#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "core/caps.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#if defined(__linux__)
#include <fcntl.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <sys/inotify.h>
#ifdef FICLONE
/* already defined by linux/fs.h if included below */
#endif
#include <linux/fs.h>
#endif

int atx_caps_probe(AtxCaps *caps, AtxError *err) {
    if (!caps) {
        atx_error_set(err, ATX_ERR_INVALID, "null caps");
        return -1;
    }
    memset(caps, 0, sizeof *caps);
    if (err) atx_error_clear(err);
    snprintf(caps->sysname, sizeof caps->sysname, "unknown");
    snprintf(caps->release, sizeof caps->release, "unknown");
    snprintf(caps->machine, sizeof caps->machine, "unknown");

#if defined(__linux__)
    caps->linux = 1;
    struct utsname uts;
    if (uname(&uts) == 0) {
        snprintf(caps->sysname, sizeof caps->sysname, "%s", uts.sysname);
        snprintf(caps->release, sizeof caps->release, "%s", uts.release);
        snprintf(caps->machine, sizeof caps->machine, "%s", uts.machine);
    }

#if defined(__NR_inotify_init1)
    {
        int fd = (int)syscall(__NR_inotify_init1, 0);
        if (fd >= 0) {
            caps->have_inotify = 1;
            close(fd);
        }
    }
#elif defined(__NR_inotify_init)
    {
        int fd = (int)syscall(__NR_inotify_init);
        if (fd >= 0) {
            caps->have_inotify = 1;
            close(fd);
        }
    }
#endif

#if defined(__NR_statx)
    {
        errno = 0;
        long r = syscall(__NR_statx, AT_FDCWD, "/", 0, 0, NULL);
        if (r == 0 || errno != ENOSYS) caps->have_statx = 1;
    }
#endif

#if defined(__NR_copy_file_range)
    {
        errno = 0;
        long r = syscall(__NR_copy_file_range, -1, NULL, -1, NULL, 0, 0);
        if (r == 0 || errno != ENOSYS) caps->have_copy_file_range = 1;
    }
#endif

#if defined(__NR_openat2)
    {
        errno = 0;
        long r = syscall(__NR_openat2, AT_FDCWD, "", NULL, 0);
        if (r == 0 || errno != ENOSYS) caps->have_openat2 = 1;
    }
#endif

#if defined(__NR_renameat2)
    {
        errno = 0;
        long r = syscall(__NR_renameat2, AT_FDCWD, "", AT_FDCWD, "", 0);
        if (r == 0 || errno != ENOSYS) caps->have_renameat2 = 1;
    }
#endif

#if defined(__NR_syncfs)
    {
        errno = 0;
        long r = syscall(__NR_syncfs, -1);
        if (r == 0 || errno != ENOSYS) caps->have_syncfs = 1;
    }
#endif

#ifdef FICLONE
    caps->have_ficlone = 1;
#endif
#ifdef SEEK_HOLE
    caps->have_seek_hole = 1;
#endif
#endif
    return 0;
}
