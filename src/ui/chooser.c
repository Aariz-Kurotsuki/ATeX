#define _DEFAULT_SOURCE
#include "ui/chooser.h"

#include <dirent.h>
#include <string.h>
#include <sys/stat.h>

#include <gdk/gdk.h>
#ifdef GDK_WINDOWING_WAYLAND
#include <gdk/gdkwayland.h>
#endif

#include "core/error.h"
#include "fs/scan.h"
#include "model/foldericons.h"
#include "model/places.h"
#include "ui/debug.h"
#include "ui/fileview.h"

typedef struct {
    guint gen;
    char *path;
    AtxListOptions opts;
} ChScanJob;

typedef struct {
    guint gen;
    bool ok;
    AtxDirListing listing;
    AtxError err;
} ChScanResult;

typedef struct {
    const AtxDirs *dirs;
    AtxConfig cfg;
    AtxChooserMode mode;
    char *home;
    GtkWidget *dialog;
    GtkWidget *view;
    GtkWidget *path_entry;
    GtkWidget *sugg_popover;
    GtkWidget *sugg_list;
    GtkWidget *sidebar;
    GtkWidget *status_label;
    GtkWidget *back_btn;
    GtkWidget *fwd_btn;
    GtkWidget *up_btn;
    GtkWidget *name_entry;
    AtxPlaces places;
    char *current;
    char *pending_select;
    char *accepted_path;
    GPtrArray *history;
    int hist_idx;
    guint gen;
    bool destroying;
    bool multiple;
    bool suppress_sugg;
    gint refs;
} Chooser;

static Chooser *active_chooser = NULL;

static void ch_sugg_hide(Chooser *ch);

static void chooser_ref(Chooser *ch) {
    if (ch) g_atomic_int_inc(&ch->refs);
}

static void chooser_unref(Chooser *ch) {
    if (!ch) return;
    if (!g_atomic_int_dec_and_test(&ch->refs)) return;
    atx_places_free(&ch->places);
    if (ch->history) g_ptr_array_free(ch->history, TRUE);
    g_free(ch->current);
    g_free(ch->pending_select);
    g_free(ch->accepted_path);
    g_free(ch->home);
    g_free(ch);
}

static void ch_scan_result_free(gpointer p) {
    ChScanResult *r = p;
    if (!r) return;
    atx_dir_listing_free(&r->listing);
    g_free(r);
}

static void ch_scan_job_free(gpointer p) {
    ChScanJob *j = p;
    if (!j) return;
    g_free(j->path);
    g_free(j);
}

static bool ch_is_dir(const char *path) {
    struct stat st;
    return path && path[0] && stat(path, &st) == 0 && S_ISDIR(st.st_mode) &&
           access(path, R_OK | X_OK) == 0;
}

static const char *ch_place_icon(const AtxPlace *p) {
    if (!p) return "folder-symbolic";
    if (p->kind == ATX_PLACE_HOME) return "user-home-symbolic";
    if (p->kind == ATX_PLACE_TRASH) return "user-trash-symbolic";
    if (p->kind == ATX_PLACE_ROOT) return "drive-harddisk-symbolic";
    if (p->kind == ATX_PLACE_MOUNT) return "drive-removable-media-symbolic";
    if (p->kind == ATX_PLACE_XDG) {
        const char *mapped = atx_folder_symbolic_icon_for_name(p->label);
        if (mapped) return mapped;
        const char *label = p->label ? p->label : "";
        if (strstr(label, "Desktop")) return "user-desktop-symbolic";
        if (strstr(label, "Download")) return "folder-download-symbolic";
        if (strstr(label, "Document")) return "folder-documents-symbolic";
        if (strstr(label, "Picture")) return "folder-pictures-symbolic";
        if (strstr(label, "Music")) return "folder-music-symbolic";
        if (strstr(label, "Video")) return "folder-videos-symbolic";
    }
    return "folder-symbolic";
}

static bool ch_valid_save_name(const char *name) {
    if (!name) return false;
    while (*name == ' ' || *name == '\t') name++;
    size_t len = strlen(name);
    while (len > 0 && (name[len - 1] == ' ' || name[len - 1] == '\t')) len--;
    if (len == 0) return false;
    if ((len == 1 && name[0] == '.') ||
        (len == 2 && name[0] == '.' && name[1] == '.'))
        return false;
    for (size_t i = 0; i < len; i++) {
        if (name[i] == '/' || name[i] == '\0') return false;
    }
    return true;
}

static void ch_update_buttons(Chooser *ch) {
    if (!ch || ch->destroying || !ch->dialog) return;
    size_t n = 0;
    char **paths = atx_file_view_get_selected_paths(ATX_FILE_VIEW(ch->view), &n);
    bool valid = false;
    char line[512];
    line[0] = '\0';
    if (ch->mode == ATX_CHOOSER_SAVE) {
        const char *name = ch->name_entry
                               ? gtk_entry_get_text(GTK_ENTRY(ch->name_entry))
                               : "";
        valid = ch->current && ch_is_dir(ch->current) &&
                ch_valid_save_name(name);
        const AtxDirListing *l =
            atx_file_view_get_listing(ATX_FILE_VIEW(ch->view));
        size_t total = l ? l->count : 0;
        const char *base =
            ch->current ? strrchr(ch->current, '/') : NULL;
        base = (base && base[1]) ? base + 1 : (ch->current ? ch->current : "");
        snprintf(line, sizeof line, "Save in %s  \xc2\xb7  %zu item%s", base,
                 total, total == 1 ? "" : "s");
    } else if (ch->mode == ATX_CHOOSER_FOLDER) {
        if (n == 1 && paths[0] && ch_is_dir(paths[0])) {
            const char *base = strrchr(paths[0], '/');
            base = (base && base[1]) ? base + 1 : paths[0];
            snprintf(line, sizeof line, "Folder: %s", base);
            valid = true;
        } else if (n == 1 && paths[0]) {
            snprintf(line, sizeof line, "Please choose a folder");
        } else if (n > 1) {
            snprintf(line, sizeof line, "Please choose one folder");
        } else {
            const AtxDirListing *l =
                atx_file_view_get_listing(ATX_FILE_VIEW(ch->view));
            size_t total = l ? l->count : 0;
            snprintf(line, sizeof line, "%zu item%s", total,
                     total == 1 ? "" : "s");
            valid = ch->current && ch_is_dir(ch->current);
        }
    } else {
        size_t files = 0;
        const char *first_file = NULL;
        for (size_t i = 0; i < n; i++) {
            if (paths[i] && !ch_is_dir(paths[i])) {
                if (!first_file) first_file = paths[i];
                files++;
            }
        }
        if (files == 1 && n == 1 && first_file) {
            const char *base = strrchr(first_file, '/');
            base = (base && base[1]) ? base + 1 : first_file;
            snprintf(line, sizeof line, "File: %s", base);
            valid = true;
        } else if (files > 0) {
            snprintf(line, sizeof line, "%zu files selected", files);
            valid = ch->multiple || files == 1;
            if (!ch->multiple && files > 1)
                snprintf(line, sizeof line, "Select one file");
        } else if (n == 1 && paths[0]) {
            const char *base = strrchr(paths[0], '/');
            base = (base && base[1]) ? base + 1 : paths[0];
            snprintf(line, sizeof line, "Folder: %s", base);
        } else {
            const AtxDirListing *l =
                atx_file_view_get_listing(ATX_FILE_VIEW(ch->view));
            size_t total = l ? l->count : 0;
            snprintf(line, sizeof line, "%zu item%s", total,
                     total == 1 ? "" : "s");
        }
    }
    gtk_dialog_set_response_sensitive(GTK_DIALOG(ch->dialog),
                                      GTK_RESPONSE_ACCEPT, valid);
    if (ch->status_label)
        gtk_label_set_text(GTK_LABEL(ch->status_label), line);
    g_strfreev(paths);
}

