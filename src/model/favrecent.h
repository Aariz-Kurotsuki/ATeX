#ifndef ATX_MODEL_FAVRECENT_H
#define ATX_MODEL_FAVRECENT_H

#include <stdbool.h>
#include <stddef.h>

#include "core/error.h"
#include "core/paths.h"

/* Favorites (explicitly marked files/folders) and Recent (files opened in
 * ATEX, newest first) shown under Quick access on the Home page. Both are
 * small bounded lists persisted as plain path-per-line TSV files. */

#define ATX_FAV_MAX 64
#define ATX_RECENT_MAX 16

typedef struct {
    char **paths;
    size_t count;
    size_t cap;
} AtxFavoriteStore;

typedef struct {
    char **paths;
    size_t count;
    size_t cap;
} AtxRecentStore;

void atx_fav_init(AtxFavoriteStore *store);
void atx_fav_free(AtxFavoriteStore *store);
int atx_fav_load(AtxFavoriteStore *store, const AtxDirs *dirs, AtxError *err);
int atx_fav_save(const AtxFavoriteStore *store, const AtxDirs *dirs,
                 AtxError *err);
bool atx_fav_contains(const AtxFavoriteStore *store, const char *path);
/* Add/remove and persist atomically; in-memory state rolls back on failure. */
int atx_fav_add(AtxFavoriteStore *store, const AtxDirs *dirs,
                const char *path, AtxError *err);
int atx_fav_remove(AtxFavoriteStore *store, const AtxDirs *dirs,
                   const char *path, AtxError *err);

void atx_recent_init(AtxRecentStore *store);
void atx_recent_free(AtxRecentStore *store);
int atx_recent_load(AtxRecentStore *store, const AtxDirs *dirs,
                    AtxError *err);
int atx_recent_save(const AtxRecentStore *store, const AtxDirs *dirs,
                    AtxError *err);
bool atx_recent_contains(const AtxRecentStore *store, const char *path);
/* Records an opened file: moves an existing entry to the front, drops the
 * oldest beyond ATX_RECENT_MAX, and persists atomically (rollback on fail). */
int atx_recent_add(AtxRecentStore *store, const AtxDirs *dirs,
                   const char *path, AtxError *err);
int atx_recent_remove(AtxRecentStore *store, const AtxDirs *dirs,
                      const char *path, AtxError *err);
void atx_recent_clear(AtxRecentStore *store);

#endif
