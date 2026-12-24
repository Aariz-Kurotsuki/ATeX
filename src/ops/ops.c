#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "ops/ops.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#if defined(__linux__)
#include <linux/fs.h>
#include <sys/ioctl.h>
#endif

#include "ops/trash.h"
#include "ops/util.h"

#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif
#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif
#ifndef O_DIRECTORY
#define O_DIRECTORY 0
#endif
#ifndef AT_SYMLINK_NOFOLLOW
#define AT_SYMLINK_NOFOLLOW 0
#endif

#ifndef RENAME_NOREPLACE
#define RENAME_NOREPLACE 1
#endif

#define COPY_CHUNK (1u << 20)
#define MAX_PREFLIGHT_DEPTH 4096
#define MAX_TREE_DEPTH 4096

/* ------------------------------------------------------------------ */
/* Options and parsing                                                 */

const char *atx_conflict_name(AtxConflictPolicy policy) {
    switch (policy) {
        case ATX_CONFLICT_FAIL: return "fail";
        case ATX_CONFLICT_SKIP: return "skip";
        case ATX_CONFLICT_REPLACE: return "replace";
        case ATX_CONFLICT_KEEP_BOTH: return "keep-both";
        case ATX_CONFLICT_MERGE: return "merge";
    }
    return "fail";
}

int atx_conflict_parse(const char *s, AtxConflictPolicy *out) {
    if (!s || !out) return -1;
    if (strcmp(s, "fail") == 0) *out = ATX_CONFLICT_FAIL;
    else if (strcmp(s, "skip") == 0) *out = ATX_CONFLICT_SKIP;
    else if (strcmp(s, "replace") == 0) *out = ATX_CONFLICT_REPLACE;
    else if (strcmp(s, "keep-both") == 0 || strcmp(s, "keepboth") == 0)
        *out = ATX_CONFLICT_KEEP_BOTH;
    else if (strcmp(s, "merge") == 0) *out = ATX_CONFLICT_MERGE;
    else return -1;
    return 0;
}

void atx_copy_options_init(AtxCopyOptions *opts) {
    if (!opts) return;
    memset(opts, 0, sizeof *opts);
    opts->recursive = false;
    opts->preserve = true;
    opts->durable = false;
    opts->follow_symlinks = false;
    opts->conflict = ATX_CONFLICT_FAIL;
}

void atx_move_options_init(AtxMoveOptions *opts) {
    if (!opts) return;
    memset(opts, 0, sizeof *opts);
    opts->recursive = false;
    opts->durable = false;
    opts->follow_symlinks = false;
    opts->conflict = ATX_CONFLICT_FAIL;
}

void atx_delete_options_init(AtxDeleteOptions *opts) {
    if (!opts) return;
    memset(opts, 0, sizeof *opts);
    opts->recursive = false;
    opts->permanent = false;
}

/* ------------------------------------------------------------------ */
/* Small helpers                                                       */

static unsigned char dirent_dtype(const struct dirent *de) {
#ifdef _DIRENT_HAVE_D_TYPE
    return de->d_type;
#else
    (void)de;
    return 0;
#endif
}

static bool same_file_l(const char *a, const char *b) {
    struct stat sa, sb;
    if (lstat(a, &sa) != 0 || lstat(b, &sb) != 0) return false;
    return sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino;
}

static void fill_timespec(const struct stat *st, struct timespec ts[2]) {
#if defined(__APPLE__)
    ts[0] = st->st_atimespec;
    ts[1] = st->st_mtimespec;
#else
    ts[0] = st->st_atim;
    ts[1] = st->st_mtim;
#endif
}

static char *parent_dir(const char *path, AtxError *err) {
    return atx_path_dirname_dup(path, err);
}

static char *unique_path(const char *path, AtxError *err) {
    struct stat st;
    if (lstat(path, &st) != 0 && errno == ENOENT) return atx_strdup(path, err);
    size_t base = strlen(path);
    for (unsigned int n = 1; n < 1000000; n++) {
        char *cand = malloc(base + 32);
        if (!cand) {
            atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
            return NULL;
        }
        snprintf(cand, base + 32, "%s (%u)", path, n);
        if (lstat(cand, &st) != 0 && errno == ENOENT) return cand;
        free(cand);
    }
    atx_error_set(err, ATX_ERR_EXISTS, "no unique name available for %s", path);
    return NULL;
}

static char *temp_template(const char *target, const char *prefix, AtxError *err) {
    char *dir = parent_dir(target, err);
    if (!dir) return NULL;
    size_t n = strlen(dir) + strlen(prefix) + 8;
    char *tmpl = malloc(n);
    if (!tmpl) {
        free(dir);
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return NULL;
    }
    snprintf(tmpl, n, "%s/%sXXXXXX", dir, prefix);
    free(dir);
    return tmpl;
}

/* Create a unique path (file created then removed) next to target. */
static int make_free_name(const char *target, const char *prefix,
                          char **path_out, AtxError *err) {
    char *tmpl = temp_template(target, prefix, err);
    if (!tmpl) return -1;
    int fd = mkstemp(tmpl);
    if (fd < 0) {
        int e = errno;
        free(tmpl);
        atx_error_set_errno(err, atx_map_errno(e), e, target);
        return -1;
    }
    close(fd);
    if (unlink(tmpl) != 0) {
        int e = errno;
        unlink(tmpl);
        free(tmpl);
        atx_error_set_errno(err, atx_map_errno(e), e, target);
        return -1;
    }
    *path_out = tmpl;
    return 0;
}

static char *cwd_alloc_ops(AtxError *err) {
    size_t cap = 256;
    for (;;) {
        char *buf = malloc(cap);
        if (!buf) {
            atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
            return NULL;
        }
        if (getcwd(buf, cap) != NULL) return buf;
        int e = errno;
        free(buf);
        if (e != ERANGE) {
            atx_error_set_errno(err, atx_map_errno(e), e, "getcwd");
            return NULL;
        }
        if (cap > (size_t)1 << 20) {
            atx_error_set(err, ATX_ERR_TOO_LARGE,
                          "current directory path too long");
            return NULL;
        }
        cap *= 2;
    }
}

static char *absolute_normalized(const char *path, AtxError *err) {
    char *joined = NULL;
    if (path[0] == '/') {
        joined = atx_strdup(path, err);
    } else {
        char *cwd = cwd_alloc_ops(err);
        if (!cwd) return NULL;
        joined = atx_path_join(cwd, path, err);
        free(cwd);
    }
    if (!joined) return NULL;
    char *norm = atx_path_normalize(joined, err);
    free(joined);
    return norm;
}

static bool path_is_within_abs(const char *dir, const char *candidate) {
    size_t dl = strlen(dir);
    while (dl > 1 && dir[dl - 1] == '/') dl--;
    if (dl == 1 && dir[0] == '/')
        return candidate[0] == '/' && candidate[1] != '\0';
    if (strncmp(candidate, dir, dl) != 0) return false;
    return candidate[dl] == '\0' || candidate[dl] == '/';
}

static bool is_root_or_dot_path(const char *path);

/* ------------------------------------------------------------------ */
/* Conflict planning                                                   */

typedef struct {
    char *target;
    bool existed;
    bool skip;
    bool replace;
    bool merge;
    struct stat st;
} TargetPlan;

static void plan_free(TargetPlan *p) {
    if (!p) return;
    free(p->target);
    memset(p, 0, sizeof *p);
}

static int plan_target(const char *target, AtxConflictPolicy policy,
                       TargetPlan *p, AtxError *err) {
    memset(p, 0, sizeof *p);
    p->target = atx_strdup(target, err);
    if (!p->target) return -1;
    if (lstat(target, &p->st) != 0) {
        if (errno == ENOENT || errno == ENOTDIR) return 0;
        int e = errno;
        atx_error_set_errno(err, atx_map_errno(e), e, target);
        plan_free(p);
        return -1;
    }
    p->existed = true;
    switch (policy) {
        case ATX_CONFLICT_FAIL:
            atx_error_set(err, ATX_ERR_EXISTS, "%s: already exists", target);
            plan_free(p);
            return -1;
        case ATX_CONFLICT_SKIP:
            p->skip = true;
            return 0;
        case ATX_CONFLICT_KEEP_BOTH: {
            free(p->target);
            p->target = unique_path(target, err);
            if (!p->target) return -1;
            p->existed = false;
            return 0;
        }
        case ATX_CONFLICT_REPLACE:
            p->replace = true;
            return 0;
        case ATX_CONFLICT_MERGE:
            if (S_ISDIR(p->st.st_mode)) {
                p->merge = true;
                return 0;
            }
            /* Merge is non-destructive: a non-directory conflict inside a
             * merge keeps the existing entry and stores ours alongside. */
            free(p->target);
            p->target = unique_path(target, err);
            if (!p->target) return -1;
            p->existed = false;
            return 0;
    }
    atx_error_set(err, ATX_ERR_INVALID, "unknown conflict policy");
    plan_free(p);
    return -1;
}

/* ------------------------------------------------------------------ */
/* Removal helpers                                                     */

static void set_child_errno(AtxError *err, int e, const char *parent,
                            const char *name) {
    AtxError ignored;
    atx_error_clear(&ignored);
    char *child = atx_path_join(parent, name, &ignored);
    if (child) {
        atx_error_set_errno(err, atx_map_errno(e), e, child);
        free(child);
    } else {
        atx_error_set_errno(err, atx_map_errno(e), e, name);
    }
}

