#ifndef ATX_OPS_ARCHIVE_H
#define ATX_OPS_ARCHIVE_H

#include <stdbool.h>

#include "core/error.h"

/* True when the file looks like a ZIP, tar or gzip-compressed tar archive.
 * Detection is by content (magic/header checksum), not by file extension. */
bool atx_archive_is_supported(const char *path);

/* Extract archive into dest. dest is created if missing. ZIP (stored and
 * deflated), plain tar and gzip-compressed tar are handled in-process using
 * zlib only. Entry paths are validated so nothing can escape dest; absolute
 * paths and ".." components are rejected. Symlinks are recreated only when
 * their target stays inside dest.
 *
 * When overwrite is false an existing destination file causes ATX_ERR_EXISTS
 * and extraction stops. With overwrite true files are replaced atomically
 * via a temporary file in the same directory. */
int atx_op_extract(const char *archive, const char *dest, bool overwrite,
                   AtxError *err);

#endif
