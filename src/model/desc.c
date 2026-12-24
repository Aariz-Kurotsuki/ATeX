#include "model/desc.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define ATX_DESC_FILE_LIMIT (4 * 1024 * 1024)

void atx_desc_init(AtxDescriptionStore *store) {
    if (!store) return;
    memset(store, 0, sizeof *store);
}

static void desc_clear_items(AtxDescriptionStore *store) {
    if (!store) return;
    for (size_t i = 0; i < store->count; i++) {
        free(store->items[i].path);
        free(store->items[i].text);
    }
    free(store->items);
    store->items = NULL;
    store->count = 0;
    store->cap = 0;
}

void atx_desc_free(AtxDescriptionStore *store) {
    desc_clear_items(store);
}

char *atx_desc_store_path(const AtxDirs *dirs, AtxError *err) {
    if (!dirs || !dirs->data_home || !dirs->data_home[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "data directory unavailable");
        return NULL;
    }
    char *dir = atx_path_join(dirs->data_home, "atex", err);
    if (!dir) return NULL;
    char *path = atx_path_join(dir, "descriptions.tsv", err);
    free(dir);
    return path;
}

static long find_slot(const AtxDescriptionStore *store, const char *path,
                      int *found) {
    *found = 0;
    size_t lo = 0, hi = store->count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int c = strcmp(store->items[mid].path, path);
        if (c == 0) {
            *found = 1;
            return (long)mid;
        }
        if (c < 0) lo = mid + 1;
        else hi = mid;
    }
    return (long)lo;
}

const char *atx_desc_get(const AtxDescriptionStore *store, const char *path) {
    if (!store || !path || !path[0] || store->count == 0) return NULL;
    int found = 0;
    long idx = find_slot(store, path, &found);
    return found ? store->items[idx].text : NULL;
}

size_t atx_desc_char_count(const char *text) {
    if (!text) return 0;
    size_t n = 0;
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        if ((*p & 0xC0u) != 0x80u) n++;
    }
    return n;
}

/* Normalize and sanitize a description. Returns 1 with *out set, 0 when the
 * text is empty (no description), -1 on error (too long / OOM). */
static int sanitize_text(const char *text, char **out, AtxError *err) {
    *out = NULL;
    if (!text) return 0;
    const char *start = text;
    while (*start == ' ' || *start == '\t' || *start == '\n' ||
           *start == '\r')
        start++;
    const char *end = start + strlen(start);
    while (end > start &&
           (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\n' ||
            end[-1] == '\r'))
        end--;
    if (end <= start) return 0;

    size_t len = (size_t)(end - start);
    char *buf = malloc(len + 1);
    if (!buf) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return -1;
    }
    size_t n = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)start[i];
        if (c < 0x20 || c == 0x7f) c = ' ';
        buf[n++] = (char)c;
    }
    /* Trim spaces again in case control characters at edges became ' '. */
    while (n > 0 && buf[n - 1] == ' ') n--;
    size_t lead = 0;
    while (lead < n && buf[lead] == ' ') lead++;
    if (lead > 0) memmove(buf, buf + lead, n - lead);
    n -= lead;
    buf[n] = '\0';
    if (n == 0) {
        free(buf);
        return 0;
    }
    if (atx_desc_char_count(buf) > ATX_DESC_MAX_CHARS) {
        char msg[96];
        snprintf(msg, sizeof msg,
                 "Description too long (max %d characters)",
                 ATX_DESC_MAX_CHARS);
        atx_error_set(err, ATX_ERR_INVALID, "%s", msg);
        free(buf);
        return -1;
    }
    *out = buf;
    return 1;
}

/* Insert/replace/remove path in the sorted store without persisting. */
static int store_put(AtxDescriptionStore *store, const char *path,
                     const char *text, AtxError *err) {
    int found = 0;
    long idx = find_slot(store, path, &found);
    if (!text) {
        if (found) {
            free(store->items[idx].path);
            free(store->items[idx].text);
            memmove(&store->items[idx], &store->items[idx + 1],
                    (store->count - (size_t)idx - 1) * sizeof *store->items);
            store->count--;
        }
        return 0;
    }
    if (found) {
        char *copy = strdup(text);
        if (!copy) {
            atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
            return -1;
        }
        free(store->items[idx].text);
        store->items[idx].text = copy;
        return 0;
    }
    if (store->count == store->cap) {
        size_t ncap = store->cap ? store->cap * 2 : 32;
        AtxDescription *ni =
            realloc(store->items, ncap * sizeof *store->items);
        if (!ni) {
            atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
            return -1;
        }
        store->items = ni;
        store->cap = ncap;
    }
    char *pdup = strdup(path);
    char *tdup = strdup(text);
    if (!pdup || !tdup) {
        free(pdup);
        free(tdup);
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return -1;
    }
    memmove(&store->items[idx + 1], &store->items[idx],
            (store->count - (size_t)idx) * sizeof *store->items);
    store->items[idx].path = pdup;
    store->items[idx].text = tdup;
    store->count++;
    return 0;
}

