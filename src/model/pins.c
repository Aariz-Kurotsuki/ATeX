#define _DEFAULT_SOURCE
#include "model/pins.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define ATX_PIN_FILE_LIMIT (256 * 1024)
#define ATX_PIN_MAX_COUNT 256

static const char *const default_names[] = {
    "Desktop", "Downloads", "Documents", "Pictures", "Music", "Videos"};

void atx_pin_init(AtxPinStore *store) {
    if (!store) return;
    memset(store, 0, sizeof *store);
}

void atx_pin_free(AtxPinStore *store) {
    if (!store) return;
    for (size_t i = 0; i < store->count; i++) free(store->paths[i]);
    free(store->paths);
    memset(store, 0, sizeof *store);
}

char *atx_pin_store_path(const AtxDirs *dirs, AtxError *err) {
    if (!dirs || !dirs->data_home || !dirs->data_home[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "data directory unavailable");
        return NULL;
    }
    char *dir = atx_path_join(dirs->data_home, "atex", err);
    if (!dir) return NULL;
    char *path = atx_path_join(dir, "pins.tsv", err);
    free(dir);
    return path;
}

static ssize_t pin_find(const AtxPinStore *store, const char *path) {
    for (size_t i = 0; i < store->count; i++) {
        if (strcmp(store->paths[i], path) == 0) return (ssize_t)i;
    }
    return -1;
}

bool atx_pin_contains(const AtxPinStore *store, const char *path) {
    if (!store || !path || !path[0]) return false;
    return pin_find(store, path) >= 0;
}

static int pin_insert_raw(AtxPinStore *store, const char *path, AtxError *err) {
    if (store->count >= ATX_PIN_MAX_COUNT) {
        atx_error_set(err, ATX_ERR_TOO_LARGE, "too many pinned folders");
        return -1;
    }
    if (store->count == store->cap) {
        size_t ncap = store->cap ? store->cap * 2 : 8;
        char **np = realloc(store->paths, ncap * sizeof *store->paths);
        if (!np) {
            atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
            return -1;
        }
        store->paths = np;
        store->cap = ncap;
    }
    char *dup = strdup(path);
    if (!dup) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return -1;
    }
    store->paths[store->count++] = dup;
    return 0;
}

static void pin_remove_at(AtxPinStore *store, size_t idx) {
    free(store->paths[idx]);
    memmove(&store->paths[idx], &store->paths[idx + 1],
            (store->count - idx - 1) * sizeof *store->paths);
    store->count--;
}

static void pin_defaults(AtxPinStore *store, const AtxDirs *dirs) {
    if (!dirs || !dirs->home) return;
    for (size_t i = 0; i < sizeof default_names / sizeof default_names[0]; i++) {
        char *path = atx_path_join(dirs->home, default_names[i], NULL);
        if (!path) continue;
        struct stat st;
        if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
            AtxError ignore;
            atx_error_clear(&ignore);
            if (atx_pin_contains(store, path) == false)
                (void)pin_insert_raw(store, path, &ignore);
        }
        free(path);
    }
}

static int check_size(int fd, const char *path, AtxError *err) {
    struct stat st;
    if (fstat(fd, &st) != 0) {
        atx_error_set_errno(err, ATX_ERR_IO, errno, path);
        return -1;
    }
    if (!S_ISREG(st.st_mode)) {
        atx_error_set(err, ATX_ERR_INVALID, "%s: not a regular file", path);
        return -1;
    }
    if (st.st_size < 0 || (uintmax_t)st.st_size > ATX_PIN_FILE_LIMIT) {
        atx_error_set(err, ATX_ERR_TOO_LARGE, "%s: pins file too large", path);
        return -1;
    }
    return 0;
}

