#define _DEFAULT_SOURCE
#include "model/favrecent.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define LIST_FILE_LIMIT (256 * 1024)

static void list_free(char ***paths, size_t *count) {
    if (!paths) return;
    for (size_t i = 0; *paths && i < *count; i++) free((*paths)[i]);
    free(*paths);
    *paths = NULL;
    *count = 0;
}

static ssize_t list_find(char **paths, size_t count, const char *path) {
    for (size_t i = 0; i < count; i++) {
        if (strcmp(paths[i], path) == 0) return (ssize_t)i;
    }
    return -1;
}

static int list_insert_raw(char ***paths, size_t *count, size_t *cap,
                           const char *path, AtxError *err) {
    if (*count == *cap) {
        size_t ncap = *cap ? *cap * 2 : 8;
        char **np = realloc(*paths, ncap * sizeof *np);
        if (!np) {
            atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
            return -1;
        }
        *paths = np;
        *cap = ncap;
    }
    char *dup = strdup(path);
    if (!dup) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return -1;
    }
    (*paths)[(*count)++] = dup;
    return 0;
}

static void list_remove_at(char ***paths, size_t *count, size_t idx) {
    free((*paths)[idx]);
    memmove(&(*paths)[idx], &(*paths)[idx + 1],
            (*count - idx - 1) * sizeof **paths);
    (*count)--;
}

static char *store_path(const AtxDirs *dirs, const char *name, AtxError *err) {
    if (!dirs || !dirs->data_home || !dirs->data_home[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "data directory unavailable");
        return NULL;
    }
    char *dir = atx_path_join(dirs->data_home, "atex", err);
    if (!dir) return NULL;
    char *path = atx_path_join(dir, name, err);
    free(dir);
    return path;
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
    if (st.st_size < 0 || (uintmax_t)st.st_size > LIST_FILE_LIMIT) {
        atx_error_set(err, ATX_ERR_TOO_LARGE, "%s: file too large", path);
        return -1;
    }
    return 0;
}

