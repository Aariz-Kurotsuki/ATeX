#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "ops/trash.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "ops/util.h"

static char *dup_str(const char *s, AtxError *err) {
    size_t n = strlen(s) + 1;
    char *out = malloc(n);
    if (!out) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return NULL;
    }
    memcpy(out, s, n);
    return out;
}

static char *trash_encode_path(const char *path, AtxError *err) {
    size_t n = strlen(path);
    if (n > ((size_t)-1 - 1) / 3) {
        atx_error_set(err, ATX_ERR_TOO_LARGE, "path too long");
        return NULL;
    }
    char *out = malloc(n * 3 + 1);
    if (!out) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return NULL;
    }
    static const char hex[] = "0123456789ABCDEF";
    size_t j = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)path[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' ||
            c == '~' || c == '/') {
            out[j++] = (char)c;
        } else {
            out[j++] = '%';
            out[j++] = hex[(c >> 4) & 0xF];
            out[j++] = hex[c & 0xF];
        }
    }
    out[j] = '\0';
    return out;
}

static int path_exists(const char *path) {
    struct stat st;
    return lstat(path, &st) == 0 || errno != ENOENT;
}

static char *pick_trash_name(const char *files_dir, const char *info_dir,
                             const char *base, AtxError *err) {
    size_t blen = strlen(base);
    if (blen == 0 || blen > 255) {
        atx_error_set(err, ATX_ERR_TOO_LARGE, "name too long for trash");
        return NULL;
    }
    for (unsigned int n = 0; n < 100000; n++) {
        char suffix[16] = "";
        if (n > 0) snprintf(suffix, sizeof suffix, ".%u", n);
        size_t need = blen + strlen(suffix) + 1;
        char *candidate = malloc(need);
        if (!candidate) {
            atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
            return NULL;
        }
        memcpy(candidate, base, blen);
        strcpy(candidate + blen, suffix);

        char *fpath = atx_path_join(files_dir, candidate, err);
        if (!fpath) { free(candidate); return NULL; }
        size_t ilen = strlen(candidate) + strlen(".trashinfo") + 1;
        char *iname = malloc(ilen);
        if (!iname) {
            free(fpath);
            free(candidate);
            atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
            return NULL;
        }
        snprintf(iname, ilen, "%s.trashinfo", candidate);
        char *ipath = atx_path_join(info_dir, iname, err);
        free(iname);
        if (!ipath) { free(fpath); free(candidate); return NULL; }

        int exists = path_exists(fpath) || path_exists(ipath);
        free(fpath);
        free(ipath);
        if (!exists) return candidate;
        free(candidate);
    }
    atx_error_set(err, ATX_ERR_EXISTS, "no free trash name for %s", base);
    return NULL;
}

/* Find the mount point containing path (walk up while the device stays the
 * same). The caller passes a directory path on the source device, so the last
 * directory whose parent is on a different device is the mount point. */
static char *find_mount_point(const char *path, dev_t dev, AtxError *err) {
    char *cur = atx_path_normalize(path, err);
    if (!cur) return NULL;
    for (;;) {
        if (strcmp(cur, "/") == 0) break;
        char *parent = atx_path_dirname_dup(cur, err);
        if (!parent) { free(cur); return NULL; }
        if (strcmp(parent, cur) == 0) {
            free(parent);
            break;
        }
        struct stat pst;
        if (stat(parent, &pst) == 0 && pst.st_dev == dev) {
            free(cur);
            cur = parent;
        } else {
            free(parent);
            break;
        }
    }
    return cur;
}

/* Choose trash directories for a source path. Sets *trash_files and
 * *trash_info to allocated directories, creating them when needed. topdir is
 * set for mount-local trash (NULL for home trash) so .trashinfo can store the
 * path relative to it as the spec requires. */