static void ch_sync_sidebar(Chooser *ch) {
    if (!ch || ch->destroying || !ch->sidebar) return;
    GList *rows = gtk_container_get_children(GTK_CONTAINER(ch->sidebar));
    GtkListBoxRow *match = NULL;
    for (GList *l = rows; l; l = l->next) {
        GtkWidget *row = GTK_WIDGET(l->data);
        const char *path = g_object_get_data(G_OBJECT(row), "atx-path");
        if (path && ch->current && strcmp(path, ch->current) == 0) {
            match = GTK_LIST_BOX_ROW(row);
            break;
        }
    }
    g_list_free(rows);
    if (match)
        gtk_list_box_select_row(GTK_LIST_BOX(ch->sidebar), match);
    else
        gtk_list_box_unselect_all(GTK_LIST_BOX(ch->sidebar));
}

static void ch_update_nav(Chooser *ch) {
    if (!ch || ch->destroying) return;
    if (ch->back_btn)
        gtk_widget_set_sensitive(ch->back_btn, ch->hist_idx > 0);
    if (ch->fwd_btn)
        gtk_widget_set_sensitive(
            ch->fwd_btn,
            ch->history && ch->hist_idx + 1 < (int)ch->history->len);
    bool root = ch->current && strcmp(ch->current, "/") == 0;
    if (ch->up_btn) gtk_widget_set_sensitive(ch->up_btn, ch->current && !root);
}

static void ch_scan_done(GObject *source, GAsyncResult *res, gpointer data) {
    (void)source;
    Chooser *ch = data;
    ChScanResult *r = g_task_propagate_pointer(G_TASK(res), NULL);
    if (r && ch) {
        if (!ch->destroying && r->gen == ch->gen && ch->view) {
            if (r->ok) {
                atx_file_view_set_loading(ATX_FILE_VIEW(ch->view), false);
                atx_file_view_set_empty_message(ATX_FILE_VIEW(ch->view), NULL);
                atx_file_view_set_listing(ATX_FILE_VIEW(ch->view),
                                          &r->listing);
                if (ch->pending_select) {
                    atx_file_view_select_path(ATX_FILE_VIEW(ch->view),
                                              ch->pending_select);
                    g_clear_pointer(&ch->pending_select, g_free);
                }
                ch_update_buttons(ch);
            } else {
                atx_file_view_set_loading(ATX_FILE_VIEW(ch->view), false);
                atx_file_view_set_listing(ATX_FILE_VIEW(ch->view), NULL);
                atx_file_view_set_empty_message(
                    ATX_FILE_VIEW(ch->view),
                    r->err.message[0] ? r->err.message
                                      : "Cannot open this folder");
                if (ch->status_label)
                    gtk_label_set_text(GTK_LABEL(ch->status_label),
                                       "Cannot open this folder");
                gtk_dialog_set_response_sensitive(GTK_DIALOG(ch->dialog),
                                                  GTK_RESPONSE_ACCEPT, FALSE);
            }
        }
    }
    ch_scan_result_free(r);
    chooser_unref(ch);
}

static void ch_scan_thread(GTask *task, gpointer source, gpointer task_data,
                           GCancellable *cancellable) {
    (void)source;
    (void)cancellable;
    ChScanJob *job = task_data;
    ChScanResult *r = g_new0(ChScanResult, 1);
    r->gen = job->gen;
    atx_error_clear(&r->err);
    r->ok = atx_dir_scan(job->path, &job->opts, &r->listing, &r->err) == 0;
    if (r->ok) (void)atx_dir_listing_load_stats(&r->listing);
    g_task_return_pointer(task, r, ch_scan_result_free);
}

static void ch_scan_start(Chooser *ch) {
    if (!ch || ch->destroying || !ch->current) return;
    guint gen = ++ch->gen;
    atx_file_view_set_listing(ATX_FILE_VIEW(ch->view), NULL);
    atx_file_view_set_empty_message(ATX_FILE_VIEW(ch->view), NULL);
    atx_file_view_set_loading(ATX_FILE_VIEW(ch->view), true);
    if (ch->status_label)
        gtk_label_set_text(GTK_LABEL(ch->status_label), "Loading folder\xe2\x80\xa6");
    gtk_dialog_set_response_sensitive(GTK_DIALOG(ch->dialog),
                                      GTK_RESPONSE_ACCEPT, FALSE);
    ChScanJob *job = g_new0(ChScanJob, 1);
    job->gen = gen;
    job->path = g_strdup(ch->current);
    atx_list_options_init(&job->opts);
    job->opts.show_hidden = ch->cfg.show_hidden;
    job->opts.sort_key = ch->cfg.sort_key;
    job->opts.sort_descending = ch->cfg.sort_descending;
    GTask *task = g_task_new(NULL, NULL, ch_scan_done, ch);
    chooser_ref(ch);
    g_task_set_task_data(task, job, ch_scan_job_free);
    g_task_run_in_thread(task, ch_scan_thread);
    g_object_unref(task);
}

