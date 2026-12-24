#ifndef ATX_CORE_CAPS_H
#define ATX_CORE_CAPS_H

#include <stddef.h>

#include "core/error.h"

/* Runtime capability snapshot. Accelerated paths must always have a fallback. */
typedef struct {
    int linux;
    int have_inotify;
    int have_statx;
    int have_copy_file_range;
    int have_ficlone;
    int have_openat2;
    int have_renameat2;
    int have_syncfs;
    int have_seek_hole;
    char sysname[65];
    char release[128];
    char machine[65];
} AtxCaps;

int atx_caps_probe(AtxCaps *caps, AtxError *err);

#endif