static bool append_raw(char **buf, size_t *len, size_t *cap, const char *s,
                       size_t n) {
    if (*len + n + 1 > *cap) {
        size_t ncap = *cap ? *cap * 2 : 256;
        while (ncap < *len + n + 1) ncap *= 2;
        char *nb = realloc(*buf, ncap);
        if (!nb) return false;
        *buf = nb;
        *cap = ncap;
    }
    if (n) memcpy(*buf + *len, s, n);
    *len += n;
    return true;
}

static bool append_escaped(char **buf, size_t *len, size_t *cap,
                           const char *s) {
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        const char *rep = NULL;
        char tmp[2] = {(char)*p, '\0'};
        if (*p == '\\') rep = "\\\\";
        else if (*p == '\t') rep = "\\t";
        else if (*p == '\n') rep = "\\n";
        else if (*p == '\r') rep = "\\r";
        if (!rep) rep = tmp;
        if (!append_raw(buf, len, cap, rep, strlen(rep))) return false;
    }
    return true;
}

static int unescape_line(const char *s, size_t n, char **out) {
    char *buf = malloc(n + 1);
    if (!buf) return -1;
    size_t w = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '\\' && i + 1 < n) {
            char c = s[++i];
            if (c == 't') buf[w++] = '\t';
            else if (c == 'n') buf[w++] = '\n';
            else if (c == 'r') buf[w++] = '\r';
            else if (c == '\\') buf[w++] = '\\';
            else buf[w++] = c;
        } else {
            buf[w++] = s[i];
        }
    }
    buf[w] = '\0';
    *out = buf;
    return 0;
}

int atx_desc_load(AtxDescriptionStore *store, const AtxDirs *dirs,
                  AtxError *err) {
    if (!store || !dirs) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    desc_clear_items(store);
    if (err) atx_error_clear(err);
    char *path = atx_desc_store_path(dirs, err);
    if (!path) return -1;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        if (errno == ENOENT) {
            free(path);
            return 0;
        }
        int e = errno;
        atx_error_set_errno(err, (e == EACCES || e == EPERM) ? ATX_ERR_PERM
                                                             : ATX_ERR_IO,
                            e, path);
        free(path);
        return -1;
    }
    struct stat st;
    if (fstat(fd, &st) != 0) {
        int e = errno;
        atx_error_set_errno(err, ATX_ERR_IO, e, path);
        close(fd);
        free(path);
        return -1;
    }
    if (!S_ISREG(st.st_mode)) {
        atx_error_set(err, ATX_ERR_INVALID, "%s: not a regular file", path);
        close(fd);
        free(path);
        return -1;
    }
    if (st.st_size < 0 || (uintmax_t)st.st_size > ATX_DESC_FILE_LIMIT) {
        atx_error_set(err, ATX_ERR_TOO_LARGE, "%s: descriptions too large",
                      path);
        close(fd);
        free(path);
        return -1;
    }
    size_t size = (size_t)st.st_size;
    char *buf = malloc(size + 1);
    if (!buf) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        close(fd);
        free(path);
        return -1;
    }
    size_t got = 0;
    while (got < size) {
        ssize_t n = read(fd, buf + got, size - got);
        if (n < 0) {
            if (errno == EINTR) continue;
            int e = errno;
            atx_error_set_errno(err, ATX_ERR_IO, e, path);
            free(buf);
            close(fd);
            free(path);
            return -1;
        }
        if (n == 0) break;
        got += (size_t)n;
    }
    close(fd);
    free(path);
    buf[got] = '\0';

    char *line = buf;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        char *s = line;
        size_t slen = strlen(s);
        if (slen > 0 && s[slen - 1] == '\r') s[--slen] = '\0';
        if (slen > 0 && s[0] != '#') {
            char *tab = strchr(s, '\t');
            if (tab) {
                *tab = '\0';
                char *raw_path = NULL, *raw_text = NULL;
                if (unescape_line(s, strlen(s), &raw_path) == 0 &&
                    unescape_line(tab + 1, strlen(tab + 1), &raw_text) == 0) {
                    AtxError nerr;
                    atx_error_clear(&nerr);
                    char *norm = atx_path_normalize(raw_path, &nerr);
                    if (norm && raw_text[0] &&
                        atx_desc_char_count(raw_text) <= ATX_DESC_MAX_CHARS) {
                        AtxError perr;
                        atx_error_clear(&perr);
                        if (store_put(store, norm, raw_text, &perr) != 0) {
                            free(norm);
                            free(raw_path);
                            free(raw_text);
                            free(buf);
                            atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
                            return -1;
                        }
                    }
                    free(norm);
                }
                free(raw_path);
                free(raw_text);
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    free(buf);
    return 0;
}

int atx_desc_save(const AtxDescriptionStore *store, const AtxDirs *dirs,
                  AtxError *err) {
    if (!store || !dirs) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    char *path = atx_desc_store_path(dirs, err);
    if (!path) return -1;
    if (store->count == 0) {
        if (unlink(path) != 0 && errno != ENOENT) {
            int e = errno;
            atx_error_set_errno(err, (e == EACCES || e == EPERM) ? ATX_ERR_PERM
                                                                 : ATX_ERR_IO,
                                e, path);
            free(path);
            return -1;
        }
        free(path);
        return 0;
    }
    char *dir = atx_path_dirname_dup(path, err);
    if (!dir) {
        free(path);
        return -1;
    }
    if (atx_mkdir_p(dir, err) != 0) {
        free(dir);
        free(path);
        return -1;
    }
    free(dir);

    char *buf = NULL;
    size_t len = 0, cap = 0;
    const char *hdr = "# atex descriptions v1\n";
    bool ok = append_raw(&buf, &len, &cap, hdr, strlen(hdr));
    for (size_t i = 0; ok && i < store->count; i++) {
        ok = append_escaped(&buf, &len, &cap, store->items[i].path) &&
             append_raw(&buf, &len, &cap, "\t", 1) &&
             append_escaped(&buf, &len, &cap, store->items[i].text) &&
             append_raw(&buf, &len, &cap, "\n", 1);
    }
    if (!ok || !buf) {
        free(buf);
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        free(path);
        return -1;
    }
    int rc = atx_write_file_atomic(path, buf, len, err);
    free(buf);
    free(path);
    return rc;
}

/* Normalize path for storage; returns NULL with err set on failure. */
static char *norm_key(const char *path, AtxError *err) {
    if (!path || !path[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "empty path");
        return NULL;
    }
    return atx_path_normalize(path, err);
}

int atx_desc_set(AtxDescriptionStore *store, const AtxDirs *dirs,
                 const char *path, const char *text, AtxError *err) {
    if (!store || !dirs) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    if (err) atx_error_clear(err);
    char *key = norm_key(path, err);
    if (!key) return -1;
    char *clean = NULL;
    if (sanitize_text(text, &clean, err) < 0) {
        free(key);
        return -1;
    }
    /* Save a snapshot for rollback. */
    const char *old = atx_desc_get(store, key);
    char *old_copy = old ? strdup(old) : NULL;
    bool had_old = old != NULL;
    if (old && !old_copy) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        free(key);
        free(clean);
        return -1;
    }
    if (store_put(store, key, clean, err) != 0) {
        free(old_copy);
        free(key);
        free(clean);
        return -1;
    }
    if (atx_desc_save(store, dirs, err) != 0) {
        AtxError ignore;
        atx_error_clear(&ignore);
        (void)store_put(store, key, had_old ? old_copy : NULL, &ignore);
        free(old_copy);
        free(key);
        free(clean);
        return -1;
    }
    free(old_copy);
    free(key);
    free(clean);
    return 0;
}