static void ch_navigate(Chooser *ch, const char *path, bool push_history) {
    if (!ch || ch->destroying || !path || !path[0]) return;
    AtxError err;
    atx_error_clear(&err);
    char *norm = atx_path_normalize(path, &err);
    if (!norm) {
        g_free(norm);
        return;
    }
    if (!ch_is_dir(norm)) {
        if (ch->status_label)
            gtk_label_set_text(GTK_LABEL(ch->status_label),
                               "Not an accessible folder");
        g_free(norm);
        return;
    }
    if (push_history) {
        if (!ch->history) ch->history = g_ptr_array_new_with_free_func(g_free);
        if (ch->hist_idx + 1 < (int)ch->history->len)
            g_ptr_array_set_size(ch->history, (guint)(ch->hist_idx + 1));
        g_ptr_array_add(ch->history, g_strdup(norm));
        ch->hist_idx = (int)ch->history->len - 1;
    }
    g_free(ch->current);
    ch->current = g_strdup(norm);
    g_free(norm);
    g_clear_pointer(&ch->pending_select, g_free);
    if (ch->path_entry) {
        ch->suppress_sugg = true;
        gtk_entry_set_text(GTK_ENTRY(ch->path_entry), ch->current);
        ch->suppress_sugg = false;
        ch_sugg_hide(ch);
    }
    ch_sync_sidebar(ch);
    ch_update_nav(ch);
    ch_scan_start(ch);
}

/* Resolve user-typed text (absolute, relative, or ~) against current folder. */
static char *ch_resolve_input(Chooser *ch, const char *text, AtxError *err) {
    if (!text || !text[0]) return NULL;
    char *expanded = atx_path_expand_home(text, ch->home, err);
    if (!expanded) return NULL;
    char *joined = NULL;
    if (atx_path_is_absolute(expanded)) {
        joined = expanded;
    } else {
        joined = atx_path_join(ch->current ? ch->current : ch->home, expanded,
                               err);
        g_free(expanded);
    }
    if (!joined) return NULL;
    char *norm = atx_path_normalize(joined, err);
    g_free(joined);
    return norm;
}

typedef struct {
    char *display;
    char *path;
    bool is_dir;
} ChSuggestion;

static void ch_sugg_free(gpointer p) {
    ChSuggestion *s = p;
    if (!s) return;
    g_free(s->display);
    g_free(s->path);
    g_free(s);
}

static void ch_sugg_hide(Chooser *ch) {
    if (ch && ch->sugg_popover && gtk_widget_get_visible(ch->sugg_popover))
        gtk_popover_popdown(GTK_POPOVER(ch->sugg_popover));
}

static void ch_sugg_clear(Chooser *ch) {
    if (!ch || !ch->sugg_list) return;
    GList *rows = gtk_container_get_children(GTK_CONTAINER(ch->sugg_list));
    for (GList *l = rows; l; l = l->next)
        gtk_widget_destroy(GTK_WIDGET(l->data));
    g_list_free(rows);
}

static void ch_sugg_row_activated(GtkListBox *box, GtkListBoxRow *row,
                                  gpointer data);

static void ch_sugg_build(Chooser *ch) {
    ch->sugg_popover = gtk_popover_new(ch->path_entry);
    gtk_popover_set_modal(GTK_POPOVER(ch->sugg_popover), FALSE);
    gtk_popover_set_position(GTK_POPOVER(ch->sugg_popover), GTK_POS_BOTTOM);
    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sw),
                                                     TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(sw), 240);
    gtk_widget_set_size_request(sw, 420, -1);
    ch->sugg_list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(ch->sugg_list),
                                    GTK_SELECTION_SINGLE);
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(ch->sugg_list),
                                              TRUE);
    g_signal_connect(ch->sugg_list, "row-activated",
                     G_CALLBACK(ch_sugg_row_activated), ch);
    gtk_container_add(GTK_CONTAINER(sw), ch->sugg_list);
    gtk_container_add(GTK_CONTAINER(ch->sugg_popover), sw);
    gtk_widget_show_all(sw);
}

static bool ch_try_accept(Chooser *ch) {
    if (!ch || ch->destroying || !ch->dialog) return false;
    GtkWidget *accept = gtk_dialog_get_widget_for_response(
        GTK_DIALOG(ch->dialog), GTK_RESPONSE_ACCEPT);
    if (accept && gtk_widget_get_sensitive(accept)) {
        gtk_dialog_response(GTK_DIALOG(ch->dialog), GTK_RESPONSE_ACCEPT);
        return true;
    }
    return false;
}

/* Accept a typed/completed file path. Open mode returns the path directly;
 * Save mode navigates to its parent, fills the name field and confirms. */
static void ch_accept_file_path(Chooser *ch, const char *path) {
    if (!ch || ch->destroying || !ch->dialog || !path || !path[0]) return;
    if (ch->mode == ATX_CHOOSER_FILE) {
        g_free(ch->accepted_path);
        ch->accepted_path = g_strdup(path);
        gtk_dialog_response(GTK_DIALOG(ch->dialog), GTK_RESPONSE_ACCEPT);
        return;
    }
    if (ch->mode == ATX_CHOOSER_SAVE) {
        AtxError err;
        atx_error_clear(&err);
        char *dir = atx_path_dirname_dup(path, &err);
        char *base = atx_path_basename_dup(path, &err);
        if (dir && base && ch_is_dir(dir) && ch_valid_save_name(base) &&
            ch->name_entry) {
            ch_navigate(ch, dir, true);
            if (!ch->destroying) {
                gtk_entry_set_text(GTK_ENTRY(ch->name_entry), base);
                ch_update_buttons(ch);
                ch_try_accept(ch);
            }
        } else if (ch->status_label) {
            gtk_label_set_text(GTK_LABEL(ch->status_label),
                               dir && !ch_is_dir(dir) ? "Path not found"
                                                      : "Invalid file name");
        }
        g_free(dir);
        g_free(base);
    }
}

static void ch_sugg_apply_row(Chooser *ch, GtkListBoxRow *row, bool activate) {
    if (!ch || !row || !ch->path_entry) return;
    const char *display = g_object_get_data(G_OBJECT(row), "atx-suggest");
    const char *path = g_object_get_data(G_OBJECT(row), "atx-suggest-path");
    bool is_dir = GPOINTER_TO_INT(
        g_object_get_data(G_OBJECT(row), "atx-suggest-dir")) != 0;
    if (!display || !path) return;
    ch_sugg_hide(ch);
    ch->suppress_sugg = true;
    gtk_entry_set_text(GTK_ENTRY(ch->path_entry), display);
    ch->suppress_sugg = false;
    if (!activate) {
        gtk_widget_grab_focus(ch->path_entry);
        gtk_editable_set_position(GTK_EDITABLE(ch->path_entry), -1);
        return;
    }
    if (is_dir)
        ch_navigate(ch, path, true);
    else
        ch_accept_file_path(ch, path);
}

