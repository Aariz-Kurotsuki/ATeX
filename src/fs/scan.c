#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "fs/scan.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "core/paths.h"

static char *dup_bytes(const char *s, AtxError *err) {
    size_t n = strlen(s) + 1;
    char *out = malloc(n);
    if (!out) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return NULL;
    }
    memcpy(out, s, n);
    return out;
}

void atx_list_options_init(AtxListOptions *opts) {
    if (!opts) return;
    memset(opts, 0, sizeof *opts);
    opts->show_hidden = false;
    opts->dirs_first = true;
    opts->sort_key = ATX_SORT_NAME;
    opts->sort_descending = false;
}

static AtxEntryKind kind_from_dtype(unsigned char dtype) {
    switch (dtype) {
#ifdef DT_REG
        case DT_REG: return ATX_KIND_FILE;
#endif
#ifdef DT_DIR
        case DT_DIR: return ATX_KIND_DIR;
#endif
#ifdef DT_LNK
        case DT_LNK: return ATX_KIND_SYMLINK;
#endif
#ifdef DT_FIFO
        case DT_FIFO: return ATX_KIND_FIFO;
#endif
#ifdef DT_SOCK
        case DT_SOCK: return ATX_KIND_SOCKET;
#endif
#ifdef DT_CHR
        case DT_CHR: return ATX_KIND_CHARDEV;
#endif
#ifdef DT_BLK
        case DT_BLK: return ATX_KIND_BLOCKDEV;
#endif
        default: return ATX_KIND_UNKNOWN;
    }
}

static int open_dir_fd(const char *path) {
    int flags = O_RDONLY | O_CLOEXEC;
#ifdef O_DIRECTORY
    flags |= O_DIRECTORY;
#endif
    return open(path, flags);
}

static void apply_stat(AtxEntry *e, const struct stat *st) {
    e->stat_loaded = true;
    e->stat_ok = true;
    e->size = st->st_size < 0 ? 0 : (uint64_t)st->st_size;
    e->mtime_sec = (int64_t)st->st_mtime;
#if defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
    e->mtime_nsec = st->st_mtimespec.tv_nsec;
#else
    e->mtime_nsec = (long)st->st_mtim.tv_nsec;
#endif
    e->mode = st->st_mode;
    e->ino = (uint64_t)st->st_ino;
    e->dev = (uint64_t)st->st_dev;
    e->nlink = (uint32_t)st->st_nlink;
    e->uid = (uint32_t)st->st_uid;
    e->gid = (uint32_t)st->st_gid;
    if (!e->kind_known) {
        e->kind = atx_entry_kind_from_mode(st->st_mode);
        e->kind_known = true;
    }
}

/* Stat one entry through an open directory fd; on failure cache the failure
 * so repeated lazy lookups do not re-hit the filesystem. */
static int stat_at(AtxEntry *e, int dfd, const char *path) {
    struct stat st;
    int rc;
    if (dfd >= 0) {
        rc = fstatat(dfd, e->name, &st, AT_SYMLINK_NOFOLLOW);
    } else {
        AtxError ignored;
        atx_error_clear(&ignored);
        char *full = atx_path_join(path, e->name, &ignored);
        if (!full) {
            e->stat_loaded = true;
            e->stat_ok = false;
            return -1;
        }
        rc = lstat(full, &st);
        free(full);
    }
    if (rc != 0) {
        e->stat_loaded = true;
        e->stat_ok = false;
        return -1;
    }
    apply_stat(e, &st);
    return 0;
}

int atx_entry_ensure_stat(const AtxDirListing *listing, AtxEntry *entry) {
    if (!listing || !entry) return -1;
    if (entry->stat_loaded) return entry->stat_ok ? 0 : -1;
    int dfd = open_dir_fd(listing->path);
    int rc = stat_at(entry, dfd, listing->path);
    if (dfd >= 0) close(dfd);
    return rc;
}

int atx_entry_ensure_kind(const AtxDirListing *listing, AtxEntry *entry) {
    if (!listing || !entry) return ATX_KIND_UNKNOWN;
    if (entry->kind_known) return entry->kind;
    (void)atx_entry_ensure_stat(listing, entry);
    return entry->kind;
}

/* Parallel metadata loading for big directories. Each worker touches only its
 * own slice of the entry array; the shared directory fd is read-only. This is
 * a short-lived, in-process helper: threads exist only during this call and
 * any creation failure transparently falls back to doing the slice inline. */
#define STAT_THREADS_MAX 4
#define STAT_THREAD_MIN_ENTRIES 256

