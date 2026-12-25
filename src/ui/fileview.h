#ifndef ATX_UI_FILEVIEW_H
#define ATX_UI_FILEVIEW_H

#include <gtk/gtk.h>

#include "core/config.h"
#include "fs/scan.h"
#include "model/desc.h"
#include "model/favrecent.h"
#include "model/pins.h"

#define ATX_TYPE_FILE_VIEW (atx_file_view_get_type())
G_DECLARE_FINAL_TYPE(AtxFileView, atx_file_view, ATX, FILE_VIEW, GtkBox)

GtkWidget *atx_file_view_new(void);

/* Takes ownership of listing on success; clears any previous listing. */
void atx_file_view_set_listing(AtxFileView *view, AtxDirListing *listing);
const AtxDirListing *atx_file_view_get_listing(AtxFileView *view);
const char *atx_file_view_get_path(AtxFileView *view);

void atx_file_view_set_view_mode(AtxFileView *view, AtxViewMode mode);
AtxViewMode atx_file_view_get_view_mode(AtxFileView *view);
/* Grid icon size in pixels (48..128, default 88). Ignored by the forced
 * Home/Main Menu tile layout. */
void atx_file_view_set_icon_size(AtxFileView *view, int px);
/* Row/cell spacing and toolbar density. */
void atx_file_view_set_density(AtxFileView *view, AtxDensity density);
void atx_file_view_set_sort(AtxFileView *view, AtxSortKey key, bool desc);
void atx_file_view_set_filter(AtxFileView *view, const char *pattern);

/* Home Quick access: only the main folders (Desktop, Downloads, Documents,
 * Pictures, Music, Videos) in reference-style tiles. Typing a search filter
 * temporarily searches the whole folder. */
void atx_file_view_set_quick_access(AtxFileView *view, bool quick);

/* Short descriptions shown under grid icons and in the Details column. The
 * store is borrowed and must outlive the view. */
void atx_file_view_set_descriptions(AtxFileView *view,
                                    AtxDescriptionStore *store);
void atx_file_view_refresh(AtxFileView *view);
/* Borrowed pin store for Quick access; pinned tiles show a working pin
 * button that emits "pin-clicked" so the owner can unpin. */
void atx_file_view_set_pins(AtxFileView *view, AtxPinStore *store);
void atx_file_view_refresh_pins(AtxFileView *view);
/* Favorites and Recent lists shown under Quick access on the Home page.
 * Stores are borrowed and must outlive the view. */
void atx_file_view_set_favorites(AtxFileView *view, AtxFavoriteStore *store);
void atx_file_view_set_recent(AtxFileView *view, AtxRecentStore *store);
void atx_file_view_set_home_dir(AtxFileView *view, const char *home);
void atx_file_view_refresh_quick_lists(AtxFileView *view);
size_t atx_file_view_visible_count(AtxFileView *view);

/* Selected paths are newly allocated; free with g_strfreev()/gp_ptr array
 * free helper. Returns a NULL-terminated array (never NULL). */
char **atx_file_view_get_selected_paths(AtxFileView *view, size_t *count_out);
void atx_file_view_select_path(AtxFileView *view, const char *path);
void atx_file_view_clear_selection(AtxFileView *view);
void atx_file_view_select_all(AtxFileView *view);
void atx_file_view_focus_first(AtxFileView *view);

/* Cached selection totals (no filesystem I/O). *complete_out is false while
 * some selected entries still lack metadata. */
void atx_file_view_selection_summary(AtxFileView *view, size_t *count_out,
                                     uint64_t *bytes_out,
                                     bool *complete_out);
/* Show an animated loading state (with an empty listing). */
void atx_file_view_set_loading(AtxFileView *view, bool loading);
bool atx_file_view_is_loading(AtxFileView *view);
/* Empty-state message shown instead of the default when no items are visible. */
void atx_file_view_set_empty_message(AtxFileView *view, const char *message);
/* Apply background-loaded metadata to the current listing if path/count
 * still match; redraws and emits selection-changed when anything changed. */
bool atx_file_view_apply_stats(AtxFileView *view, const AtxDirListing *stats);
/* Call after metadata (stats) was filled in on an existing listing. */
void atx_file_view_listing_updated(AtxFileView *view);

/* Inline rename: shows an entry over the selected entry. Emits
 * "rename-committed" (const char *old_path, const char *new_name). */
void atx_file_view_begin_rename(AtxFileView *view, const char *path);
bool atx_file_view_is_renaming(AtxFileView *view);

/* Emitted when an item is activated (double click / Enter). */
/* "activate" (const char *path) */
/* "selection-changed" () */
/* "sort-changed" (int sort_key) */
/* "context-menu" (const char *path, double x, double y) */
/* "rename-committed" (const char *old_path, const char *new_name) */
/* "pin-clicked" (const char *path) */
/* "extra-context-menu" (const char *path, int section, double x, double y)
 * section: 0 = Favorites, 1 = Recent */
/* "paths-dropped" (char **srcs, const char *dest, gboolean copy)
 * Local paths dropped from inside or outside ATEX; dest is the folder the
 * user dropped on (a folder tile/row or the current folder). */

#endif