static void ch_sugg_row_activated(GtkListBox *box, GtkListBoxRow *row,
                                  gpointer data) {
    (void)box;
    ch_sugg_apply_row(data, row, true);
}

static gint ch_sugg_cmp(gconstpointer a, gconstpointer b) {
    const ChSuggestion *sa = *(ChSuggestion *const *)a;
    const ChSuggestion *sb = *(ChSuggestion *const *)b;
    if (sa->is_dir != sb->is_dir) return sa->is_dir ? -1 : 1;
    return g_ascii_strcasecmp(sa->display, sb->display);
}

/* Build suggestions for the typed path under the path entry. Folders and
 * files are both suggested in File/Save modes; Folder mode suggests folders
 * only. Hidden entries appear when the prefix starts with '.' or Show hidden
 * files is enabled. */
static void ch_sugg_update(Chooser *ch, const char *text) {
    if (!ch || ch->destroying || !ch->sugg_popover || !ch->path_entry ||
        !gtk_widget_get_visible(ch->path_entry) || !text || !text[0]) {
        ch_sugg_hide(ch);
        return;
    }
    char *typed_dir = NULL;
    const char *base = "";
    bool absolute = text[0] == '/' || strcmp(text, "~") == 0 ||
                    strncmp(text, "~/", 2) == 0;
    if (strcmp(text, "~") == 0) {
        typed_dir = g_strdup("~/");
        base = "";
    } else {
        const char *slash = strrchr(text, '/');
        if (slash) {
            typed_dir = g_strndup(text, (size_t)(slash - text) + 1);
            base = slash + 1;
        } else {
            typed_dir = g_strdup("");
            base = text;
        }
    }
    char *scan_dir = NULL;
    AtxError err;
    atx_error_clear(&err);
    if (absolute) {
        scan_dir = atx_path_expand_home(typed_dir, ch->home, &err);
    } else if (!typed_dir[0]) {
        scan_dir = g_strdup(ch->current && ch->current[0]
                                ? ch->current
                                : (ch->home ? ch->home : "/"));
    } else {
        const char *base_abs = ch->current && ch->current[0]
                                   ? ch->current
                                   : (ch->home ? ch->home : "/");
        char *rel = g_strdup(typed_dir);
        size_t tl = strlen(rel);
        if (tl > 1 && rel[tl - 1] == '/') rel[tl - 1] = 0;
        scan_dir = g_build_filename(base_abs, rel, NULL);
        g_free(rel);
    }
    if (!scan_dir) {
        g_free(typed_dir);
        ch_sugg_hide(ch);
        return;
    }

    GPtrArray *sugs = g_ptr_array_new_with_free_func(ch_sugg_free);
    DIR *d = opendir(scan_dir);
    if (d) {
        size_t blen = strlen(base);
        bool allow_hidden =
            ch->cfg.show_hidden || (blen > 0 && base[0] == '.');
        size_t examined = 0;
        struct dirent *de;
        while ((de = readdir(d)) != NULL && examined < 4096 &&
               sugs->len < 64) {
            examined++;
            const char *name = de->d_name;
            if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
            if (name[0] == '.' && !allow_hidden) continue;
            if (blen > 0 && g_ascii_strncasecmp(name, base, blen) != 0)
                continue;
            char *full = g_build_filename(scan_dir, name, NULL);
            struct stat st;
            if (!full || stat(full, &st) != 0) {
                g_free(full);
                continue;
            }
            bool is_dir = S_ISDIR(st.st_mode);
            if (!is_dir && !S_ISREG(st.st_mode)) {
                g_free(full);
                continue;
            }
            if (is_dir && access(full, R_OK | X_OK) != 0) {
                g_free(full);
                continue;
            }
            if (ch->mode == ATX_CHOOSER_FOLDER && !is_dir) {
                g_free(full);
                continue;
            }
            ChSuggestion *s = g_new0(ChSuggestion, 1);
            s->display = g_strdup_printf("%s%s%s", typed_dir, name,
                                         is_dir ? "/" : "");
            s->path = full;
            s->is_dir = is_dir;
            g_ptr_array_add(sugs, s);
        }
        closedir(d);
    }
    g_free(scan_dir);
    g_free(typed_dir);

    ch_sugg_clear(ch);
    if (sugs->len == 0) {
        g_ptr_array_free(sugs, TRUE);
        ch_sugg_hide(ch);
        return;
    }
    g_ptr_array_sort(sugs, ch_sugg_cmp);
    guint n = sugs->len > 12 ? 12 : sugs->len;
    for (guint i = 0; i < n; i++) {
        const ChSuggestion *s = g_ptr_array_index(sugs, i);
        GtkWidget *row = gtk_list_box_row_new();
        GtkWidget *lbl = gtk_label_new(s->display);
        gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_MIDDLE);
        gtk_widget_set_margin_start(lbl, 8);
        gtk_widget_set_margin_end(lbl, 8);
        gtk_widget_set_margin_top(lbl, 5);
        gtk_widget_set_margin_bottom(lbl, 5);
        gtk_container_add(GTK_CONTAINER(row), lbl);
        g_object_set_data_full(G_OBJECT(row), "atx-suggest",
                               g_strdup(s->display), g_free);
        g_object_set_data_full(G_OBJECT(row), "atx-suggest-path",
                               g_strdup(s->path), g_free);
        g_object_set_data(G_OBJECT(row), "atx-suggest-dir",
                          GINT_TO_POINTER(s->is_dir ? 1 : 0));
        gtk_widget_show_all(row);
        gtk_container_add(GTK_CONTAINER(ch->sugg_list), row);
    }
    g_ptr_array_free(sugs, TRUE);

    if (!gtk_widget_get_visible(ch->sugg_popover))
        gtk_popover_popup(GTK_POPOVER(ch->sugg_popover));
    else
        gtk_widget_queue_resize(ch->sugg_popover);
    gtk_widget_grab_focus(ch->path_entry);
}

static void ch_sugg_move_selection(Chooser *ch, bool down) {
    if (!ch || !ch->sugg_list) return;
    GList *rows = gtk_container_get_children(GTK_CONTAINER(ch->sugg_list));
    guint n = g_list_length(rows);
    if (n == 0) {
        g_list_free(rows);
        return;
    }
    GtkListBoxRow *sel =
        gtk_list_box_get_selected_row(GTK_LIST_BOX(ch->sugg_list));
    int idx = -1;
    for (guint i = 0; i < n; i++) {
        if (g_list_nth_data(rows, i) == sel) {
            idx = (int)i;
            break;
        }
    }
    int nidx = down ? (idx + 1 < (int)n ? idx + 1 : 0)
                    : (idx <= 0 ? (int)n - 1 : idx - 1);
    gtk_list_box_select_row(GTK_LIST_BOX(ch->sugg_list),
                            GTK_LIST_BOX_ROW(g_list_nth_data(rows,
                                                            (guint)nidx)));
    g_list_free(rows);
}

