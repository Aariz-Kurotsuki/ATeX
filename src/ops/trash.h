#ifndef ATX_OPS_TRASH_H
#define ATX_OPS_TRASH_H

#include <stdbool.h>

#include "core/error.h"
#include "core/paths.h"
#include "ops/ops.h"

typedef int (*AtxTrashFallbackMove)(const char *src, const char *dst,
                                    const AtxJob *job, AtxError *err);

/* Move src into the freedesktop trash. fallback_move is used only when the
 * chosen trash is on another filesystem (should be rare). */
int atx_trash_move(const char *src, const AtxJob *job, const AtxDirs *dirs,
                   AtxTrashFallbackMove fallback_move, AtxError *err);

#endif
