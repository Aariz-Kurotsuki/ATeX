#ifndef ATX_FS_ENTRY_H
#define ATX_FS_ENTRY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

typedef enum {
    ATX_KIND_UNKNOWN = 0,
    ATX_KIND_FILE,
    ATX_KIND_DIR,
    ATX_KIND_SYMLINK,
    ATX_KIND_FIFO,
    ATX_KIND_SOCKET,
    ATX_KIND_CHARDEV,
    ATX_KIND_BLOCKDEV,
    ATX_KIND_OTHER
} AtxEntryKind;

/* One directory entry. name is the raw on-disk byte string (never NUL
 * terminated differently; it is a usual C string with no embedded NUL).
 * Metadata is loaded lazily; only kind from d_type is known after scan. */
typedef struct {
    char *name;
    AtxEntryKind kind;
    bool kind_known;
    bool hidden;

    bool stat_loaded;
    bool stat_ok;
    uint64_t size;
    int64_t mtime_sec;
    long mtime_nsec;
    mode_t mode;
    uint64_t ino;
    uint64_t dev;
    uint32_t nlink;
    uint32_t uid;
    uint32_t gid;
} AtxEntry;

const char *atx_entry_kind_name(AtxEntryKind kind);
AtxEntryKind atx_entry_kind_from_mode(mode_t mode);

/* Human-readable file type label for the Type column and Properties
 * (for example "File folder", "PNG image", "ZIP archive", "C source"). */
void atx_entry_type_label(const char *name, AtxEntryKind kind, bool known,
                          char *buf, size_t n);

/* Icon theme name for an entry; regular files get a type-specific icon. */
const char *atx_entry_icon_name(const char *name, AtxEntryKind kind,
                                bool known);

/* Adaptive size string: B below 1 KiB, then KB/MB/GB/TB/PB in 1024 steps. */
void atx_format_size(uint64_t bytes, char *buf, size_t n);

/* True when the file name has a common image extension (case-insensitive). */
bool atx_entry_is_image_name(const char *name);

#endif