typedef struct {
    AtxDirListing *listing;
    int dfd;
    size_t start;
    size_t end;
    size_t failures;
} StatJob;

static void stat_slice(StatJob *job) {
    job->failures = 0;
    for (size_t i = job->start; i < job->end; i++) {
        AtxEntry *e = &job->listing->entries[i];
        if (e->stat_loaded) {
            if (!e->stat_ok) job->failures++;
            continue;
        }
        if (stat_at(e, job->dfd, job->listing->path) != 0) job->failures++;
    }
}

static void *stat_worker(void *arg) {
    stat_slice((StatJob *)arg);
    return NULL;
}

int atx_dir_listing_load_stats(AtxDirListing *listing) {
    if (!listing) return -1;
    listing->stat_failures = 0;
    int dfd = open_dir_fd(listing->path);
    size_t nthreads = 1;
    long online = sysconf(_SC_NPROCESSORS_ONLN);
    if (dfd >= 0 && listing->count >= STAT_THREAD_MIN_ENTRIES && online > 1) {
        nthreads = (size_t)(online > STAT_THREADS_MAX ? STAT_THREADS_MAX
                                                       : online);
    }
    if (nthreads == 1) {
        for (size_t i = 0; i < listing->count; i++) {
            AtxEntry *e = &listing->entries[i];
            if (e->stat_loaded) {
                if (!e->stat_ok) listing->stat_failures++;
                continue;
            }
            if (stat_at(e, dfd, listing->path) != 0) listing->stat_failures++;
        }
        if (dfd >= 0) close(dfd);
        return 0;
    }
    StatJob jobs[STAT_THREADS_MAX];
    pthread_t threads[STAT_THREADS_MAX];
    bool started[STAT_THREADS_MAX];
    for (size_t i = 0; i < nthreads; i++) {
        jobs[i].listing = listing;
        jobs[i].dfd = dfd;
        jobs[i].start = listing->count * i / nthreads;
        jobs[i].end = listing->count * (i + 1) / nthreads;
        jobs[i].failures = 0;
        started[i] = false;
    }
    for (size_t i = 1; i < nthreads; i++) {
        if (pthread_create(&threads[i], NULL, stat_worker, &jobs[i]) == 0)
            started[i] = true;
    }
    stat_slice(&jobs[0]);
    for (size_t i = 1; i < nthreads; i++) {
        if (started[i]) {
            pthread_join(threads[i], NULL);
        } else {
            stat_slice(&jobs[i]);
        }
    }
    for (size_t i = 0; i < nthreads; i++)
        listing->stat_failures += jobs[i].failures;
    if (dfd >= 0) close(dfd);
    return 0;
}

static void ensure_all_kinds(AtxDirListing *listing) {
    int dfd = open_dir_fd(listing->path);
    for (size_t i = 0; i < listing->count; i++) {
        AtxEntry *e = &listing->entries[i];
        if (e->kind_known) continue;
        (void)stat_at(e, dfd, listing->path);
    }
    if (dfd >= 0) close(dfd);
}

char *atx_entry_readlink(const AtxDirListing *listing, const AtxEntry *entry,
                         AtxError *err) {
    if (!listing || !entry) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return NULL;
    }
    char *full = atx_path_join(listing->path, entry->name, err);
    if (!full) return NULL;
    size_t cap = 256;
    for (;;) {
        char *buf = malloc(cap);
        if (!buf) {
            atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
            free(full);
            return NULL;
        }
        ssize_t n = readlink(full, buf, cap);
        if (n < 0) {
            int e = errno;
            atx_error_set_errno(err, (e == EACCES || e == EPERM) ? ATX_ERR_PERM
                                       : (e == EINVAL ? ATX_ERR_INVALID : ATX_ERR_IO),
                                e, full);
            free(buf);
            free(full);
            return NULL;
        }
        if ((size_t)n < cap) {
            buf[n] = '\0';
            free(full);
            return buf;
        }
        free(buf);
        if (cap > (size_t)1 << 20) {
            atx_error_set(err, ATX_ERR_TOO_LARGE, "symlink target too long");
            free(full);
            return NULL;
        }
        cap *= 2;
    }
}