static GtkListBoxRow *ch_sugg_first_row(Chooser *ch) {
    if (!ch || !ch->sugg_list) return NULL;
    GList *rows = gtk_container_get_children(GTK_CONTAINER(ch->sugg_list));
    GtkListBoxRow *row = rows ? GTK_LIST_BOX_ROW(rows->data) : NULL;
    g_list_free(rows);
    return row;
}

static void ch_path_changed(GtkEntry *entry, gpointer data) {
    Chooser *ch = data;
    if (!ch || ch->destroying) return;
    if (ch->suppress_sugg) {
        ch_sugg_hide(ch);
        return;
    }
    ch_sugg_update(ch, gtk_entry_get_text(entry));
}

static gboolean ch_path_key_press(GtkWidget *widget, GdkEventKey *event,
                                  gpointer data) {
    (void)widget;
    Chooser *ch = data;
    if (!ch || ch->destroying || !event || !ch->sugg_popover) return FALSE;
    bool pop = gtk_widget_get_visible(ch->sugg_popover);
    if (pop && (event->keyval == GDK_KEY_Down || event->keyval == GDK_KEY_Up)) {
        ch_sugg_move_selection(ch, event->keyval == GDK_KEY_Down);
        return TRUE;
    }
    if (pop && event->keyval == GDK_KEY_Tab) {
        GtkListBoxRow *row =
            gtk_list_box_get_selected_row(GTK_LIST_BOX(ch->sugg_list));
        if (!row) row = ch_sugg_first_row(ch);
        if (row) {
            ch_sugg_apply_row(ch, row, false);
            return TRUE;
        }
    }
    if (pop && (event->keyval == GDK_KEY_Return ||
                event->keyval == GDK_KEY_KP_Enter ||
                event->keyval == GDK_KEY_ISO_Enter)) {
        GtkListBoxRow *row =
            gtk_list_box_get_selected_row(GTK_LIST_BOX(ch->sugg_list));
        if (row) {
            ch_sugg_apply_row(ch, row, true);
            return TRUE;
        }
        ch_sugg_hide(ch);
        return FALSE;
    }
    if (pop && event->keyval == GDK_KEY_Escape) {
        ch_sugg_hide(ch);
        return TRUE;
    }
    return FALSE;
}

static gboolean ch_key_press(GtkWidget *widget, GdkEventKey *event,
                             gpointer data) {
    (void)widget;
    Chooser *ch = data;
    if (!ch || ch->destroying || !ch->path_entry || !event) return FALSE;
    guint mods = event->state & gtk_accelerator_get_default_mod_mask();
    bool ctrl = (mods & GDK_CONTROL_MASK) != 0;
    bool entry_focused = gtk_widget_has_focus(ch->path_entry);
    if (ctrl && (event->keyval == GDK_KEY_l || event->keyval == GDK_KEY_L)) {
        gtk_widget_grab_focus(ch->path_entry);
        gtk_editable_select_region(GTK_EDITABLE(ch->path_entry), 0, -1);
        return TRUE;
    }
    if (!ctrl && mods == 0 && event->keyval == GDK_KEY_slash &&
        !entry_focused) {
        gtk_entry_set_text(GTK_ENTRY(ch->path_entry), "/");
        gtk_widget_grab_focus(ch->path_entry);
        gtk_editable_set_position(GTK_EDITABLE(ch->path_entry), -1);
        return TRUE;
    }
    return FALSE;
}

static void ch_path_activate(GtkEntry *entry, gpointer data) {
    (void)entry;
    Chooser *ch = data;
    if (!ch || ch->destroying) return;
    ch_sugg_hide(ch);
    const char *text = gtk_entry_get_text(GTK_ENTRY(ch->path_entry));
    AtxError err;
    atx_error_clear(&err);
    char *abs = ch_resolve_input(ch, text, &err);
    if (!abs) {
        if (ch->status_label)
            gtk_label_set_text(GTK_LABEL(ch->status_label), "Invalid path");
        return;
    }
    struct stat st;
    if (stat(abs, &st) != 0) {
        if (ch->mode == ATX_CHOOSER_SAVE) {
            /* Save mode accepts a new file name in an existing folder. */
            ch_accept_file_path(ch, abs);
            g_free(abs);
            return;
        }
        if (ch->status_label)
            gtk_label_set_text(GTK_LABEL(ch->status_label), "Path not found");
        g_free(abs);
        return;
    }
    if (S_ISDIR(st.st_mode)) {
        ch_navigate(ch, abs, true);
        g_free(abs);
        return;
    }
    if (ch->mode == ATX_CHOOSER_FILE) {
        ch_accept_file_path(ch, abs);
    } else if (ch->mode == ATX_CHOOSER_SAVE) {
        ch_accept_file_path(ch, abs);
    } else if (ch->status_label) {
        gtk_label_set_text(GTK_LABEL(ch->status_label),
                           "Please choose a folder");
    }
    g_free(abs);
}

static void ch_back(GtkButton *btn, gpointer data) {
    (void)btn;
    Chooser *ch = data;
    if (!ch->history || ch->hist_idx <= 0) return;
    ch->hist_idx--;
    const char *path = g_ptr_array_index(ch->history, (guint)ch->hist_idx);
    ch_navigate(ch, path, false);
}

static void ch_forward(GtkButton *btn, gpointer data) {
    (void)btn;
    Chooser *ch = data;
    if (!ch->history || ch->hist_idx + 1 >= (int)ch->history->len) return;
    ch->hist_idx++;
    const char *path = g_ptr_array_index(ch->history, (guint)ch->hist_idx);
    ch_navigate(ch, path, false);
}

static void ch_up(GtkButton *btn, gpointer data) {
    (void)btn;
    Chooser *ch = data;
    if (!ch->current || strcmp(ch->current, "/") == 0) return;
    AtxError err;
    atx_error_clear(&err);
    char *parent = atx_path_dirname_dup(ch->current, &err);
    if (parent) {
        ch_navigate(ch, parent, true);
        g_free(parent);
    }
}