static int set_child_error(AtxError *err, AtxErrorCode code,
                           const char *parent, const char *name,
                           const char *suffix) {
    AtxError ignored;
    atx_error_clear(&ignored);
    char *child = atx_path_join(parent, name, &ignored);
    if (child) {
        atx_error_set(err, code, "%s: %s", child, suffix);
        free(child);
    } else {
        atx_error_set(err, code, "%s: %s", name, suffix);
    }
    return -1;
}

static int remove_entry_at(int parent_fd, const char *name,
                           const char *parent_path, bool recursive, int depth,
                           unsigned char dtype, const AtxJob *job,
                           AtxError *err) {
    if (atx_job_canceled(job, err)) return -1;

    bool is_dir = false;
    /* Fast path: the directory entry type is known and is not a directory.
     * unlinkat is safe regardless of a concurrent type change (it never
     * follows symlinks); fall through to stat-based handling on EISDIR or
     * unknown types. */
#ifdef DT_DIR
    if (dtype == DT_DIR) {
        is_dir = true;
    } else
#endif
    if (dtype != 0) {
        if (unlinkat(parent_fd, name, 0) == 0) return 0;
        int e = errno;
        if (e == ENOENT) return 0;
        if (e != EISDIR) {
            set_child_errno(err, e, parent_path, name);
            return -1;
        }
        /* Raced into a directory; resolve the real type below. */
        dtype = 0;
    }

    if (!is_dir) {
        struct stat st;
        if (fstatat(parent_fd, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
            if (errno == ENOENT) return 0;
            int e = errno;
            set_child_errno(err, e, parent_path, name);
            return -1;
        }
        is_dir = S_ISDIR(st.st_mode);
    }

    if (is_dir) {
        if (!recursive) {
            return set_child_error(err, ATX_ERR_IS_DIR, parent_path, name,
                                   "is a directory");
        }
        if (depth > MAX_TREE_DEPTH) {
            return set_child_error(err, ATX_ERR_TOO_LARGE, parent_path, name,
                                   "directory tree too deep");
        }
        int fd = openat(parent_fd, name,
                        O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW);
        if (fd < 0) {
            int e = errno;
            if (e == ENOENT) return 0;
            set_child_errno(err, e, parent_path, name);
            return -1;
        }
        DIR *d = fdopendir(fd);
        if (!d) {
            int e = errno;
            close(fd);
            set_child_errno(err, e, parent_path, name);
            return -1;
        }
        char *dirpath = NULL;
        {
            AtxError ignored;
            atx_error_clear(&ignored);
            dirpath = atx_path_join(parent_path, name, &ignored);
            if (!dirpath) {
                atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
                closedir(d);
                return -1;
            }
        }
        /* Snapshot names and d_type before deleting anything so directory
         * mutation cannot cause readdir to skip entries. */
        char *namebuf = NULL;
        size_t namebuf_len = 0, namebuf_cap = 0;
        typedef struct {
            size_t off;
            unsigned char dtype;
        } ChildRef;
        ChildRef *kids = NULL;
        size_t count = 0, cap = 0;
        int rc = 0;
        for (;;) {
            struct dirent *de;
            do {
                errno = 0;
                de = readdir(d);
            } while (!de && errno == EINTR);
            if (!de) {
                if (errno != 0) {
                    int e = errno;
                    set_child_errno(err, e, dirpath, ".");
                    rc = -1;
                }
                break;
            }
            if (strcmp(de->d_name, ".") == 0 ||
                strcmp(de->d_name, "..") == 0)
                continue;
            size_t nlen = strlen(de->d_name) + 1;
            if (namebuf_len + nlen > namebuf_cap) {
                size_t ncap = namebuf_cap ? namebuf_cap * 2 : 512;
                while (ncap < namebuf_len + nlen) ncap *= 2;
                char *nb = realloc(namebuf, ncap);
                if (!nb) {
                    atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
                    rc = -1;
                    break;
                }
                namebuf = nb;
                namebuf_cap = ncap;
            }
            if (count == cap) {
                size_t ncap = cap ? cap * 2 : 16;
                ChildRef *nk = realloc(kids, ncap * sizeof *nk);
                if (!nk) {
                    atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
                    rc = -1;
                    break;
                }
                kids = nk;
                cap = ncap;
            }
            memcpy(namebuf + namebuf_len, de->d_name, nlen);
            kids[count].off = namebuf_len;
            kids[count].dtype = dirent_dtype(de);
            namebuf_len += nlen;
            count++;
        }
        if (rc == 0) {
            for (size_t i = 0; i < count; i++) {
                const char *cname = namebuf + kids[i].off;
                rc = remove_entry_at(dirfd(d), cname, dirpath, true,
                                     depth + 1, kids[i].dtype, job, err);
                if (rc != 0) break;
            }
        }
        free(kids);
        free(namebuf);
        closedir(d);
        free(dirpath);
        if (rc != 0) return -1;
        if (unlinkat(parent_fd, name, AT_REMOVEDIR) != 0) {
            int e = errno;
            if (e == ENOENT) return 0;
            set_child_errno(err, e, parent_path, name);
            return -1;
        }
        return 0;
    }
    if (unlinkat(parent_fd, name, 0) != 0) {
        int e = errno;
        if (e == ENOENT) return 0;
        set_child_errno(err, e, parent_path, name);
        return -1;
    }
    return 0;
}

/* Remove any path (file, symlink, or directory tree) with fixed recursion. */
static int remove_path_any(const char *path, const AtxJob *job, AtxError *err) {
    if (!path || !path[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid path");
        return -1;
    }
    char *clean = atx_strdup(path, err);
    if (!clean) return -1;
    size_t len = strlen(clean);
    while (len > 1 && clean[len - 1] == '/') clean[--len] = '\0';
    char *base = atx_path_basename_dup(clean, err);
    if (!base) {
        free(clean);
        return -1;
    }
    if (strcmp(clean, "/") == 0 || strcmp(base, ".") == 0 ||
        strcmp(base, "..") == 0 || strcmp(base, "/") == 0) {
        atx_error_set(err, ATX_ERR_INVALID, "refusing to remove %s", path);
        free(base);
        free(clean);
        return -1;
    }
    char *parent = parent_dir(clean, err);
    if (!parent) {
        free(base);
        free(clean);
        return -1;
    }
    int pfd = open(parent, O_RDONLY | O_CLOEXEC | O_DIRECTORY);
    if (pfd < 0) {
        int e = errno;
        atx_error_set_errno(err, atx_map_errno(e), e, clean);
        free(parent);
        free(base);
        free(clean);
        return -1;
    }
    int rc = remove_entry_at(pfd, base, parent, true, 0, 0, job, err);
    close(pfd);
    free(parent);
    free(base);
    free(clean);
    return rc;
}

/* Replace target with src atomically when possible; for directory targets use
 * a backup rename so a failure can restore the original. */
static int replace_path_with(const char *src_path, const char *target,
                             AtxError *err) {
    struct stat sst, tst;
    bool have_src = lstat(src_path, &sst) == 0;
    if (!have_src) {
        int e = errno;
        atx_error_set_errno(err, atx_map_errno(e), e, src_path);
        return -1;
    }
    if (lstat(target, &tst) != 0) {
        if (errno == ENOENT) return atx_rename_noreplace(src_path, target);
        int e = errno;
        atx_error_set_errno(err, atx_map_errno(e), e, target);
        return -1;
    }
    /* Non-directory over non-directory can be replaced atomically. */
    if (!S_ISDIR(tst.st_mode) && !S_ISDIR(sst.st_mode)) {
        if (rename(src_path, target) != 0) {
            int e = errno;
            atx_error_set_errno(err, atx_map_errno(e), e, target);
            return -1;
        }
        return 0;
    }
    /* Directory involved: move old target aside, install new, delete backup. */
    char *backup = NULL;
    if (make_free_name(target, ".atex.old.", &backup, err) != 0) return -1;
    if (rename(target, backup) != 0) {
        int e = errno;
        atx_error_set_errno(err, atx_map_errno(e), e, target);
        free(backup);
        return -1;
    }
    if (rename(src_path, target) != 0) {
        int e = errno;
        /* Restore the original target. */
        if (rename(backup, target) != 0) {
            int re = errno;
            atx_error_set_errno(err, atx_map_errno(e), e, target);
            if (err) {
                char extra[256];
                snprintf(extra, sizeof extra,
                         " (original kept as %s; restore failed: %s)",
                         backup, strerror(re));
                size_t cur = strlen(err->message);
                size_t add = strlen(extra);
                if (cur + add + 1 < sizeof err->message)
                    memcpy(err->message + cur, extra, add + 1);
            }
        } else {
            atx_error_set_errno(err, atx_map_errno(e), e, target);
        }
        free(backup);
        return -1;
    }
    /* Cleanup failure should not undo a successful replace; report it but the
     * destination is already correctly updated. */
    int rc = remove_path_any(backup, NULL, err);
    free(backup);
    return rc;
}

/* ------------------------------------------------------------------ */
/* Copy engine                                                         */

typedef struct {
    const AtxCopyOptions *opts;
    const AtxJob *job;
    uint64_t done;
    dev_t *vis_dev;
    ino_t *vis_ino;
    size_t vis_count;
    size_t vis_cap;
    unsigned long tmp_seq;
} CopyCtx;

static int changed_or_canceled(const CopyCtx *ctx, AtxError *err) {
    return atx_job_canceled(ctx->job, err);
}

static int visited_push(CopyCtx *ctx, const struct stat *st, AtxError *err) {
    for (size_t i = 0; i < ctx->vis_count; i++) {
        if (ctx->vis_dev[i] == st->st_dev && ctx->vis_ino[i] == st->st_ino) {
            atx_error_set(err, ATX_ERR_INVALID, "symlink loop detected");
            return -1;
        }
    }
    if (ctx->vis_count == ctx->vis_cap) {
        size_t ncap = ctx->vis_cap ? ctx->vis_cap * 2 : 16;
        dev_t *nd = realloc(ctx->vis_dev, ncap * sizeof *nd);
        if (!nd) {
            atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
            return -1;
        }
        ctx->vis_dev = nd;
        ino_t *ni = realloc(ctx->vis_ino, ncap * sizeof *ni);
        if (!ni) {
            atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
            return -1;
        }
        ctx->vis_ino = ni;
        ctx->vis_cap = ncap;
    }
    ctx->vis_dev[ctx->vis_count] = st->st_dev;
    ctx->vis_ino[ctx->vis_count] = st->st_ino;
    ctx->vis_count++;
    return 0;
}

static void visited_pop(CopyCtx *ctx) {
    if (ctx->vis_count > 0) ctx->vis_count--;
}

/* Generate a unique-looking temp path next to target. Callers create it with
 * O_EXCL / mkdir / symlink and retry on EEXIST, so predictable names cannot
 * be exploited to overwrite or follow an existing entry. */
static char *temp_candidate_ctx(CopyCtx *ctx, const char *target,
                                const char *prefix, AtxError *err) {
    char *dir = parent_dir(target, err);
    if (!dir) return NULL;
    size_t n = strlen(dir) + strlen(prefix) + 48;
    char *out = malloc(n);
    if (!out) {
        free(dir);
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return NULL;
    }
    snprintf(out, n, "%s/%s%ld.%lu", dir, prefix, (long)getpid(),
             ++ctx->tmp_seq);
    free(dir);
    return out;
}

static int make_temp_file_ctx(CopyCtx *ctx, const char *target,
                              char **path_out, AtxError *err) {
    for (int attempt = 0; attempt < 10000; attempt++) {
        char *cand = temp_candidate_ctx(ctx, target, ".atex.tmp.", err);
        if (!cand) return -1;
        int fd = open(cand, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd >= 0) {
            *path_out = cand;
            return fd;
        }
        int e = errno;
        free(cand);
        if (e != EEXIST) {
            atx_error_set_errno(err, atx_map_errno(e), e, target);
            return -1;
        }
    }
    atx_error_set(err, ATX_ERR_EXISTS, "%s: cannot create temporary file",
                  target);
    return -1;
}

static int make_temp_dir_ctx(CopyCtx *ctx, const char *target,
                             char **path_out, AtxError *err) {
    for (int attempt = 0; attempt < 10000; attempt++) {
        char *cand = temp_candidate_ctx(ctx, target, ".atex.tmp.", err);
        if (!cand) return -1;
        if (mkdir(cand, 0700) == 0) {
            *path_out = cand;
            return 0;
        }
        int e = errno;
        free(cand);
        if (e != EEXIST) {
            atx_error_set_errno(err, atx_map_errno(e), e, target);
            return -1;
        }
    }
    atx_error_set(err, ATX_ERR_EXISTS, "%s: cannot create temporary directory",
                  target);
    return -1;
}

static int write_all_at(int fd, const unsigned char *data, size_t len,
                        off_t offset, AtxError *err, const char *path) {
    while (len > 0) {
        ssize_t n = pwrite(fd, data, len, offset);
        if (n < 0) {
            if (errno == EINTR) continue;
            int e = errno;
            atx_error_set_errno(err, atx_map_errno(e), e, path);
            return -1;
        }
        if (n == 0) {
            atx_error_set(err, ATX_ERR_IO, "%s: short write", path);
            return -1;
        }
        data += (size_t)n;
        len -= (size_t)n;
        offset += n;
    }
    return 0;
}

static int copy_data(CopyCtx *ctx, const char *srcpath, int sfd, int dfd,
                     uint64_t size, AtxError *err) {
    if (size == 0) return 0;
#if defined(__linux__) && defined(FICLONE) && \
    !defined(ATX_FORCE_COPY_FALLBACK)
    /* Reflink is instant on btrfs/XFS and preserves sharing; fall through on
     * any failure since the destination is still an empty new file. */
    if (changed_or_canceled(ctx, err)) return -1;
    if (ioctl(dfd, FICLONE, (unsigned long)sfd) == 0) {
        if (changed_or_canceled(ctx, err)) return -1;
        ctx->done += size;
        atx_job_progress(ctx->job, srcpath, ctx->done, 0, false);
        return 0;
    }
#endif
    uint64_t copied = 0;
#if defined(__linux__) && defined(__NR_copy_file_range) && \
    !defined(ATX_FORCE_COPY_FALLBACK)
    {
        off_t in_off = 0, out_off = 0;
        int fallback = 0;
        while (copied < size) {
            if (changed_or_canceled(ctx, err)) return -1;
            uint64_t rem = size - copied;
            size_t chunk = rem > COPY_CHUNK ? COPY_CHUNK : (size_t)rem;
            ssize_t n = syscall(__NR_copy_file_range, sfd, &in_off, dfd,
                                &out_off, chunk, 0);
            if (n > 0) {
                copied += (uint64_t)n;
                ctx->done += (uint64_t)n;
                atx_job_progress(ctx->job, srcpath, ctx->done, 0, false);
                continue;
            }
            if (n == 0) {
                atx_error_set(err, ATX_ERR_IO,
                              "%s: unexpected end of file during copy", srcpath);
                return -1;
            }
            if (errno == EINTR) continue;
            int e = errno;
            if (e == ENOSYS || e == EXDEV || e == EINVAL ||
                e == EOPNOTSUPP || e == EBADF || e == EPERM) {
                fallback = 1;
                break;
            }
            atx_error_set_errno(err, atx_map_errno(e), e, srcpath);
            return -1;
        }
        if (!fallback && copied >= size) {
            if (ftruncate(dfd, (off_t)size) != 0) {
                int e = errno;
                atx_error_set_errno(err, atx_map_errno(e), e, srcpath);
                return -1;
            }
            return 0;
        }
    }
#endif
    unsigned char *buf = malloc(COPY_CHUNK);
    if (!buf) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return -1;
    }
    uint64_t pos = copied;
#if defined(SEEK_DATA) && defined(SEEK_HOLE) && \
    !defined(ATX_FORCE_COPY_FALLBACK)
    int sparse_ok = 0;
    errno = 0;
    off_t probe = lseek(sfd, 0, SEEK_DATA);
    if (probe >= 0 || errno == ENXIO) sparse_ok = 1;
#endif
    while (pos < size) {
        if (changed_or_canceled(ctx, err)) {
            free(buf);
            return -1;
        }
        uint64_t end = size;
#if defined(SEEK_DATA) && defined(SEEK_HOLE) && \
    !defined(ATX_FORCE_COPY_FALLBACK)
        if (sparse_ok) {
            off_t data = lseek(sfd, (off_t)pos, SEEK_DATA);
            if (data < 0) {
                int e = errno;
                if (e == ENXIO) {
                    pos = size;
                    break;
                }
                if (e == EINVAL || e == EOPNOTSUPP) {
                    sparse_ok = 0;
                } else {
                    atx_error_set_errno(err, atx_map_errno(e), e, srcpath);
                    free(buf);
                    return -1;
                }
            } else {
                if ((uint64_t)data >= size) break;
                if ((uint64_t)data > pos) pos = (uint64_t)data;
                off_t hole = lseek(sfd, (off_t)pos, SEEK_HOLE);
                if (hole < 0) {
                    int e = errno;
                    if (e == EINVAL || e == EOPNOTSUPP) {
                        sparse_ok = 0;
                    } else {
                        hole = (off_t)size;
                    }
                }
                if (sparse_ok) {
                    uint64_t hend = (uint64_t)hole;
                    if (hend > size) hend = size;
                    if (hend <= pos) hend = pos + 1;
                    end = hend;
                }
            }
        }
#endif
        if (end > size) end = size;
        while (pos < end) {
            if (changed_or_canceled(ctx, err)) {
                free(buf);
                return -1;
            }
            uint64_t rem = end - pos;
            size_t chunk = rem > COPY_CHUNK ? COPY_CHUNK : (size_t)rem;
            ssize_t r = pread(sfd, buf, chunk, (off_t)pos);
            if (r < 0) {
                if (errno == EINTR) continue;
                int e = errno;
                atx_error_set_errno(err, atx_map_errno(e), e, srcpath);
                free(buf);
                return -1;
            }
            if (r == 0) {
                atx_error_set(err, ATX_ERR_IO,
                              "%s: unexpected end of file during copy", srcpath);
                free(buf);
                return -1;
            }
            if (write_all_at(dfd, buf, (size_t)r, (off_t)pos, err, srcpath) != 0) {
                free(buf);
                return -1;
            }
            pos += (uint64_t)r;
            ctx->done += (uint64_t)r;
            atx_job_progress(ctx->job, srcpath, ctx->done, 0, false);
        }
#if defined(SEEK_DATA) && defined(SEEK_HOLE) && \
    !defined(ATX_FORCE_COPY_FALLBACK)
        if (sparse_ok) {
            /* Next iteration's SEEK_DATA will skip the hole. Ensure progress
             * even if a filesystem reported a hole at the same pos. */
            if (pos < size) {
                off_t next = lseek(sfd, (off_t)pos, SEEK_DATA);
                if (next < 0 && errno == ENXIO) {
                    pos = size;
                    break;
                }
                if (next >= 0 && (uint64_t)next > pos) pos = (uint64_t)next;
            }
        }
#endif
    }
    free(buf);
    if (ftruncate(dfd, (off_t)size) != 0) {
        int e = errno;
        atx_error_set_errno(err, atx_map_errno(e), e, srcpath);
        return -1;
    }
    return 0;
}

static int copy_symlink(CopyCtx *ctx, const char *src, const char *dst,
                        const struct stat *srcst, AtxError *err) {
    size_t cap = 256;
    char *link = NULL;
    for (;;) {
        char *b = malloc(cap);
        if (!b) {
            atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
            free(link);
            return -1;
        }
        ssize_t n = readlink(src, b, cap);
        if (n < 0) {
            int e = errno;
            atx_error_set_errno(err, atx_map_errno(e), e, src);
            free(b);
            free(link);
            return -1;
        }
        if ((size_t)n < cap) {
            b[n] = '\0';
            link = b;
            break;
        }
        free(b);
        if (cap > (1u << 20)) {
            atx_error_set(err, ATX_ERR_TOO_LARGE, "%s: symlink target too long",
                          src);
            free(link);
            return -1;
        }
        cap *= 2;
    }

    TargetPlan plan;
    if (plan_target(dst, ctx->opts->conflict, &plan, err) != 0) {
        free(link);
        return -1;
    }
    if (plan.skip) {
        free(link);
        plan_free(&plan);
        return 0;
    }
    if (plan.merge) {
        atx_error_set(err, ATX_ERR_EXISTS,
                      "%s: cannot replace an existing directory with a symlink under merge",
                      dst);
        free(link);
        plan_free(&plan);
        return -1;
    }

    char *tmp = NULL;
    for (int attempt = 0; attempt < 10000; attempt++) {
        tmp = temp_candidate_ctx(ctx, plan.target, ".atex.tmp.", err);
        if (!tmp) {
            free(link);
            plan_free(&plan);
            return -1;
        }
        if (symlink(link, tmp) == 0) break;
        int e = errno;
        free(tmp);
        tmp = NULL;
        if (e != EEXIST) {
            atx_error_set_errno(err, atx_map_errno(e), e, plan.target);
            free(link);
            plan_free(&plan);
            return -1;
        }
    }
    if (!tmp) {
        atx_error_set(err, ATX_ERR_EXISTS,
                      "%s: cannot create temporary symlink", plan.target);
        free(link);
        plan_free(&plan);
        return -1;
    }
    int rc = 0;
    if (changed_or_canceled(ctx, err)) rc = -1;
    if (rc == 0) {
        rc = plan.replace ? replace_path_with(tmp, plan.target, err)
                          : atx_rename_noreplace(tmp, plan.target);
        if (rc != 0 && !plan.replace) {
            int e = errno;
            atx_error_set_errno(err, atx_map_errno(e), e, plan.target);
        }
    }
    if (rc != 0) {
        unlink(tmp);
    } else {
        if (ctx->opts->preserve) {
            struct timespec ts[2];
            fill_timespec(srcst, ts);
            (void)utimensat(AT_FDCWD, plan.target, ts, AT_SYMLINK_NOFOLLOW);
        }
        if (ctx->opts->durable && atx_fsync_parent_dir(plan.target) != 0) {
            int e = errno ? errno : EIO;
            atx_error_set_errno(err, atx_map_errno(e), e, plan.target);
            rc = -1;
        } else {
            ctx->done += (uint64_t)strlen(link);
            atx_job_progress(ctx->job, src, ctx->done, 0, false);
        }
    }
    free(tmp);
    free(link);
    plan_free(&plan);
    return rc;
}

/* Copy data and preserve metadata onto an already-open destination fd.
 * The caller owns and closes both fds. */
static int write_regular_data(CopyCtx *ctx, const char *srcpath,
                              const char *dstpath, int sfd,
                              const struct stat *st, int dfd, AtxError *err) {
    int rc = copy_data(ctx, srcpath, sfd, dfd, (uint64_t)st->st_size, err);
    if (rc == 0 && changed_or_canceled(ctx, err)) rc = -1;
    if (rc == 0 && ctx->opts->preserve) {
        if (fchmod(dfd, st->st_mode & 07777) != 0) {
            int e = errno;
            atx_error_set_errno(err, atx_map_errno(e), e, dstpath);
            rc = -1;
        } else {
            struct timespec ts[2];
            fill_timespec(st, ts);
            if (futimens(dfd, ts) != 0 && errno != ENOSYS &&
                errno != EOPNOTSUPP) {
                int e = errno;
                atx_error_set_errno(err, atx_map_errno(e), e, dstpath);
                rc = -1;
            }
        }
    }
    if (rc == 0 && ctx->opts->durable) {
        if (fsync(dfd) != 0 && errno != EINVAL && errno != ENOSYS) {
            int e = errno;
            atx_error_set_errno(err, atx_map_errno(e), e, dstpath);
            rc = -1;
        }
    }
    return rc;
}

static int copy_regular_fd(CopyCtx *ctx, const char *src, const char *dst,
                           int sfd, const struct stat *stp, AtxError *err) {
    struct stat st = *stp;
    TargetPlan plan;
    if (plan_target(dst, ctx->opts->conflict, &plan, err) != 0) {
        close(sfd);
        return -1;
    }
    if (plan.skip) {
        close(sfd);
        plan_free(&plan);
        return 0;
    }
    if (plan.merge) {
        atx_error_set(err, ATX_ERR_EXISTS,
                      "%s: cannot replace an existing directory with a file under merge",
                      dst);
        close(sfd);
        plan_free(&plan);
        return -1;
    }

    char *tmp = NULL;
    int dfd = make_temp_file_ctx(ctx, plan.target, &tmp, err);
    if (dfd < 0) {
        close(sfd);
        plan_free(&plan);
        return -1;
    }
    int rc = write_regular_data(ctx, src, plan.target, sfd, &st, dfd, err);
    if (close(dfd) != 0 && rc == 0) {
        int e = errno;
        atx_error_set_errno(err, atx_map_errno(e), e, plan.target);
        rc = -1;
    }
    if (close(sfd) != 0 && rc == 0) {
        int e = errno;
        atx_error_set_errno(err, atx_map_errno(e), e, src);
        rc = -1;
    }
    if (rc == 0) {
        rc = plan.replace ? replace_path_with(tmp, plan.target, err)
                          : atx_rename_noreplace(tmp, plan.target);
        if (rc != 0 && !plan.replace) {
            int e = errno;
            atx_error_set_errno(err, atx_map_errno(e), e, plan.target);
        }
        if (rc == 0 && ctx->opts->durable &&
            atx_fsync_parent_dir(plan.target) != 0) {
            int e = errno ? errno : EIO;
            atx_error_set_errno(err, atx_map_errno(e), e, plan.target);
            rc = -1; /* destination already replaced; report durability error */
        }
    }
    if (rc != 0) unlink(tmp);
    free(tmp);
    plan_free(&plan);
    return rc;
}

static int copy_regular(CopyCtx *ctx, const char *src, const char *dst,
                        AtxError *err) {
    int sfd = open(src, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (sfd < 0) {
        int e = errno;
        atx_error_set_errno(err, atx_map_errno(e), e, src);
        return -1;
    }
    struct stat st;
    if (fstat(sfd, &st) != 0) {
        int e = errno;
        atx_error_set_errno(err, atx_map_errno(e), e, src);
        close(sfd);
        return -1;
    }
    if (!S_ISREG(st.st_mode)) {
        atx_error_set(err, ATX_ERR_UNSUPPORTED, "%s: not a regular file", src);
        close(sfd);
        return -1;
    }
    return copy_regular_fd(ctx, src, dst, sfd, &st, err);
}

static int copy_entry_depth(CopyCtx *ctx, const char *src, const char *dst,
                            int depth, AtxError *err);
static int copy_entry_dtype(CopyCtx *ctx, const char *src, const char *dst,
                            int depth, unsigned char dtype, AtxError *err);

/* Copy a directory whose destination already exists as a brand-new, private
 * temp directory (mode 0700). Entries are created directly with *at calls:
 * no per-child target conflict check, temp file, or rename is needed because
 * the whole tree is installed atomically by renaming the top temp dir. This
 * is only used when not following symlinks (no directory cycles possible). */
static int copy_fresh_dir(CopyCtx *ctx, DIR *dir, int ddirfd,
                          const char *srcpath, const char *dstpath,
                          int depth, AtxError *err) {
    int sdirfd = dirfd(dir);
    int rc = 0;
    char *schild = NULL;
    char *dchild = NULL;
    size_t pathcap = 0;
    for (;;) {
        struct dirent *de;
        do {
            errno = 0;
            de = readdir(dir);
        } while (!de && errno == EINTR);
        if (!de) {
            if (errno != 0) {
                int e = errno;
                atx_error_set_errno(err, atx_map_errno(e), e, srcpath);
                rc = -1;
            }
            break;
        }
        const char *name = de->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
        if (changed_or_canceled(ctx, err)) {
            rc = -1;
            break;
        }
        if (depth + 1 > MAX_TREE_DEPTH) {
            atx_error_set(err, ATX_ERR_TOO_LARGE,
                          "%s: directory tree too deep", srcpath);
            rc = -1;
            break;
        }
        unsigned char dtype = dirent_dtype(de);
        size_t nl = strlen(name);
        size_t sl = strlen(srcpath), dl = strlen(dstpath);
        int sslash = sl > 0 && srcpath[sl - 1] == '/';
        int dslash = dl > 0 && dstpath[dl - 1] == '/';
        size_t sneed = sl + (size_t)(sslash ? 0 : 1) + nl + 1;
        size_t dneed = dl + (size_t)(dslash ? 0 : 1) + nl + 1;
        size_t need = sneed > dneed ? sneed : dneed;
        if (need > pathcap) {
            size_t ncap = need + 64;
            char *ns = realloc(schild, ncap);
            if (!ns) {
                atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
                rc = -1;
                break;
            }
            schild = ns;
            char *nd = realloc(dchild, ncap);
            if (!nd) {
                atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
                rc = -1;
                break;
            }
            dchild = nd;
            pathcap = ncap;
        }
        snprintf(schild, pathcap, sslash ? "%s%s" : "%s/%s", srcpath, name);
        snprintf(dchild, pathcap, dslash ? "%s%s" : "%s/%s", dstpath, name);
        bool handled = false;
        if (dtype != 0) {
#ifdef DT_REG
            if (dtype == DT_REG) {
                int sfd = openat(sdirfd, name,
                                 O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
                if (sfd >= 0) {
                    struct stat st;
                    if (fstat(sfd, &st) == 0 && S_ISREG(st.st_mode)) {
                        int dfd = openat(ddirfd, name,
                                         O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC,
                                         0600);
                        if (dfd < 0) {
                            int e = errno;
                            close(sfd);
                            atx_error_set_errno(err, atx_map_errno(e), e,
                                                dchild);
                            rc = -1;
                        } else {
                            rc = write_regular_data(ctx, schild, dchild, sfd,
                                                    &st, dfd, err);
                            if (close(dfd) != 0 && rc == 0) {
                                int e = errno;
                                atx_error_set_errno(err, atx_map_errno(e), e,
                                                    dchild);
                                rc = -1;
                            }
                            if (close(sfd) != 0 && rc == 0) {
                                int e = errno;
                                atx_error_set_errno(err, atx_map_errno(e), e,
                                                    schild);
                                rc = -1;
                            }
                        }
                        handled = true;
                    } else {
                        close(sfd);
                    }
                } else if (errno != ELOOP && errno != ENOTDIR) {
                    int e = errno;
                    atx_error_set_errno(err, atx_map_errno(e), e, schild);
                    rc = -1;
                    handled = true;
                }
            }
#endif
#ifdef DT_DIR
            if (!handled && rc == 0 && dtype == DT_DIR) {
                int sfd = openat(sdirfd, name,
                                 O_RDONLY | O_CLOEXEC | O_DIRECTORY |
                                     O_NOFOLLOW);
                if (sfd >= 0) {
                    struct stat st;
                    if (fstat(sfd, &st) != 0) {
                        int e = errno;
                        close(sfd);
                        atx_error_set_errno(err, atx_map_errno(e), e, schild);
                        rc = -1;
                        handled = true;
                    } else {
                        DIR *sub = fdopendir(sfd);
                        if (!sub) {
                            int e = errno;
                            close(sfd);
                            atx_error_set_errno(err, atx_map_errno(e), e,
                                                schild);
                            rc = -1;
                            handled = true;
                        } else if (mkdirat(ddirfd, name, 0700) != 0) {
                            int e = errno;
                            closedir(sub);
                            atx_error_set_errno(err, atx_map_errno(e), e,
                                                dchild);
                            rc = -1;
                            handled = true;
                        } else {
                            int cdfd = openat(ddirfd, name,
                                              O_RDONLY | O_CLOEXEC |
                                                  O_DIRECTORY | O_NOFOLLOW);
                            if (cdfd < 0) {
                                int e = errno;
                                closedir(sub);
                                atx_error_set_errno(err, atx_map_errno(e), e,
                                                    dchild);
                                rc = -1;
                                handled = true;
                            } else {
                                rc = copy_fresh_dir(ctx, sub, cdfd, schild,
                                                    dchild, depth + 1, err);
                                closedir(sub);
                                if (rc == 0 && ctx->opts->preserve) {
                                    struct timespec ts[2];
                                    fill_timespec(&st, ts);
                                    if (fchmod(cdfd, st.st_mode & 07777) != 0) {
                                        int e = errno;
                                        atx_error_set_errno(
                                            err, atx_map_errno(e), e, dchild);
                                        rc = -1;
                                    } else if (futimens(cdfd, ts) != 0 &&
                                               errno != ENOSYS &&
                                               errno != EOPNOTSUPP) {
                                        int e = errno;
                                        atx_error_set_errno(
                                            err, atx_map_errno(e), e, dchild);
                                        rc = -1;
                                    }
                                }
                                if (rc == 0 && ctx->opts->durable &&
                                    fsync(cdfd) != 0 && errno != EINVAL &&
                                    errno != ENOSYS) {
                                    int e = errno;
                                    atx_error_set_errno(err, atx_map_errno(e),
                                                        e, dchild);
                                    rc = -1;
                                }
                                if (close(cdfd) != 0 && rc == 0) {
                                    int e = errno;
                                    atx_error_set_errno(err, atx_map_errno(e),
                                                        e, dchild);
                                    rc = -1;
                                }
                                handled = true;
                            }
                        }
                    }
                } else if (errno != ENOTDIR && errno != ELOOP) {
                    int e = errno;
                    atx_error_set_errno(err, atx_map_errno(e), e, schild);
                    rc = -1;
                    handled = true;
                }
            }
#endif
        }
        if (!handled) {
            /* Symlinks, special files, DT_UNKNOWN, or a raced type change:
             * use the full checked path, still inside the private temp dir. */
            rc = copy_entry_dtype(ctx, schild, dchild, depth + 1, dtype, err);
        }
        if (rc != 0) break;
    }
    free(schild);
    free(dchild);
    return rc;
}

static int copy_directory(CopyCtx *ctx, const char *src, const char *dst,
                          const struct stat *srcst, int depth, AtxError *err) {
    if (!ctx->opts->recursive) {
        atx_error_set(err, ATX_ERR_IS_DIR, "%s: is a directory", src);
        return -1;
    }
    if (depth > MAX_TREE_DEPTH) {
        atx_error_set(err, ATX_ERR_TOO_LARGE, "%s: directory tree too deep",
                      src);
        return -1;
    }
    if (ctx->opts->follow_symlinks) {
        if (visited_push(ctx, srcst, err) != 0) return -1;
    }

    TargetPlan plan;
    if (plan_target(dst, ctx->opts->conflict, &plan, err) != 0) {
        if (ctx->opts->follow_symlinks) visited_pop(ctx);
        return -1;
    }
    if (plan.skip) {
        plan_free(&plan);
        if (ctx->opts->follow_symlinks) visited_pop(ctx);
        return 0;
    }

    DIR *dir = opendir(src);
    if (!dir) {
        int e = errno;
        atx_error_set_errno(err, atx_map_errno(e), e, src);
        plan_free(&plan);
        if (ctx->opts->follow_symlinks) visited_pop(ctx);
        return -1;
    }

    int rc = 0;
    if (plan.merge) {
        if (!S_ISDIR(plan.st.st_mode)) {
            atx_error_set(err, ATX_ERR_EXISTS,
                          "%s: cannot merge into an existing non-directory",
                          dst);
            closedir(dir);
            plan_free(&plan);
            if (ctx->opts->follow_symlinks) visited_pop(ctx);
            return -1;
        }
        for (;;) {
            struct dirent *de;
            do {
                errno = 0;
                de = readdir(dir);
            } while (!de && errno == EINTR);
            if (!de) {
                if (errno != 0) {
                    int e = errno;
                    atx_error_set_errno(err, atx_map_errno(e), e, src);
                    rc = -1;
                }
                break;
            }
            if (strcmp(de->d_name, ".") == 0 ||
                strcmp(de->d_name, "..") == 0)
                continue;
            if (changed_or_canceled(ctx, err)) {
                rc = -1;
                break;
            }
            char *schild = atx_path_join(src, de->d_name, err);
            if (!schild) {
                rc = -1;
                break;
            }
            char *dchild = atx_path_join(plan.target, de->d_name, err);
            if (!dchild) {
                free(schild);
                rc = -1;
                break;
            }
            rc = copy_entry_dtype(ctx, schild, dchild, depth + 1,
                                  dirent_dtype(de), err);
            free(schild);
            free(dchild);
            if (rc != 0) break;
        }
        closedir(dir);
        plan_free(&plan);
        if (ctx->opts->follow_symlinks) visited_pop(ctx);
        if (rc == 0 && changed_or_canceled(ctx, err)) rc = -1;
        if (rc == 0)
            atx_job_progress(ctx->job, src, ctx->done, 0, false);
        return rc;
    }

    char *tmpdir = NULL;
    int ddirfd = -1;
    if (make_temp_dir_ctx(ctx, plan.target, &tmpdir, err) != 0) {
        closedir(dir);
        plan_free(&plan);
        if (ctx->opts->follow_symlinks) visited_pop(ctx);
        return -1;
    }

    if (!ctx->opts->follow_symlinks) {
        ddirfd = open(tmpdir, O_RDONLY | O_CLOEXEC | O_DIRECTORY);
        if (ddirfd < 0) {
            int e = errno;
            atx_error_set_errno(err, atx_map_errno(e), e, tmpdir);
            rc = -1;
        } else {
            rc = copy_fresh_dir(ctx, dir, ddirfd, src, tmpdir, depth, err);
        }
    } else {
        for (;;) {
            struct dirent *de;
            do {
                errno = 0;
                de = readdir(dir);
            } while (!de && errno == EINTR);
            if (!de) {
                if (errno != 0) {
                    int e = errno;
                    atx_error_set_errno(err, atx_map_errno(e), e, src);
                    rc = -1;
                }
                break;
            }
            if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0)
                continue;
            if (changed_or_canceled(ctx, err)) {
                rc = -1;
                break;
            }
            char *schild = atx_path_join(src, de->d_name, err);
            if (!schild) {
                rc = -1;
                break;
            }
            char *dchild = atx_path_join(tmpdir, de->d_name, err);
            if (!dchild) {
                free(schild);
                rc = -1;
                break;
            }
            rc = copy_entry_dtype(ctx, schild, dchild, depth + 1,
                                  dirent_dtype(de), err);
            free(schild);
            free(dchild);
            if (rc != 0) break;
        }
    }
    closedir(dir);

    if (rc == 0 && changed_or_canceled(ctx, err)) rc = -1;
    if (rc == 0 && ctx->opts->preserve) {
        struct timespec ts[2];
        fill_timespec(srcst, ts);
        if (chmod(tmpdir, srcst->st_mode & 07777) != 0) {
            int e = errno;
            atx_error_set_errno(err, atx_map_errno(e), e, plan.target);
            rc = -1;
        } else if (utimensat(AT_FDCWD, tmpdir, ts, 0) != 0 &&
                   errno != ENOSYS && errno != EOPNOTSUPP) {
            int e = errno;
            atx_error_set_errno(err, atx_map_errno(e), e, plan.target);
            rc = -1;
        }
    }
    /* Flush the temp dir metadata/entries after chmod/utimens, before the
     * atomic rename, so durable mode covers the whole tree. */
    if (ddirfd >= 0) {
        if (rc == 0 && ctx->opts->durable && fsync(ddirfd) != 0 &&
            errno != EINVAL && errno != ENOSYS) {
            int e = errno;
            atx_error_set_errno(err, atx_map_errno(e), e, tmpdir);
            rc = -1;
        }
        if (close(ddirfd) != 0 && rc == 0) {
            int e = errno;
            atx_error_set_errno(err, atx_map_errno(e), e, tmpdir);
            rc = -1;
        }
        ddirfd = -1;
    }
    if (rc == 0) {
        rc = plan.replace ? replace_path_with(tmpdir, plan.target, err)
                          : atx_rename_noreplace(tmpdir, plan.target);
        if (rc != 0 && !plan.replace) {
            int e = errno;
            atx_error_set_errno(err, atx_map_errno(e), e, plan.target);
        }
    }
    if (rc != 0) {
        AtxError ignored;
        atx_error_clear(&ignored);
        (void)remove_path_any(tmpdir, NULL, &ignored);
    } else {
        if (ctx->opts->durable && atx_fsync_parent_dir(plan.target) != 0) {
            int e = errno ? errno : EIO;
            atx_error_set_errno(err, atx_map_errno(e), e, plan.target);
            rc = -1;
        } else {
            atx_job_progress(ctx->job, src, ctx->done, 0, false);
        }
    }
    free(tmpdir);
    plan_free(&plan);
    if (ctx->opts->follow_symlinks) visited_pop(ctx);
    return rc;
}

static int copy_entry_depth(CopyCtx *ctx, const char *src, const char *dst,
                            int depth, AtxError *err) {
    if (changed_or_canceled(ctx, err)) return -1;
    struct stat lst;
    if (lstat(src, &lst) != 0) {
        int e = errno;
        atx_error_set_errno(err, atx_map_errno(e), e, src);
        return -1;
    }
    bool is_link = S_ISLNK(lst.st_mode);
    struct stat st = lst;
    if (is_link && ctx->opts->follow_symlinks) {
        if (stat(src, &st) != 0) {
            int e = errno;
            atx_error_set_errno(err, atx_map_errno(e), e, src);
            return -1;
        }
        is_link = false;
    }
    if (is_link) return copy_symlink(ctx, src, dst, &lst, err);
    if (S_ISDIR(st.st_mode))
        return copy_directory(ctx, src, dst, &st, depth, err);
    if (S_ISREG(st.st_mode)) return copy_regular(ctx, src, dst, err);
    atx_error_set(err, ATX_ERR_UNSUPPORTED, "%s: unsupported file type", src);
    return -1;
}

/* Copy one child when readdir supplied a d_type hint. For regular files this
 * avoids a separate lstat/stat path lookup: open(O_NOFOLLOW)+fstat is
 * authoritative. Any type mismatch (race or unknown d_type) falls back to the
 * full lstat dispatch, so behavior and safety are identical. */
static int copy_entry_dtype(CopyCtx *ctx, const char *src, const char *dst,
                            int depth, unsigned char dtype, AtxError *err) {
#ifdef DT_REG
    if (!ctx->opts->follow_symlinks && dtype == DT_REG) {
        int sfd = open(src, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
        if (sfd >= 0) {
            struct stat st;
            if (fstat(sfd, &st) != 0) {
                int e = errno;
                close(sfd);
                atx_error_set_errno(err, atx_map_errno(e), e, src);
                return -1;
            }
            if (S_ISREG(st.st_mode))
                return copy_regular_fd(ctx, src, dst, sfd, &st, err);
            close(sfd);
            /* Entry changed type concurrently; handle it as its new type. */
        } else if (errno != ELOOP && errno != ENOTDIR) {
            int e = errno;
            atx_error_set_errno(err, atx_map_errno(e), e, src);
            return -1;
        }
    }
#else
    (void)dtype;
#endif
    return copy_entry_depth(ctx, src, dst, depth, err);
}

/* Resolve dst semantics: an existing directory (including a symlink that
 * resolves to a directory supplied as the destination) receives the source
 * basename. Source entries are still never followed implicitly; only the
 * explicit destination directory argument is resolved here. */
static char *resolve_dst(const char *src, const char *dst, AtxError *err) {
    struct stat st;
    if (stat(dst, &st) == 0 && S_ISDIR(st.st_mode)) {
        char *base = atx_path_basename_dup(src, err);
        if (!base) return NULL;
        char *target = atx_path_join(dst, base, err);
        free(base);
        return target;
    }
    if (stat(dst, &st) != 0 && errno != ENOENT && errno != ENOTDIR) {
        int e = errno;
        atx_error_set_errno(err, atx_map_errno(e), e, dst);
        return NULL;
    }
    return atx_strdup(dst, err);
}

static char *canonical_for_check(const char *path, bool follow,
                                 AtxError *err) {
    if (!follow) return absolute_normalized(path, err);
    char buf[PATH_MAX];
    if (realpath(path, buf)) return atx_strdup(buf, err);
    if (errno == ENOENT) {
        char *parent = parent_dir(path, err);
        if (!parent) return NULL;
        char *base = atx_path_basename_dup(path, err);
        if (!base) {
            free(parent);
            return NULL;
        }
        if (realpath(parent, buf)) {
            char *joined = atx_path_join(buf, base, err);
            free(parent);
            free(base);
            return joined;
        }
        free(parent);
        free(base);
    }
    return absolute_normalized(path, err);
}

/* Check that copying/moving source dir into target is not into itself. */
static int check_not_into_self(const char *src, const char *target,
                               bool src_is_dir, bool follow, AtxError *err) {
    if (!src_is_dir) return 0;
    char *asrc = canonical_for_check(src, follow, err);
    if (!asrc) return -1;
    char *atgt = canonical_for_check(target, follow, err);
    if (!atgt) {
        free(asrc);
        return -1;
    }
    int bad = path_is_within_abs(asrc, atgt);
    if (bad) {
        atx_error_set(err, ATX_ERR_INVALID,
                      "%s: cannot copy a directory into itself (%s)", src,
                      target);
    }
    free(asrc);
    free(atgt);
    return bad ? -1 : 0;
}

/* ------------------------------------------------------------------ */
/* Public operations                                                   */

int atx_op_create_file(const char *path, AtxError *err) {
    if (!path || !path[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid path");
        return -1;
    }
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
    if (fd < 0) {
        int e = errno;
        atx_error_set_errno(err, atx_map_errno(e), e, path);
        return -1;
    }
    if (close(fd) != 0) {
        int e = errno;
        atx_error_set_errno(err, atx_map_errno(e), e, path);
        return -1;
    }
    return 0;
}

int atx_op_mkdir(const char *path, bool parents, AtxError *err) {
    if (!path || !path[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid path");
        return -1;
    }
    if (parents) return atx_mkdir_p(path, err);
    if (mkdir(path, 0777) != 0) {
        int e = errno;
        atx_error_set_errno(err, atx_map_errno(e), e, path);
        return -1;
    }
    return 0;
}

static int rename_with_plan(const char *src, const char *dst, bool replace,
                            AtxError *err) {
    if (replace) return replace_path_with(src, dst, err);
    if (atx_rename_noreplace(src, dst) != 0) {
        int e = errno;
        atx_error_set_errno(err, atx_map_errno(e), e, dst);
        return -1;
    }
    return 0;
}

int atx_op_rename(const char *src, const char *dst, AtxConflictPolicy conflict,
                  AtxError *err) {
    if (!src || !src[0] || !dst || !dst[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid path");
        return -1;
    }
    if (is_root_or_dot_path(src)) {
        atx_error_set(err, ATX_ERR_INVALID, "refusing to move %s", src);
        return -1;
    }
    struct stat sst;
    if (lstat(src, &sst) != 0) {
        int e = errno;
        atx_error_set_errno(err, atx_map_errno(e), e, src);
        return -1;
    }
    if (conflict == ATX_CONFLICT_MERGE) {
        atx_error_set(err, ATX_ERR_UNSUPPORTED,
                      "merge is not supported for rename");
        return -1;
    }
    if (same_file_l(src, dst)) {
        if (conflict == ATX_CONFLICT_SKIP) return 0;
        if (conflict != ATX_CONFLICT_KEEP_BOTH) {
            atx_error_set(err, ATX_ERR_INVALID,
                          "%s: source and destination are the same", src);
            return -1;
        }
    }
    TargetPlan plan;
    if (plan_target(dst, conflict, &plan, err) != 0) return -1;
    if (plan.skip) {
        plan_free(&plan);
        return 0;
    }
    int rc = rename_with_plan(src, plan.target, plan.replace, err);
    plan_free(&plan);
    return rc;
}

static int copy_to_target(const char *src, const char *target,
                          const AtxCopyOptions *opts, const AtxJob *job,
                          AtxError *err) {
    struct stat sst;
    if (lstat(src, &sst) != 0) {
        int e = errno;
        atx_error_set_errno(err, atx_map_errno(e), e, src);
        return -1;
    }
    bool src_is_dir = S_ISDIR(sst.st_mode);
    if (!src_is_dir && opts->follow_symlinks) {
        struct stat followed;
        if (stat(src, &followed) == 0 && S_ISDIR(followed.st_mode))
            src_is_dir = true;
    }
    if (src_is_dir &&
        check_not_into_self(src, target, true, opts->follow_symlinks, err) != 0)
        return -1;
    if (same_file_l(src, target)) {
        if (opts->conflict == ATX_CONFLICT_SKIP) return 0;
        if (opts->conflict != ATX_CONFLICT_KEEP_BOTH) {
            atx_error_set(err, ATX_ERR_INVALID,
                          "%s: source and destination are the same", src);
            return -1;
        }
    }
    CopyCtx ctx;
    memset(&ctx, 0, sizeof ctx);
    ctx.opts = opts;
    ctx.job = job;
    int rc = copy_entry_depth(&ctx, src, target, 0, err);
    free(ctx.vis_dev);
    free(ctx.vis_ino);
    return rc;
}

int atx_op_copy(const char *src, const char *dst, const AtxCopyOptions *opts,
                const AtxJob *job, AtxError *err) {
    if (!src || !src[0] || !dst || !dst[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid path");
        return -1;
    }
    AtxCopyOptions defaults;
    if (!opts) {
        atx_copy_options_init(&defaults);
        opts = &defaults;
    }
    char *target = resolve_dst(src, dst, err);
    if (!target) return -1;
    int rc = copy_to_target(src, target, opts, job, err);
    free(target);
    return rc;
}

int atx_op_move(const char *src, const char *dst, const AtxMoveOptions *opts,
                const AtxJob *job, AtxError *err) {
    if (!src || !src[0] || !dst || !dst[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid path");
        return -1;
    }
    if (is_root_or_dot_path(src)) {
        atx_error_set(err, ATX_ERR_INVALID, "refusing to move %s", src);
        return -1;
    }
    AtxMoveOptions defaults;
    if (!opts) {
        atx_move_options_init(&defaults);
        opts = &defaults;
    }
    struct stat sst;
    if (lstat(src, &sst) != 0) {
        int e = errno;
        atx_error_set_errno(err, atx_map_errno(e), e, src);
        return -1;
    }
    char *target = resolve_dst(src, dst, err);
    if (!target) return -1;
    bool src_is_dir = S_ISDIR(sst.st_mode);
    if (!src_is_dir && opts->follow_symlinks) {
        struct stat followed;
        if (stat(src, &followed) == 0 && S_ISDIR(followed.st_mode))
            src_is_dir = true;
    }
    if (src_is_dir &&
        check_not_into_self(src, target, true, opts->follow_symlinks, err) != 0) {
        free(target);
        return -1;
    }
    if (same_file_l(src, target)) {
        if (opts->conflict == ATX_CONFLICT_SKIP) {
            free(target);
            return 0;
        }
        if (opts->conflict != ATX_CONFLICT_KEEP_BOTH) {
            atx_error_set(err, ATX_ERR_INVALID,
                          "%s: source and destination are the same", src);
            free(target);
            return -1;
        }
    }

    if (atx_job_canceled(job, err)) {
        free(target);
        return -1;
    }

    TargetPlan plan;
    if (plan_target(target, opts->conflict, &plan, err) != 0) {
        free(target);
        return -1;
    }
    free(target);
    if (plan.skip) {
        plan_free(&plan);
        return 0;
    }
    if (plan.merge && plan.existed && !S_ISDIR(plan.st.st_mode)) {
        atx_error_set(err, ATX_ERR_EXISTS,
                      "%s: cannot merge into an existing non-directory",
                      plan.target);
        plan_free(&plan);
        return -1;
    }

    /* Same-filesystem atomic rename first (including merge? merge needs copy
     * semantics to combine directories, so only use rename when not merging
     * existing dirs). */
    if (!plan.merge) {
        if (plan.replace) {
            int rc = replace_path_with(src, plan.target, err);
            if (rc == 0) {
                plan_free(&plan);
                return 0;
            }
            /* EXDEV may occur when moving across filesystems; fall through to
             * cross-device copy+delete. Other errors fail. */
            if (!err || err->code != ATX_ERR_CROSS_DEVICE) {
                plan_free(&plan);
                return -1;
            }
            atx_error_clear(err);
        } else {
            if (atx_rename_noreplace(src, plan.target) == 0) {
                plan_free(&plan);
                return 0;
            }
            int e = errno;
            if (e != EXDEV) {
                atx_error_set_errno(err, atx_map_errno(e), e, plan.target);
                plan_free(&plan);
                return -1;
            }
        }
    }

    /* Cross-device (or merge): durable copy then delete source. */
    AtxCopyOptions copts;
    atx_copy_options_init(&copts);
    copts.recursive = opts->recursive || S_ISDIR(sst.st_mode);
    copts.preserve = true;
    copts.durable = true;
    copts.follow_symlinks = opts->follow_symlinks;
    copts.conflict = plan.merge ? ATX_CONFLICT_MERGE : ATX_CONFLICT_FAIL;
    /* For cross-device move, destination must not be clobbered unexpectedly:
     * plan already resolved conflict. For keep-both plan.target is unique; for
     * replace plan.target may exist and copy uses FAIL — so pre-delete? Use
     * replace policy for replace. */
    if (plan.replace) copts.conflict = ATX_CONFLICT_REPLACE;
    if (plan.merge) copts.conflict = ATX_CONFLICT_MERGE;

    int rc = copy_to_target(src, plan.target, &copts, job, err);
    if (rc == 0) {
        if (atx_job_canceled(job, err)) {
            rc = -1;
        } else {
            AtxError derr;
            atx_error_clear(&derr);
            int drc = remove_path_any(src, job, &derr);
            if (drc != 0) {
                if (err) *err = derr;
                rc = -1;
            }
        }
    }
    plan_free(&plan);
    return rc;
}

static int trash_fallback_move(const char *src, const char *dst,
                               const AtxJob *job, AtxError *err) {
    AtxCopyOptions copts;
    atx_copy_options_init(&copts);
    copts.recursive = true;
    copts.preserve = true;
    copts.durable = true;
    copts.conflict = ATX_CONFLICT_FAIL;
    if (copy_to_target(src, dst, &copts, job, err) != 0) return -1;
    if (atx_job_canceled(job, err)) return -1;
    return remove_path_any(src, job, err);
}

/* Refuse root, "." and ".." (with trailing slashes) as delete/trash targets. */
static bool is_root_or_dot_path(const char *path) {
    size_t len = strlen(path);
    while (len > 0 && path[len - 1] == '/') len--;
    if (len == 0) return true; /* "/" or "///" */
    size_t start = len;
    while (start > 0 && path[start - 1] != '/') start--;
    size_t clen = len - start;
    if (clen == 1 && path[start] == '.') return true;
    if (clen == 2 && path[start] == '.' && path[start + 1] == '.') return true;
    return false;
}

/* Delete with recursion control for permanent delete. */
static int delete_path_recursive(const char *path, bool recursive,
                                 const AtxJob *job, AtxError *err) {
    if (!path || !path[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid path");
        return -1;
    }
    struct stat st;
    if (lstat(path, &st) != 0) {
        int e = errno;
        atx_error_set_errno(err, atx_map_errno(e), e, path);
        return -1;
    }
    if (S_ISDIR(st.st_mode) && !recursive) {
        atx_error_set(err, ATX_ERR_IS_DIR,
                      "%s: is a directory (use recursive)", path);
        return -1;
    }
    if (S_ISDIR(st.st_mode)) return remove_path_any(path, job, err);
    /* Non-directory: unlink directly without recursion overhead. */
    if (unlink(path) != 0) {
        int e = errno;
        atx_error_set_errno(err, atx_map_errno(e), e, path);
        return -1;
    }
    return 0;
}

int atx_op_delete(const char *path, const AtxDeleteOptions *opts,
                  const AtxJob *job, const AtxDirs *dirs, AtxError *err) {
    if (!path || !path[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid path");
        return -1;
    }
    if (is_root_or_dot_path(path)) {
        atx_error_set(err, ATX_ERR_INVALID, "refusing to delete %s", path);
        return -1;
    }
    AtxDeleteOptions defaults;
    if (!opts) {
        atx_delete_options_init(&defaults);
        opts = &defaults;
    }
    if (opts->permanent)
        return delete_path_recursive(path, opts->recursive, job, err);

    /* Trash: directories require recursive just like rm -r. */
    struct stat st;
    if (lstat(path, &st) != 0) {
        int e = errno;
        atx_error_set_errno(err, atx_map_errno(e), e, path);
        return -1;
    }
    if (S_ISDIR(st.st_mode) && !opts->recursive) {
        atx_error_set(err, ATX_ERR_IS_DIR,
                      "%s: is a directory (use recursive)", path);
        return -1;
    }
    AtxDirs local_dirs;
    const AtxDirs *d = dirs;
    bool own = false;
    if (!d) {
        if (atx_dirs_init(&local_dirs, err) != 0) return -1;
        d = &local_dirs;
        own = true;
    }
    int rc = atx_trash_move(path, job, d, trash_fallback_move, err);
    if (own) atx_dirs_free(&local_dirs);
    return rc;
}

int atx_op_trash(const char *path, const AtxJob *job, const AtxDirs *dirs,
                 AtxError *err) {
    AtxDeleteOptions opts;
    atx_delete_options_init(&opts);
    opts.recursive = true;
    return atx_op_delete(path, &opts, job, dirs, err);
}

/* ------------------------------------------------------------------ */
/* Preflight                                                           */

typedef struct {
    char **targets;
    size_t count;
    size_t cap;
} TargetList;

static void targets_free(TargetList *t) {
    for (size_t i = 0; i < t->count; i++) free(t->targets[i]);
    free(t->targets);
    t->targets = NULL;
    t->count = t->cap = 0;
}

static int targets_add_unique(TargetList *t, const char *path,
                              bool *duplicate, AtxError *err) {
    *duplicate = false;
    for (size_t i = 0; i < t->count; i++) {
        if (strcmp(t->targets[i], path) == 0) {
            *duplicate = true;
            return 0;
        }
    }
    if (t->count == t->cap) {
        size_t ncap = t->cap ? t->cap * 2 : 16;
        char **n = realloc(t->targets, ncap * sizeof *n);
        if (!n) {
            atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
            return -1;
        }
        t->targets = n;
        t->cap = ncap;
    }
    t->targets[t->count] = atx_strdup(path, err);
    if (!t->targets[t->count]) return -1;
    t->count++;
    return 0;
}

typedef struct {
    AtxPreflight *out;
    bool follow;
    bool recursive;
    dev_t *devs;
    ino_t *inos;
    size_t vis_count;
    size_t vis_cap;
    bool oom;
} PreflightCtx;

static void walk_preflight_at(PreflightCtx *ctx, int parent_fd,
                              const char *name, int depth);

static int preflight_push(PreflightCtx *ctx, const struct stat *st) {
    for (size_t i = 0; i < ctx->vis_count; i++) {
        if (ctx->devs[i] == st->st_dev && ctx->inos[i] == st->st_ino) {
            ctx->out->unsupported++;
            return -1; /* symlink loop: count once, do not descend */
        }
    }
    if (ctx->vis_count == ctx->vis_cap) {
        size_t ncap = ctx->vis_cap ? ctx->vis_cap * 2 : 16;
        dev_t *nd = realloc(ctx->devs, ncap * sizeof *nd);
        if (!nd) {
            ctx->oom = true;
            return -1;
        }
        ctx->devs = nd;
        ino_t *ni = realloc(ctx->inos, ncap * sizeof *ni);
        if (!ni) {
            ctx->oom = true;
            return -1;
        }
        ctx->inos = ni;
        ctx->vis_cap = ncap;
    }
    ctx->devs[ctx->vis_count] = st->st_dev;
    ctx->inos[ctx->vis_count] = st->st_ino;
    ctx->vis_count++;
    return 0;
}

static void preflight_pop(PreflightCtx *ctx) {
    if (ctx->vis_count > 0) ctx->vis_count--;
}

static void stat_one_preflight(PreflightCtx *ctx, int parent_fd,
                               const char *name, const struct stat *st,
                               int depth) {
    AtxPreflight *out = ctx->out;
    if (S_ISLNK(st->st_mode) && ctx->follow) {
        struct stat tst;
        if (fstatat(parent_fd, name, &tst, 0) != 0) {
            out->unreadable++;
            return;
        }
        stat_one_preflight(ctx, parent_fd, name, &tst, depth);
        return;
    }
    if (S_ISDIR(st->st_mode)) {
        if (!ctx->recursive) {
            out->unsupported++;
            return;
        }
        out->dirs++;
        out->entries++;
        if (faccessat(parent_fd, name, R_OK | X_OK, 0) != 0) out->unreadable++;
        bool tracked = false;
        if (ctx->follow) {
            if (preflight_push(ctx, st) != 0) return;
            tracked = true;
        }
        walk_preflight_at(ctx, parent_fd, name, depth + 1);
        if (tracked) preflight_pop(ctx);
        return;
    }
    out->files++;
    out->entries++;
    if (S_ISLNK(st->st_mode)) return; /* copied as a symlink, no data bytes */
    if (S_ISREG(st->st_mode)) {
        out->bytes += (uint64_t)st->st_size;
        if (faccessat(parent_fd, name, R_OK, 0) != 0) out->unreadable++;
    } else {
        out->unsupported++;
        out->bytes += (st->st_size > 0) ? (uint64_t)st->st_size : 0;
    }
}

static void walk_preflight_at(PreflightCtx *ctx, int parent_fd,
                              const char *name, int depth) {
    AtxPreflight *out = ctx->out;
    if (depth > MAX_PREFLIGHT_DEPTH) {
        out->unsupported++;
        return;
    }
    int flags = O_RDONLY | O_CLOEXEC | O_DIRECTORY;
    if (!ctx->follow) flags |= O_NOFOLLOW;
    int fd = openat(parent_fd, name, flags);
    if (fd < 0) {
        out->unreadable++;
        return;
    }
    DIR *d = fdopendir(fd);
    if (!d) {
        close(fd);
        out->unreadable++;
        return;
    }
    int dfd = dirfd(d);
    for (;;) {
        if (ctx->oom) break;
        struct dirent *de;
        do {
            errno = 0;
            de = readdir(d);
        } while (!de && errno == EINTR);
        if (!de) {
            if (errno != 0) out->unreadable++;
            break;
        }
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0)
            continue;
        struct stat st;
        int rc = fstatat(dfd, de->d_name, &st,
                         ctx->follow ? 0 : AT_SYMLINK_NOFOLLOW);
        if (rc != 0) {
            if (errno == ENOENT) out->missing++;
            else out->unreadable++;
        } else {
            stat_one_preflight(ctx, dfd, de->d_name, &st, depth);
        }
    }
    closedir(d);
}

int atx_op_preflight(const AtxPreflightRequest *req, AtxPreflight *out,
                     AtxError *err) {
    if (!req || !out || !req->dst || !req->dst[0] || !req->srcs ||
        req->nsrcs == 0) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    for (size_t i = 0; i < req->nsrcs; i++) {
        if (!req->srcs[i] || !req->srcs[i][0]) {
            atx_error_set(err, ATX_ERR_INVALID, "invalid source path");
            return -1;
        }
    }
    memset(out, 0, sizeof *out);
    struct stat dst_st;
    bool dst_is_dir = stat(req->dst, &dst_st) == 0 && S_ISDIR(dst_st.st_mode);
    if (req->nsrcs > 1 && !dst_is_dir) {
        atx_error_set(err, ATX_ERR_NOT_DIR,
                      "%s: target must be an existing directory", req->dst);
        return -1;
    }
    TargetList targets;
    memset(&targets, 0, sizeof targets);
    uint64_t needed_bytes = 0;

    for (size_t i = 0; i < req->nsrcs; i++) {
        const char *src = req->srcs[i];
        struct stat sst;
        bool stat_ok = req->follow_symlinks ? (stat(src, &sst) == 0)
                                            : (lstat(src, &sst) == 0);
        if (!stat_ok) {
            if (errno == ENOENT) out->missing++;
            else out->unreadable++;
            continue;
        }
        char *target;
        if (dst_is_dir) {
            char *base = atx_path_basename_dup(src, err);
            if (!base) goto fail;
            target = atx_path_join(req->dst, base, err);
            free(base);
        } else {
            target = atx_strdup(req->dst, err);
        }
        if (!target) goto fail;

        bool dup = false;
        if (targets_add_unique(&targets, target, &dup, err) != 0) {
            free(target);
            goto fail;
        }
        struct stat tst;
        if (dup || lstat(target, &tst) == 0) out->conflicts++;

        PreflightCtx ctx;
        memset(&ctx, 0, sizeof ctx);
        ctx.out = out;
        ctx.follow = req->follow_symlinks;
        ctx.recursive = req->recursive;
        stat_one_preflight(&ctx, AT_FDCWD, src, &sst, 0);
        free(ctx.devs);
        free(ctx.inos);
        if (ctx.oom) {
            atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
            free(target);
            goto fail;
        }
        free(target);
    }
    needed_bytes = out->bytes;
    out->needed_bytes = needed_bytes;

    /* Destination permission check. */
    char *check_dir = NULL;
    if (dst_is_dir) {
        check_dir = atx_strdup(req->dst, err);
    } else {
        check_dir = parent_dir(req->dst, err);
    }
    if (!check_dir) goto fail;
    if (access(check_dir, W_OK | X_OK) != 0) out->unreadable++;
    struct statvfs vfs;
    if (statvfs(check_dir, &vfs) == 0) {
        uint64_t frsize = vfs.f_frsize ? (uint64_t)vfs.f_frsize
                                       : (uint64_t)vfs.f_bsize;
        uint64_t avail = (uint64_t)vfs.f_bavail;
        const uint64_t max = ~(uint64_t)0;
        if (frsize != 0 && avail > max / frsize)
            out->free_bytes = max;
        else
            out->free_bytes = avail * frsize;
        out->free_known = true;
        out->enough_space = out->free_bytes >= needed_bytes;
    } else {
        out->free_known = false;
        out->enough_space = true;
    }
    free(check_dir);
    targets_free(&targets);
    return 0;

fail:
    targets_free(&targets);
    return -1;
}