static int list_load(char ***paths, size_t *count, size_t *cap, size_t max,
                     const AtxDirs *dirs, const char *name, AtxError *err) {
    if (!paths || !count || !cap) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    list_free(paths, count);
    *cap = 0;
    if (err) atx_error_clear(err);
    char *path = store_path(dirs, name, err);
    if (!path) return -1;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        int e = errno;
        if (e == ENOENT) {
            free(path);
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
    size_t bcap = 1024, len = 0;
    char *buf = malloc(bcap);
    if (!buf) {
        close(fd);
        free(path);
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return -1;
    }
    for (;;) {
        if (len + 1 >= bcap) {
            if (bcap >= LIST_FILE_LIMIT + 1) break;
            size_t ncap = bcap * 2;
            if (ncap > LIST_FILE_LIMIT + 1) ncap = LIST_FILE_LIMIT + 1;
            char *nb = realloc(buf, ncap);
            if (!nb) {
                free(buf);
                close(fd);
                free(path);
                atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
                return -1;
            }
            buf = nb;
            bcap = ncap;
        }
        ssize_t n = read(fd, buf + len, bcap - 1 - len);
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
    while (line && *line && *count < max) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        size_t ll = strlen(line);
        if (ll > 0 && line[ll - 1] == '\r') line[--ll] = '\0';
        if (ll > 0 && line[0] != '#' && line[0] == '/') {
            AtxError nerr;
            atx_error_clear(&nerr);
            char *norm = atx_path_normalize(line, &nerr);
            if (norm) {
                if (list_find(*paths, *count, norm) < 0) {
                    AtxError perr;
                    atx_error_clear(&perr);
                    (void)list_insert_raw(paths, count, cap, norm, &perr);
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

static int list_save(char **paths, size_t count, const AtxDirs *dirs,
                     const char *name, const char *hdr, AtxError *err) {
    if (!dirs) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    char *path = store_path(dirs, name, err);
    if (!path) return -1;
    if (count == 0) {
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
    bool ok = append_all(&buf, &len, &cap, hdr, strlen(hdr));
    for (size_t i = 0; ok && i < count; i++) {
        if (strchr(paths[i], '\n')) continue;
        ok = append_all(&buf, &len, &cap, paths[i], strlen(paths[i])) &&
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

/* Add with rollback: append when !front, insert at 0 (dropping existing and
 * trimming to max) when front. */
static int list_add(char ***paths, size_t *count, size_t *cap, size_t max,
                    const char *path, bool front, const AtxDirs *dirs,
                    const char *name, const char *hdr, AtxError *err) {
    if (!paths || !count || !cap || !dirs || !path || !path[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    if (err) atx_error_clear(err);
    char *norm = atx_path_normalize(path, err);
    if (!norm) return -1;
    if (norm[0] != '/') {
        free(norm);
        atx_error_set(err, ATX_ERR_INVALID, "path must be absolute");
        return -1;
    }
    ssize_t found = list_find(*paths, *count, norm);
    if (!front && found >= 0) {
        free(norm);
        return 0;
    }
    /* Snapshot for rollback (bounded small list). */
    char **old = NULL;
    if (*count > 0) {
        old = malloc(*count * sizeof *old);
        if (!old) {
            free(norm);
            atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
            return -1;
        }
        for (size_t i = 0; i < *count; i++) {
            old[i] = strdup((*paths)[i]);
            if (!old[i]) {
                for (size_t k = 0; k < i; k++) free(old[k]);
                free(old);
                free(norm);
                atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
                return -1;
            }
        }
    }
    size_t old_count = *count;
    if (front) {
        if (found >= 0) list_remove_at(paths, count, (size_t)found);
        if (*count >= max) list_remove_at(paths, count, *count - 1);
        if (list_insert_raw(paths, count, cap, norm, err) != 0) {
            goto fail;
        }
        /* Move the new entry from the end to the front. */
        char *item = (*paths)[*count - 1];
        memmove(&(*paths)[1], &(*paths)[0], (*count - 1) * sizeof **paths);
        (*paths)[0] = item;
    } else {
        if (*count >= max) {
            free(norm);
            for (size_t i = 0; i < old_count; i++) free(old[i]);
            free(old);
            return 0;
        }
        if (list_insert_raw(paths, count, cap, norm, err) != 0) goto fail;
    }
    if (list_save(*paths, *count, dirs, name, hdr, err) != 0) goto fail;
    for (size_t i = 0; i < old_count; i++) free(old[i]);
    free(old);
    free(norm);
    return 0;

fail:
    list_free(paths, count);
    *paths = old;
    *count = old_count;
    *cap = old_count;
    free(norm);
    return -1;
}

static int list_remove(char ***paths, size_t *count, size_t *cap,
                       const char *path, const AtxDirs *dirs,
                       const char *name, const char *hdr, AtxError *err) {
    if (!paths || !count || !cap || !dirs || !path || !path[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    if (err) atx_error_clear(err);
    char *norm = atx_path_normalize(path, err);
    if (!norm) return -1;
    ssize_t idx = list_find(*paths, *count, norm);
    if (idx < 0) {
        free(norm);
        return 0;
    }
    char *saved = (*paths)[idx];
    memmove(&(*paths)[idx], &(*paths)[idx + 1],
            (*count - (size_t)idx - 1) * sizeof **paths);
    (*count)--;
    if (list_save(*paths, *count, dirs, name, hdr, err) != 0) {
        /* Roll back by re-inserting at the original index. */
        if (*count == *cap) {
            size_t ncap = *cap ? *cap * 2 : 8;
            char **np = realloc(*paths, ncap * sizeof **paths);
            if (np) {
                *paths = np;
                *cap = ncap;
            }
        }
        if (*count < *cap) {
            memmove(&(*paths)[idx + 1], &(*paths)[idx],
                    (*count - (size_t)idx) * sizeof **paths);
            (*paths)[idx] = saved;
            (*count)++;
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

void atx_fav_init(AtxFavoriteStore *store) {
    if (store) memset(store, 0, sizeof *store);
}

void atx_fav_free(AtxFavoriteStore *store) {
    if (!store) return;
    list_free(&store->paths, &store->count);
    store->cap = 0;
}

int atx_fav_load(AtxFavoriteStore *store, const AtxDirs *dirs, AtxError *err) {
    if (!store) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    return list_load(&store->paths, &store->count, &store->cap, ATX_FAV_MAX,
                     dirs, "favorites.tsv", err);
}

int atx_fav_save(const AtxFavoriteStore *store, const AtxDirs *dirs,
                 AtxError *err) {
    if (!store) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    return list_save(store->paths, store->count, dirs, "favorites.tsv",
                     "# atex favorites v1\n", err);
}

bool atx_fav_contains(const AtxFavoriteStore *store, const char *path) {
    if (!store || !path || !path[0]) return false;
    return list_find(store->paths, store->count, path) >= 0;
}

int atx_fav_add(AtxFavoriteStore *store, const AtxDirs *dirs,
                const char *path, AtxError *err) {
    if (!store) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    return list_add(&store->paths, &store->count, &store->cap, ATX_FAV_MAX,
                    path, false, dirs, "favorites.tsv", "# atex favorites v1\n",
                    err);
}

int atx_fav_remove(AtxFavoriteStore *store, const AtxDirs *dirs,
                   const char *path, AtxError *err) {
    if (!store) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    return list_remove(&store->paths, &store->count, &store->cap, path, dirs,
                       "favorites.tsv", "# atex favorites v1\n", err);
}

void atx_recent_init(AtxRecentStore *store) {
    if (store) memset(store, 0, sizeof *store);
}

void atx_recent_free(AtxRecentStore *store) {
    if (!store) return;
    list_free(&store->paths, &store->count);
    store->cap = 0;
}

int atx_recent_load(AtxRecentStore *store, const AtxDirs *dirs,
                    AtxError *err) {
    if (!store) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    return list_load(&store->paths, &store->count, &store->cap, ATX_RECENT_MAX,
                     dirs, "recent.tsv", err);
}

int atx_recent_save(const AtxRecentStore *store, const AtxDirs *dirs,
                    AtxError *err) {
    if (!store) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    return list_save(store->paths, store->count, dirs, "recent.tsv",
                     "# atex recent files v1\n", err);
}

bool atx_recent_contains(const AtxRecentStore *store, const char *path) {
    if (!store || !path || !path[0]) return false;
    return list_find(store->paths, store->count, path) >= 0;
}

int atx_recent_add(AtxRecentStore *store, const AtxDirs *dirs,
                   const char *path, AtxError *err) {
    if (!store) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    return list_add(&store->paths, &store->count, &store->cap, ATX_RECENT_MAX,
                    path, true, dirs, "recent.tsv",
                    "# atex recent files v1\n", err);
}

int atx_recent_remove(AtxRecentStore *store, const AtxDirs *dirs,
                      const char *path, AtxError *err) {
    if (!store) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    return list_remove(&store->paths, &store->count, &store->cap, path, dirs,
                       "recent.tsv", "# atex recent files v1\n", err);
}

void atx_recent_clear(AtxRecentStore *store) {
    if (!store) return;
    list_free(&store->paths, &store->count);
    store->cap = 0;
}