static void ch_refresh(GtkButton *btn, gpointer data) {
    (void)btn;
    Chooser *ch = data;
    if (ch && ch->current) ch_scan_start(ch);
}

static void ch_sidebar_activated(GtkListBox *box, GtkListBoxRow *row,
                                 gpointer data) {
    (void)box;
    Chooser *ch = data;
    if (!row) return;
    const char *path = g_object_get_data(G_OBJECT(row), "atx-path");
    if (path) ch_navigate(ch, path, true);
}

static void ch_view_activate(AtxFileView *view, const char *path,
                             gpointer data) {
    (void)view;
    Chooser *ch = data;
    if (!ch || !path) return;
    struct stat st;
    if (stat(path, &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        ch_navigate(ch, path, true);
        return;
    }
    if (ch->mode == ATX_CHOOSER_SAVE) {
        const char *base = strrchr(path, '/');
        base = base && base[1] ? base + 1 : path;
        if (ch->name_entry) {
            gtk_entry_set_text(GTK_ENTRY(ch->name_entry), base);
            ch_update_buttons(ch);
            ch_try_accept(ch);
        }
        return;
    }
    if (ch->mode == ATX_CHOOSER_FILE) ch_try_accept(ch);
}

static void ch_selection_changed(AtxFileView *view, gpointer data) {
    (void)view;
    ch_update_buttons(data);
}

static GtkWidget *ch_add_place_row(Chooser *ch, const char *label,
                                   const char *icon, const char *path) {
    GtkWidget *row = gtk_list_box_row_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(box), 4);
    GtkWidget *img = gtk_image_new_from_icon_name(icon, GTK_ICON_SIZE_MENU);
    GtkWidget *lbl = gtk_label_new(label);
    gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(box), img, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), lbl, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(row), box);
    gtk_widget_set_tooltip_text(row, path);
    g_object_set_data_full(G_OBJECT(row), "atx-path", g_strdup(path), g_free);
    gtk_container_add(GTK_CONTAINER(ch->sidebar), row);
    return row;
}

static GtkWidget *ch_icon_button(const char *icon, const char *tip,
                                 GCallback cb, Chooser *ch) {
    GtkWidget *btn = gtk_button_new_from_icon_name(icon, GTK_ICON_SIZE_MENU);
    gtk_button_set_relief(GTK_BUTTON(btn), GTK_RELIEF_NONE);
    gtk_widget_set_tooltip_text(btn, tip);
    g_signal_connect(btn, "clicked", cb, ch);
    return btn;
}

static void ch_on_dialog_destroy(GtkWidget *widget, gpointer data) {
    (void)widget;
    Chooser *ch = data;
    if (!ch) return;
    ch->destroying = true;
    ch->gen++;
    ch->dialog = NULL;
    ch->view = NULL;
    ch->path_entry = NULL;
    ch->sugg_popover = NULL;
    ch->sugg_list = NULL;
    ch->sidebar = NULL;
    ch->status_label = NULL;
    ch->back_btn = NULL;
    ch->fwd_btn = NULL;
    ch->up_btn = NULL;
    ch->name_entry = NULL;
}

static void ch_name_changed(GtkEditable *editable, gpointer data) {
    (void)editable;
    ch_update_buttons(data);
}

static void ch_name_activate(GtkEntry *entry, gpointer data) {
    (void)entry;
    Chooser *ch = data;
    if (!ch || ch->destroying || !ch->dialog) return;
    GtkWidget *accept = gtk_dialog_get_widget_for_response(
        GTK_DIALOG(ch->dialog), GTK_RESPONSE_ACCEPT);
    if (accept && gtk_widget_get_sensitive(accept))
        gtk_dialog_response(GTK_DIALOG(ch->dialog), GTK_RESPONSE_ACCEPT);
}

static char **ch_collect_paths(Chooser *ch) {
    if (!ch || ch->destroying || !ch->view) return NULL;
    char **out = NULL;
    size_t count = 0;
    if (ch->mode == ATX_CHOOSER_SAVE) {
        const char *raw = ch->name_entry
                              ? gtk_entry_get_text(GTK_ENTRY(ch->name_entry))
                              : "";
        char *name = g_strdup(raw ? raw : "");
        char *start = name;
        if (name) {
            size_t len = strlen(name);
            while (len > 0 && (name[len - 1] == ' ' || name[len - 1] == '\t'))
                name[--len] = '\0';
            while (*start == ' ' || *start == '\t') start++;
        }
        if (name && ch_valid_save_name(start)) {
            AtxError err;
            atx_error_clear(&err);
            char *joined = ch->current && ch_is_dir(ch->current)
                               ? atx_path_join(ch->current, start, &err)
                               : NULL;
            if (joined) {
                char *norm = atx_path_normalize(joined, &err);
                g_free(joined);
                if (norm) {
                    out = g_new0(char *, 2);
                    out[0] = norm;
                    count = 1;
                }
            }
        }
        g_free(name);
        (void)count;
        return out;
    }
    if (ch->mode == ATX_CHOOSER_FILE && ch->accepted_path &&
        ch->accepted_path[0] && !ch_is_dir(ch->accepted_path)) {
        out = g_new0(char *, 2);
        out[0] = g_strdup(ch->accepted_path);
        return out;
    }
    size_t n = 0;
    char **sel = atx_file_view_get_selected_paths(ATX_FILE_VIEW(ch->view), &n);
    GPtrArray *arr = g_ptr_array_new();
    if (ch->mode == ATX_CHOOSER_FOLDER) {
        if (n == 1 && sel[0] && ch_is_dir(sel[0]))
            g_ptr_array_add(arr, g_strdup(sel[0]));
        else if (n == 0 && ch->current && ch_is_dir(ch->current))
            g_ptr_array_add(arr, g_strdup(ch->current));
    } else {
        for (size_t i = 0; i < n; i++) {
            if (sel[i] && !ch_is_dir(sel[i]))
                g_ptr_array_add(arr, g_strdup(sel[i]));
        }
        if (!ch->multiple && arr->len > 1) g_ptr_array_set_size(arr, 0);
    }
    g_strfreev(sel);
    if (arr->len == 0) {
        g_ptr_array_free(arr, TRUE);
        return NULL;
    }
    out = g_new0(char *, arr->len + 1);
    for (guint i = 0; i < arr->len; i++)
        out[i] = g_strdup(g_ptr_array_index(arr, i));
    g_ptr_array_free(arr, TRUE);
    return out;
}

/* Keep the chooser distinguishable from the main file manager window so window
 * managers can float pickers without floating every ATEX window. */