int atx_pin_load(AtxPinStore *store, const AtxDirs *dirs, AtxError *err) {
    if (!store || !dirs) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    atx_pin_free(store);
    if (err) atx_error_clear(err);
    char *path = atx_pin_store_path(dirs, err);
    if (!path) return -1;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        int e = errno;
        if (e == ENOENT) {
            free(path);
            pin_defaults(store, dirs);
            return 0;
        }
        atx_error_set_errno(err, (e == EACCES || e == EPERM) ? ATX_ERR_PERM
                                                             : ATX_ERR_IO,
                            e, path);
        free(path);
        return -1;
    }
    if (check_size(fd, path, err) != 0) {
        close(fd);
        free(path);
        return -1;
    }
    /* Bounded read (small file; also tolerate proc-like st_size quirks). */
    size_t cap = 1024, len = 0;
    char *buf = malloc(cap);
    if (!buf) {
        close(fd);
        free(path);
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return -1;
    }
    for (;;) {
        if (len + 1 >= cap) {
            if (cap >= ATX_PIN_FILE_LIMIT + 1) break;
            size_t ncap = cap * 2;
            if (ncap > ATX_PIN_FILE_LIMIT + 1) ncap = ATX_PIN_FILE_LIMIT + 1;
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
        ssize_t n = read(fd, buf + len, cap - 1 - len);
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
        len += (size_t)n;
    }
    close(fd);
    free(path);
    buf[len] = '\0';

    char *line = buf;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        size_t ll = strlen(line);
        if (ll > 0 && line[ll - 1] == '\r') line[--ll] = '\0';
        if (ll > 0 && line[0] != '#' && line[0] == '/') {
            AtxError nerr;
            atx_error_clear(&nerr);
            char *norm = atx_path_normalize(line, &nerr);
            if (norm) {
                if (!atx_pin_contains(store, norm) &&
                    store->count < ATX_PIN_MAX_COUNT) {
                    AtxError perr;
                    atx_error_clear(&perr);
                    (void)pin_insert_raw(store, norm, &perr);
                }
                free(norm);
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    free(buf);
    return 0;
}

static bool append_all(char **buf, size_t *len, size_t *cap, const char *s,
                       size_t n) {
    if (*len + n + 1 > *cap) {
        size_t ncap = *cap ? *cap * 2 : 256;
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

static bool append_path_line(char **buf, size_t *len, size_t *cap,
                             const char *path) {
    /* Paths with embedded newlines cannot be represented line-wise. */
    if (strchr(path, '\n')) return true;
    return append_all(buf, len, cap, path, strlen(path)) &&
           append_all(buf, len, cap, "\n", 1);
}

int atx_pin_save(const AtxPinStore *store, const AtxDirs *dirs,
                 AtxError *err) {
    if (!store || !dirs) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    char *path = atx_pin_store_path(dirs, err);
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
    const char *hdr = "# atex pinned folders v1\n";
    bool ok = append_all(&buf, &len, &cap, hdr, strlen(hdr));
    for (size_t i = 0; ok && i < store->count; i++)
        ok = append_path_line(&buf, &len, &cap, store->paths[i]);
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

int atx_pin_add(AtxPinStore *store, const AtxDirs *dirs, const char *path,
                AtxError *err) {
    if (!store || !dirs || !path || !path[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    if (err) atx_error_clear(err);
    char *norm = atx_path_normalize(path, err);
    if (!norm) return -1;
    if (atx_pin_contains(store, norm)) {
        free(norm);
        return 0;
    }
    if (pin_insert_raw(store, norm, err) != 0) {
        free(norm);
        return -1;
    }
    free(norm);
    if (atx_pin_save(store, dirs, err) != 0) {
        size_t idx = store->count - 1;
        pin_remove_at(store, idx);
        return -1;
    }
    return 0;
}

int atx_pin_remove(AtxPinStore *store, const AtxDirs *dirs, const char *path,
                   AtxError *err) {
    if (!store || !dirs || !path || !path[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    if (err) atx_error_clear(err);
    char *norm = atx_path_normalize(path, err);
    if (!norm) return -1;
    ssize_t idx = pin_find(store, norm);
    if (idx < 0) {
        free(norm);
        return 0;
    }
    /* Detach without freeing so a failed save can put the same pointer back. */
    char *saved = store->paths[idx];
    memmove(&store->paths[idx], &store->paths[idx + 1],
            (store->count - (size_t)idx - 1) * sizeof *store->paths);
    store->count--;
    if (atx_pin_save(store, dirs, err) != 0) {
        /* Roll back by inserting at the original position. */
        AtxError ignore;
        atx_error_clear(&ignore);
        if (store->count == store->cap) {
            size_t ncap = store->cap ? store->cap * 2 : 8;
            char **np = realloc(store->paths, ncap * sizeof *store->paths);
            if (np) {
                store->paths = np;
                store->cap = ncap;
            }
        }
        if (store->count < store->cap) {
            memmove(&store->paths[idx + 1], &store->paths[idx],
                    (store->count - (size_t)idx) * sizeof *store->paths);
            store->paths[idx] = saved;
            store->count++;
        } else {
            free(saved);
        }
        free(norm);
        return -1;
    }
    free(saved);
    free(norm);
    return 0;
}
