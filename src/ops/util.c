#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "ops/util.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "core/paths.h"

#ifndef AT_FDCWD
#define AT_FDCWD -100
#endif
#ifndef RENAME_NOREPLACE
#define RENAME_NOREPLACE 1
#endif

AtxErrorCode atx_map_errno(int e) {
    switch (e) {
        case ENOENT: return ATX_ERR_NOT_FOUND;
        case EACCES:
        case EPERM: return ATX_ERR_PERM;
        case EEXIST: return ATX_ERR_EXISTS;
        case ENOTDIR: return ATX_ERR_NOT_DIR;
        case EISDIR: return ATX_ERR_IS_DIR;
        case ENOTEMPTY: return ATX_ERR_NOT_EMPTY;
        case EXDEV: return ATX_ERR_CROSS_DEVICE;
        case ENOSPC:
#ifdef EDQUOT
        case EDQUOT:
#endif
        case EFBIG:
        case ENAMETOOLONG:
            return ATX_ERR_TOO_LARGE;
#ifdef EOPNOTSUPP
        case EOPNOTSUPP:
#endif
        case ENOSYS: return ATX_ERR_UNSUPPORTED;
        case EINVAL: return ATX_ERR_INVALID;
        case ENOMEM: return ATX_ERR_NOMEM;
        default: return ATX_ERR_IO;
    }
}

int atx_job_canceled(const AtxJob *job, AtxError *err) {
    if (job && job->is_canceled && job->is_canceled(job->userdata)) {
        atx_error_set(err, ATX_ERR_CANCELED, "operation canceled");
        return 1;
    }
    return 0;
}

void atx_job_progress(const AtxJob *job, const char *name, uint64_t done,
                      uint64_t total, bool total_known) {
    if (!job || !job->progress) return;
    AtxProgress p;
    p.name = name;
    p.done = done;
    p.total = total;
    p.total_known = total_known;
    job->progress(job->userdata, &p);
}

int atx_write_all_fd(int fd, const void *data, size_t len) {
    const unsigned char *p = data;
    while (len > 0) {
        ssize_t n = write(fd, p, len);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) {
            errno = EIO;
            return -1;
        }
        p += (size_t)n;
        len -= (size_t)n;
    }
    return 0;
}

bool atx_local_time_r(const time_t *t, struct tm *out) {
    return localtime_r(t, out) != NULL;
}

char *atx_strdup(const char *s, AtxError *err) {
    size_t n = strlen(s) + 1;
    char *out = malloc(n);
    if (!out) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return NULL;
    }
    memcpy(out, s, n);
    return out;
}


int atx_rename_noreplace(const char *from, const char *to) {
#if defined(__linux__) && defined(__NR_renameat2) && \
    !defined(ATX_FORCE_RENAME_FALLBACK)
    if (syscall(__NR_renameat2, AT_FDCWD, from, AT_FDCWD, to,
                RENAME_NOREPLACE) == 0)
        return 0;
    if (errno != ENOSYS && errno != EINVAL && errno != EOPNOTSUPP)
        return -1;
#endif
    struct stat st;
    if (lstat(to, &st) == 0) {
        errno = EEXIST;
        return -1;
    }
    if (errno != ENOENT) return -1;
    return rename(from, to);
}

/* Best-effort directory fsync used for durable mode. Unsupported filesystems
 * (EINVAL/ENOSYS/EOPNOTSUPP/EROFS) are silently skipped; real I/O errors are
 * returned. */
int atx_fsync_parent_dir(const char *path) {
    AtxError ignored;
    atx_error_clear(&ignored);
    char *dir = atx_path_dirname_dup(path, &ignored);
    if (!dir) return 0;
    int fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    free(dir);
    if (fd < 0) return 0;
    int rc = 0;
    if (fsync(fd) != 0) {
        int e = errno;
        if (e != EINVAL && e != ENOSYS && e != EOPNOTSUPP && e != EROFS &&
            e != EBADF)
            rc = -1;
    }
    if (close(fd) != 0 && rc == 0) rc = -1;
    return rc;
}