static void ch_apply_wayland_app_id(GtkWidget *dialog) {
#ifdef GDK_WINDOWING_WAYLAND
    GdkWindow *gw = gtk_widget_get_window(dialog);
    if (gw && GDK_IS_WAYLAND_WINDOW(gw))
        gdk_wayland_window_set_application_id(gw, "atex-chooser");
#else
    (void)dialog;
#endif
}

static gboolean ch_on_dialog_map(GtkWidget *dialog, GdkEvent *event,
                                 gpointer data) {
    (void)event;
    (void)data;
    ch_apply_wayland_app_id(dialog);
    return FALSE;
}

static void ch_set_window_identity(GtkWidget *dialog) {
    GtkWindow *win = GTK_WINDOW(dialog);
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    gtk_window_set_wmclass(win, "atex-chooser", "Atex-chooser");
    G_GNUC_END_IGNORE_DEPRECATIONS
    g_signal_connect(dialog, "map-event", G_CALLBACK(ch_on_dialog_map), NULL);
}

bool atx_chooser_active(void) { return active_chooser != NULL; }

void atx_chooser_cancel_active(void) {
    Chooser *ch = active_chooser;
    if (!ch || ch->destroying || !ch->dialog) return;
    gtk_dialog_response(GTK_DIALOG(ch->dialog), GTK_RESPONSE_CANCEL);
}

