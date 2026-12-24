#include "fs/entry.h"

#include <sys/stat.h>

const char *atx_entry_kind_name(AtxEntryKind kind) {
    switch (kind) {
        case ATX_KIND_FILE: return "file";
        case ATX_KIND_DIR: return "directory";
        case ATX_KIND_SYMLINK: return "symlink";
        case ATX_KIND_FIFO: return "fifo";
        case ATX_KIND_SOCKET: return "socket";
        case ATX_KIND_CHARDEV: return "char-device";
        case ATX_KIND_BLOCKDEV: return "block-device";
        case ATX_KIND_OTHER: return "other";
        case ATX_KIND_UNKNOWN: break;
    }
    return "unknown";
}

AtxEntryKind atx_entry_kind_from_mode(mode_t mode) {
    if (S_ISREG(mode)) return ATX_KIND_FILE;
    if (S_ISDIR(mode)) return ATX_KIND_DIR;
    if (S_ISLNK(mode)) return ATX_KIND_SYMLINK;
    if (S_ISFIFO(mode)) return ATX_KIND_FIFO;
    if (S_ISSOCK(mode)) return ATX_KIND_SOCKET;
    if (S_ISCHR(mode)) return ATX_KIND_CHARDEV;
    if (S_ISBLK(mode)) return ATX_KIND_BLOCKDEV;
    return ATX_KIND_OTHER;
}