static int ascii_lower(int c) {
    return (c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c;
}

/* Case-insensitive natural compare ("file2" before "file10"). Returns 0 when
 * numerically/case-insensitively equal; raw byte order breaks ties later. */
static int natural_cmp(const char *a, const char *b) {
    const unsigned char *p = (const unsigned char *)a;
    const unsigned char *q = (const unsigned char *)b;
    while (*p && *q) {
        if (*p >= '0' && *p <= '9' && *q >= '0' && *q <= '9') {
            while (*p == '0') p++;
            while (*q == '0') q++;
            const unsigned char *p0 = p, *q0 = q;
            while (*p >= '0' && *p <= '9') p++;
            while (*q >= '0' && *q <= '9') q++;
            size_t lp = (size_t)(p - p0), lq = (size_t)(q - q0);
            if (lp != lq) return lp < lq ? -1 : 1;
            int r = memcmp(p0, q0, lp);
            if (r != 0) return r < 0 ? -1 : 1;
            continue;
        }
        int ca = ascii_lower(*p), cb = ascii_lower(*q);
        if (ca != cb) return ca < cb ? -1 : 1;
        p++;
        q++;
    }
    if (*p) return 1;
    if (*q) return -1;
    return 0;
}

static const char *extension_of(const char *name) {
    const char *dot = strrchr(name, '.');
    if (!dot || dot == name || dot[1] == '\0') return "";
    return dot + 1;
}

static int extension_cmp(const char *a, const char *b) {
    return natural_cmp(extension_of(a), extension_of(b));
}

typedef struct {
    const AtxListOptions *opts;
} SortCtx;

static int entry_cmp(const SortCtx *ctx, const AtxEntry *a, const AtxEntry *b) {
    const AtxListOptions *o = ctx->opts;
    if (o->dirs_first) {
        int ad = a->kind == ATX_KIND_DIR;
        int bd = b->kind == ATX_KIND_DIR;
        if (ad != bd) return ad ? -1 : 1;
    }
    int r = 0;
    switch (o->sort_key) {
        case ATX_SORT_SIZE:
            if (a->size != b->size) r = a->size < b->size ? -1 : 1;
            break;
        case ATX_SORT_MODIFIED:
            if (a->mtime_sec != b->mtime_sec)
                r = a->mtime_sec < b->mtime_sec ? -1 : 1;
            else if (a->mtime_nsec != b->mtime_nsec)
                r = a->mtime_nsec < b->mtime_nsec ? -1 : 1;
            break;
        case ATX_SORT_TYPE: {
            int k = strcmp(atx_entry_kind_name(a->kind),
                           atx_entry_kind_name(b->kind));
            if (k != 0) r = k < 0 ? -1 : 1;
            else r = extension_cmp(a->name, b->name);
            break;
        }
        case ATX_SORT_NAME:
        default:
            r = natural_cmp(a->name, b->name);
            break;
    }
    if (r == 0 && o->sort_key != ATX_SORT_NAME)
        r = natural_cmp(a->name, b->name);
    if (o->sort_descending) r = -r;
    if (r == 0) {
        int raw = strcmp(a->name, b->name);
        if (raw != 0) r = raw < 0 ? -1 : 1;
    }
    return r;
}

static void merge_sort(AtxEntry *arr, AtxEntry *tmp, size_t n,
                       const SortCtx *ctx) {
    if (n < 2) return;
    size_t mid = n / 2;
    merge_sort(arr, tmp, mid, ctx);
    merge_sort(arr + mid, tmp, n - mid, ctx);
    size_t i = 0, j = mid, k = 0;
    while (i < mid && j < n) {
        if (entry_cmp(ctx, &arr[i], &arr[j]) <= 0)
            tmp[k++] = arr[i++];
        else
            tmp[k++] = arr[j++];
    }
    while (i < mid) tmp[k++] = arr[i++];
    while (j < n) tmp[k++] = arr[j++];
    memcpy(arr, tmp, n * sizeof *arr);
}

int atx_dir_listing_sort(AtxDirListing *listing, const AtxListOptions *opts,
                         AtxError *err) {
    if (!listing || !opts) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    if (listing->count < 2) {
        /* Still ensure kind is available when dirs_first is requested. */
        ensure_all_kinds(listing);
        return 0;
    }
    if (opts->sort_key == ATX_SORT_SIZE ||
        opts->sort_key == ATX_SORT_MODIFIED) {
        atx_dir_listing_load_stats(listing);
    } else {
        ensure_all_kinds(listing);
    }
    AtxEntry *tmp = malloc(listing->count * sizeof *tmp);
    if (!tmp) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return -1;
    }
    SortCtx ctx = { opts };
    merge_sort(listing->entries, tmp, listing->count, &ctx);
    free(tmp);
    return 0;
}