char **atx_chooser_run_paths(const AtxChooserOptions *opts) {
    if (!opts || !opts->dirs) return NULL;
    const AtxDirs *dirs = opts->dirs;
    const AtxConfig *cfg = opts->cfg;
    const char *title = opts->title;
    const char *initial_path = opts->initial_path;
    AtxChooserMode mode = opts->mode;
    const char *accept_label = opts->accept_label;
    atx_ui_debug("chooser: open title=%s mode=%d initial=%s multiple=%d",
                 title ? title : "", (int)mode,
                 initial_path ? initial_path : "(default)",
                 opts->multiple ? 1 : 0);
    Chooser *ch = g_new0(Chooser, 1);
    g_atomic_int_set(&ch->refs, 1);
    ch->dirs = dirs;
    if (cfg) ch->cfg = *cfg;
    else atx_config_init(&ch->cfg);
    ch->mode = mode;
    ch->multiple = opts->multiple && mode == ATX_CHOOSER_FILE;
    ch->home = g_strdup(dirs->home ? dirs->home : "/");
    ch->hist_idx = -1;
    AtxError perr;
    atx_error_clear(&perr);
    if (atx_places_build(dirs, &ch->places, &perr) != 0) {
        atx_error_clear(&perr);
        memset(&ch->places, 0, sizeof ch->places);
    }

    GtkWidget *d = gtk_dialog_new_with_buttons(
        title && title[0] ? title : "Choose",
        opts->parent,
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        "_Cancel", GTK_RESPONSE_CANCEL,
        accept_label && accept_label[0] ? accept_label : "_Select",
        GTK_RESPONSE_ACCEPT, NULL);
    ch->dialog = d;
    gtk_style_context_add_class(gtk_widget_get_style_context(d),
                                "atex-dialog");
    gtk_style_context_add_class(gtk_widget_get_style_context(d),
                                "atex-chooser");
    gtk_window_set_default_size(GTK_WINDOW(d), 920, 620);
    gtk_window_set_modal(GTK_WINDOW(d), TRUE);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_ACCEPT);
    g_signal_connect(d, "destroy", G_CALLBACK(ch_on_dialog_destroy), ch);
    g_signal_connect(d, "key-press-event", G_CALLBACK(ch_key_press), ch);

    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(d));
    gtk_container_set_border_width(GTK_CONTAINER(area), 0);
    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_set_spacing(GTK_BOX(vbox), 0);
    gtk_container_add(GTK_CONTAINER(area), vbox);

    /* Navigation / editable path bar */
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_style_context_add_class(gtk_widget_get_style_context(bar),
                                "atex-chooser-bar");
    ch->back_btn = ch_icon_button("go-previous-symbolic", "Back",
                                  G_CALLBACK(ch_back), ch);
    ch->fwd_btn = ch_icon_button("go-next-symbolic", "Forward",
                                 G_CALLBACK(ch_forward), ch);
    ch->up_btn = ch_icon_button("go-up-symbolic", "Up", G_CALLBACK(ch_up), ch);
    GtkWidget *refresh_btn = ch_icon_button("view-refresh-symbolic", "Refresh",
                                            G_CALLBACK(ch_refresh), ch);
    ch->path_entry = gtk_entry_new();
    gtk_widget_set_hexpand(ch->path_entry, TRUE);
    gtk_entry_set_placeholder_text(GTK_ENTRY(ch->path_entry),
                                   "Type a file or folder path");
    gtk_style_context_add_class(gtk_widget_get_style_context(ch->path_entry),
                                "atex-addr");
    gtk_widget_set_tooltip_text(ch->path_entry,
                                "Type a path; use Tab to complete, Enter to confirm");
    g_signal_connect(ch->path_entry, "activate",
                     G_CALLBACK(ch_path_activate), ch);
    g_signal_connect(ch->path_entry, "changed",
                     G_CALLBACK(ch_path_changed), ch);
    g_signal_connect(ch->path_entry, "key-press-event",
                     G_CALLBACK(ch_path_key_press), ch);
    ch_sugg_build(ch);
    gtk_box_pack_start(GTK_BOX(bar), ch->back_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), ch->fwd_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), ch->up_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), refresh_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), ch->path_entry, TRUE, TRUE, 4);
    gtk_box_pack_start(GTK_BOX(vbox), bar, FALSE, FALSE, 0);

    /* Sidebar + file view */
    GtkWidget *paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_vexpand(paned, TRUE);
    GtkWidget *scrolled = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_style_context_add_class(gtk_widget_get_style_context(scrolled),
                                "atex-sidebar-scroll");
    ch->sidebar = gtk_list_box_new();
    gtk_style_context_add_class(gtk_widget_get_style_context(ch->sidebar),
                                "atex-sidebar");
    g_signal_connect(ch->sidebar, "row-activated",
                     G_CALLBACK(ch_sidebar_activated), ch);
    gtk_container_add(GTK_CONTAINER(scrolled), ch->sidebar);
    gtk_widget_set_size_request(scrolled, 190, -1);
    gtk_paned_pack1(GTK_PANED(paned), scrolled, FALSE, FALSE);

    ch->view = atx_file_view_new();
    atx_file_view_set_home_dir(ATX_FILE_VIEW(ch->view), ch->home);
    atx_file_view_set_icon_size(ATX_FILE_VIEW(ch->view), ch->cfg.icon_size);
    atx_file_view_set_density(ATX_FILE_VIEW(ch->view), ch->cfg.density);
    atx_file_view_set_view_mode(ATX_FILE_VIEW(ch->view), ATX_VIEW_DETAILS);
    atx_file_view_set_sort(ATX_FILE_VIEW(ch->view), ch->cfg.sort_key,
                           ch->cfg.sort_descending);
    g_signal_connect(ch->view, "activate", G_CALLBACK(ch_view_activate), ch);
    g_signal_connect(ch->view, "selection-changed",
                     G_CALLBACK(ch_selection_changed), ch);
    gtk_paned_pack2(GTK_PANED(paned), ch->view, TRUE, FALSE);
    gtk_paned_set_position(GTK_PANED(paned), 190);
    gtk_box_pack_start(GTK_BOX(vbox), paned, TRUE, TRUE, 0);

    if (mode == ATX_CHOOSER_SAVE) {
        GtkWidget *namebar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_style_context_add_class(gtk_widget_get_style_context(namebar),
                                    "atex-chooser-footer");
        GtkWidget *nlbl = gtk_label_new("Name:");
        gtk_box_pack_start(GTK_BOX(namebar), nlbl, FALSE, FALSE, 0);
        ch->name_entry = gtk_entry_new();
        gtk_widget_set_hexpand(ch->name_entry, TRUE);
        gtk_entry_set_placeholder_text(GTK_ENTRY(ch->name_entry),
                                       "File name");
        gtk_style_context_add_class(
            gtk_widget_get_style_context(ch->name_entry), "atex-addr");
        if (opts->suggested_name && opts->suggested_name[0])
            gtk_entry_set_text(GTK_ENTRY(ch->name_entry),
                               opts->suggested_name);
        g_signal_connect(ch->name_entry, "changed",
                         G_CALLBACK(ch_name_changed), ch);
        g_signal_connect(ch->name_entry, "activate",
                         G_CALLBACK(ch_name_activate), ch);
        gtk_box_pack_start(GTK_BOX(namebar), ch->name_entry, TRUE, TRUE, 0);
        gtk_box_pack_start(GTK_BOX(vbox), namebar, FALSE, FALSE, 0);
    }

    /* Footer with selection/summary */
    GtkWidget *footer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_style_context_add_class(gtk_widget_get_style_context(footer),
                                "atex-chooser-footer");
    ch->status_label = gtk_label_new("Ready");
    gtk_label_set_ellipsize(GTK_LABEL(ch->status_label), PANGO_ELLIPSIZE_MIDDLE);
    gtk_widget_set_halign(ch->status_label, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(footer), ch->status_label, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), footer, FALSE, FALSE, 0);

    /* Sidebar places */
    for (size_t i = 0; i < ch->places.count; i++) {
        const AtxPlace *p = &ch->places.items[i];
        if (!p->path || !p->path[0]) continue;
        if (p->kind == ATX_PLACE_TRASH) continue;
        if (p->kind == ATX_PLACE_MOUNT && !p->mounted) continue;
        if (!ch_is_dir(p->path)) continue;
        ch_add_place_row(ch, p->label ? p->label : p->path,
                         ch_place_icon(p), p->path);
    }

    /* Resolve initial folder; if a file path was supplied in FILE mode, open
     * its parent and select the file. */
    char *start_dir = NULL;
    char *start_file = NULL;
    if (initial_path && initial_path[0]) {
        AtxError err;
        atx_error_clear(&err);
        char *abs = ch_resolve_input(ch, initial_path, &err);
        struct stat st;
        if (abs && stat(abs, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                start_dir = g_strdup(abs);
            } else if (mode == ATX_CHOOSER_FILE) {
                start_file = g_strdup(abs);
                start_dir = atx_path_dirname_dup(abs, &err);
            } else if (mode == ATX_CHOOSER_SAVE) {
                start_dir = atx_path_dirname_dup(abs, &err);
                if (ch->name_entry &&
                    gtk_entry_get_text_length(GTK_ENTRY(ch->name_entry)) == 0) {
                    char *base = atx_path_basename_dup(abs, &err);
                    if (base) {
                        gtk_entry_set_text(GTK_ENTRY(ch->name_entry), base);
                        g_free(base);
                    }
                }
            }
        }
        if (!start_dir) g_free(abs);
        else g_free(abs);
    }
    if (!start_dir && ch_is_dir(ch->home)) start_dir = g_strdup(ch->home);
    if (!start_dir && ch_is_dir("/")) start_dir = g_strdup("/");
    if (start_dir) {
        ch->pending_select = start_file ? g_strdup(start_file) : NULL;
        g_free(start_file);
        ch_navigate(ch, start_dir, true);
        g_free(start_dir);
    } else {
        ch_update_buttons(ch);
        if (ch->status_label)
            gtk_label_set_text(GTK_LABEL(ch->status_label),
                               "No accessible folder");
    }

    ch_set_window_identity(d);
    gtk_widget_show_all(d);
    gtk_window_present(GTK_WINDOW(d));
    if (ch->name_entry) gtk_widget_grab_focus(ch->name_entry);

    char **result = NULL;
    active_chooser = ch;
    int resp = gtk_dialog_run(GTK_DIALOG(d));
    if (active_chooser == ch) active_chooser = NULL;
    if (resp == GTK_RESPONSE_ACCEPT && !ch->destroying)
        result = ch_collect_paths(ch);
    size_t nresult = 0;
    if (result)
        while (result[nresult]) nresult++;
    atx_ui_debug("chooser: closed response=%d paths=%zu path=%s", resp,
                 nresult,
                 nresult > 0 && result && result[0] ? result[0] : "(none)");
    ch->destroying = true;
    ch->gen++;
    gtk_widget_destroy(d);
    chooser_unref(ch);
    return result;
}

char *atx_chooser_run(GtkWindow *parent, const AtxDirs *dirs,
                      const AtxConfig *cfg, const char *title,
                      const char *initial_path, AtxChooserMode mode,
                      const char *accept_label) {
    AtxChooserOptions opts = {
        .parent = parent,
        .dirs = dirs,
        .cfg = cfg,
        .title = title,
        .initial_path = initial_path,
        .mode = mode,
        .accept_label = accept_label,
        .suggested_name = NULL,
        .multiple = false,
    };
    char **paths = atx_chooser_run_paths(&opts);
    char *result = (paths && paths[0]) ? g_strdup(paths[0]) : NULL;
    g_strfreev(paths);
    return result;
}
