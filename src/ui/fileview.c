#define _DEFAULT_SOURCE
#include "ui/fileview.h"

#include <math.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "model/desc.h"
#include "model/favrecent.h"
#include "model/foldericons.h"
#include "model/pins.h"
#include "query/query.h"

typedef struct {
    char *path;
    char *name;
    char *location;
    char *date;
    bool is_dir;
} ViewExtraItem;

typedef struct {
    ViewExtraItem *items;
    size_t count;
} ViewExtraList;

struct _AtxFileView {
    GtkBox parent_instance;

    GtkWidget *header;
    GtkWidget *scrolled;
    GtkWidget *overlay;
    GtkWidget *canvas;
    GtkWidget *rename_entry;

    AtxDirListing listing;
    bool has_listing;
    char *listing_path;

    size_t *visible;
    size_t nvis;

    GHashTable *selected; /* basenames */
    char *focus_name;
    long anchor; /* visible index, -1 none */

    AtxViewMode mode;
    int icon_size; /* grid icon size in pixels; 48..128, default 88 */
    AtxDensity density;
    AtxSortKey sort_key;
    bool sort_desc;
    char *filter;

    PangoLayout *layout;
    PangoLayout *layout_small;
    PangoLayout *layout_title;
    bool quick_access;
    AtxDescriptionStore *descs;
    AtxPinStore *pins;
    AtxFavoriteStore *favorites;
    AtxRecentStore *recent;
    char *home_dir;
    ViewExtraList fav_list;
    ViewExtraList rec_list;
    int extra_hover_section; /* -1 none, 0 favorites, 1 recent */
    long extra_hover_idx;
    int extra_sel_section;
    long extra_sel_idx;
    bool fav_collapsed;
    bool recent_collapsed;
    GHashTable *icons;
    GtkIconTheme *icon_theme;

    bool renaming;
    char *rename_old_path;

    char typeahead[64];
    size_t typeahead_len;
    gint64 typeahead_time;

    int last_width;
    int last_height;

    /* Hover highlight animation (timer only runs while fading). */
    long hover_idx; /* visible index under pointer, -1 none */
    double hover_a; /* 0..1 current fade-in amount */
    bool hover_prev_valid;
    double hover_prev_a;
    int hover_prev_x, hover_prev_y, hover_prev_w, hover_prev_h;
    gint64 hover_last; /* monotonic time of last animation step */
    guint hover_timer; /* 0 when idle */

    /* Drag source state: start dragging selected items after a threshold. */
    bool press_valid;
    bool dragging;
    double press_x, press_y;
    char **drag_paths;
    size_t drag_count;

    /* Drop target state while a drag hovers over the view. */
    bool drop_active;
    bool drop_copy;
    char *drop_dest;
    long drop_idx;           /* visible folder index; -1 = current folder */
    int drop_extra_section;  /* -1 none, 0 favorites, 1 recent */
    long drop_extra_idx;
    char *drop_pending_dest; /* destination captured at drag-drop */
    bool drop_pending_copy;

    /* Async loading / empty-state message and short content fade-in. */
    bool loading;
    double loading_phase;
    gint64 loading_last;
    guint load_timer;
    char *empty_message;
    double appear_a;
    gint64 appear_last;
    guint appear_timer;
};

enum {
    SIG_ACTIVATE,
    SIG_SELECTION_CHANGED,
    SIG_SORT_CHANGED,
    SIG_CONTEXT_MENU,
    SIG_RENAME_COMMITTED,
    SIG_PIN_CLICKED,
    SIG_EXTRA_CONTEXT_MENU,
    SIG_PATHS_DROPPED,
    N_SIGNALS
};
static guint signals[N_SIGNALS];

G_DEFINE_TYPE(AtxFileView, atx_file_view, GTK_TYPE_BOX)

#define ROW_H 26
#define LIST_ROW_H 24
#define HEADER_H 28
#define QA_TILE_MIN_W 230
#define HOVER_FADE_IN_S 0.15
#define HOVER_FADE_OUT_S 0.12

#define GRID_ICON_DEFAULT 88
#define GRID_ICON_MIN 48
#define GRID_ICON_MAX 128

static int view_icon_size(const AtxFileView *v) {
    if (!v || v->icon_size < GRID_ICON_MIN || v->icon_size > GRID_ICON_MAX)
        return GRID_ICON_DEFAULT;
    return v->icon_size;
}

static int view_cell_w(const AtxFileView *v) {
    int extra = 96;
    if (v && v->density == ATX_DENSITY_COMPACT) extra = 84;
    else if (v && v->density == ATX_DENSITY_COMFORTABLE) extra = 112;
    return view_icon_size(v) + extra;
}

static int view_cell_h(const AtxFileView *v) {
    int extra = 76;
    if (v && v->density == ATX_DENSITY_COMPACT) extra = 64;
    else if (v && v->density == ATX_DENSITY_COMFORTABLE) extra = 94;
    return view_icon_size(v) + extra;
}

static void view_update_layout(AtxFileView *v, bool redraw);
static void view_update_header(AtxFileView *v);
static void view_sync_loading_timer(AtxFileView *v);

static char view_mime_path[] = "application/x-atex-path";
static char view_mime_uri[] = "text/uri-list";
static char view_mime_text[] = "text/plain;charset=utf-8";
static char view_mime_plain[] = "text/plain";
static GtkTargetEntry view_drag_targets[] = {
    {view_mime_path, 0, 0},
    {view_mime_uri, 0, 1},
    {view_mime_text, 0, 2},
};
static GtkTargetEntry view_drop_targets[] = {
    {view_mime_path, 0, 0},
    {view_mime_uri, 0, 1},
    {view_mime_text, 0, 2},
    {view_mime_plain, 0, 3},
};

static char *safe_utf8(const char *s) {
    if (!s) return g_strdup("");
    if (g_utf8_validate(s, -1, NULL)) return g_strdup(s);
    return g_utf8_make_valid(s, -1);
}

static void rgba_lookup(GtkWidget *w, const char *name, GdkRGBA *fallback,
                        GdkRGBA *out) {
    GtkStyleContext *sc = gtk_widget_get_style_context(w);
    if (!gtk_style_context_lookup_color(sc, name, out)) *out = *fallback;
}

/* Prefer the ATEX palette defined by the UI stylesheet; fall back to the GTK
 * theme color with the supplied hard-coded default. */
static void atex_lookup(GtkWidget *w, const char *atex_name,
                        const char *theme_name, const GdkRGBA *fallback,
                        GdkRGBA *out) {
    GtkStyleContext *sc = gtk_widget_get_style_context(w);
    if (gtk_style_context_lookup_color(sc, atex_name, out)) return;
    GdkRGBA fb = *fallback;
    rgba_lookup(w, theme_name, &fb, out);
}

static void set_source_rgba(cairo_t *cr, const GdkRGBA *c) {
    cairo_set_source_rgba(cr, c->red, c->green, c->blue, c->alpha);
}

static void rounded_rect(cairo_t *cr, double x, double y, double w, double h,
                         double r) {
    if (r > w / 2.0) r = w / 2.0;
    if (r > h / 2.0) r = h / 2.0;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2.0, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2.0);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2.0, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3.0 * M_PI / 2.0);
    cairo_close_path(cr);
}

/* Draw a soft, rounded hover card: translucent accent gradient, thin rim and a
 * faint outer glow. alpha scales the whole card for fade in/out. */
static void draw_hover_card(cairo_t *cr, double x, double y, double w, double h,
                            const GdkRGBA *accent, double alpha) {
    if (alpha <= 0.001 || w <= 1 || h <= 1) return;
    const double r = 10.0;
    /* outer glow */
    rounded_rect(cr, x - 0.5, y - 0.5, w + 1.0, h + 1.0, r + 0.5);
    cairo_set_source_rgba(cr, accent->red, accent->green, accent->blue,
                          0.10 * alpha);
    cairo_set_line_width(cr, 3.0);
    cairo_stroke(cr);
    /* gradient fill */
    cairo_pattern_t *pat = cairo_pattern_create_linear(0, y, 0, y + h);
    cairo_pattern_add_color_stop_rgba(pat, 0.0, accent->red, accent->green,
                                      accent->blue, 0.17 * alpha);
    cairo_pattern_add_color_stop_rgba(pat, 0.55, accent->red, accent->green,
                                      accent->blue, 0.10 * alpha);
    cairo_pattern_add_color_stop_rgba(pat, 1.0, accent->red, accent->green,
                                      accent->blue, 0.06 * alpha);
    rounded_rect(cr, x, y, w, h, r);
    cairo_set_source(cr, pat);
    cairo_fill(cr);
    cairo_pattern_destroy(pat);
    /* rim */
    rounded_rect(cr, x + 0.5, y + 0.5, w - 1.0, h - 1.0, r);
    cairo_set_source_rgba(cr, accent->red, accent->green, accent->blue,
                          0.34 * alpha);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);
}

/* Home quick-access layout: reference-style horizontal tiles under a
 * "Quick access" heading. Only active while no search filter is typed. */
static bool view_is_quick_tiles(const AtxFileView *v) {
    return v && v->quick_access && v->mode == ATX_VIEW_GRID &&
           !(v->filter && v->filter[0]);
}

static int qa_header_h(const AtxFileView *v) {
    if (v && v->density == ATX_DENSITY_COMPACT) return 38;
    if (v && v->density == ATX_DENSITY_COMFORTABLE) return 48;
    return 44;
}

static int qa_icon(const AtxFileView *v) {
    int sz = view_icon_size(v);
    if (sz > 64) sz = 64;
    if (sz < 36) sz = 36;
    return sz;
}

static int qa_tile_h(const AtxFileView *v) {
    int h = qa_icon(v) + 24;
    if (v && v->density == ATX_DENSITY_COMPACT) h = qa_icon(v) + 18;
    else if (v && v->density == ATX_DENSITY_COMFORTABLE) h = qa_icon(v) + 32;
    /* Keep room for the name, optional description and the pin chip. */
    if (h < 62) h = 62;
    return h;
}

static int qa_sect_hdr_h(const AtxFileView *v) {
    if (v && v->density == ATX_DENSITY_COMPACT) return 34;
    if (v && v->density == ATX_DENSITY_COMFORTABLE) return 44;
    return 38;
}

static int qa_extra_row_h(const AtxFileView *v) {
    if (v && v->density == ATX_DENSITY_COMPACT) return 28;
    if (v && v->density == ATX_DENSITY_COMFORTABLE) return 40;
    return 34;
}

static int qa_sect_empty_h(const AtxFileView *v) {
    if (v && v->density == ATX_DENSITY_COMPACT) return 24;
    if (v && v->density == ATX_DENSITY_COMFORTABLE) return 32;
    return 28;
}

static int qa_cols(const AtxFileView *v, int width) {
    (void)v;
    int cols = width / QA_TILE_MIN_W;
    if (cols < 1) cols = 1;
    return cols;
}

static int qa_tile_w(AtxFileView *v, int width) {
    int cols = qa_cols(v, width);
    int tw = width / cols;
    if (tw < 1) tw = QA_TILE_MIN_W;
    return tw;
}

typedef struct {
    int fav_top, fav_body;
    int recent_top, recent_body;
    int total;
} QaGeom;

static int qa_section_height(const AtxFileView *v, size_t count,
                             bool collapsed) {
    if (collapsed) return qa_sect_hdr_h(v);
    if (count == 0) return qa_sect_hdr_h(v) + qa_sect_empty_h(v);
    return qa_sect_hdr_h(v) + (int)count * qa_extra_row_h(v) + 8;
}

static void qa_geometry(const AtxFileView *v, int width, QaGeom *g) {
    int cols = qa_cols(v, width);
    size_t rows = 0;
    if (v->quick_access && v->mode == ATX_VIEW_GRID && v->nvis > 0)
        rows = (v->nvis + (size_t)cols - 1) / (size_t)cols;
    int top = qa_header_h(v) + (int)rows * qa_tile_h(v) + (rows ? 6 : 40);
    g->fav_top = top;
    g->fav_body = top + qa_sect_hdr_h(v);
    g->recent_top = g->fav_top +
                    qa_section_height(v, v->fav_list.count,
                                      v->fav_collapsed);
    g->recent_body = g->recent_top + qa_sect_hdr_h(v);
    g->total = g->recent_top +
               qa_section_height(v, v->rec_list.count,
                                 v->recent_collapsed) +
               12;
}

static void view_extra_list_free(ViewExtraList *l) {
    if (!l) return;
    for (size_t i = 0; i < l->count; i++) {
        g_free(l->items[i].path);
        g_free(l->items[i].name);
        g_free(l->items[i].location);
        g_free(l->items[i].date);
    }
    g_free(l->items);
    l->items = NULL;
    l->count = 0;
}

static void view_extra_add(ViewExtraList *l, const char *path,
                           const char *home) {
    struct stat st;
    if (!path || stat(path, &st) != 0) return;
    ViewExtraItem *ni =
        g_renew(ViewExtraItem, l->items, l->count + 1);
    if (!ni) return;
    l->items = ni;
    ViewExtraItem *it = &l->items[l->count];
    memset(it, 0, sizeof *it);
    it->path = g_strdup(path);
    const char *base = strrchr(path, '/');
    base = (base && base[1]) ? base + 1 : path;
    it->name = g_strdup(base);
    it->is_dir = S_ISDIR(st.st_mode);
    char *dir = g_path_get_dirname(path);
    if (home && home[0] && dir) {
        size_t hl = strlen(home);
        if (strcmp(dir, home) == 0) {
            it->location = g_strdup("Home");
        } else if (strncmp(dir, home, hl) == 0 && dir[hl] == '/') {
            it->location = g_strdup_printf("Home%s", dir + hl);
        } else {
            it->location = g_strdup(dir);
        }
    } else {
        it->location = g_strdup(dir ? dir : "");
    }
    g_free(dir);
    char date[64] = "";
    struct tm tm;
    time_t t = (time_t)st.st_mtime;
    if (localtime_r(&t, &tm))
        strftime(date, sizeof date, "%m/%d/%Y %I:%M %p", &tm);
    it->date = g_strdup(date);
    l->count++;
}

static void view_rebuild_extras(AtxFileView *v) {
    if (!v) return;
    view_extra_list_free(&v->fav_list);
    view_extra_list_free(&v->rec_list);
    if (!v->quick_access) return;
    if (v->favorites) {
        for (size_t i = 0; i < v->favorites->count; i++)
            view_extra_add(&v->fav_list, v->favorites->paths[i], v->home_dir);
    }
    if (v->recent) {
        for (size_t i = 0; i < v->recent->count; i++)
            view_extra_add(&v->rec_list, v->recent->paths[i], v->home_dir);
    }
}

static void view_extras_changed(AtxFileView *v) {
    if (!v) return;
    view_rebuild_extras(v);
    if (v->extra_hover_section > 0 ||
        (v->extra_hover_section == 0 && v->extra_hover_idx >= 0)) {
        v->extra_hover_section = -1;
        v->extra_hover_idx = -1;
    }
    if (v->extra_sel_section >= 0) {
        v->extra_sel_section = -1;
        v->extra_sel_idx = -1;
    }
    if (view_is_quick_tiles(v)) view_update_layout(v, true);
    else if (v->canvas) gtk_widget_queue_draw(v->canvas);
}

static int view_cols(AtxFileView *v, int width) {
    if (view_is_quick_tiles(v)) return qa_cols(v, width);
    if (v->mode != ATX_VIEW_GRID) return 1;
    int cols = width / view_cell_w(v);
    if (cols < 1) cols = 1;
    return cols;
}

static int view_row_height(AtxFileView *v) {
    if (view_is_quick_tiles(v)) return qa_tile_h(v);
    if (v->mode == ATX_VIEW_GRID) return view_cell_h(v);
    int base = v->mode == ATX_VIEW_LIST ? LIST_ROW_H : ROW_H;
    if (v->density == ATX_DENSITY_COMPACT) return base - 3;
    if (v->density == ATX_DENSITY_COMFORTABLE) return base + 7;
    return base;
}