static int append_entry(AtxDirListing *listing, size_t *cap, AtxEntry *e,
                        AtxError *err) {
    if (listing->count == *cap) {
        size_t ncap = *cap ? *cap * 2 : 64;
        if (ncap < *cap || ncap > ((size_t)-1) / sizeof *listing->entries) {
            atx_error_set(err, ATX_ERR_TOO_LARGE, "too many entries");
            return -1;
        }
        AtxEntry *n = realloc(listing->entries, ncap * sizeof *n);
        if (!n) {
            atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
            return -1;
        }
        listing->entries = n;
        *cap = ncap;
    }
    listing->entries[listing->count++] = *e;
    return 0;
}

int atx_dir_scan(const char *path, const AtxListOptions *opts,
                 AtxDirListing *out, AtxError *err) {
    if (!path || !path[0] || !out) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    memset(out, 0, sizeof *out);
    if (err) atx_error_clear(err);
    AtxListOptions defaults;
    if (!opts) {
        atx_list_options_init(&defaults);
        opts = &defaults;
    }

    DIR *dir = opendir(path);
    if (!dir) {
        int e = errno;
        AtxErrorCode code = ATX_ERR_IO;
        if (e == ENOENT) code = ATX_ERR_NOT_FOUND;
        else if (e == EACCES || e == EPERM) code = ATX_ERR_PERM;
        else if (e == ENOTDIR) code = ATX_ERR_NOT_DIR;
        atx_error_set_errno(err, code, e, path);
        return -1;
    }
    out->path = dup_bytes(path, err);
    if (!out->path) {
        closedir(dir);
        return -1;
    }

    size_t cap = 0;
    errno = 0;
    for (;;) {
        struct dirent *de;
        do {
            errno = 0;
            de = readdir(dir);
        } while (!de && errno == EINTR);
        if (!de) break;
        const char *name = de->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
        if (!opts->show_hidden && name[0] == '.') continue;

        AtxEntry e;
        memset(&e, 0, sizeof e);
        e.name = dup_bytes(name, err);
        if (!e.name) {
            closedir(dir);
            atx_dir_listing_free(out);
            return -1;
        }
        e.hidden = name[0] == '.';
#ifdef _DIRENT_HAVE_D_TYPE
        AtxEntryKind k = kind_from_dtype(de->d_type);
        e.kind = k;
        e.kind_known = k != ATX_KIND_UNKNOWN;
#else
        (void)kind_from_dtype;
        e.kind = ATX_KIND_UNKNOWN;
        e.kind_known = false;
#endif
        if (append_entry(out, &cap, &e, err) != 0) {
            free(e.name);
            closedir(dir);
            atx_dir_listing_free(out);
            return -1;
        }
    }
    if (errno != 0) {
        int e = errno;
        closedir(dir);
        atx_dir_listing_free(out);
        atx_error_set_errno(err, ATX_ERR_IO, e, path);
        return -1;
    }
    closedir(dir);

    if (atx_dir_listing_sort(out, opts, err) != 0) {
        atx_dir_listing_free(out);
        return -1;
    }
    out->complete = true;
    return 0;
}

void atx_dir_listing_free(AtxDirListing *listing) {
    if (!listing) return;
    if (listing->entries) {
        for (size_t i = 0; i < listing->count; i++)
            free(listing->entries[i].name);
        free(listing->entries);
    }
    free(listing->path);
    memset(listing, 0, sizeof *listing);
}

void atx_entry_clear(AtxEntry *entry) {
    if (!entry) return;
    free(entry->name);
    memset(entry, 0, sizeof *entry);
}

int atx_stat_path(const char *path, AtxEntry *out, AtxError *err) {
    if (!path || !path[0] || !out) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    memset(out, 0, sizeof *out);
    struct stat st;
    if (lstat(path, &st) != 0) {
        int e = errno;
        AtxErrorCode code = ATX_ERR_IO;
        if (e == ENOENT) code = ATX_ERR_NOT_FOUND;
        else if (e == EACCES || e == EPERM) code = ATX_ERR_PERM;
        else if (e == ENOTDIR) code = ATX_ERR_NOT_DIR;
        atx_error_set_errno(err, code, e, path);
        return -1;
    }
    out->name = atx_path_basename_dup(path, err);
    if (!out->name) return -1;
    out->hidden = out->name[0] == '.';
    apply_stat(out, &st);
    out->kind = atx_entry_kind_from_mode(st.st_mode);
    out->kind_known = true;
    return 0;
}
