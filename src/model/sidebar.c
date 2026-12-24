#define _DEFAULT_SOURCE
#include "model/sidebar.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define ATX_SIDEBAR_FILE_LIMIT (256 * 1024)
#define ATX_SIDEBAR_MAX_ITEMS 512

void atx_sidebar_init(AtxSidebarLayout *layout) {
    if (!layout) return;
    memset(layout, 0, sizeof *layout);
}

void atx_sidebar_clear(AtxSidebarLayout *layout) {
    if (!layout) return;
    for (size_t i = 0; i < layout->count; i++) free(layout->items[i].path);
    free(layout->items);
    for (size_t i = 0; i < layout->hidden_count; i++)
        free(layout->hidden[i]);
    free(layout->hidden);
    memset(layout, 0, sizeof *layout);
}

void atx_sidebar_free(AtxSidebarLayout *layout) {
    atx_sidebar_clear(layout);
}

char *atx_sidebar_store_path(const AtxDirs *dirs, AtxError *err) {
    if (!dirs || !dirs->data_home || !dirs->data_home[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "data directory unavailable");
        return NULL;
    }
    char *dir = atx_path_join(dirs->data_home, "atex", err);
    if (!dir) return NULL;
    char *path = atx_path_join(dir, "sidebar.tsv", err);
    free(dir);
    return path;
}

static ssize_t layout_find(const AtxSidebarLayout *layout, const char *path) {
    for (size_t i = 0; i < layout->count; i++) {
        if (strcmp(layout->items[i].path, path) == 0) return (ssize_t)i;
    }
    return -1;
}

static int layout_append_raw(AtxSidebarLayout *layout, int cat,
                             const char *path, AtxError *err) {
    if (layout->count >= ATX_SIDEBAR_MAX_ITEMS) {
        atx_error_set(err, ATX_ERR_TOO_LARGE, "too many sidebar entries");
        return -1;
    }
    if (layout->count == layout->cap) {
        size_t ncap = layout->cap ? layout->cap * 2 : 16;
        AtxSidebarItem *ni = realloc(layout->items, ncap * sizeof *ni);
        if (!ni) {
            atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
            return -1;
        }
        layout->items = ni;
        layout->cap = ncap;
    }
    char *dup = strdup(path);
    if (!dup) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return -1;
    }
    layout->items[layout->count].path = dup;
    layout->items[layout->count].cat = cat;
    layout->count++;
    return 0;
}

static void layout_remove_at(AtxSidebarLayout *layout, size_t idx) {
    free(layout->items[idx].path);
    memmove(&layout->items[idx], &layout->items[idx + 1],
            (layout->count - idx - 1) * sizeof *layout->items);
    layout->count--;
}

static ssize_t hidden_find(const AtxSidebarLayout *layout, const char *path) {
    for (size_t i = 0; i < layout->hidden_count; i++) {
        if (strcmp(layout->hidden[i], path) == 0) return (ssize_t)i;
    }
    return -1;
}

static void hidden_remove_at(AtxSidebarLayout *layout, size_t idx) {
    free(layout->hidden[idx]);
    memmove(&layout->hidden[idx], &layout->hidden[idx + 1],
            (layout->hidden_count - idx - 1) * sizeof *layout->hidden);
    layout->hidden_count--;
}

static int hidden_append(AtxSidebarLayout *layout, const char *path,
                         AtxError *err) {
    if (layout->hidden_count >= ATX_SIDEBAR_MAX_ITEMS) {
        atx_error_set(err, ATX_ERR_TOO_LARGE, "too many hidden sidebar entries");
        return -1;
    }
    if (layout->hidden_count == layout->hidden_cap) {
        size_t ncap = layout->hidden_cap ? layout->hidden_cap * 2 : 8;
        char **nh = realloc(layout->hidden, ncap * sizeof *nh);
        if (!nh) {
            atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
            return -1;
        }
        layout->hidden = nh;
        layout->hidden_cap = ncap;
    }
    char *dup = strdup(path);
    if (!dup) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return -1;
    }
    layout->hidden[layout->hidden_count++] = dup;
    return 0;
}

bool atx_sidebar_is_hidden(const AtxSidebarLayout *layout, const char *path) {
    if (!layout || !path) return false;
    return hidden_find(layout, path) >= 0;
}