int atx_desc_remove(AtxDescriptionStore *store, const AtxDirs *dirs,
                    const char *path, AtxError *err) {
    if (!store || !dirs) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    char *key = norm_key(path, err);
    if (!key) return -1;
    int found = 0;
    find_slot(store, key, &found);
    free(key);
    if (!found) return 0;
    return atx_desc_set(store, dirs, path, "", err);
}

int atx_desc_rename(AtxDescriptionStore *store, const AtxDirs *dirs,
                    const char *old_path, const char *new_path, AtxError *err) {
    if (!store || !dirs) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    if (err) atx_error_clear(err);
    char *old_norm = norm_key(old_path, err);
    if (!old_norm) return -1;
    const char *old_text = atx_desc_get(store, old_norm);
    if (!old_text) {
        free(old_norm);
        return 0;
    }
    char *new_key = norm_key(new_path, err);
    if (!new_key) {
        free(old_norm);
        return -1;
    }
    if (strcmp(old_norm, new_key) == 0) {
        free(old_norm);
        free(new_key);
        return 0;
    }
    char *old_copy = strdup(old_text);
    char *new_prev = NULL;
    const char *existing_new = atx_desc_get(store, new_key);
    if (existing_new) new_prev = strdup(existing_new);

    /* Move: put new entry, remove old entry, then persist once. */
    AtxError ignore;
    atx_error_clear(&ignore);
    if (store_put(store, new_key, old_text, &ignore) != 0 ||
        store_put(store, old_norm, NULL, &ignore) != 0) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        free(old_copy);
        free(new_prev);
        free(old_norm);
        free(new_key);
        return -1;
    }
    if (atx_desc_save(store, dirs, err) != 0) {
        atx_error_clear(&ignore);
        (void)store_put(store, new_key, new_prev, &ignore);
        (void)store_put(store, old_norm, old_copy, &ignore);
        free(old_copy);
        free(new_prev);
        free(old_norm);
        free(new_key);
        return -1;
    }
    free(old_copy);
    free(new_prev);
    free(old_norm);
    free(new_key);
    return 0;
}