static void view_entry_rect(AtxFileView *v, size_t vis_idx, int width,
                            int *x, int *y, int *w, int *h) {
    if (view_is_quick_tiles(v)) {
        int cols = qa_cols(v, width);
        int tw = qa_tile_w(v, width);
        size_t row = vis_idx / (size_t)cols;
        size_t col = vis_idx % (size_t)cols;
        *x = (int)col * tw;
        *y = qa_header_h(v) + (int)row * qa_tile_h(v);
        *w = tw;
        *h = qa_tile_h(v);
    } else if (v->mode == ATX_VIEW_GRID) {
        int cols = view_cols(v, width);
        size_t row = vis_idx / (size_t)cols;
        size_t col = vis_idx % (size_t)cols;
        *x = (int)col * view_cell_w(v);
        *y = (int)row * view_cell_h(v);
        *w = view_cell_w(v);
        *h = view_cell_h(v);
    } else {
        *x = 0;
        *y = (int)vis_idx * view_row_height(v);
        *w = width;
        *h = view_row_height(v);
    }
}

static void view_columns(AtxFileView *v, int width, int *name_w,
                         int *mod_x, int *type_x, int *size_x) {
    (void)v;
    int mod_w = width >= 680 ? 138 : 120;
    int type_w = width >= 680 ? 124 : 98;
    int size_w = width >= 680 ? 96 : 80;
    int nw = width - mod_w - type_w - size_w - 8;
    if (nw < 110) nw = 110;
    *name_w = nw;
    *mod_x = nw + 8;
    *type_x = *mod_x + mod_w;
    *size_x = *type_x + type_w;
}

static bool name_is_selected(AtxFileView *v, const char *name) {
    return v->selected && g_hash_table_contains(v->selected, name);
}

static void view_set_focus_visible(AtxFileView *v, long vis_idx, bool extend,
                                   bool keep_anchor) {
    if (vis_idx < 0 || (size_t)vis_idx >= v->nvis) return;
    const AtxEntry *e = &v->listing.entries[v->visible[vis_idx]];
    if (!extend) {
        g_hash_table_remove_all(v->selected);
        g_hash_table_add(v->selected, g_strdup(e->name));
        v->anchor = vis_idx;
    } else {
        long a = v->anchor;
        if (a < 0 || (size_t)a >= v->nvis) a = vis_idx;
        if (!keep_anchor) v->anchor = a;
        long lo = a < vis_idx ? a : vis_idx;
        long hi = a > vis_idx ? a : vis_idx;
        g_hash_table_remove_all(v->selected);
        for (long i = lo; i <= hi; i++) {
            const AtxEntry *x = &v->listing.entries[v->visible[i]];
            g_hash_table_add(v->selected, g_strdup(x->name));
        }
    }
    g_free(v->focus_name);
    v->focus_name = g_strdup(e->name);
    g_signal_emit(v, signals[SIG_SELECTION_CHANGED], 0);
    if (v->last_width > 0) {
        int x, y, w, h;
        view_entry_rect(v, (size_t)vis_idx, v->last_width, &x, &y, &w, &h);
        GtkAdjustment *adj =
            gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(v->scrolled));
        if (adj) {
            double val = gtk_adjustment_get_value(adj);
            double page = gtk_adjustment_get_page_size(adj);
            if (y < val) gtk_adjustment_set_value(adj, y);
            else if (y + h > val + page)
                gtk_adjustment_set_value(adj, y + h - page);
        }
    }
    gtk_widget_queue_draw(v->canvas);
}

static void view_scroll_to_index(AtxFileView *v, long vis_idx) {
    if (v->last_width <= 0 || vis_idx < 0) return;
    int x, y, w, h;
    view_entry_rect(v, (size_t)vis_idx, v->last_width, &x, &y, &w, &h);
    GtkAdjustment *adj =
        gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(v->scrolled));
    if (!adj) return;
    double val = gtk_adjustment_get_value(adj);
    double page = gtk_adjustment_get_page_size(adj);
    if (y < val) gtk_adjustment_set_value(adj, y);
    else if (y + h > val + page) gtk_adjustment_set_value(adj, y + h - page);
}

static int main_folder_rank(const char *name) {
    static const char *names[] = {"Desktop", "Downloads", "Documents",
                                  "Pictures", "Music",    "Videos"};
    if (!name) return -1;
    for (int i = 0; i < 6; i++) {
        if (strcmp(name, names[i]) == 0) return i;
    }
    return -1;
}

static void rebuild_visible(AtxFileView *v) {
    free(v->visible);
    v->visible = NULL;
    v->nvis = 0;
    if (!v->has_listing || v->listing.count == 0) return;
    v->visible = malloc(v->listing.count * sizeof *v->visible);
    if (!v->visible) return;
    bool filtering = v->filter && v->filter[0];
    if (v->quick_access && !filtering && v->pins) {
        /* Quick access shows precisely the pinned folders from the store,
         * in store order. Pins outside the current listing are skipped. */
        for (size_t pi = 0; pi < v->pins->count; pi++) {
            const char *pp = v->pins->paths[pi];
            if (!pp || !pp[0]) continue;
            const char *slash = strrchr(pp, '/');
            if (!slash) continue;
            const char *base = slash + 1;
            if (!base[0]) continue;
            /* Parent must match the listing path. */
            size_t plen = (size_t)(slash - pp);
            size_t llen = v->listing_path ? strlen(v->listing_path) : 0;
            bool parent_ok = false;
            if (plen == 0 && llen == 1 && v->listing_path[0] == '/')
                parent_ok = true;
            else if (llen > 0 && plen == llen &&
                     strncmp(pp, v->listing_path, llen) == 0)
                parent_ok = true;
            if (!parent_ok) continue;
            for (size_t i = 0; i < v->listing.count; i++) {
                if (strcmp(v->listing.entries[i].name, base) == 0) {
                    bool dup = false;
                    for (size_t k = 0; k < v->nvis; k++)
                        if (v->visible[k] == i) dup = true;
                    if (!dup) v->visible[v->nvis++] = i;
                    break;
                }
            }
        }
        return;
    }
    if (v->quick_access && !filtering) {
        /* Fallback without a pin store: only the main folders, in the
         * reference Quick access order for the default sort. */
        if (v->sort_key == ATX_SORT_NAME && !v->sort_desc) {
            for (int rank = 0; rank < 6; rank++) {
                for (size_t i = 0; i < v->listing.count; i++) {
                    if (main_folder_rank(v->listing.entries[i].name) == rank) {
                        v->visible[v->nvis++] = i;
                        break;
                    }
                }
            }
        } else {
            for (size_t i = 0; i < v->listing.count; i++) {
                if (main_folder_rank(v->listing.entries[i].name) >= 0)
                    v->visible[v->nvis++] = i;
            }
        }
        return;
    }
    for (size_t i = 0; i < v->listing.count; i++) {
        const AtxEntry *e = &v->listing.entries[i];
        if (!filtering ||
            atx_query_match_name(e->name, v->filter, false)) {
            v->visible[v->nvis++] = i;
        }
    }
}

static void prune_selection(AtxFileView *v) {
    if (!v->selected) return;
    GHashTableIter it;
    gpointer key;
    g_hash_table_iter_init(&it, v->selected);
    while (g_hash_table_iter_next(&it, &key, NULL)) {
        const char *name = key;
        bool found = false;
        for (size_t i = 0; i < v->nvis; i++) {
            if (strcmp(v->listing.entries[v->visible[i]].name, name) == 0) {
                found = true;
                break;
            }
        }
        if (!found) g_hash_table_iter_remove(&it);
    }
    if (v->focus_name) {
        bool found = false;
        for (size_t i = 0; i < v->nvis; i++) {
            if (strcmp(v->listing.entries[v->visible[i]].name,
                       v->focus_name) == 0) {
                found = true;
                break;
            }
        }
        if (!found) {
            g_free(v->focus_name);
            v->focus_name = NULL;
        }
    }
}

static void view_update_layout(AtxFileView *v, bool redraw) {
    if (!v->canvas) return;
    int width = v->last_width > 0 ? v->last_width : view_cell_w(v) * 4;
    int rows_h;
    if (view_is_quick_tiles(v)) {
        QaGeom g;
        qa_geometry(v, width, &g);
        rows_h = g.total;
    } else if (v->mode == ATX_VIEW_GRID) {
        int cols = view_cols(v, width);
        size_t rows = v->nvis == 0 ? 0 : (v->nvis + (size_t)cols - 1) / (size_t)cols;
        rows_h = (int)rows * view_cell_h(v) + 8;
    } else {
        rows_h = (int)v->nvis * view_row_height(v);
    }
    if (rows_h < 1) rows_h = 1;
    if (rows_h != v->last_height) {
        v->last_height = rows_h;
        gtk_widget_set_size_request(v->canvas, -1, rows_h);
    }
    gtk_widget_set_visible(v->header, v->mode == ATX_VIEW_DETAILS ||
                                         v->mode == ATX_VIEW_LIST);
    view_update_header(v);
    if (redraw) gtk_widget_queue_draw(v->canvas);
}

static const char *icon_name_for(AtxEntryKind kind) {
    switch (kind) {
        case ATX_KIND_DIR: return "folder";
        case ATX_KIND_SYMLINK: return "emblem-symbolic-link";
        case ATX_KIND_SOCKET:
        case ATX_KIND_FIFO: return "utilities-terminal";
        case ATX_KIND_CHARDEV:
        case ATX_KIND_BLOCKDEV: return "drive-harddisk";
        default: return "text-x-generic";
    }
}

/* Dedicated Adwaita icon for folders matching well-known names, else the
 * ordinary folder icon. */
static const char *folder_icon_name(const char *name) {
    const char *icon = atx_folder_icon_for_name(name);
    return icon ? icon : "folder";
}

static const char *entry_icon_name(const AtxEntry *e) {
    if (!e) return "folder";
    if (e->kind == ATX_KIND_DIR) return folder_icon_name(e->name);
    return atx_entry_icon_name(e->name, e->kind, e->kind_known);
}

static GdkPixbuf *load_icon(AtxFileView *v, const char *name, int size) {
    if (!v->icon_theme || !name) return NULL;
    GError *err = NULL;
    GdkPixbuf *pb = gtk_icon_theme_load_icon(v->icon_theme, name, size,
                                             GTK_ICON_LOOKUP_FORCE_SIZE, &err);
    if (err) g_error_free(err);
    return pb;
}

static GdkPixbuf *view_icon(AtxFileView *v, AtxEntryKind kind,
                            const char *icon_name, int size) {
    if (!v->icon_theme) {
        /* Prefer the colorful Adwaita set so folder/file icons look the same
         * even when the desktop theme ships monochrome symbolic icons. */
        GtkIconTheme *adw = gtk_icon_theme_new();
        if (adw) {
            gtk_icon_theme_set_custom_theme(adw, "Adwaita");
            if (gtk_icon_theme_has_icon(adw, "folder")) {
                v->icon_theme = adw;
            } else {
                g_object_unref(adw);
            }
        }
        if (!v->icon_theme) {
            v->icon_theme = gtk_icon_theme_get_default();
            if (v->icon_theme) g_object_ref(v->icon_theme);
        }
    }
    if (!v->icons) v->icons = g_hash_table_new_full(g_str_hash, g_str_equal,
                                                    g_free, g_object_unref);
    if (g_hash_table_size(v->icons) > 96) g_hash_table_remove_all(v->icons);
    const char *name = (icon_name && icon_name[0]) ? icon_name
                                                   : icon_name_for(kind);
    char key[128];
    snprintf(key, sizeof key, "%s-%d", name, size);
    GdkPixbuf *pb = g_hash_table_lookup(v->icons, key);
    if (pb) return pb;
    if (v->icon_theme) {
        pb = load_icon(v, name, size);
        if (!pb && kind == ATX_KIND_DIR && strcmp(name, "folder") != 0)
            pb = load_icon(v, "folder", size);
        if (!pb && kind == ATX_KIND_FILE)
            pb = load_icon(v, "unknown", size);
    }
    if (pb) g_hash_table_insert(v->icons, g_strdup(key), pb);
    return pb;
}

static void draw_fallback_icon(cairo_t *cr, double x, double y, int size,
                               AtxEntryKind kind) {
    double s = size;
    if (kind == ATX_KIND_DIR) {
        /* Two-tone blue folder, theme-independent. */
        double bx = x + s * 0.06, by = y + s * 0.12;
        double bw = s * 0.88, bh = s * 0.74;
        cairo_set_source_rgb(cr, 0.34, 0.60, 0.88);
        rounded_rect(cr, bx, by, s * 0.40, s * 0.24, s * 0.07);
        cairo_fill(cr);
        rounded_rect(cr, bx, by + s * 0.10, bw, bh - s * 0.10, s * 0.08);
        cairo_fill(cr);
        cairo_pattern_t *pat = cairo_pattern_create_linear(
            0, by + s * 0.22, 0, by + bh);
        cairo_pattern_add_color_stop_rgb(pat, 0.0, 0.52, 0.76, 0.96);
        cairo_pattern_add_color_stop_rgb(pat, 1.0, 0.31, 0.58, 0.88);
        rounded_rect(cr, bx, by + s * 0.22, bw, bh - s * 0.22, s * 0.08);
        cairo_set_source(cr, pat);
        cairo_fill(cr);
        cairo_pattern_destroy(pat);
        cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.16);
        cairo_set_line_width(cr, s * 0.02);
        cairo_move_to(cr, bx + s * 0.08, by + s * 0.28);
        cairo_line_to(cr, bx + bw - s * 0.08, by + s * 0.28);
        cairo_stroke(cr);
    } else {
        cairo_set_source_rgb(cr, 0.92, 0.94, 0.97);
        cairo_rectangle(cr, x + s * 0.16, y + s * 0.06, s * 0.68, s * 0.86);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 0.55, 0.60, 0.68);
        cairo_set_line_width(cr, 1.2);
        cairo_rectangle(cr, x + s * 0.16, y + s * 0.06, s * 0.68, s * 0.86);
        cairo_stroke(cr);
        cairo_move_to(cr, x + s * 0.30, y + s * 0.36);
        cairo_line_to(cr, x + s * 0.70, y + s * 0.36);
        cairo_move_to(cr, x + s * 0.30, y + s * 0.54);
        cairo_line_to(cr, x + s * 0.70, y + s * 0.54);
        cairo_stroke(cr);
    }
}

static void draw_icon(AtxFileView *v, cairo_t *cr, AtxEntryKind kind,
                      const char *icon_name, double x, double y, int size) {
    GdkPixbuf *pb = view_icon(v, kind, icon_name, size);
    if (pb && gdk_pixbuf_get_width(pb) > 0) {
        cairo_save(cr);
        cairo_translate(cr, floor(x), floor(y));
        gdk_cairo_set_source_pixbuf(cr, pb, 0, 0);
        int w = gdk_pixbuf_get_width(pb);
        int h = gdk_pixbuf_get_height(pb);
        cairo_rectangle(cr, 0, 0, w, h);
        cairo_fill(cr);
        cairo_restore(cr);
    } else {
        draw_fallback_icon(cr, x, y, size, kind);
    }
}

/* Redrawn pushpin glyph for pinned quick-access folders: rounded cap, flared
 * body, needle and a soft highlight so it reads as a real pin, not a wedge. */