int atx_sidebar_hide(AtxSidebarLayout *layout, const char *path,
                     AtxError *err) {
    if (!layout || !path || path[0] != '/') {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    if (err) atx_error_clear(err);
    char *norm = atx_path_normalize(path, err);
    if (!norm) return -1;
    atx_sidebar_remove(layout, norm);
    if (hidden_find(layout, norm) >= 0) {
        free(norm);
        return 0;
    }
    int rc = hidden_append(layout, norm, err);
    free(norm);
    return rc == 0 ? 1 : -1;
}

int atx_sidebar_remove(AtxSidebarLayout *layout, const char *path) {
    if (!layout || !path || !path[0]) return 0;
    ssize_t idx = layout_find(layout, path);
    if (idx < 0) return 0;
    layout_remove_at(layout, (size_t)idx);
    return 1;
}

int atx_sidebar_insert(AtxSidebarLayout *layout, int cat, size_t index,
                       const char *path, AtxError *err) {
    if (!layout || !path || path[0] != '/' || cat < 0 ||
        cat >= ATX_SB_CAT_COUNT) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    if (err) atx_error_clear(err);
    char *norm = atx_path_normalize(path, err);
    if (!norm) return -1;
    ssize_t old = layout_find(layout, norm);
    if (old >= 0) layout_remove_at(layout, (size_t)old);
    ssize_t hi = hidden_find(layout, norm);
    if (hi >= 0) hidden_remove_at(layout, (size_t)hi);
    /* Find the global insertion point within the category's block. */
    size_t seen = 0, pos = layout->count;
    for (size_t i = 0; i < layout->count; i++) {
        if (layout->items[i].cat < cat) continue;
        if (layout->items[i].cat > cat) {
            pos = i;
            break;
        }
        if (seen == index) {
            pos = i;
            break;
        }
        seen++;
    }
    if (layout->count >= ATX_SIDEBAR_MAX_ITEMS) {
        free(norm);
        atx_error_set(err, ATX_ERR_TOO_LARGE, "too many sidebar entries");
        return -1;
    }
    if (layout->count == layout->cap) {
        size_t ncap = layout->cap ? layout->cap * 2 : 16;
        AtxSidebarItem *ni = realloc(layout->items, ncap * sizeof *ni);
        if (!ni) {
            free(norm);
            atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
            return -1;
        }
        layout->items = ni;
        layout->cap = ncap;
    }
    memmove(&layout->items[pos + 1], &layout->items[pos],
            (layout->count - pos) * sizeof *layout->items);
    layout->items[pos].path = norm;
    layout->items[pos].cat = cat;
    layout->count++;
    return 1;
}

int atx_sidebar_place(AtxSidebarLayout *layout, int cat, const char *path,
                      AtxError *err) {
    if (!layout || !path || path[0] != '/' || cat < 0 ||
        cat >= ATX_SB_CAT_COUNT) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    if (err) atx_error_clear(err);
    char *norm = atx_path_normalize(path, err);
    if (!norm) return -1;
    ssize_t old = layout_find(layout, norm);
    if (old >= 0 && layout->items[old].cat == cat) {
        bool later_same = false;
        for (size_t i = (size_t)old + 1; i < layout->count; i++) {
            if (layout->items[i].cat == cat) {
                later_same = true;
                break;
            }
        }
        if (!later_same) {
            free(norm);
            return 0;
        }
    }
    int rc = atx_sidebar_insert(layout, cat, (size_t)-1, norm, err);
    free(norm);
    return rc == 0 ? 1 : rc;
}

static bool append_all(char **buf, size_t *len, size_t *cap, const char *s,
                       size_t n) {
    if (*len + n + 1 > *cap) {
        size_t ncap = *cap ? *cap * 2 : 512;
        while (ncap < *len + n + 1) ncap *= 2;
        char *nb = realloc(*buf, ncap);
        if (!nb) return false;
        *buf = nb;
        *cap = ncap;
    }
    memcpy(*buf + *len, s, n);
    *len += n;
    return true;
}

static bool append_escaped(char **buf, size_t *len, size_t *cap,
                           const char *s) {
    for (const char *p = s; *p; p++) {
        const char *rep = NULL;
        char tmp[2] = {0, 0};
        switch (*p) {
            case '\\': rep = "\\\\"; break;
            case '\t': rep = "\\t"; break;
            case '\n': rep = "\\n"; break;
            case '\r': rep = "\\r"; break;
            default: tmp[0] = *p; rep = tmp; break;
        }
        if (!append_all(buf, len, cap, rep, strlen(rep))) return false;
    }
    return true;
}

int atx_sidebar_save(const AtxSidebarLayout *layout, const AtxDirs *dirs,
                     AtxError *err) {
    if (!layout || !dirs) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    char *path = atx_sidebar_store_path(dirs, err);
    if (!path) return -1;
    if (layout->count == 0 && layout->hidden_count == 0) {
        if (unlink(path) != 0 && errno != ENOENT) {
            int e = errno;
            atx_error_set_errno(err,
                                (e == EACCES || e == EPERM) ? ATX_ERR_PERM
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
    const char *hdr = "# atex sidebar layout v1\n";
    bool ok = append_all(&buf, &len, &cap, hdr, strlen(hdr));
    for (size_t i = 0; ok && i < layout->count; i++) {
        char catbuf[16];
        snprintf(catbuf, sizeof catbuf, "%d\t", layout->items[i].cat);
        ok = append_all(&buf, &len, &cap, catbuf, strlen(catbuf)) &&
             append_escaped(&buf, &len, &cap, layout->items[i].path) &&
             append_all(&buf, &len, &cap, "\n", 1);
    }
    for (size_t i = 0; ok && i < layout->hidden_count; i++) {
        ok = append_all(&buf, &len, &cap, "h\t", 2) &&
             append_escaped(&buf, &len, &cap, layout->hidden[i]) &&
             append_all(&buf, &len, &cap, "\n", 1);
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

static char *unescape_field(const char *s, size_t len) {
    char *out = malloc(len + 1);
    if (!out) return NULL;
    size_t j = 0;
    for (size_t i = 0; i < len; i++) {
        if (s[i] == '\\' && i + 1 < len) {
            char c = s[++i];
            if (c == 't') out[j++] = '\t';
            else if (c == 'n') out[j++] = '\n';
            else if (c == 'r') out[j++] = '\r';
            else if (c == '\\') out[j++] = '\\';
            else out[j++] = c;
        } else {
            out[j++] = s[i];
        }
    }
    out[j] = '\0';
    return out;
}

int atx_sidebar_load(AtxSidebarLayout *layout, const AtxDirs *dirs,
                     AtxError *err) {
    if (!layout || !dirs) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    atx_sidebar_clear(layout);
    if (err) atx_error_clear(err);
    char *path = atx_sidebar_store_path(dirs, err);
    if (!path) return -1;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        int e = errno;
        if (e == ENOENT) {
            free(path);
            return 0;
        }
        atx_error_set_errno(err,
                            (e == EACCES || e == EPERM) ? ATX_ERR_PERM
                                                        : ATX_ERR_IO,
                            e, path);
        free(path);
        return -1;
    }
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 ||
        (uintmax_t)st.st_size > ATX_SIDEBAR_FILE_LIMIT) {
        atx_error_set(err, ATX_ERR_INVALID, "%s: invalid sidebar file", path);
        close(fd);
        free(path);
        return -1;
    }
    size_t cap = st.st_size > 0 ? (size_t)st.st_size + 1 : 1024;
    if (cap > ATX_SIDEBAR_FILE_LIMIT + 1) cap = ATX_SIDEBAR_FILE_LIMIT + 1;
    char *buf = malloc(cap);
    if (!buf) {
        close(fd);
        free(path);
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return -1;
    }
    size_t got = 0;
    for (;;) {
        if (got + 1 >= cap) {
            if (cap >= ATX_SIDEBAR_FILE_LIMIT + 1) break;
            size_t ncap = cap * 2;
            if (ncap > ATX_SIDEBAR_FILE_LIMIT + 1)
                ncap = ATX_SIDEBAR_FILE_LIMIT + 1;
            char *nb = realloc(buf, ncap);
            if (!nb) {
                free(buf);
                close(fd);
                free(path);
                atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
                return -1;
            }
            buf = nb;
            cap = ncap;
        }
        ssize_t n = read(fd, buf + got, cap - 1 - got);
        if (n < 0) {
            if (errno == EINTR) continue;
            int e = errno;
            free(buf);
            close(fd);
            atx_error_set_errno(err, ATX_ERR_IO, e, path);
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
        size_t ll = strlen(line);
        if (ll > 0 && line[ll - 1] == '\r') line[--ll] = '\0';
        if (ll > 0 && line[0] != '#') {
            char *tab = strchr(line, '\t');
            if (tab) {
                *tab = '\0';
                int cat = -1;
                bool hide = strcmp(line, "h") == 0;
                if (strlen(line) == 1 && line[0] >= '0' &&
                    line[0] < '0' + ATX_SB_CAT_COUNT)
                    cat = line[0] - '0';
                char *raw = unescape_field(tab + 1, strlen(tab + 1));
                if (raw && (cat >= 0 || hide) && raw[0] == '/') {
                    AtxError nerr;
                    atx_error_clear(&nerr);
                    char *norm = atx_path_normalize(raw, &nerr);
                    if (norm) {
                        if (hide) {
                            if (layout_find(layout, norm) < 0 &&
                                hidden_find(layout, norm) < 0) {
                                AtxError aerr;
                                atx_error_clear(&aerr);
                                (void)hidden_append(layout, norm, &aerr);
                            }
                        } else if (layout_find(layout, norm) < 0 &&
                                   layout->count < ATX_SIDEBAR_MAX_ITEMS) {
                            ssize_t hi = hidden_find(layout, norm);
                            if (hi >= 0) hidden_remove_at(layout, (size_t)hi);
                            AtxError aerr;
                            atx_error_clear(&aerr);
                            (void)layout_append_raw(layout, cat, norm, &aerr);
                        }
                        free(norm);
                    }
                }
                free(raw);
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    free(buf);
    return 0;
}