static int choose_trash_dirs(const char *src, const AtxDirs *dirs,
                             char **trash_files, char **trash_info,
                             char **topdir, AtxError *err) {
    *topdir = NULL;
    struct stat sst;
    if (lstat(src, &sst) != 0) {
        /* If source itself fails, try its parent directory for device id. */
        char *parent = atx_path_dirname_dup(src, err);
        if (!parent) return -1;
        int rc = stat(parent, &sst);
        free(parent);
        if (rc != 0) {
            atx_error_set_errno(err, atx_map_errno(errno), errno, src);
            return -1;
        }
    }

    char *home_trash = atx_path_join(dirs->data_home, "Trash", err);
    if (!home_trash) return -1;
    struct stat tst;
    int need_home = 0;
    if (stat(home_trash, &tst) == 0) {
        need_home = (tst.st_dev == sst.st_dev);
    } else if (errno == ENOENT) {
        /* Resolve data_home device by finding existing ancestor. */
        char *probe = dup_str(dirs->data_home, err);
        if (!probe) { free(home_trash); return -1; }
        int same = 0;
        for (;;) {
            if (stat(probe, &tst) == 0) {
                same = (tst.st_dev == sst.st_dev);
                break;
            }
            if (errno != ENOENT) break;
            char *parent = atx_path_dirname_dup(probe, err);
            if (!parent) { free(probe); free(home_trash); return -1; }
            if (strcmp(parent, probe) == 0) {
                free(parent);
                break;
            }
            free(probe);
            probe = parent;
        }
        free(probe);
        need_home = same;
    } else {
        atx_error_set_errno(err, atx_map_errno(errno), errno, home_trash);
        free(home_trash);
        return -1;
    }

    char *files = NULL, *info = NULL;
    if (need_home) {
        files = atx_path_join(home_trash, "files", err);
        info = files ? atx_path_join(home_trash, "info", err) : NULL;
        free(home_trash);
        if (!files || !info) { free(files); free(info); return -1; }
        if (atx_mkdir_p(files, err) != 0 || atx_mkdir_p(info, err) != 0) {
            free(files); free(info);
            return -1;
        }
    } else {
        free(home_trash);
        /* Mount-local trash: find mount point containing src. */
        char *parent = atx_path_dirname_dup(src, err);
        if (!parent) return -1;
        char *mnt = find_mount_point(parent, sst.st_dev, err);
        free(parent);
        if (!mnt) return -1;
        char *mnt_keep = dup_str(mnt, err);
        if (!mnt_keep) { free(mnt); return -1; }
        /* Prefer $mnt/.Trash/$uid only when .Trash already exists as a
         * non-symlink directory; otherwise use $mnt/.Trash-$uid. */
        char *dot_trash = atx_path_join(mnt, ".Trash", err);
        if (!dot_trash) { free(mnt); free(mnt_keep); return -1; }
        struct stat dst;
        int shared = lstat(dot_trash, &dst) == 0 && S_ISDIR(dst.st_mode) &&
                     !S_ISLNK(dst.st_mode);
        char *root = NULL;
        if (shared) {
            char uidbuf[32];
            snprintf(uidbuf, sizeof uidbuf, "%lu", (unsigned long)getuid());
            root = atx_path_join(dot_trash, uidbuf, err);
            free(dot_trash);
        } else {
            char name[64];
            snprintf(name, sizeof name, ".Trash-%lu", (unsigned long)getuid());
            root = atx_path_join(mnt, name, err);
            free(dot_trash);
        }
        free(mnt);
        if (!root) { free(mnt_keep); return -1; }
        files = atx_path_join(root, "files", err);
        info = files ? atx_path_join(root, "info", err) : NULL;
        free(root);
        if (!files || !info) {
            free(files); free(info); free(mnt_keep);
            return -1;
        }
        if (atx_mkdir_p(files, err) != 0 || atx_mkdir_p(info, err) != 0) {
            free(files); free(info); free(mnt_keep);
            return -1;
        }
        *topdir = mnt_keep;
    }
    *trash_files = files;
    *trash_info = info;
    return 0;
}

static char *absolute_original_path(const char *path, AtxError *err) {
    const char *expanded = path;
    char *joined = NULL;
    if (path[0] != '/') {
        size_t cap = 256;
        char *cwd = NULL;
        for (;;) {
            char *buf = malloc(cap);
            if (!buf) {
                atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
                return NULL;
            }
            if (getcwd(buf, cap) != NULL) {
                cwd = buf;
                break;
            }
            int e = errno;
            free(buf);
            if (e != ERANGE) {
                atx_error_set_errno(err, atx_map_errno(e), e, path);
                return NULL;
            }
            if (cap > (size_t)1 << 20) {
                atx_error_set(err, ATX_ERR_TOO_LARGE,
                              "current directory path too long");
                return NULL;
            }
            cap *= 2;
        }
        joined = atx_path_join(cwd, expanded, err);
        free(cwd);
        if (!joined) return NULL;
        expanded = joined;
    }
    char *norm = atx_path_normalize(expanded, err);
    free(joined);
    return norm;
}