static void draw_pin(cairo_t *cr, double x, double y, double size,
                     const GdkRGBA *color) {
    double s = size;
    cairo_save(cr);
    cairo_translate(cr, x + s / 2.0, y + s / 2.0);
    cairo_rotate(cr, -M_PI / 5.5);
    set_source_rgba(cr, color);
    /* needle */
    cairo_set_line_width(cr, s * 0.11);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_move_to(cr, 0, s * 0.12);
    cairo_line_to(cr, 0, s * 0.64);
    cairo_stroke(cr);
    /* neck */
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
    cairo_rectangle(cr, -s * 0.10, -s * 0.24, s * 0.20, s * 0.12);
    cairo_fill(cr);
    /* flared body */
    cairo_move_to(cr, -s * 0.20, -s * 0.16);
    cairo_line_to(cr, s * 0.20, -s * 0.16);
    cairo_curve_to(cr, s * 0.20, s * 0.02, s * 0.12, s * 0.05,
                   s * 0.09, s * 0.16);
    cairo_line_to(cr, -s * 0.09, s * 0.16);
    cairo_curve_to(cr, -s * 0.12, s * 0.05, -s * 0.20, s * 0.02,
                   -s * 0.20, -s * 0.16);
    cairo_close_path(cr);
    cairo_fill(cr);
    /* rounded head cap */
    rounded_rect(cr, -s * 0.36, -s * 0.40, s * 0.72, s * 0.21, s * 0.09);
    cairo_fill(cr);
    /* highlight on the cap */
    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.38);
    cairo_set_line_width(cr, s * 0.055);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_move_to(cr, -s * 0.24, -s * 0.33);
    cairo_line_to(cr, s * 0.04, -s * 0.33);
    cairo_stroke(cr);
    cairo_restore(cr);
}

/* Shared geometry for the pin chip under a tile's name/description. */
#define VIEW_PIN_CHIP_W 34
#define VIEW_PIN_CHIP_H 20

static void view_pin_chip_rect(const AtxFileView *v, int cx, int cy, int tw,
                               int th, bool has_desc, int *chip_x,
                               int *chip_y) {
    (void)tw;
    int icon = qa_icon(v);
    int tx = cx + 14 + icon + 12;
    int name_h = 18;
    int desc_h = has_desc ? 17 : 0;
    int block_h = name_h + desc_h + 4 + VIEW_PIN_CHIP_H;
    int top = cy + (th - block_h) / 2;
    *chip_x = tx;
    *chip_y = top + name_h + desc_h + 4;
}

static void view_draw_hover_rect(AtxFileView *v, cairo_t *cr, int x, int y,
                                 int w, int h, const GdkRGBA *accent,
                                 double alpha) {
    if (view_is_quick_tiles(v))
        draw_hover_card(cr, x + 4, y + 3, w - 8, h - 6, accent, alpha);
    else if (v->mode == ATX_VIEW_GRID)
        draw_hover_card(cr, x + 8, y + 6, w - 16, h - 12, accent, alpha);
    else
        draw_hover_card(cr, x + 4, y + 2, w - 8, h - 4, accent, alpha);
}

static void view_draw_quick_header(AtxFileView *v, cairo_t *cr,
                                   const GdkRGBA *text) {
    int hh = qa_header_h(v);
    double cy = hh / 2.0;
    GdkRGBA hc = *text;
    hc.alpha = 0.80;
    set_source_rgba(cr, &hc);
    cairo_set_line_width(cr, 1.7);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_move_to(cr, 18, cy - 5);
    cairo_line_to(cr, 23, cy);
    cairo_line_to(cr, 28, cy - 5);
    cairo_stroke(cr);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_MITER);
    if (v->layout_title) {
        pango_layout_set_text(v->layout_title, "Quick access", -1);
        pango_layout_set_ellipsize(v->layout_title, PANGO_ELLIPSIZE_END);
        pango_layout_set_single_paragraph_mode(v->layout_title, TRUE);
        pango_layout_set_width(v->layout_title, -1);
        PangoRectangle logical;
        pango_layout_get_pixel_extents(v->layout_title, NULL, &logical);
        GdkRGBA tc = *text;
        tc.alpha = 0.92;
        set_source_rgba(cr, &tc);
        cairo_move_to(cr, 40, cy - logical.height / 2.0);
        pango_cairo_show_layout(cr, v->layout_title);
    }
}

static void draw_text(AtxFileView *v, cairo_t *cr, const char *text, double x,
                      double y, double max_w, const GdkRGBA *color,
                      bool center) {
    pango_layout_set_text(v->layout, text, -1);
    pango_layout_set_ellipsize(v->layout, PANGO_ELLIPSIZE_END);
    pango_layout_set_single_paragraph_mode(v->layout, TRUE);
    pango_layout_set_width(v->layout,
                           max_w > 0 ? (int)(max_w * PANGO_SCALE) : -1);
    PangoRectangle logical;
    pango_layout_get_pixel_extents(v->layout, NULL, &logical);
    if (center && max_w > 0) x += (max_w - logical.width) / 2.0;
    set_source_rgba(cr, color);
    cairo_move_to(cr, x, y);
    pango_cairo_show_layout(cr, v->layout);
}

/* Draw the drop target highlight: the folder under the pointer, a favorite
 * folder row, or the whole visible current folder when over empty space. */
static void view_draw_drop_highlight(AtxFileView *v, cairo_t *cr, int width,
                                     int height, const GdkRGBA *accent) {
    if (!v->drop_active || !v->drop_dest) return;
    GdkRGBA fill = *accent;
    fill.alpha = 0.16;
    GdkRGBA rim = *accent;
    rim.alpha = 0.88;
    if (v->drop_idx >= 0 && (size_t)v->drop_idx < v->nvis) {
        long idx = v->drop_idx;
        int x = 0, y = 0, w = width, h = 0;
        int ix = 4, iy = 2;
        if (view_is_quick_tiles(v)) {
            int cols = qa_cols(v, width);
            int tw = qa_tile_w(v, width);
            int th = qa_tile_h(v);
            int row = (int)(idx / cols);
            int col = (int)(idx % cols);
            x = col * tw;
            y = qa_header_h(v) + row * th;
            w = tw;
            h = th;
            ix = 4;
            iy = 3;
        } else if (v->mode == ATX_VIEW_GRID) {
            int cols = view_cols(v, width);
            int cw = view_cell_w(v);
            int ch = view_cell_h(v);
            int row = (int)(idx / cols);
            int col = (int)(idx % cols);
            x = col * cw;
            y = row * ch;
            w = cw;
            h = ch;
            ix = 8;
            iy = 6;
        } else {
            int row_h = view_row_height(v);
            x = 4;
            y = (int)idx * row_h + 2;
            w = width - 8;
            h = row_h - 4;
            ix = 0;
            iy = 0;
        }
        rounded_rect(cr, x + ix, y + iy, w - 2 * ix, h - 2 * iy, 9.0);
        set_source_rgba(cr, &fill);
        cairo_fill_preserve(cr);
        set_source_rgba(cr, &rim);
        cairo_set_line_width(cr, 2.0);
        cairo_stroke(cr);
        return;
    }
    if (v->drop_extra_section >= 0 && v->drop_extra_idx >= 0) {
        QaGeom g;
        qa_geometry(v, width, &g);
        int row_h = qa_extra_row_h(v);
        int body = v->drop_extra_section == 0 ? g.fav_body : g.recent_body;
        int y = body + (int)v->drop_extra_idx * row_h;
        rounded_rect(cr, 8, y + 2, width - 16, row_h - 4, 7.0);
        set_source_rgba(cr, &fill);
        cairo_fill_preserve(cr);
        set_source_rgba(cr, &rim);
        cairo_set_line_width(cr, 2.0);
        cairo_stroke(cr);
        return;
    }
    /* Current folder: outline the visible viewport and show a short hint. */
    double scroll_y = 0.0, page = height;
    if (v->scrolled) {
        GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(
            GTK_SCROLLED_WINDOW(v->scrolled));
        if (adj) {
            scroll_y = gtk_adjustment_get_value(adj);
            double ps = gtk_adjustment_get_page_size(adj);
            if (ps > 60 && ps <= height) page = ps;
        }
    }
    rounded_rect(cr, 4, scroll_y + 4, width - 8, page - 8, 10.0);
    set_source_rgba(cr, &fill);
    cairo_fill_preserve(cr);
    set_source_rgba(cr, &rim);
    cairo_set_line_width(cr, 1.6);
    cairo_stroke(cr);
    const char *msg = v->drop_copy ? "Drop to copy here" : "Drop to move here";
    draw_text(v, cr, msg, 28, scroll_y + 16, width - 56, &rim, true);
}

static double view_ease_out(double t) {
    if (t <= 0.0) return 0.0;
    if (t >= 1.0) return 1.0;
    double inv = 1.0 - t;
    return 1.0 - inv * inv * inv;
}

