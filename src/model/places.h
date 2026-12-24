#ifndef ATX_MODEL_PLACES_H
#define ATX_MODEL_PLACES_H

#include <stdbool.h>
#include <stddef.h>

#include "core/error.h"
#include "core/paths.h"

typedef enum {
    ATX_PLACE_HOME = 0,
    ATX_PLACE_XDG,
    ATX_PLACE_ROOT,
    ATX_PLACE_TRASH,
    ATX_PLACE_BOOKMARK,
    ATX_PLACE_MOUNT
} AtxPlaceKind;

typedef struct {
    char *label;
    char *path;
    AtxPlaceKind kind;
    bool external; /* removable media / under /media, /run/media or /mnt */
} AtxPlace;

typedef struct {
    AtxPlace *items;
    size_t count;
} AtxPlaces;

/* Build the places list from XDG dirs, user-dirs.dirs, bookmarks, and local
 * mounts. Missing optional files are tolerated; only allocation/invalid-arg
 * failures return -1. */
int atx_places_build(const AtxDirs *dirs, AtxPlaces *out, AtxError *err);
void atx_places_free(AtxPlaces *places);
const char *atx_place_kind_name(AtxPlaceKind kind);

#endif