int atx_trash_move(const char *src, const AtxJob *job, const AtxDirs *dirs,
                   AtxTrashFallbackMove fallback_move, AtxError *err) {
    if (!src || !src[0] || !dirs) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    struct stat st;
    if (lstat(src, &st) != 0) {
        atx_error_set_errno(err, atx_map_errno(errno), errno, src);
        return -1;
    }
    if (atx_job_canceled(job, err)) return -1;

    char *files_dir = NULL, *info_dir = NULL, *topdir = NULL;
    if (choose_trash_dirs(src, dirs, &files_dir, &info_dir, &topdir, err) != 0)
        return -1;

    char *base = atx_path_basename_dup(src, err);
    if (!base) {
        free(files_dir); free(info_dir); free(topdir);
        return -1;
    }
    char *candidate = pick_trash_name(files_dir, info_dir, base, err);
    free(base);
    if (!candidate) {
        free(files_dir); free(info_dir); free(topdir);
        return -1;
    }

    char *dest = atx_path_join(files_dir, candidate, err);
    char *infopath = NULL;
    if (dest) {
        size_t ilen = strlen(candidate) + strlen(".trashinfo") + 1;
        char *iname = malloc(ilen);
        if (!iname) {
            atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
            free(dest);
            dest = NULL;
        } else {
            snprintf(iname, ilen, "%s.trashinfo", candidate);
            infopath = atx_path_join(info_dir, iname, err);
            free(iname);
        }
    }
    free(candidate);
    if (!dest || !infopath) {
        free(dest); free(infopath); free(files_dir); free(info_dir);
        free(topdir);
        return -1;
    }

    /* Create .trashinfo exclusively before moving the file. */
    int ifd = open(infopath, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (ifd < 0) {
        atx_error_set_errno(err, atx_map_errno(errno), errno, infopath);
        free(dest); free(infopath); free(files_dir); free(info_dir);
        free(topdir);
        return -1;
    }
    char *orig = absolute_original_path(src, err);
    if (orig && topdir) {
        /* Path key is relative to the trash topdir for mount-local trash. */
        size_t tl = strlen(topdir);
        while (tl > 1 && topdir[tl - 1] == '/') tl--;
        if (strncmp(orig, topdir, tl) == 0 && orig[tl] == '/') {
            char *rel = dup_str(orig + tl + 1, err);
            if (rel) {
                free(orig);
                orig = rel;
            }
        }
    }
    char *enc = orig ? trash_encode_path(orig, err) : NULL;
    free(orig);
    time_t now = time(NULL);
    struct tm tm;
    char datebuf[32] = "1970-01-01T00:00:00";
    if (atx_local_time_r(&now, &tm))
        strftime(datebuf, sizeof datebuf, "%Y-%m-%dT%H:%M:%S", &tm);
    int write_failed = 0;
    if (!enc) {
        write_failed = 1;
    } else {
        char *content = malloc(strlen(enc) + 128);
        if (!content) {
            write_failed = 1;
            atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        } else {
            int len = snprintf(content, strlen(enc) + 128,
                               "[Trash Info]\nPath=%s\nDeletionDate=%s\n",
                               enc, datebuf);
            if (len < 0 || atx_write_all_fd(ifd, content, (size_t)len) != 0) {
                write_failed = 1;
                if (err && err->code == ATX_OK)
                    atx_error_set_errno(err, atx_map_errno(errno), errno, infopath);
            }
            free(content);
        }
    }
    free(enc);
    if (close(ifd) != 0 && !write_failed) {
        write_failed = 1;
        atx_error_set_errno(err, atx_map_errno(errno), errno, infopath);
    }
    if (write_failed) {
        unlink(infopath);
        if (err && err->code == ATX_OK)
            atx_error_set(err, ATX_ERR_IO, "failed to write %s", infopath);
        free(dest); free(infopath); free(files_dir); free(info_dir);
        free(topdir);
        return -1;
    }

    int moved = 0;
    if (atx_rename_noreplace(src, dest) == 0) {
        moved = 0;
    } else {
        int e = errno;
        if (e == EXDEV && fallback_move) {
            /* Cross-device into mount-local trash: safe copy+delete. */
            if (fallback_move(src, dest, job, err) == 0) moved = 0;
            else moved = -1;
        } else {
            atx_error_set_errno(err, atx_map_errno(e), e, src);
            moved = -1;
        }
    }
    if (moved != 0) {
        unlink(infopath);
    }
    free(dest); free(infopath); free(files_dir); free(info_dir);
    free(topdir);
    return moved;
}