static gboolean view_loading_tick(gpointer data) {
    AtxFileView *v = data;
    gint64 now = g_get_monotonic_time();
    double dt = (double)(now - v->loading_last) / 1e6;
    v->loading_last = now;
    if (dt < 0.0 || dt > 0.12) dt = 0.03;
    v->loading_phase += dt * 4.2;
    if (v->loading_phase > 6.283185307) v->loading_phase -= 6.283185307;
    if (v->canvas) gtk_widget_queue_draw(v->canvas);
    if (!v->loading) {
        v->load_timer = 0;
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static void view_loading_timer_stop(AtxFileView *v) {
    if (v->load_timer) {
        g_source_remove(v->load_timer);
        v->load_timer = 0;
    }
}

static void view_sync_loading_timer(AtxFileView *v) {
    if (v->loading) {
        if (!v->load_timer) {
            v->loading_last = g_get_monotonic_time();
            v->load_timer = g_timeout_add(33, view_loading_tick, v);
        }
    } else {
        view_loading_timer_stop(v);
    }
}

static gboolean view_appear_tick(gpointer data) {
    AtxFileView *v = data;
    gint64 now = g_get_monotonic_time();
    double dt = (double)(now - v->appear_last) / 1e6;
    v->appear_last = now;
    if (dt < 0.0 || dt > 0.1) dt = 0.016;
    v->appear_a += dt / 0.14;
    if (v->appear_a > 1.0) v->appear_a = 1.0;
    if (v->canvas) gtk_widget_queue_draw(v->canvas);
    if (v->appear_a >= 1.0) {
        v->appear_timer = 0;
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static void view_appear_timer_stop(AtxFileView *v) {
    if (v->appear_timer) {
        g_source_remove(v->appear_timer);
        v->appear_timer = 0;
    }
}

static void view_appear_kick(AtxFileView *v) {
    v->appear_a = 0.0;
    v->appear_last = g_get_monotonic_time();
    if (!v->appear_timer)
        v->appear_timer = g_timeout_add(16, view_appear_tick, v);
}

static void view_hover_timer_stop(AtxFileView *v) {
    if (v->hover_timer) {
        g_source_remove(v->hover_timer);
        v->hover_timer = 0;
    }
}

static void view_hover_reset(AtxFileView *v) {
    view_hover_timer_stop(v);
    v->hover_idx = -1;
    v->hover_a = 0.0;
    v->hover_prev_valid = false;
    v->hover_prev_a = 0.0;
    if (v->canvas) gtk_widget_queue_draw(v->canvas);
}

static gboolean view_hover_tick(gpointer data) {
    AtxFileView *v = data;
    gint64 now = g_get_monotonic_time();
    double dt = (double)(now - v->hover_last) / 1e6;
    v->hover_last = now;
    if (dt < 0 || dt > 0.1) dt = 0.016;
    if (v->hover_idx >= 0 && v->hover_a < 1.0) {
        v->hover_a += dt / HOVER_FADE_IN_S;
        if (v->hover_a > 1.0) v->hover_a = 1.0;
    } else if (v->hover_idx < 0) {
        v->hover_a = 0.0;
    }
    if (v->hover_prev_valid) {
        v->hover_prev_a -= dt / HOVER_FADE_OUT_S;
        if (v->hover_prev_a <= 0.0) {
            v->hover_prev_a = 0.0;
            v->hover_prev_valid = false;
        }
    }
    if (v->canvas) gtk_widget_queue_draw(v->canvas);
    bool busy = (v->hover_idx >= 0 && v->hover_a < 1.0) ||
                (v->hover_prev_valid && v->hover_prev_a > 0.0);
    if (!busy) {
        v->hover_timer = 0;
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static void view_hover_kick(AtxFileView *v) {
    if (v->hover_timer) return;
    v->hover_last = g_get_monotonic_time();
    v->hover_timer = g_timeout_add(16, view_hover_tick, v);
}

/* Move the hover to new_idx (-1 for none), starting a cross-fade. */
static void view_hover_move(AtxFileView *v, long new_idx) {
    if (new_idx == v->hover_idx) return;
    long old_idx = v->hover_idx;
    double old_a = v->hover_a;
    bool had_old = old_idx >= 0 && old_idx < (long)v->nvis;
    /* Snapshot the outgoing cell rectangle before switching. */
    if (had_old && old_a > 0.001 && v->last_width > 0) {
        int x, y, w, h;
        view_entry_rect(v, (size_t)old_idx, v->last_width, &x, &y, &w, &h);
        v->hover_prev_valid = true;
        v->hover_prev_x = x;
        v->hover_prev_y = y;
        v->hover_prev_w = w;
        v->hover_prev_h = h;
        /* If the new cell is also valid, the old fade overlaps the new fade-in;
         * start the outgoing fade at its current level. */
        v->hover_prev_a = old_a;
    } else if (new_idx < 0) {
        v->hover_prev_valid = false;
        v->hover_prev_a = 0.0;
    }
    v->hover_idx = (new_idx >= 0 && new_idx < (long)v->nvis) ? new_idx : -1;
    v->hover_a = 0.0;
    bool animating = (v->hover_idx >= 0) ||
                     (v->hover_prev_valid && v->hover_prev_a > 0.0);
    if (animating) view_hover_kick(v);
    else view_hover_timer_stop(v);
    gtk_widget_queue_draw(v->canvas);
}

static double hover_ease(double t) {
    if (t <= 0.0) return 0.0;
    if (t >= 1.0) return 1.0;
    double inv = 1.0 - t;
    return 1.0 - inv * inv * inv;
}

static void draw_text_small(AtxFileView *v, cairo_t *cr, const char *text,
                            double x, double y, double max_w,
                            const GdkRGBA *color, bool center) {
    if (!v->layout_small) {
        draw_text(v, cr, text, x, y, max_w, color, center);
        return;
    }
    pango_layout_set_text(v->layout_small, text, -1);
    pango_layout_set_ellipsize(v->layout_small, PANGO_ELLIPSIZE_END);
    pango_layout_set_single_paragraph_mode(v->layout_small, TRUE);
    pango_layout_set_width(v->layout_small,
                           max_w > 0 ? (int)(max_w * PANGO_SCALE) : -1);
    PangoRectangle logical;
    pango_layout_get_pixel_extents(v->layout_small, NULL, &logical);
    if (center && max_w > 0) x += (max_w - logical.width) / 2.0;
    set_source_rgba(cr, color);
    cairo_move_to(cr, x, y);
    pango_cairo_show_layout(cr, v->layout_small);
}

static const char *view_desc_for(AtxFileView *v, const char *name) {
    if (!v->descs || v->descs->count == 0 || !v->listing_path || !name)
        return NULL;
    char path[4096];
    size_t bl = strlen(v->listing_path);
    const char *slash = (bl > 0 && v->listing_path[bl - 1] == '/') ? "" : "/";
    int n = snprintf(path, sizeof path, "%s%s%s", v->listing_path, slash, name);
    if (n <= 0 || (size_t)n >= sizeof path) return NULL;
    return atx_desc_get(v->descs, path);
}

static void view_draw_header(GtkWidget *widget, cairo_t *cr, gpointer data) {
    (void)widget;
    AtxFileView *v = data;
    int width = gtk_widget_get_allocated_width(GTK_WIDGET(data));
    GdkRGBA fg_fb = {0.15, 0.15, 0.18, 1.0};
    GdkRGBA bg_fb = {0.95, 0.95, 0.96, 1.0};
    GdkRGBA line_fb = {0.80, 0.80, 0.84, 1.0};
    GdkRGBA fg, bg, line;
    atex_lookup(GTK_WIDGET(data), "atex_text_color", "theme_text_color",
                &fg_fb, &fg);
    atex_lookup(GTK_WIDGET(data), "atex_surface_color", "theme_base_color",
                &bg_fb, &bg);
    atex_lookup(GTK_WIDGET(data), "atex_border_color",
                "theme_unfocused_bg_color", &line_fb, &line);
    set_source_rgba(cr, &bg);
    cairo_paint(cr);
    cairo_set_source_rgba(cr, line.red, line.green, line.blue, 0.45);
    cairo_rectangle(cr, 0, HEADER_H - 1, width, 1);
    cairo_fill(cr);

    int name_w, mod_x, type_x, size_x;
    view_columns(v, width, &name_w, &mod_x, &type_x, &size_x);
    char label[320];
    struct {
        const char *title;
        AtxSortKey key;
        int x;
        int w;
        bool sortable;
    } cols[4] = {
        {"Name", ATX_SORT_NAME, 8, name_w, true},
        {"Date modified", ATX_SORT_MODIFIED, mod_x, 138, true},
        {"Type", ATX_SORT_TYPE, type_x, 120, true},
        {"Size", ATX_SORT_SIZE, size_x, 92, true},
    };
    for (int i = 0; i < 4; i++) {
        snprintf(label, sizeof label, "%s", cols[i].title);
        bool active = cols[i].sortable && v->sort_key == cols[i].key;
        if (active) {
            strncat(label, v->sort_desc ? "  \xe2\x96\xbc" : "  \xe2\x96\xb2",
                    sizeof label - strlen(label) - 1);
        }
        GdkRGBA txt = fg;
        if (active) {
            txt.red = fg.red * 0.8;
            txt.green = fg.green * 0.8;
            txt.blue = fg.blue * 0.8;
        }
        draw_text(v, cr, label, cols[i].x, 6, cols[i].w - 4, &txt,
                  cols[i].key == ATX_SORT_SIZE);
    }
}

static void view_update_header(AtxFileView *v) {
    if (v->header) gtk_widget_queue_draw(v->header);
}

static void view_draw_section_header(AtxFileView *v, cairo_t *cr,
                                     const char *title, int y,
                                     bool collapsed, const GdkRGBA *text) {
    int hh = qa_sect_hdr_h(v);
    GdkRGBA hc = *text;
    hc.alpha = 0.80;
    set_source_rgba(cr, &hc);
    cairo_set_line_width(cr, 1.7);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    double cx = 25.0, cy = y + hh / 2.0;
    if (collapsed) {
        cairo_move_to(cr, cx - 2.5, cy - 5.0);
        cairo_line_to(cr, cx + 3.5, cy);
        cairo_line_to(cr, cx - 2.5, cy + 5.0);
    } else {
        cairo_move_to(cr, cx - 5.0, cy - 2.5);
        cairo_line_to(cr, cx, cy + 3.5);
        cairo_line_to(cr, cx + 5.0, cy - 2.5);
    }
    cairo_stroke(cr);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_MITER);
    if (v->layout_title) {
        pango_layout_set_text(v->layout_title, title, -1);
        pango_layout_set_ellipsize(v->layout_title, PANGO_ELLIPSIZE_END);
        pango_layout_set_single_paragraph_mode(v->layout_title, TRUE);
        pango_layout_set_width(v->layout_title, -1);
        PangoRectangle logical;
        pango_layout_get_pixel_extents(v->layout_title, NULL, &logical);
        GdkRGBA tc = *text;
        tc.alpha = 0.92;
        set_source_rgba(cr, &tc);
        cairo_move_to(cr, 40, y + (hh - logical.height) / 2.0);
        pango_cairo_show_layout(cr, v->layout_title);
    }
}

static void view_draw_extra_section(AtxFileView *v, cairo_t *cr,
                                    const ViewExtraList *list,
                                    const char *title, int top, int body,
                                    int section, bool collapsed, int width,
                                    const GdkRGBA *text, const GdkRGBA *sel_bg,
                                    const GdkRGBA *sel_fg) {
    view_draw_section_header(v, cr, title, top, collapsed, text);
    if (collapsed) return;
    if (list->count == 0) {
        const char *hint =
            section == 0
                ? "No favorites yet \xe2\x80\x94 right-click an item and choose Add to Favorites"
                : "No recent files yet \xe2\x80\x94 files you open in ATEX appear here";
        GdkRGBA dim = *text;
        dim.alpha = 0.55;
        char *h = safe_utf8(hint);
        draw_text(v, cr, h, 40, body + 3, width - 64, &dim, false);
        g_free(h);
        return;
    }
    int row_h = qa_extra_row_h(v);
    bool show_date = width >= 660;
    bool show_loc = width >= 860;
    int name_w = show_date ? (int)(width * 0.48) - 58 : width - 64;
    if (name_w < 120) name_w = 120;
    int date_x = 58 + name_w + 12;
    int date_w = show_date ? (int)(width * 0.22) - 12 : 0;
    if (date_w < 100) date_w = 100;
    int loc_x = date_x + date_w + 8;
    int loc_w = width - loc_x - 16;
    int isize = v->density == ATX_DENSITY_COMFORTABLE ? 20 : 18;
    for (size_t i = 0; i < list->count; i++) {
        const ViewExtraItem *it = &list->items[i];
        int y = body + (int)i * row_h;
        bool sel = v->extra_sel_section == section &&
                   v->extra_sel_idx == (long)i;
        bool hov = v->extra_hover_section == section &&
                   v->extra_hover_idx == (long)i;
        if (!sel && hov) {
            draw_hover_card(cr, 8, y + 2, width - 16, row_h - 4,
                            sel_bg, 1.0);
        }
        if (sel) {
            GdkRGBA tint = *sel_bg;
            tint.alpha = 0.16;
            set_source_rgba(cr, &tint);
            rounded_rect(cr, 8, y + 2, width - 16, row_h - 4, 7.0);
            cairo_fill_preserve(cr);
            GdkRGBA rim = *sel_bg;
            rim.alpha = 0.45;
            set_source_rgba(cr, &rim);
            cairo_set_line_width(cr, 1.0);
            cairo_stroke(cr);
        }
        GdkRGBA fg = sel ? *sel_fg : *text;
        draw_icon(v, cr, it->is_dir ? ATX_KIND_DIR : ATX_KIND_FILE,
                  it->is_dir ? folder_icon_name(it->name) : NULL, 28,
                  y + (row_h - isize) / 2, isize);
        char *nm = safe_utf8(it->name);
        draw_text(v, cr, nm, 58, y + (row_h - 16) / 2, name_w, &fg, false);
        g_free(nm);
        if (show_date) {
            GdkRGBA dc = fg;
            dc.alpha = sel ? 0.88 : 0.68;
            draw_text_small(v, cr, it->date, date_x,
                            y + (row_h - 14) / 2, date_w, &dc, false);
        }
        if (show_loc && loc_w > 40) {
            GdkRGBA lc = fg;
            lc.alpha = sel ? 0.86 : 0.58;
            char *loc = safe_utf8(it->location);
            draw_text_small(v, cr, loc, loc_x,
                            y + (row_h - 14) / 2, loc_w, &lc, false);
            g_free(loc);
        }
    }
}

static void view_draw_quick_sections(AtxFileView *v, cairo_t *cr, int width,
                                     const GdkRGBA *text,
                                     const GdkRGBA *sel_bg,
                                     const GdkRGBA *sel_fg) {
    QaGeom g;
    qa_geometry(v, width, &g);
    view_draw_extra_section(v, cr, &v->fav_list, "Favorites", g.fav_top,
                            g.fav_body, 0, v->fav_collapsed, width, text,
                            sel_bg, sel_fg);
    view_draw_extra_section(v, cr, &v->rec_list, "Recent", g.recent_top,
                            g.recent_body, 1, v->recent_collapsed, width,
                            text, sel_bg, sel_fg);
}

static gboolean view_draw_canvas(GtkWidget *widget, cairo_t *cr,
                                 gpointer data) {
    AtxFileView *v = data;
    int width = gtk_widget_get_allocated_width(widget);
    int height = gtk_widget_get_allocated_height(widget);
    GdkRGBA base_fb = {1, 1, 1, 1};
    GdkRGBA text_fb = {0.12, 0.12, 0.15, 1};
    GdkRGBA sel_bg_fb = {0.20, 0.45, 0.85, 1};
    GdkRGBA sel_fg_fb = {1, 1, 1, 1};
    GdkRGBA base, text, sel_bg, sel_fg;
    atex_lookup(widget, "atex_surface_color", "theme_base_color", &base_fb,
                &base);
    atex_lookup(widget, "atex_text_color", "theme_text_color", &text_fb,
                &text);
    atex_lookup(widget, "atex_selection_color", "theme_selected_bg_color",
                &sel_bg_fb, &sel_bg);
    atex_lookup(widget, "atex_selection_text_color", "theme_selected_fg_color",
                &sel_fg_fb, &sel_fg);
    /* Selected items use a translucent accent tint (the row stays readable
     * underneath) with a soft accent rim; text keeps the normal foreground. */
    GdkRGBA sel_tint = sel_bg;
    sel_tint.alpha = 0.16;
    GdkRGBA sel_rim = sel_bg;
    sel_rim.alpha = 0.45;
    sel_fg = text;

    set_source_rgba(cr, &base);
    cairo_paint(cr);

    if (v->nvis == 0) {
        if (v->loading) {
            int cy = height > 160 ? height / 2 - 24 : 62;
            double cx = width / 2.0;
            cairo_save(cr);
            cairo_set_line_width(cr, 2.6);
            GdkRGBA track = sel_bg;
            track.alpha = 0.16;
            set_source_rgba(cr, &track);
            cairo_arc(cr, cx, cy, 13.0, 0.0, 6.283185307);
            cairo_stroke(cr);
            set_source_rgba(cr, &sel_bg);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_arc(cr, cx, cy, 13.0, v->loading_phase,
                      v->loading_phase + 1.7);
            cairo_stroke(cr);
            cairo_restore(cr);
            GdkRGBA dim = text;
            dim.alpha = 0.65;
            draw_text(v, cr, "Loading folder\xe2\x80\xa6", 24, cy + 24,
                      width - 48, &dim, true);
        } else {
            const char *msg = (v->empty_message && v->empty_message[0])
                                  ? v->empty_message
                                  : ((v->filter && v->filter[0])
                                         ? "No matching items"
                                         : (view_is_quick_tiles(v)
                                                ? "No pinned folders — right-click a main folder in the sidebar to pin it"
                                                : "This folder is empty"));
            GdkRGBA dim = text;
            dim.alpha = 0.58;
            int ey = view_is_quick_tiles(v) ? qa_header_h(v) + 6 : 28;
            draw_text(v, cr, msg, 24, ey, width - 48, &dim, false);
            if (view_is_quick_tiles(v))
                view_draw_quick_sections(v, cr, width, &text, &sel_bg, &sel_fg);
        }
        return TRUE;
    }

    if (view_is_quick_tiles(v)) view_draw_quick_header(v, cr, &text);

    /* Fading-out hover card from the previous cell (if any). */
    if (v->hover_prev_valid && v->hover_prev_a > 0.0) {
        view_draw_hover_rect(v, cr, v->hover_prev_x, v->hover_prev_y,
                             v->hover_prev_w, v->hover_prev_h, &sel_bg,
                             hover_ease(v->hover_prev_a));
    }

    double clip_x1, clip_y1, clip_x2, clip_y2;
    cairo_clip_extents(cr, &clip_x1, &clip_y1, &clip_x2, &clip_y2);
    (void)clip_x2;
    if (view_is_quick_tiles(v)) {
        int cols = qa_cols(v, width);
        int tw = qa_tile_w(v, width);
        int th = qa_tile_h(v);
        int icon = qa_icon(v);
        int hh = qa_header_h(v);
        long first_row = (long)floor((clip_y1 - hh) / th);
        long last_row = (long)ceil((clip_y2 - hh) / th);
        if (first_row < 0) first_row = 0;
        const int pad = 14;
        for (long r = first_row; r <= last_row; r++) {
            for (int c = 0; c < cols; c++) {
                size_t vi = (size_t)r * (size_t)cols + (size_t)c;
                if (vi >= v->nvis) break;
                AtxEntry *e = &v->listing.entries[v->visible[vi]];
                int cx = c * tw;
                int cy = hh + (int)r * th;
                bool sel = name_is_selected(v, e->name);
                if (!sel && (long)vi == v->hover_idx && v->hover_a > 0.0) {
                    view_draw_hover_rect(v, cr, cx, cy, tw, th, &sel_bg,
                                         hover_ease(v->hover_a));
                }
                if (sel) {
                    set_source_rgba(cr, &sel_tint);
                    rounded_rect(cr, cx + 4, cy + 3, tw - 8, th - 6, 8.0);
                    cairo_fill_preserve(cr);
                    set_source_rgba(cr, &sel_rim);
                    cairo_set_line_width(cr, 1.0);
                    cairo_stroke(cr);
                }
                GdkRGBA fg = sel ? sel_fg : text;
                int ix = cx + pad;
                draw_icon(v, cr, e->kind, entry_icon_name(e), ix,
                          cy + (th - icon) / 2, icon);
                int tx = ix + icon + 12;
                int text_w = tw - (tx - cx) - pad;
                if (text_w < 40) text_w = 40;
                const char *desc = view_desc_for(v, e->name);
                bool has_desc = desc && desc[0];
                int block_h = 18 + (has_desc ? 17 : 0) + 4 + VIEW_PIN_CHIP_H;
                int ty = cy + (th - block_h) / 2;
                char *nm = safe_utf8(e->name);
                draw_text(v, cr, nm, tx, ty, text_w, &fg, false);
                g_free(nm);
                if (has_desc) {
                    GdkRGBA dc = sel ? sel_fg : text;
                    dc.alpha = sel ? 0.86 : 0.60;
                    char *dtext = safe_utf8(desc);
                    draw_text_small(v, cr, dtext, tx, ty + 18, text_w, &dc,
                                    false);
                    g_free(dtext);
                }
                /* Coloured pin chip under the description (or name). Clicking
                 * it unpins the folder from Quick access. */
                bool hov = (long)vi == v->hover_idx;
                GdkRGBA pin_col;
                if (sel) {
                    pin_col = sel_bg;
                } else if (hov) {
                    pin_col = sel_bg;
                } else {
                    pin_col.red = 0.85;
                    pin_col.green = 0.33;
                    pin_col.blue = 0.45;
                    pin_col.alpha = 1.0;
                }
                int chip_x, chip_y;
                view_pin_chip_rect(v, cx, cy, tw, th, has_desc, &chip_x,
                                   &chip_y);
                GdkRGBA chip = pin_col;
                chip.alpha = sel ? 0.16 : (hov ? 0.22 : 0.13);
                rounded_rect(cr, chip_x, chip_y, VIEW_PIN_CHIP_W,
                             VIEW_PIN_CHIP_H, VIEW_PIN_CHIP_H / 2.0);
                set_source_rgba(cr, &chip);
                cairo_fill(cr);
                pin_col.alpha = sel ? 0.95 : 1.0;
                draw_pin(cr, chip_x + (VIEW_PIN_CHIP_W - 15) / 2.0,
                         chip_y + (VIEW_PIN_CHIP_H - 15) / 2.0, 15.0,
                         &pin_col);
            }
        }
        view_draw_quick_sections(v, cr, width, &text, &sel_bg, &sel_fg);
        if (v->appear_a < 1.0) {
            GdkRGBA veil = base;
            veil.alpha = (1.0 - view_ease_out(v->appear_a)) * 0.72;
            set_source_rgba(cr, &veil);
            cairo_paint(cr);
        }
        view_draw_drop_highlight(v, cr, width, height, &sel_bg);
        return TRUE;
    }

    if (v->mode == ATX_VIEW_GRID) {
        int cols = view_cols(v, width);
        int gi = view_icon_size(v);
        int cw = view_cell_w(v);
        int ch = view_cell_h(v);
        long first_row = (long)floor(clip_y1 / ch);
        long last_row = (long)ceil(clip_y2 / ch);
        if (first_row < 0) first_row = 0;
        for (long r = first_row; r <= last_row; r++) {
            for (int c = 0; c < cols; c++) {
                size_t vi = (size_t)r * (size_t)cols + (size_t)c;
                if (vi >= v->nvis) break;
                AtxEntry *e = &v->listing.entries[v->visible[vi]];
                int cx = c * cw;
                int cy = (int)r * ch;
                bool sel = name_is_selected(v, e->name);
                if (!sel && (long)vi == v->hover_idx && v->hover_a > 0.0) {
                    view_draw_hover_rect(v, cr, cx, cy, cw, ch, &sel_bg,
                                         hover_ease(v->hover_a));
                }
                if (sel) {
                    set_source_rgba(cr, &sel_tint);
                    rounded_rect(cr, cx + 8, cy + 6, cw - 16, ch - 12, 10.0);
                    cairo_fill_preserve(cr);
                    set_source_rgba(cr, &sel_rim);
                    cairo_set_line_width(cr, 1.0);
                    cairo_stroke(cr);
                }
                GdkRGBA fg = sel ? sel_fg : text;
                int icon_pad = v->density == ATX_DENSITY_COMPACT
                                   ? 8
                                   : (v->density == ATX_DENSITY_COMFORTABLE
                                          ? 18
                                          : 14);
                int name_dy = v->density == ATX_DENSITY_COMPACT
                                  ? 12
                                  : (v->density == ATX_DENSITY_COMFORTABLE
                                         ? 24
                                         : 18);
                draw_icon(v, cr, e->kind, entry_icon_name(e),
                          cx + (cw - gi) / 2, cy + icon_pad, gi);
                char *nm = safe_utf8(e->name);
                draw_text(v, cr, nm, cx + 8, cy + gi + name_dy, cw - 16, &fg,
                          true);
                g_free(nm);
                const char *desc = view_desc_for(v, e->name);
                if (desc && desc[0]) {
                    GdkRGBA dc = sel ? sel_fg : text;
                    dc.alpha = sel ? 0.88 : 0.60;
                    char *dtext = safe_utf8(desc);
                    draw_text_small(v, cr, dtext, cx + 10,
                                    cy + gi + name_dy + 17, cw - 20, &dc, true);
                    g_free(dtext);
                }
            }
        }
        if (v->appear_a < 1.0) {
            GdkRGBA veil = base;
            veil.alpha = (1.0 - view_ease_out(v->appear_a)) * 0.72;
            set_source_rgba(cr, &veil);
            cairo_paint(cr);
        }
        view_draw_drop_highlight(v, cr, width, height, &sel_bg);
        return TRUE;
    }

    int row_h = view_row_height(v);
    long first = (long)floor(clip_y1 / row_h);
    long last = (long)ceil(clip_y2 / row_h);
    if (first < 0) first = 0;
    if (last >= (long)v->nvis) last = (long)v->nvis - 1;
    int name_w, mod_x, type_x, size_x;
    view_columns(v, width, &name_w, &mod_x, &type_x, &size_x);
    for (long i = first; i <= last; i++) {
        AtxEntry *e = &v->listing.entries[v->visible[i]];
        int y = (int)i * row_h;
        bool sel = name_is_selected(v, e->name);
        if (!sel && i == v->hover_idx && v->hover_a > 0.0) {
            draw_hover_card(cr, 4, y + 2, width - 8, row_h - 4, &sel_bg,
                            hover_ease(v->hover_a));
        }
        GdkRGBA fg = sel ? sel_fg : text;
        if (sel) {
            set_source_rgba(cr, &sel_tint);
            rounded_rect(cr, 4, y + 2, width - 8, row_h - 4, 7.0);
            cairo_fill_preserve(cr);
            set_source_rgba(cr, &sel_rim);
            cairo_set_line_width(cr, 1.0);
            cairo_stroke(cr);
            GdkRGBA bar = sel_bg;
            bar.alpha = 0.85;
            set_source_rgba(cr, &bar);
            rounded_rect(cr, 6, y + 5, 3, row_h - 10, 1.5);
            cairo_fill(cr);
        }
        int isize = v->density == ATX_DENSITY_COMFORTABLE ? 20 : 16;
        draw_icon(v, cr, e->kind, entry_icon_name(e), 8,
                  y + (row_h - isize) / 2, isize);
        char *nm = safe_utf8(e->name);
        draw_text(v, cr, nm, 30, y + (row_h - 16) / 2, name_w - 26, &fg,
                  false);
        char date[64] = "";
        if (e->stat_loaded && e->stat_ok) {
            struct tm tm;
            time_t t = (time_t)e->mtime_sec;
            if (localtime_r(&t, &tm)) {
                strftime(date, sizeof date, "%Y-%m-%d %H:%M", &tm);
            }
        }
        int date_w = type_x - mod_x - 6;
        draw_text(v, cr, date, mod_x, y + (row_h - 16) / 2,
                  date_w > 8 ? date_w : 100, &fg, false);
        char tbuf[64];
        atx_entry_type_label(e->name, e->kind, e->kind_known, tbuf,
                             sizeof tbuf);
        int type_w = size_x - type_x;
        draw_text(v, cr, tbuf, type_x, y + (row_h - 16) / 2,
                  type_w > 8 ? type_w - 6 : 90, &fg, false);
        if (e->kind == ATX_KIND_FILE && e->stat_loaded && e->stat_ok) {
            char sbuf[48];
            atx_format_size(e->size, sbuf, sizeof sbuf);
            draw_text(v, cr, sbuf, size_x, y + (row_h - 16) / 2, 88, &fg,
                      false);
        }
        g_free(nm);
    }
    if (v->appear_a < 1.0) {
        GdkRGBA veil = base;
        veil.alpha = (1.0 - view_ease_out(v->appear_a)) * 0.72;
        set_source_rgba(cr, &veil);
        cairo_paint(cr);
    }
    view_draw_drop_highlight(v, cr, width, height, &sel_bg);
    return TRUE;
}

static long view_hit_test(AtxFileView *v, double x, double y, int width) {
    if (v->nvis == 0 || y < 0) return -1;
    if (view_is_quick_tiles(v)) {
        int hh = qa_header_h(v);
        if (y < hh) return -1;
        int cols = qa_cols(v, width);
        int tw = qa_tile_w(v, width);
        int row = (int)floor((y - hh) / qa_tile_h(v));
        int col = (int)floor(x / tw);
        if (col < 0 || col >= cols || tw <= 0) return -1;
        size_t idx = (size_t)row * (size_t)cols + (size_t)col;
        if (idx >= v->nvis) return -1;
        return (long)idx;
    }
    if (v->mode == ATX_VIEW_GRID) {
        int cols = view_cols(v, width);
        int row = (int)floor(y / view_cell_h(v));
        int col = (int)floor(x / view_cell_w(v));
        if (col < 0 || col >= cols) return -1;
        size_t idx = (size_t)row * (size_t)cols + (size_t)col;
        if (idx >= v->nvis) return -1;
        return (long)idx;
    }
    int row_h = view_row_height(v);
    long idx = (long)floor(y / row_h);
    if (idx < 0 || (size_t)idx >= v->nvis) return -1;
    return idx;
}

static void view_clear_drag_paths(AtxFileView *v) {
    if (!v) return;
    for (size_t i = 0; i < v->drag_count; i++) g_free(v->drag_paths[i]);
    g_free(v->drag_paths);
    v->drag_paths = NULL;
    v->drag_count = 0;
}

static void view_clear_drop(AtxFileView *v, bool redraw) {
    if (!v) return;
    v->drop_active = false;
    v->drop_copy = false;
    g_clear_pointer(&v->drop_dest, g_free);
    v->drop_idx = -1;
    v->drop_extra_section = -1;
    v->drop_extra_idx = -1;
    if (redraw && v->canvas) gtk_widget_queue_draw(v->canvas);
}

static void view_drag_data_get(GtkWidget *widget, GdkDragContext *ctx,
                               GtkSelectionData *sel, guint info, guint time,
                               gpointer data) {
    (void)widget;
    (void)ctx;
    (void)info;
    (void)time;
    AtxFileView *v = data;
    if (!v->drag_paths || v->drag_count == 0) return;
    GdkAtom target = gtk_selection_data_get_target(sel);
    if (target == gdk_atom_intern_static_string("text/uri-list")) {
        GString *uris = g_string_new(NULL);
        for (size_t i = 0; i < v->drag_count; i++) {
            char *uri = g_filename_to_uri(v->drag_paths[i], NULL, NULL);
            if (!uri) continue;
            g_string_append(uris, uri);
            g_string_append(uris, "\r\n");
            g_free(uri);
        }
        gtk_selection_data_set(sel, target, 8, (const guchar *)uris->str,
                               (int)uris->len);
        g_string_free(uris, TRUE);
        return;
    }
    GString *paths = g_string_new(NULL);
    for (size_t i = 0; i < v->drag_count; i++) {
        if (i > 0) g_string_append_c(paths, '\n');
        g_string_append(paths, v->drag_paths[i]);
    }
    gtk_selection_data_set(sel, target, 8, (const guchar *)paths->str,
                           (int)paths->len);
    g_string_free(paths, TRUE);
}

static void view_drag_end(GtkWidget *widget, GdkDragContext *ctx,
                          gpointer data) {
    (void)widget;
    (void)ctx;
    AtxFileView *v = data;
    v->dragging = false;
    v->press_valid = false;
    view_clear_drag_paths(v);
}

static gboolean view_button_release(GtkWidget *widget, GdkEventButton *ev,
                                    gpointer data) {
    (void)widget;
    (void)ev;
    AtxFileView *v = data;
    v->press_valid = false;
    if (!v->dragging) view_clear_drag_paths(v);
    return FALSE;
}

typedef enum {
    QX_NONE,
    QX_HDR_FAV,
    QX_HDR_RECENT,
    QX_FAV,
    QX_RECENT
} QuickExtraKind;

typedef struct {
    QuickExtraKind kind;
    size_t idx;
} QuickExtra;

static QuickExtra view_quick_extra_hit(AtxFileView *v, double x, double y,
                                       int width) {
    QuickExtra none = {QX_NONE, 0};
    if (!view_is_quick_tiles(v) || x < 0 || x >= width) return none;
    QaGeom g;
    qa_geometry(v, width, &g);
    if (y >= g.fav_top && y < g.recent_top) {
        if (y < g.fav_body) {
            QuickExtra h = {QX_HDR_FAV, 0};
            return h;
        }
        if (!v->fav_collapsed) {
            double ry = y - g.fav_body;
            int row = (int)floor(ry / qa_extra_row_h(v));
            if (row >= 0 && (size_t)row < v->fav_list.count) {
                QuickExtra h = {QX_FAV, (size_t)row};
                return h;
            }
        }
    } else if (y >= g.recent_top && y < g.total) {
        if (y < g.recent_body) {
            QuickExtra h = {QX_HDR_RECENT, 0};
            return h;
        }
        if (!v->recent_collapsed) {
            double ry = y - g.recent_body;
            int row = (int)floor(ry / qa_extra_row_h(v));
            if (row >= 0 && (size_t)row < v->rec_list.count) {
                QuickExtra h = {QX_RECENT, (size_t)row};
                return h;
            }
        }
    }
    return none;
}

static gboolean view_motion_notify(GtkWidget *widget, GdkEventMotion *ev,
                                   gpointer data) {
    AtxFileView *v = data;
    int width = gtk_widget_get_allocated_width(widget);
    int ehs = -1;
    long ehi = -1;
    if (v->quick_access) {
        QuickExtra qx = view_quick_extra_hit(v, ev->x, ev->y, width);
        if (qx.kind == QX_FAV) {
            ehs = 0;
            ehi = (long)qx.idx;
        } else if (qx.kind == QX_RECENT) {
            ehs = 1;
            ehi = (long)qx.idx;
        }
    }
    if (ehs != v->extra_hover_section || ehi != v->extra_hover_idx) {
        v->extra_hover_section = ehs;
        v->extra_hover_idx = ehi;
        gtk_widget_queue_draw(v->canvas);
    }
    long idx = view_hit_test(v, ev->x, ev->y, width);
    if (idx != v->hover_idx) view_hover_move(v, idx);
    if (v->press_valid && !v->dragging && v->drag_paths &&
        v->drag_count > 0 && (ev->state & GDK_BUTTON1_MASK)) {
        double dx = ev->x - v->press_x;
        double dy = ev->y - v->press_y;
        if (dx * dx + dy * dy >= 64.0) {
            v->press_valid = false;
            v->dragging = true;
            GtkTargetList *targets = gtk_target_list_new(
                view_drag_targets, G_N_ELEMENTS(view_drag_targets));
            GdkDragContext *ctx = gtk_drag_begin_with_coordinates(
                widget, targets, GDK_ACTION_MOVE | GDK_ACTION_COPY, 1,
                (GdkEvent *)ev, ev->x, ev->y);
            gtk_target_list_unref(targets);
            if (!ctx) {
                v->dragging = false;
                view_clear_drag_paths(v);
            }
            return TRUE;
        }
    }
    return FALSE;
}

static gboolean view_leave_notify(GtkWidget *widget, GdkEventCrossing *ev,
                                  gpointer data) {
    (void)widget;
    (void)ev;
    AtxFileView *v = data;
    if (v->hover_idx >= 0) view_hover_move(v, -1);
    if (v->extra_hover_section >= 0) {
        v->extra_hover_section = -1;
        v->extra_hover_idx = -1;
        gtk_widget_queue_draw(v->canvas);
    }
    return FALSE;
}

/* True when (x, y) is on the pin glyph of quick-access tile vis_idx. */
static bool view_pin_hit(AtxFileView *v, size_t vis_idx, double x, double y,
                         int width) {
    if (!view_is_quick_tiles(v) || vis_idx >= v->nvis) return false;
    int cols = qa_cols(v, width);
    int tw = qa_tile_w(v, width);
    int row = (int)(vis_idx / (size_t)cols);
    int col = (int)(vis_idx % (size_t)cols);
    int th = qa_tile_h(v);
    int cx = col * tw;
    int cy = qa_header_h(v) + row * th;
    const AtxEntry *e = &v->listing.entries[v->visible[vis_idx]];
    const char *desc = view_desc_for(v, e->name);
    int chip_x, chip_y;
    view_pin_chip_rect(v, cx, cy, tw, th, desc && desc[0], &chip_x, &chip_y);
    return x >= chip_x - 5 && x <= chip_x + VIEW_PIN_CHIP_W + 5 &&
           y >= chip_y - 5 && y <= chip_y + VIEW_PIN_CHIP_H + 5;
}

/* True when visible entry vis_idx is a folder (or a symlink to one). */
static bool view_entry_accepts_drop(AtxFileView *v, long vis_idx) {
    if (!v || vis_idx < 0 || (size_t)vis_idx >= v->nvis) return false;
    const AtxEntry *e = &v->listing.entries[v->visible[vis_idx]];
    if (e->kind == ATX_KIND_DIR) return true;
    if (e->kind == ATX_KIND_SYMLINK && v->listing_path) {
        char *p = atx_path_join(v->listing_path, e->name, NULL);
        bool ok = p && g_file_test(p, G_FILE_TEST_IS_DIR);
        g_free(p);
        return ok;
    }
    return false;
}

static GdkAtom view_path_atom(void) {
    return gdk_atom_intern_static_string("application/x-atex-path");
}

/* Resolve the folder a drop at (x, y) targets: a folder tile/row, a folder
 * favorite entry, or the current folder for empty space and non-folder rows. */
static char *view_drop_resolve(AtxFileView *v, double x, double y, int width,
                               long *out_idx, int *out_sec, long *out_extra) {
    *out_idx = -1;
    *out_sec = -1;
    *out_extra = -1;
    if (!v || !v->listing_path) return NULL;
    if (v->quick_access) {
        QuickExtra qx = view_quick_extra_hit(v, x, y, width);
        if (qx.kind == QX_FAV || qx.kind == QX_RECENT) {
            const ViewExtraList *list =
                qx.kind == QX_FAV ? &v->fav_list : &v->rec_list;
            if (qx.idx < list->count && list->items[qx.idx].is_dir) {
                *out_sec = qx.kind == QX_FAV ? 0 : 1;
                *out_extra = (long)qx.idx;
                return g_strdup(list->items[qx.idx].path);
            }
        }
    }
    long idx = view_hit_test(v, x, y, width);
    if (idx >= 0 && view_entry_accepts_drop(v, idx)) {
        const AtxEntry *e = &v->listing.entries[v->visible[idx]];
        *out_idx = idx;
        return atx_path_join(v->listing_path, e->name, NULL);
    }
    return g_strdup(v->listing_path);
}

static GdkAtom view_target_atom(GtkWidget *widget, GdkDragContext *ctx) {
    return gtk_drag_dest_find_target(widget, ctx, NULL);
}

static bool view_ctrl_down(void) {
    /* Modifier state from the live keymap is reliable during Xdnd drags,
     * where the synthetic motion events may not carry the modifier mask. */
    GdkKeymap *km = gdk_keymap_get_for_display(gdk_display_get_default());
    if (km && (gdk_keymap_get_modifier_state(km) & GDK_CONTROL_MASK) != 0)
        return true;
    GdkModifierType state = 0;
    if (!gtk_get_current_event_state(&state)) return false;
    return (state & GDK_CONTROL_MASK) != 0;
}

static gboolean view_drag_motion(GtkWidget *widget, GdkDragContext *ctx,
                                 gint x, gint y, guint time, gpointer data) {
    AtxFileView *v = data;
    GdkAtom target = view_target_atom(widget, ctx);
    if (target == GDK_NONE) {
        view_clear_drop(v, true);
        gdk_drag_status(ctx, 0, time);
        return FALSE;
    }
    int width = gtk_widget_get_allocated_width(widget);
    long idx = -1, extra = -1;
    int sec = -1;
    char *dest = view_drop_resolve(v, x, y, width, &idx, &sec, &extra);
    if (!dest) {
        view_clear_drop(v, true);
        gdk_drag_status(ctx, 0, time);
        return FALSE;
    }
    bool internal = target == view_path_atom();
    bool copy = internal ? view_ctrl_down() : true;
    if (v->drop_active && v->drop_dest && strcmp(v->drop_dest, dest) == 0 &&
        v->drop_idx == idx && v->drop_extra_section == sec &&
        v->drop_extra_idx == extra && v->drop_copy == copy) {
        g_free(dest);
        gdk_drag_status(ctx, copy ? GDK_ACTION_COPY : GDK_ACTION_MOVE, time);
        return TRUE;
    }
    view_clear_drop(v, false);
    v->drop_active = true;
    v->drop_dest = dest;
    v->drop_idx = idx;
    v->drop_extra_section = sec;
    v->drop_extra_idx = extra;
    v->drop_copy = copy;
    if (v->canvas) gtk_widget_queue_draw(v->canvas);
    gdk_drag_status(ctx, copy ? GDK_ACTION_COPY : GDK_ACTION_MOVE, time);
    return TRUE;
}

static void view_drag_leave(GtkWidget *widget, GdkDragContext *ctx,
                            guint time, gpointer data) {
    (void)widget;
    (void)ctx;
    (void)time;
    view_clear_drop(data, true);
}

static gboolean view_drag_drop(GtkWidget *widget, GdkDragContext *ctx,
                               gint x, gint y, guint time, gpointer data) {
    AtxFileView *v = data;
    GdkAtom target = view_target_atom(widget, ctx);
    if (target == GDK_NONE) {
        view_clear_drop(v, true);
        gtk_drag_finish(ctx, FALSE, FALSE, time);
        return FALSE;
    }
    int width = gtk_widget_get_allocated_width(widget);
    long idx = -1, extra = -1;
    int sec = -1;
    char *dest = view_drop_resolve(v, x, y, width, &idx, &sec, &extra);
    if (!dest) {
        view_clear_drop(v, true);
        gtk_drag_finish(ctx, FALSE, FALSE, time);
        return FALSE;
    }
    bool internal = target == view_path_atom();
    bool copy = internal ? view_ctrl_down() : true;
    g_clear_pointer(&v->drop_pending_dest, g_free);
    v->drop_pending_dest = dest;
    v->drop_pending_copy = copy;
    gtk_drag_get_data(widget, ctx, target, time);
    return TRUE;
}

static void view_drag_data_received(GtkWidget *widget, GdkDragContext *ctx,
                                    gint x, gint y, GtkSelectionData *sel,
                                    guint info, guint time, gpointer data) {
    (void)widget;
    (void)x;
    (void)y;
    (void)info;
    AtxFileView *v = data;
    GdkAtom target = gtk_selection_data_get_target(sel);
    bool uri_list = target == gdk_atom_intern_static_string("text/uri-list");
    const guchar *raw = gtk_selection_data_get_data(sel);
    int len = gtk_selection_data_get_length(sel);
    GPtrArray *paths = g_ptr_array_new_with_free_func(g_free);
    if (raw && len > 0) {
        char *text = g_strndup((const char *)raw, (gsize)len);
        char **lines = g_strsplit_set(text, "\r\n", -1);
        for (size_t i = 0; lines[i]; i++) {
            char *line = lines[i];
            while (*line == ' ' || *line == '\t') line++;
            size_t ll = strlen(line);
            while (ll > 0 && (line[ll - 1] == ' ' || line[ll - 1] == '\t'))
                line[--ll] = '\0';
            if (!line[0] || line[0] == '#') continue;
            char *path = NULL;
            if (g_str_has_prefix(line, "file://")) {
                path = g_filename_from_uri(line, NULL, NULL);
            } else if (line[0] == '/') {
                path = g_strdup(line);
            } else if (!uri_list && strstr(line, "://")) {
                path = NULL;
            }
            if (path && path[0] == '/')
                g_ptr_array_add(paths, path);
            else
                g_free(path);
        }
        g_strfreev(lines);
        g_free(text);
    }
    bool ok = false;
    if (paths->len > 0 && v->drop_pending_dest) {
        size_t n = paths->len;
        g_ptr_array_add(paths, NULL);
        char **srcs = (char **)g_ptr_array_free(paths, FALSE);
        paths = NULL;
        g_signal_emit(v, signals[SIG_PATHS_DROPPED], 0, srcs,
                      v->drop_pending_dest,
                      (gboolean)v->drop_pending_copy);
        g_strfreev(srcs);
        ok = true;
        (void)n;
    }
    if (paths) g_ptr_array_free(paths, TRUE);
    view_clear_drop(v, true);
    g_clear_pointer(&v->drop_pending_dest, g_free);
    gtk_drag_finish(ctx, ok, FALSE, time);
}

static gboolean view_button_press(GtkWidget *widget, GdkEventButton *ev,
                                  gpointer data) {
    AtxFileView *v = data;
    gtk_widget_grab_focus(widget);
    int width = gtk_widget_get_allocated_width(widget);
    if (v->quick_access) {
        QuickExtra qx = view_quick_extra_hit(v, ev->x, ev->y, width);
        if (qx.kind == QX_HDR_FAV || qx.kind == QX_HDR_RECENT) {
            if (ev->type == GDK_BUTTON_PRESS && ev->button == 1) {
                if (qx.kind == QX_HDR_FAV)
                    v->fav_collapsed = !v->fav_collapsed;
                else
                    v->recent_collapsed = !v->recent_collapsed;
                v->extra_hover_section = -1;
                v->extra_hover_idx = -1;
                view_update_layout(v, true);
            }
            return TRUE;
        }
        if (qx.kind == QX_FAV || qx.kind == QX_RECENT) {
            int section = qx.kind == QX_FAV ? 0 : 1;
            const ViewExtraList *list =
                section == 0 ? &v->fav_list : &v->rec_list;
            if (qx.idx < list->count) {
                const char *ep = list->items[qx.idx].path;
                if (ev->type == GDK_2BUTTON_PRESS && ev->button == 1) {
                    char *dup = g_strdup(ep);
                    g_signal_emit(v, signals[SIG_ACTIVATE], 0, dup);
                    g_free(dup);
                    return TRUE;
                }
                if (ev->type == GDK_BUTTON_PRESS && ev->button == 1) {
                    atx_file_view_clear_selection(v);
                    v->extra_sel_section = section;
                    v->extra_sel_idx = (long)qx.idx;
                    gtk_widget_queue_draw(v->canvas);
                    return TRUE;
                }
                if (ev->button == 3) {
                    v->extra_sel_section = section;
                    v->extra_sel_idx = (long)qx.idx;
                    gtk_widget_queue_draw(v->canvas);
                    char *dup = g_strdup(ep);
                    g_signal_emit(v, signals[SIG_EXTRA_CONTEXT_MENU], 0, dup,
                                  section, ev->x_root, ev->y_root);
                    g_free(dup);
                    return TRUE;
                }
            }
        }
        if (ev->type == GDK_BUTTON_PRESS && ev->button == 1 &&
            v->extra_sel_section >= 0) {
            v->extra_sel_section = -1;
            v->extra_sel_idx = -1;
            gtk_widget_queue_draw(v->canvas);
        }
    }
    long idx = view_hit_test(v, ev->x, ev->y, width);
    if (ev->type == GDK_BUTTON_PRESS && ev->button == 1 && idx >= 0 &&
        view_pin_hit(v, (size_t)idx, ev->x, ev->y, width) &&
        v->pins && v->listing_path) {
        const AtxEntry *e = &v->listing.entries[v->visible[idx]];
        char *p = atx_path_join(v->listing_path, e->name, NULL);
        if (p) {
            g_signal_emit(v, signals[SIG_PIN_CLICKED], 0, p);
            g_free(p);
        }
        return TRUE;
    }
    if (ev->type == GDK_2BUTTON_PRESS && ev->button == 1) {
        if (idx >= 0) {
            const AtxEntry *e = &v->listing.entries[v->visible[idx]];
            char *p = atx_path_join(v->listing_path, e->name, NULL);
            if (p) {
                g_signal_emit(v, signals[SIG_ACTIVATE], 0, p);
                g_free(p);
            }
        }
        return TRUE;
    }
    if (ev->button != 1 && ev->button != 3) return FALSE;
    if (ev->button == 1) {
        bool ctrl = (ev->state & GDK_CONTROL_MASK) != 0;
        bool shift = (ev->state & GDK_SHIFT_MASK) != 0;
        if (idx >= 0) {
            const AtxEntry *e = &v->listing.entries[v->visible[idx]];
            if (shift) {
                view_set_focus_visible(v, idx, true, true);
            } else if (ctrl) {
                if (g_hash_table_contains(v->selected, e->name)) {
                    g_hash_table_remove(v->selected, e->name);
                } else {
                    g_hash_table_add(v->selected, g_strdup(e->name));
                }
                g_free(v->focus_name);
                v->focus_name = g_strdup(e->name);
                v->anchor = idx;
                g_signal_emit(v, signals[SIG_SELECTION_CHANGED], 0);
                gtk_widget_queue_draw(v->canvas);
            } else {
                view_set_focus_visible(v, idx, false, false);
            }
        } else if (!ctrl && !shift) {
            atx_file_view_clear_selection(v);
        }
        v->press_valid = false;
        view_clear_drag_paths(v);
        if (ev->type == GDK_BUTTON_PRESS && idx >= 0 && v->listing_path) {
            const AtxEntry *e = &v->listing.entries[v->visible[idx]];
            if (name_is_selected(v, e->name)) {
                size_t n = 0;
                char **sel_paths = atx_file_view_get_selected_paths(v, &n);
                if (n > 0) {
                    v->drag_paths = sel_paths;
                    v->drag_count = n;
                    sel_paths = NULL;
                }
                g_strfreev(sel_paths);
            }
            if (v->drag_count == 0) {
                char *p = atx_path_join(v->listing_path, e->name, NULL);
                if (p) {
                    v->drag_paths = g_new0(char *, 2);
                    v->drag_paths[0] = p;
                    v->drag_count = 1;
                }
            }
            if (v->drag_count > 0) {
                v->press_valid = true;
                v->press_x = ev->x;
                v->press_y = ev->y;
            }
        }
    } else {
        /* Right click: select target if not already selected, then menu. */
        if (idx >= 0) {
            const AtxEntry *e = &v->listing.entries[v->visible[idx]];
            if (!name_is_selected(v, e->name)) {
                view_set_focus_visible(v, idx, false, false);
            }
            char *p = atx_path_join(v->listing_path, e->name, NULL);
            if (p) {
                g_signal_emit(v, signals[SIG_CONTEXT_MENU], 0, p, ev->x_root,
                              ev->y_root);
                g_free(p);
            }
        } else {
            atx_file_view_clear_selection(v);
            g_signal_emit(v, signals[SIG_CONTEXT_MENU], 0, NULL, ev->x_root,
                          ev->y_root);
        }
    }
    return TRUE;
}

static long view_focus_index(AtxFileView *v) {
    if (!v->focus_name) return -1;
    for (size_t i = 0; i < v->nvis; i++) {
        if (strcmp(v->listing.entries[v->visible[i]].name, v->focus_name) == 0)
            return (long)i;
    }
    return -1;
}

static void view_activate_index(AtxFileView *v, long idx) {
    if (idx < 0 || (size_t)idx >= v->nvis) return;
    const AtxEntry *e = &v->listing.entries[v->visible[idx]];
    char *p = atx_path_join(v->listing_path, e->name, NULL);
    if (p) {
        g_signal_emit(v, signals[SIG_ACTIVATE], 0, p);
        g_free(p);
    }
}

static gboolean view_key_press(GtkWidget *widget, GdkEventKey *ev,
                               gpointer data) {
    AtxFileView *v = data;
    (void)widget;
    long cur = view_focus_index(v);
    bool shift = (ev->state & GDK_SHIFT_MASK) != 0;
    bool ctrl = (ev->state & GDK_CONTROL_MASK) != 0;
    int cols =
        v->mode == ATX_VIEW_GRID
            ? view_cols(v, v->last_width > 0 ? v->last_width : view_cell_w(v) * 4)
            : 1;
    long move_to = cur;
    switch (ev->keyval) {
        case GDK_KEY_Down: move_to = cur < 0 ? 0 : cur + cols; break;
        case GDK_KEY_Up: move_to = cur < 0 ? 0 : cur - cols; break;
        case GDK_KEY_Right:
            if (v->mode == ATX_VIEW_GRID) move_to = cur < 0 ? 0 : cur + 1;
            break;
        case GDK_KEY_Left:
            if (v->mode == ATX_VIEW_GRID) move_to = cur < 0 ? 0 : cur - 1;
            break;
        case GDK_KEY_Home: move_to = 0; break;
        case GDK_KEY_End: move_to = (long)v->nvis - 1; break;
        case GDK_KEY_Page_Down: {
            GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(
                GTK_SCROLLED_WINDOW(v->scrolled));
            int page_rows = adj ? (int)(gtk_adjustment_get_page_size(adj) /
                                        view_row_height(v))
                                : 10;
            if (page_rows < 1) page_rows = 1;
            move_to = cur < 0 ? page_rows : cur + (long)page_rows * cols;
            break;
        }
        case GDK_KEY_Page_Up: {
            GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(
                GTK_SCROLLED_WINDOW(v->scrolled));
            int page_rows = adj ? (int)(gtk_adjustment_get_page_size(adj) /
                                        view_row_height(v))
                                : 10;
            if (page_rows < 1) page_rows = 1;
            move_to = cur < 0 ? 0 : cur - (long)page_rows * cols;
            break;
        }
        case GDK_KEY_Return:
        case GDK_KEY_KP_Enter:
            view_activate_index(v, cur);
            return TRUE;
        case GDK_KEY_F2:
            if (cur >= 0) {
                const AtxEntry *e = &v->listing.entries[v->visible[cur]];
                char *p = atx_path_join(v->listing_path, e->name, NULL);
                if (p) {
                    atx_file_view_begin_rename(v, p);
                    g_free(p);
                }
            }
            return TRUE;
        case GDK_KEY_a:
            if (ctrl) {
                g_hash_table_remove_all(v->selected);
                for (size_t i = 0; i < v->nvis; i++) {
                    const AtxEntry *e = &v->listing.entries[v->visible[i]];
                    g_hash_table_add(v->selected, g_strdup(e->name));
                }
                v->anchor = 0;
                g_signal_emit(v, signals[SIG_SELECTION_CHANGED], 0);
                gtk_widget_queue_draw(v->canvas);
                return TRUE;
            }
            break;
        case GDK_KEY_c:
        case GDK_KEY_x:
            if (ctrl) return FALSE; /* let window handle clipboard */
            break;
        default: break;
    }
    if (move_to != cur) {
        if (move_to < 0) move_to = 0;
        if ((size_t)move_to >= v->nvis) move_to = (long)v->nvis - 1;
        if (move_to >= 0) {
            view_set_focus_visible(v, move_to, shift, true);
            view_scroll_to_index(v, move_to);
        }
        return TRUE;
    }
    /* Type-ahead: printable characters, no modifiers other than shift. */
    if (!ctrl && !(ev->state & GDK_MOD1_MASK) && ev->string && ev->string[0] &&
        (unsigned char)ev->string[0] >= 0x20) {
        gint64 now = g_get_monotonic_time();
        if (now - v->typeahead_time > 800000) v->typeahead_len = 0;
        v->typeahead_time = now;
        size_t slen = strlen(ev->string);
        if (v->typeahead_len + slen < sizeof v->typeahead - 1) {
            memcpy(v->typeahead + v->typeahead_len, ev->string, slen);
            v->typeahead_len += slen;
            v->typeahead[v->typeahead_len] = '\0';
        }
        if (v->nvis > 0 && v->typeahead_len > 0) {
            long start = cur < 0 ? 0 : cur;
            for (size_t step = 0; step < v->nvis; step++) {
                long idx = (start + (long)step) % (long)v->nvis;
                const AtxEntry *e = &v->listing.entries[v->visible[idx]];
                if (g_ascii_strncasecmp(e->name, v->typeahead,
                                        v->typeahead_len) == 0) {
                    view_set_focus_visible(v, idx, false, false);
                    view_scroll_to_index(v, idx);
                    break;
                }
            }
        }
        return TRUE;
    }
    return FALSE;
}

static gboolean view_scroll_event(GtkWidget *widget, GdkEventScroll *ev,
                                  gpointer data) {
    (void)widget;
    AtxFileView *v = data;
    GtkAdjustment *adj =
        gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(v->scrolled));
    if (!adj) return FALSE;
    double delta = 0;
    if (ev->direction == GDK_SCROLL_UP) delta = -3 * ROW_H;
    else if (ev->direction == GDK_SCROLL_DOWN) delta = 3 * ROW_H;
    else if (ev->direction == GDK_SCROLL_SMOOTH && ev->delta_y != 0)
        delta = ev->delta_y * 3 * ROW_H;
    else return FALSE;
    double val = gtk_adjustment_get_value(adj) + delta;
    double max = gtk_adjustment_get_upper(adj) -
                 gtk_adjustment_get_page_size(adj);
    if (max < 0) max = 0;
    if (val < 0) val = 0;
    if (val > max) val = max;
    gtk_adjustment_set_value(adj, val);
    if (v->hover_idx >= 0) view_hover_reset(v);
    if (v->extra_hover_section >= 0) {
        v->extra_hover_section = -1;
        v->extra_hover_idx = -1;
        gtk_widget_queue_draw(v->canvas);
    }
    return TRUE;
}

static gboolean view_header_press(GtkWidget *widget, GdkEventButton *ev,
                                  gpointer data) {
    (void)widget;
    AtxFileView *v = data;
    if (ev->button != 1) return FALSE;
    int width = gtk_widget_get_allocated_width(v->header);
    int name_w, mod_x, type_x, size_x;
    view_columns(v, width, &name_w, &mod_x, &type_x, &size_x);
    AtxSortKey key = v->sort_key;
    if (ev->x < mod_x) {
        key = ATX_SORT_NAME;
    } else if (ev->x < type_x) {
        key = ATX_SORT_MODIFIED;
    } else if (ev->x < size_x) {
        key = ATX_SORT_TYPE;
    } else {
        key = ATX_SORT_SIZE;
    }
    g_signal_emit(v, signals[SIG_SORT_CHANGED], 0, (int)key);
    return TRUE;
}

static void view_canvas_allocate(GtkWidget *widget, GdkRectangle *alloc,
                                 gpointer data) {
    (void)widget;
    AtxFileView *v = data;
    if (alloc->width != v->last_width) {
        v->last_width = alloc->width;
        if (v->mode == ATX_VIEW_GRID) view_update_layout(v, true);
    }
}

static void view_rename_hide(AtxFileView *v) {
    if (!v->renaming) return;
    v->renaming = false;
    gtk_widget_set_visible(v->rename_entry, FALSE);
    g_free(v->rename_old_path);
    v->rename_old_path = NULL;
    gtk_widget_grab_focus(v->canvas);
}

static void view_rename_commit(AtxFileView *v) {
    if (!v->renaming) return;
    const char *text = gtk_entry_get_text(GTK_ENTRY(v->rename_entry));
    if (!text) text = "";
    char *new_name = g_strdup(text);
    char *old_path = g_strdup(v->rename_old_path);
    view_rename_hide(v);
    if (new_name[0] && old_path) {
        char *base = g_path_get_basename(old_path);
        bool same = base && strcmp(base, new_name) == 0;
        g_free(base);
        if (!same) g_signal_emit(v, signals[SIG_RENAME_COMMITTED], 0, old_path,
                                 new_name);
    }
    g_free(old_path);
    g_free(new_name);
}

static void view_rename_activate(GtkEntry *entry, gpointer data) {
    (void)entry;
    view_rename_commit(data);
}

static gboolean view_rename_focus_out(GtkWidget *widget, GdkEventFocus *ev,
                                      gpointer data) {
    (void)widget;
    (void)ev;
    AtxFileView *v = data;
    if (v->renaming) view_rename_commit(v);
    return FALSE;
}

static gboolean view_rename_key(GtkWidget *widget, GdkEventKey *ev,
                                gpointer data) {
    (void)widget;
    AtxFileView *v = data;
    if (ev->keyval == GDK_KEY_Escape) {
        view_rename_hide(v);
        return TRUE;
    }
    return FALSE;
}

void atx_file_view_begin_rename(AtxFileView *v, const char *path) {
    if (!v || !path || !v->has_listing) return;
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    long idx = -1;
    for (size_t i = 0; i < v->nvis; i++) {
        if (strcmp(v->listing.entries[v->visible[i]].name, base) == 0) {
            idx = (long)i;
            break;
        }
    }
    if (idx < 0) return;
    view_set_focus_visible(v, idx, false, false);
    g_free(v->rename_old_path);
    v->rename_old_path = g_strdup(path);
    v->renaming = true;
    gtk_entry_set_text(GTK_ENTRY(v->rename_entry), base);
    int x, y, w, h;
    view_entry_rect(v, (size_t)idx,
                    v->last_width > 0 ? v->last_width : view_cell_w(v) * 4, &x,
                    &y, &w, &h);
    if (view_is_quick_tiles(v)) {
        int icon = qa_icon(v);
        int tx_rel = 14 + icon + 12;
        int ew = w - tx_rel - 42;
        if (ew < 80) ew = 80;
        if (ew > v->last_width - 16 && v->last_width > 80)
            ew = v->last_width - 16;
        gtk_widget_set_size_request(v->rename_entry, ew, -1);
        gtk_widget_set_margin_start(v->rename_entry, x + tx_rel);
        gtk_widget_set_margin_top(v->rename_entry,
                                  y + (h - 30) / 2);
    } else {
        int ew = v->mode == ATX_VIEW_GRID ? view_cell_w(v) - 24 : 260;
        if (v->mode == ATX_VIEW_DETAILS || v->mode == ATX_VIEW_LIST) ew = 280;
        if (ew > v->last_width - 16 && v->last_width > 80)
            ew = v->last_width - 16;
        gtk_widget_set_size_request(v->rename_entry, ew, -1);
        gtk_widget_set_margin_start(v->rename_entry,
                                    x + (v->mode == ATX_VIEW_GRID ? 12 : 28));
        gtk_widget_set_margin_top(v->rename_entry,
                                  y + (v->mode == ATX_VIEW_GRID ? 102 : 1));
    }
    gtk_widget_set_visible(v->rename_entry, TRUE);
    /* Select the basename without its extension for files. */
    const AtxEntry *e = &v->listing.entries[v->visible[idx]];
    glong chars = g_utf8_strlen(base, -1);
    glong sel_end = chars;
    if (e->kind == ATX_KIND_FILE) {
        const char *dot = strrchr(base, '.');
        if (dot && dot != base) {
            glong prefix = g_utf8_strlen(base, (gssize)(dot - base));
            if (prefix > 0) sel_end = prefix;
        }
    }
    gtk_editable_select_region(GTK_EDITABLE(v->rename_entry), 0,
                               (gint)sel_end);
    gtk_widget_grab_focus(v->rename_entry);
    view_scroll_to_index(v, idx);
}

bool atx_file_view_is_renaming(AtxFileView *v) {
    return v && v->renaming;
}

void atx_file_view_set_listing(AtxFileView *v, AtxDirListing *listing) {
    if (!v) {
        if (listing) atx_dir_listing_free(listing);
        return;
    }
    bool same_path = v->has_listing && listing && v->listing.path &&
                     listing->path &&
                     strcmp(v->listing.path, listing->path) == 0;
    view_rename_hide(v);
    view_hover_reset(v);
    view_clear_drop(v, false);
    g_clear_pointer(&v->drop_pending_dest, g_free);
    v->extra_hover_section = -1;
    v->extra_hover_idx = -1;
    v->extra_sel_section = -1;
    v->extra_sel_idx = -1;
    if (v->has_listing) atx_dir_listing_free(&v->listing);
    memset(&v->listing, 0, sizeof v->listing);
    v->has_listing = false;
    g_clear_pointer(&v->listing_path, g_free);
    if (!listing) {
        v->loading = false;
        view_sync_loading_timer(v);
        rebuild_visible(v);
        gtk_widget_queue_draw(v->canvas);
        view_update_layout(v, true);
        return;
    }
    v->listing = *listing;
    memset(listing, 0, sizeof *listing);
    v->has_listing = true;
    v->listing_path = g_strdup(v->listing.path);
    v->loading = false;
    view_sync_loading_timer(v);
    g_clear_pointer(&v->empty_message, g_free);
    rebuild_visible(v);
    prune_selection(v);
    gtk_adjustment_set_value(
        gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(v->scrolled)),
        0);
    view_update_layout(v, true);
    if (!same_path) view_appear_kick(v);
    g_signal_emit(v, signals[SIG_SELECTION_CHANGED], 0);
}

void atx_file_view_set_loading(AtxFileView *v, bool loading) {
    if (!v) return;
    if (v->loading == loading) return;
    v->loading = loading;
    if (loading) {
        v->loading_phase = 0.0;
        view_hover_reset(v);
    }
    view_sync_loading_timer(v);
    if (v->canvas) gtk_widget_queue_draw(v->canvas);
}

bool atx_file_view_is_loading(AtxFileView *v) {
    return v && v->loading;
}

void atx_file_view_set_empty_message(AtxFileView *v, const char *message) {
    if (!v) return;
    g_clear_pointer(&v->empty_message, g_free);
    if (message && message[0]) v->empty_message = g_strdup(message);
    if (v->canvas) gtk_widget_queue_draw(v->canvas);
}

bool atx_file_view_apply_stats(AtxFileView *v, const AtxDirListing *stats) {
    if (!v || !stats || !v->has_listing || !v->listing.path ||
        !stats->path || stats->count != v->listing.count ||
        strcmp(v->listing.path, stats->path) != 0)
        return false;
    bool changed = false;
    for (size_t i = 0; i < stats->count; i++) {
        const AtxEntry *src = &stats->entries[i];
        AtxEntry *dst = &v->listing.entries[i];
        if (!src->stat_loaded) continue;
        dst->stat_loaded = src->stat_loaded;
        dst->stat_ok = src->stat_ok;
        dst->size = src->size;
        dst->mtime_sec = src->mtime_sec;
        dst->mtime_nsec = src->mtime_nsec;
        dst->mode = src->mode;
        dst->ino = src->ino;
        dst->dev = src->dev;
        dst->nlink = src->nlink;
        dst->uid = src->uid;
        dst->gid = src->gid;
        if (!dst->kind_known && src->kind_known) {
            dst->kind = src->kind;
            dst->kind_known = true;
        }
        changed = true;
    }
    if (changed) {
        gtk_widget_queue_draw(v->canvas);
        gtk_widget_queue_draw(v->header);
        g_signal_emit(v, signals[SIG_SELECTION_CHANGED], 0);
    }
    return true;
}

void atx_file_view_listing_updated(AtxFileView *v) {
    if (!v) return;
    if (v->canvas) gtk_widget_queue_draw(v->canvas);
    if (v->header) gtk_widget_queue_draw(v->header);
    g_signal_emit(v, signals[SIG_SELECTION_CHANGED], 0);
}

void atx_file_view_selection_summary(AtxFileView *v, size_t *count_out,
                                     uint64_t *bytes_out, bool *complete_out) {
    size_t count = 0;
    uint64_t bytes = 0;
    bool complete = true;
    if (v && v->has_listing && v->selected) {
        for (size_t i = 0; i < v->nvis; i++) {
            const AtxEntry *e = &v->listing.entries[v->visible[i]];
            if (!name_is_selected(v, e->name)) continue;
            count++;
            if (e->kind == ATX_KIND_DIR) continue;
            if (!e->stat_loaded) {
                complete = false;
                continue;
            }
            if (e->stat_ok && e->kind == ATX_KIND_FILE) bytes += e->size;
        }
    }
    if (count_out) *count_out = count;
    if (bytes_out) *bytes_out = bytes;
    if (complete_out) *complete_out = complete;
}

const AtxDirListing *atx_file_view_get_listing(AtxFileView *v) {
    return v && v->has_listing ? &v->listing : NULL;
}

const char *atx_file_view_get_path(AtxFileView *v) {
    return v ? v->listing_path : NULL;
}

void atx_file_view_set_descriptions(AtxFileView *v,
                                    AtxDescriptionStore *store) {
    if (!v) return;
    v->descs = store;
    if (v->canvas) gtk_widget_queue_draw(v->canvas);
}

void atx_file_view_set_pins(AtxFileView *v, AtxPinStore *store) {
    if (!v) return;
    v->pins = store;
    rebuild_visible(v);
    prune_selection(v);
    view_update_layout(v, true);
    g_signal_emit(v, signals[SIG_SELECTION_CHANGED], 0);
}

void atx_file_view_refresh_pins(AtxFileView *v) {
    if (!v) return;
    view_hover_reset(v);
    rebuild_visible(v);
    prune_selection(v);
    view_update_layout(v, true);
    g_signal_emit(v, signals[SIG_SELECTION_CHANGED], 0);
}

void atx_file_view_set_favorites(AtxFileView *v, AtxFavoriteStore *store) {
    if (!v) return;
    v->favorites = store;
    view_extras_changed(v);
}

void atx_file_view_set_recent(AtxFileView *v, AtxRecentStore *store) {
    if (!v) return;
    v->recent = store;
    view_extras_changed(v);
}

void atx_file_view_set_home_dir(AtxFileView *v, const char *home) {
    if (!v) return;
    g_free(v->home_dir);
    v->home_dir = g_strdup(home ? home : "");
    view_extras_changed(v);
}

void atx_file_view_refresh_quick_lists(AtxFileView *v) {
    if (!v) return;
    view_extras_changed(v);
}

void atx_file_view_refresh(AtxFileView *v) {
    if (!v) return;
    if (v->canvas) gtk_widget_queue_draw(v->canvas);
    if (v->header) gtk_widget_queue_draw(v->header);
}

void atx_file_view_set_view_mode(AtxFileView *v, AtxViewMode mode) {
    if (!v) return;
    if (v->quick_access) mode = ATX_VIEW_GRID;
    view_rename_hide(v);
    view_hover_reset(v);
    bool changed = v->mode != mode;
    v->mode = mode;
    gtk_widget_set_visible(v->header, mode != ATX_VIEW_GRID);
    view_update_layout(v, true);
    if (changed && v->has_listing) view_appear_kick(v);
    gtk_widget_queue_draw(v->header);
}

void atx_file_view_set_icon_size(AtxFileView *v, int px) {
    if (!v) return;
    if (px < GRID_ICON_MIN) px = GRID_ICON_MIN;
    if (px > GRID_ICON_MAX) px = GRID_ICON_MAX;
    if (v->icon_size == px) return;
    v->icon_size = px;
    view_update_layout(v, true);
    gtk_widget_queue_draw(v->header);
}

void atx_file_view_set_density(AtxFileView *v, AtxDensity density) {
    if (!v) return;
    if (density != ATX_DENSITY_COMPACT &&
        density != ATX_DENSITY_COMFORTABLE)
        density = ATX_DENSITY_NORMAL;
    if (v->density == density) return;
    v->density = density;
    view_rename_hide(v);
    view_hover_reset(v);
    view_update_layout(v, true);
    gtk_widget_queue_draw(v->header);
}

AtxViewMode atx_file_view_get_view_mode(AtxFileView *v) {
    return v ? v->mode : ATX_VIEW_GRID;
}

void atx_file_view_set_sort(AtxFileView *v, AtxSortKey key, bool desc) {
    if (!v) return;
    v->sort_key = key;
    v->sort_desc = desc;
    view_update_header(v);
}

size_t atx_file_view_visible_count(AtxFileView *v) {
    return v ? v->nvis : 0;
}

void atx_file_view_set_filter(AtxFileView *v, const char *pattern) {
    if (!v) return;
    view_rename_hide(v);
    view_hover_reset(v);
    g_free(v->filter);
    v->filter = g_strdup(pattern ? pattern : "");
    rebuild_visible(v);
    prune_selection(v);
    view_update_layout(v, true);
    g_signal_emit(v, signals[SIG_SELECTION_CHANGED], 0);
}

void atx_file_view_set_quick_access(AtxFileView *v, bool quick) {
    if (!v || v->quick_access == quick) return;
    view_rename_hide(v);
    view_hover_reset(v);
    v->quick_access = quick;
    if (quick) {
        /* Home/Main Menu always uses the grid tile layout. */
        v->mode = ATX_VIEW_GRID;
        gtk_widget_set_visible(v->header, FALSE);
    }
    v->extra_hover_section = -1;
    v->extra_hover_idx = -1;
    v->extra_sel_section = -1;
    v->extra_sel_idx = -1;
    view_rebuild_extras(v);
    rebuild_visible(v);
    prune_selection(v);
    view_update_layout(v, true);
    g_signal_emit(v, signals[SIG_SELECTION_CHANGED], 0);
}

char **atx_file_view_get_selected_paths(AtxFileView *v, size_t *count_out) {
    if (count_out) *count_out = 0;
    if (!v || !v->has_listing) {
        char **empty = g_new0(char *, 1);
        return empty;
    }
    char **out = g_new0(char *, v->nvis + 1);
    size_t n = 0;
    for (size_t i = 0; i < v->nvis; i++) {
        const AtxEntry *e = &v->listing.entries[v->visible[i]];
        if (name_is_selected(v, e->name)) {
            char *p = atx_path_join(v->listing_path, e->name, NULL);
            if (p) out[n++] = p;
        }
    }
    if (count_out) *count_out = n;
    return out;
}

void atx_file_view_select_path(AtxFileView *v, const char *path) {
    if (!v || !path || !v->has_listing) return;
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    for (size_t i = 0; i < v->nvis; i++) {
        if (strcmp(v->listing.entries[v->visible[i]].name, base) == 0) {
            view_set_focus_visible(v, (long)i, false, false);
            view_scroll_to_index(v, (long)i);
            return;
        }
    }
}

void atx_file_view_clear_selection(AtxFileView *v) {
    if (!v) return;
    bool had = v->selected && g_hash_table_size(v->selected) > 0;
    g_hash_table_remove_all(v->selected);
    g_clear_pointer(&v->focus_name, g_free);
    v->anchor = -1;
    if (had) g_signal_emit(v, signals[SIG_SELECTION_CHANGED], 0);
    gtk_widget_queue_draw(v->canvas);
}

void atx_file_view_select_all(AtxFileView *v) {
    if (!v || !v->selected) return;
    g_hash_table_remove_all(v->selected);
    for (size_t i = 0; i < v->nvis; i++) {
        const AtxEntry *e = &v->listing.entries[v->visible[i]];
        g_hash_table_add(v->selected, g_strdup(e->name));
    }
    v->anchor = 0;
    if (v->nvis > 0) {
        const AtxEntry *e = &v->listing.entries[v->visible[0]];
        g_free(v->focus_name);
        v->focus_name = g_strdup(e->name);
    }
    g_signal_emit(v, signals[SIG_SELECTION_CHANGED], 0);
    gtk_widget_queue_draw(v->canvas);
}

void atx_file_view_focus_first(AtxFileView *v) {
    if (!v || v->nvis == 0) return;
    view_set_focus_visible(v, 0, false, false);
}

static void atx_file_view_finalize(GObject *obj) {
    AtxFileView *v = ATX_FILE_VIEW(obj);
    if (v->has_listing) atx_dir_listing_free(&v->listing);
    free(v->visible);
    g_clear_pointer(&v->listing_path, g_free);
    g_clear_pointer(&v->selected, g_hash_table_destroy);
    g_clear_pointer(&v->focus_name, g_free);
    g_clear_pointer(&v->filter, g_free);
    g_clear_pointer(&v->home_dir, g_free);
    view_extra_list_free(&v->fav_list);
    view_extra_list_free(&v->rec_list);
    g_clear_pointer(&v->layout, g_object_unref);
    g_clear_pointer(&v->layout_small, g_object_unref);
    g_clear_pointer(&v->layout_title, g_object_unref);
    g_clear_pointer(&v->icons, g_hash_table_destroy);
    g_clear_object(&v->icon_theme);
    g_clear_pointer(&v->rename_old_path, g_free);
    view_clear_drag_paths(v);
    view_clear_drop(v, false);
    g_clear_pointer(&v->drop_pending_dest, g_free);
    g_clear_pointer(&v->empty_message, g_free);
    view_hover_timer_stop(v);
    view_loading_timer_stop(v);
    view_appear_timer_stop(v);
    G_OBJECT_CLASS(atx_file_view_parent_class)->finalize(obj);
}

static void atx_file_view_init(AtxFileView *v) {
    gtk_orientable_set_orientation(GTK_ORIENTABLE(v), GTK_ORIENTATION_VERTICAL);
    v->mode = ATX_VIEW_GRID;
    v->icon_size = GRID_ICON_DEFAULT;
    v->density = ATX_DENSITY_NORMAL;
    v->sort_key = ATX_SORT_NAME;
    v->anchor = -1;
    v->hover_idx = -1;
    v->extra_hover_section = -1;
    v->extra_hover_idx = -1;
    v->extra_sel_section = -1;
    v->extra_sel_idx = -1;
    v->hover_prev_valid = false;
    v->hover_timer = 0;
    v->drop_idx = -1;
    v->drop_extra_section = -1;
    v->drop_extra_idx = -1;
    v->loading = false;
    v->load_timer = 0;
    v->empty_message = NULL;
    v->appear_a = 1.0;
    v->appear_timer = 0;
    v->selected = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    v->layout = gtk_widget_create_pango_layout(GTK_WIDGET(v), NULL);
    v->layout_small = gtk_widget_create_pango_layout(GTK_WIDGET(v), NULL);
    v->layout_title = gtk_widget_create_pango_layout(GTK_WIDGET(v), NULL);
    {
        PangoAttrList *attrs = pango_attr_list_new();
        pango_attr_list_insert(attrs, pango_attr_scale_new(0.84));
        pango_layout_set_attributes(v->layout_small, attrs);
        pango_attr_list_unref(attrs);
    }
    {
        PangoAttrList *attrs = pango_attr_list_new();
        pango_attr_list_insert(attrs, pango_attr_scale_new(1.02));
        pango_attr_list_insert(attrs,
                               pango_attr_weight_new(PANGO_WEIGHT_SEMIBOLD));
        pango_layout_set_attributes(v->layout_title, attrs);
        pango_attr_list_unref(attrs);
    }

    v->header = gtk_drawing_area_new();
    gtk_widget_set_size_request(v->header, -1, HEADER_H);
    gtk_widget_add_events(v->header, GDK_BUTTON_PRESS_MASK);
    g_signal_connect(v->header, "draw", G_CALLBACK(view_draw_header), v);
    g_signal_connect(v->header, "button-press-event",
                     G_CALLBACK(view_header_press), v);
    gtk_box_pack_start(GTK_BOX(v), v->header, FALSE, FALSE, 0);

    v->scrolled = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(v->scrolled),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(v->scrolled, TRUE);

    v->overlay = gtk_overlay_new();
    v->canvas = gtk_drawing_area_new();
    gtk_widget_set_can_focus(v->canvas, TRUE);
    gtk_widget_add_events(v->canvas,
                          GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                              GDK_KEY_PRESS_MASK | GDK_SCROLL_MASK |
                              GDK_SMOOTH_SCROLL_MASK |
                              GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK);
    gtk_drag_source_set(v->canvas, 0, view_drag_targets,
                        G_N_ELEMENTS(view_drag_targets),
                        GDK_ACTION_MOVE | GDK_ACTION_COPY);
    g_signal_connect(v->canvas, "draw", G_CALLBACK(view_draw_canvas), v);
    g_signal_connect(v->canvas, "button-press-event",
                     G_CALLBACK(view_button_press), v);
    g_signal_connect(v->canvas, "key-press-event", G_CALLBACK(view_key_press),
                     v);
    g_signal_connect(v->canvas, "scroll-event", G_CALLBACK(view_scroll_event),
                     v);
    g_signal_connect(v->canvas, "size-allocate",
                     G_CALLBACK(view_canvas_allocate), v);
    g_signal_connect(v->canvas, "motion-notify-event",
                     G_CALLBACK(view_motion_notify), v);
    g_signal_connect(v->canvas, "button-release-event",
                     G_CALLBACK(view_button_release), v);
    g_signal_connect(v->canvas, "drag-data-get",
                     G_CALLBACK(view_drag_data_get), v);
    g_signal_connect(v->canvas, "drag-end", G_CALLBACK(view_drag_end), v);
    gtk_drag_dest_set(v->canvas, 0, view_drop_targets,
                      G_N_ELEMENTS(view_drop_targets),
                      GDK_ACTION_COPY | GDK_ACTION_MOVE);
    g_signal_connect(v->canvas, "drag-motion", G_CALLBACK(view_drag_motion),
                     v);
    g_signal_connect(v->canvas, "drag-leave", G_CALLBACK(view_drag_leave), v);
    g_signal_connect(v->canvas, "drag-drop", G_CALLBACK(view_drag_drop), v);
    g_signal_connect(v->canvas, "drag-data-received",
                     G_CALLBACK(view_drag_data_received), v);
    g_signal_connect(v->canvas, "leave-notify-event",
                     G_CALLBACK(view_leave_notify), v);
    gtk_container_add(GTK_CONTAINER(v->overlay), v->canvas);

    v->rename_entry = gtk_entry_new();
    gtk_widget_set_halign(v->rename_entry, GTK_ALIGN_START);
    gtk_widget_set_valign(v->rename_entry, GTK_ALIGN_START);
    gtk_widget_set_no_show_all(v->rename_entry, TRUE);
    gtk_widget_set_visible(v->rename_entry, FALSE);
    g_signal_connect(v->rename_entry, "activate",
                     G_CALLBACK(view_rename_activate), v);
    g_signal_connect(v->rename_entry, "focus-out-event",
                     G_CALLBACK(view_rename_focus_out), v);
    g_signal_connect(v->rename_entry, "key-press-event",
                     G_CALLBACK(view_rename_key), v);
    gtk_overlay_add_overlay(GTK_OVERLAY(v->overlay), v->rename_entry);
    gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(v->overlay),
                                         v->rename_entry, FALSE);

    gtk_container_add(GTK_CONTAINER(v->scrolled), v->overlay);
    gtk_box_pack_start(GTK_BOX(v), v->scrolled, TRUE, TRUE, 0);
}

static void atx_file_view_class_init(AtxFileViewClass *klass) {
    GObjectClass *object_class = G_OBJECT_CLASS(klass);
    object_class->finalize = atx_file_view_finalize;
    signals[SIG_ACTIVATE] =
        g_signal_new("activate", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST,
                     0, NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_STRING);
    signals[SIG_SELECTION_CHANGED] =
        g_signal_new("selection-changed", G_TYPE_FROM_CLASS(klass),
                     G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
    signals[SIG_SORT_CHANGED] =
        g_signal_new("sort-changed", G_TYPE_FROM_CLASS(klass),
                     G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 1,
                     G_TYPE_INT);
    signals[SIG_CONTEXT_MENU] =
        g_signal_new("context-menu", G_TYPE_FROM_CLASS(klass),
                     G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 3,
                     G_TYPE_STRING, G_TYPE_DOUBLE, G_TYPE_DOUBLE);
    signals[SIG_RENAME_COMMITTED] =
        g_signal_new("rename-committed", G_TYPE_FROM_CLASS(klass),
                     G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 2,
                     G_TYPE_STRING, G_TYPE_STRING);
    signals[SIG_PIN_CLICKED] =
        g_signal_new("pin-clicked", G_TYPE_FROM_CLASS(klass),
                     G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 1,
                     G_TYPE_STRING);
    signals[SIG_EXTRA_CONTEXT_MENU] =
        g_signal_new("extra-context-menu", G_TYPE_FROM_CLASS(klass),
                     G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 4,
                     G_TYPE_STRING, G_TYPE_INT, G_TYPE_DOUBLE, G_TYPE_DOUBLE);
    signals[SIG_PATHS_DROPPED] =
        g_signal_new("paths-dropped", G_TYPE_FROM_CLASS(klass),
                     G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 3,
                     G_TYPE_STRV, G_TYPE_STRING, G_TYPE_BOOLEAN);
}

GtkWidget *atx_file_view_new(void) {
    return g_object_new(ATX_TYPE_FILE_VIEW, NULL);
}
