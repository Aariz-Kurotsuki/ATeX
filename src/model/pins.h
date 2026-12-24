#ifndef ATX_MODEL_PINS_H
#define ATX_MODEL_PINS_H

#include <stdbool.h>
#include <stddef.h>

#include "core/error.h"
#include "core/paths.h"

/* Pinned folders shown in Home Quick access, in display order. */
typedef struct {
    char **paths;
    size_t count;
    size_t cap;
} AtxPinStore;

void atx_pin_init(AtxPinStore *store);
void atx_pin_free(AtxPinStore *store);

/* <data_home>/atex/pins.tsv (allocated; free with free()). */
char *atx_pin_store_path(const AtxDirs *dirs, AtxError *err);

/* Missing store file loads the default pins (the main home folders). An
 * existing empty file means the user unpinned everything. Malformed lines
 * and non-absolute paths are skipped. */
int atx_pin_load(AtxPinStore *store, const AtxDirs *dirs, AtxError *err);
int atx_pin_save(const AtxPinStore *store, const AtxDirs *dirs,
                 AtxError *err);

bool atx_pin_contains(const AtxPinStore *store, const char *path);
/* Add/remove and persist atomically; in-memory state is rolled back when the
 * save fails. Paths are normalized before storing. */
int atx_pin_add(AtxPinStore *store, const AtxDirs *dirs, const char *path,
                AtxError *err);
int atx_pin_remove(AtxPinStore *store, const AtxDirs *dirs, const char *path,
                   AtxError *err);

#endif
