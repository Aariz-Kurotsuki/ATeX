#ifndef ATX_MODEL_SIDEBAR_H
#define ATX_MODEL_SIDEBAR_H

#include <stdbool.h>
#include <stddef.h>

#include "core/error.h"
#include "core/paths.h"

/* Sidebar categories in display order. */
typedef enum {
    ATX_SB_CAT_MAIN = 0,
    ATX_SB_CAT_THISPC,
    ATX_SB_CAT_EXTERNAL,
    ATX_SB_CAT_DEVICES,
    ATX_SB_CAT_NETWORK,
    ATX_SB_CAT_COUNT
} AtxSidebarCat;

typedef struct {
    char *path;
    int cat; /* AtxSidebarCat */
} AtxSidebarItem;

/* Saved sidebar order: each path appears once, grouped by category in the
 * order the user arranged by drag and drop. Paths missing from the store use
 * their default category. */
typedef struct {
    AtxSidebarItem *items;
    size_t count;
    size_t cap;
    char **hidden;
    size_t hidden_count;
    size_t hidden_cap;
} AtxSidebarLayout;

void atx_sidebar_init(AtxSidebarLayout *layout);
void atx_sidebar_free(AtxSidebarLayout *layout);
void atx_sidebar_clear(AtxSidebarLayout *layout);

/* <data_home>/atex/sidebar.tsv (allocated; free with free()). */
char *atx_sidebar_store_path(const AtxDirs *dirs, AtxError *err);

/* Missing store file is not an error (empty layout = defaults). Malformed
 * lines, invalid categories, relative paths and duplicates are skipped. */
int atx_sidebar_load(AtxSidebarLayout *layout, const AtxDirs *dirs,
                     AtxError *err);
int atx_sidebar_save(const AtxSidebarLayout *layout, const AtxDirs *dirs,
                     AtxError *err);

/* Move/add path at the end of a category. Removes any previous entry for the
 * same path so each path has one category. Returns 1 when the layout changed,
 * 0 when it was already at the end of that category, -1 on error. */
int atx_sidebar_place(AtxSidebarLayout *layout, int cat, const char *path,
                      AtxError *err);

/* Remove path from the layout. Returns 1 when removed, 0 when absent. */
int atx_sidebar_remove(AtxSidebarLayout *layout, const char *path);

/* Remove any existing entry for path, then insert it at index within the
 * target category (0 = first, clamped to the end of that category). */
int atx_sidebar_insert(AtxSidebarLayout *layout, int cat, size_t index,
                       const char *path, AtxError *err);

/* Hide a path from the sidebar (both saved placements and default catalog
 * entries). Returns 1 when newly hidden, 0 when already hidden, -1 on error.
 * Inserting a path again un-hides it. */
int atx_sidebar_hide(AtxSidebarLayout *layout, const char *path,
                     AtxError *err);
bool atx_sidebar_is_hidden(const AtxSidebarLayout *layout, const char *path);

#endif
