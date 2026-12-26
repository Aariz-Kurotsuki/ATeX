#define _DEFAULT_SOURCE
#include "ui/ui.h"

#include <dirent.h>
#include <errno.h>
#include <gtk/gtk.h>
#include <gio/gio.h>
#ifdef GDK_WINDOWING_X11
#include <gdk/gdkx.h>
#include <X11/Xatom.h>
#endif
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "core/config.h"
#include "core/error.h"
#include "core/paths.h"
#include "core/theme.h"
#include "fs/scan.h"
#include "model/desc.h"
#include "model/favrecent.h"
#include "model/foldericons.h"
#include "model/nav.h"
#include "model/pins.h"
#include "model/places.h"
#include "model/sidebar.h"
#include "ops/archive.h"
#include "ops/ops.h"
#include "query/query.h"
#include "status/status.h"
#include "ui/apps.h"
#include "ui/chooser.h"
#include "ui/debug.h"
#include "ui/portal.h"
#include "ui/fileview.h"
#include "ui/terminal.h"
#include "watch/watch.h"

typedef struct {
    AtxDirs dirs;
    AtxConfig cfg;
    AtxNav nav;
    AtxPlaces places;
    AtxDescriptionStore desc;
    AtxPinStore pins;
    AtxFavoriteStore fav;
    AtxRecentStore recent;
    AtxSidebarLayout sb_layout;
    char *ctx_target;

    GtkWidget *window;
    GtkWidget *view;
    GtkWidget *headerbar, *navrow, *cmdbar;
    GtkWidget *tab_btn, *tab_icon, *tab_label, *add_btn;
    GtkWidget *back_btn, *fwd_btn, *up_btn, *refresh_btn;
    GtkWidget *crumb_scroll, *crumb_box, *loc_entry, *loc_button;
    GtkWidget *loc_popover, *loc_list;
    GtkWidget *search_entry;
    GtkWidget *hidden_btn;
    GtkWidget *view_btns[3];
    GtkWidget *new_btn, *cut_btn, *copy_btn, *paste_btn, *rename_btn;
    GtkWidget *delete_btn, *empty_trash_btn, *extract_btn;
    GtkWidget *sort_btn, *view_btn, *filter_btn, *more_btn, *details_btn;
    GtkWidget *hidden_item;
    GtkWidget *sidebar;
    GtkWidget *sidebar_scroll;
    GtkWidget *paned;
    GtkWidget *content_overlay;
    GtkWidget *preview_revealer;
    GtkWidget *preview_panel;
    GtkWidget *preview_title;
    GtkWidget *preview_image;
    GtkWidget *preview_meta_grid;
    GtkWidget *preview_fullscreen;
    GtkWidget *preview_fs_area;
    GdkPixbuf *preview_pixbuf;
    GHashTable *theme_icons; /* colour icon pixbufs keyed by "size:name" */
    GdkCursor *preview_hand_cursor;
    char *preview_path;
    char *preview_error;
    int preview_orig_w;
    int preview_orig_h;
    bool preview_hover;
    bool preview_fs_hover;
    bool preview_loading;
    guint preview_gen;
    guint fullscreen_gen;
    double preview_anim;
    double preview_phase;
    gint64 preview_anim_last;
    guint preview_timer;
    GtkWidget *sb_drop_row;
    guint sb_idle; /* deferred sidebar rebuild after a drop */
    int sb_drop_mode; /* 0 none, 1 above, 2 below, 3 into */
    int sb_pending_cat;
    size_t sb_pending_idx;
    bool sb_pending_internal;
    bool sb_pending_copy;
    char *sb_pending_dest;
    GtkWidget *status_left, *status_right;
    GtkWidget *status_atfind;
    GtkWidget *status_spinner;
    GtkWidget *term_revealer;
    GtkWidget *term_holder;
    GtkWidget *term_widget;
    GtkWidget *term_path;
    guint term_hide_idle;
    GtkWidget *term_btn;
    GtkWidget *term_item;
    GtkWidget *settings_terminal_check;
    AtxTerminal *terminal;
    bool syncing_terminal;
    guint status_idle;
    guint scan_gen;
    bool scan_busy;
    bool search_active;
    bool search_busy;
    guint search_gen;
    GCancellable *search_cancel;
    char *search_query;
    char *search_root;
    AtxSearchSource search_source;
    size_t search_count;
    bool search_truncated;
    char *pending_select_path;
    GtkWidget *context_menu;
    GtkWidget *settings_dialog;
    GtkWidget *settings_scale;
    GtkWidget *settings_value;
    GtkWidget *settings_theme_combo;
    GtkWidget *settings_colors[16];
    GtkWidget *settings_density_combo;
    GtkWidget *settings_sidebar_scale;
    GtkWidget *settings_sidebar_value;
    GtkWidget *settings_view_combo;
    GtkWidget *settings_editor_combo;
    GtkWidget *settings_terminal_combo;
    GtkWidget *settings_hidden_check;
    GtkWidget *settings_transparency_scale;
    GtkWidget *settings_transparency_value;
    GtkWidget *settings_blur_check;
    GtkWidget *settings_sidebar_transparency_scale;
    GtkWidget *settings_sidebar_transparency_value;
    GtkWidget *settings_sidebar_blur_check;
    bool settings_syncing;
    bool blur_region_set;

    char **clip_paths;
    size_t clip_count;
    bool clip_cut;
    guint paste_gen;
    bool paste_busy;

    AtxWatch watch;
    bool watch_open;
    bool watch_manual;
    GIOChannel *watch_channel;
    guint watch_io_tag;
    guint watch_timer_tag;
    bool destroying;
    bool syncing_filter;
    bool syncing_hidden;
    bool syncing_view;
    bool home_full; /* Home opened from This PC: list all files, no quick access */
} AtxUi;

static void ui_reload(AtxUi *ui);
static bool ui_start_operation(AtxUi *ui, char **srcs, size_t n,
                               const char *dest, bool cut, bool clear_clip);
static void ui_navigate_at(AtxUi *ui, const char *input);
static void ui_navigate_at_home(AtxUi *ui, const char *input, bool full_home);
static void ui_loc_popover_hide(AtxUi *ui);
static void ui_loc_row_activated(GtkListBox *box, GtkListBoxRow *row,
                                 gpointer data);
static void ui_update_selection(AtxUi *ui);
static void ui_show_error(AtxUi *ui, const AtxError *err);
static void ui_delete_selected(AtxUi *ui, bool permanent);
static void ui_menu_add(GtkWidget *menu, const char *label, GCallback cb,
                        gpointer data);
static void ui_menu_sep(GtkWidget *menu);
static char *ui_single_selected_path(AtxUi *ui);
static void ui_reload_css(const AtxUi *ui);
static void ui_apply_appearance(AtxUi *ui);
static void ui_apply_sidebar_width(AtxUi *ui);
static void ui_sidebar_populate(AtxUi *ui);
static void ui_mount_device(AtxUi *ui, const char *device, const char *fstype,
                            const char *target);
static void ui_open_admin_window(AtxUi *ui, const char *path);
static void ui_ctx_open_admin(GtkMenuItem *item, gpointer data);
static void ui_preview_open(AtxUi *ui, const char *path);
static void ui_preview_close(AtxUi *ui);
static char *ui_content_type_for_path(const char *path);
static void ui_record_recent(AtxUi *ui, const char *path);
static void ui_settings_sync_controls(AtxUi *ui);
static void ui_search_stop(AtxUi *ui, bool clear_entry);
static void ui_update_atfind_indicator(AtxUi *ui);
static void ui_runtime_stop(AtxUi *ui);
static gboolean ui_on_window_destroy(GtkWidget *widget, gpointer data);

#define UI_PREVIEW_MAX_FILE (64u * 1024u * 1024u)

static char *display_for_path(const char *path, const char *home) {
    if (!path) return g_strdup("");
    if (home && strncmp(path, home, strlen(home)) == 0) {
        const char *rest = path + strlen(home);
        if (*rest == '\0') return g_strdup("Home");
        if (*rest == '/') {
            char *out = g_strconcat("Home", rest, NULL);
            return out;
        }
    }
    return g_strdup(path);
}

static void ui_set_status(AtxUi *ui, const char *left, const char *right) {
    if (left && ui->status_left) gtk_label_set_text(GTK_LABEL(ui->status_left), left);
    if (right && ui->status_right)
        gtk_label_set_text(GTK_LABEL(ui->status_right), right);
}

static void ui_tag_dialog(GtkWidget *d) {
    if (!d) return;
    gtk_style_context_add_class(gtk_widget_get_style_context(d),
                                "atex-dialog");
}

static void ui_show_message(AtxUi *ui, GtkMessageType type, const char *title,
                            const char *text) {
    GtkWidget *d = gtk_message_dialog_new(
        (ui && ui->window) ? GTK_WINDOW(ui->window) : NULL,
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, type,
        GTK_BUTTONS_OK, "%s", text);
    ui_tag_dialog(d);
    gtk_window_set_title(GTK_WINDOW(d), title);
    gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
}

static void ui_show_error(AtxUi *ui, const AtxError *err) {
    const char *msg = (err && err->message[0])
                          ? err->message
                          : (err ? atx_error_code_name(err->code) : "Unknown error");
    ui_show_message(ui, GTK_MESSAGE_ERROR, "ATEX", msg);
}

static gboolean ui_publish_status_idle(gpointer data) {
    AtxUi *ui = data;
    ui->status_idle = 0;
    if (!ui || ui->destroying || !ui->nav.current) return G_SOURCE_REMOVE;
    AtxStatus st;
    atx_status_init(&st);
    AtxError err;
    atx_error_clear(&err);
    if (atx_status_collect(&st, &ui->dirs, ui->nav.current, &err) == 0) {
        atx_error_clear(&err);
        (void)atx_status_publish(&st, &ui->dirs, &err);
    }
    atx_status_clear(&st);
    return G_SOURCE_REMOVE;
}

/* Publishing writes a small cache file; defer it so navigation paints first. */
static void ui_publish_status(AtxUi *ui) {
    if (!ui || ui->destroying || ui->status_idle) return;
    ui->status_idle = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE,
                                      ui_publish_status_idle, ui, NULL);
}

/* ---------------- embedded terminal panel ---------------- */

static void ui_config_save_quiet(AtxUi *ui) {
    if (!ui) return;
    AtxError err;
    atx_error_clear(&err);
    if (atx_config_save(&ui->cfg, &ui->dirs, &err) != 0) {
        char msg[640];
        snprintf(msg, sizeof msg, "Could not save settings: %s",
                 err.message[0] ? err.message : "unknown error");
        ui_set_status(ui, NULL, msg);
    }
}

static void ui_terminal_sync_controls(AtxUi *ui) {
    if (!ui) return;
    bool want = ui->cfg.terminal && ui->term_revealer &&
                atx_terminal_available();
    ui->syncing_terminal = true;
    if (ui->term_btn)
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui->term_btn), want);
    if (ui->term_item)
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(ui->term_item),
                                       want);
    if (ui->settings_terminal_check)
        gtk_toggle_button_set_active(
            GTK_TOGGLE_BUTTON(ui->settings_terminal_check), want);
    ui->syncing_terminal = false;
}

static void ui_terminal_update_path(AtxUi *ui) {
    if (!ui || !ui->term_path) return;
    const char *dir = ui->terminal ? atx_terminal_cwd(ui->terminal)
                                    : (ui->nav.current ? ui->nav.current : "");
    char *disp = display_for_path(dir && dir[0] ? dir : "", ui->dirs.home);
    gtk_label_set_text(GTK_LABEL(ui->term_path), disp ? disp : "");
    g_free(disp);
}

static void ui_terminal_widget_destroyed(GtkWidget *widget, gpointer data) {
    AtxUi *ui = data;
    if (!ui) return;
    if (ui->term_widget == widget) ui->term_widget = NULL;
    ui->terminal = NULL;
}

static void ui_terminal_destroy(AtxUi *ui) {
    if (!ui) return;
    GtkWidget *tw = ui->term_widget;
    ui->term_widget = NULL;
    ui->terminal = NULL;
    if (tw) gtk_widget_destroy(tw);
    if (ui->term_revealer) {
        gtk_revealer_set_reveal_child(GTK_REVEALER(ui->term_revealer), FALSE);
        gtk_widget_set_visible(ui->term_revealer, FALSE);
    }
}

static gboolean ui_terminal_hide_idle(gpointer data) {
    AtxUi *ui = data;
    if (!ui) return G_SOURCE_REMOVE;
    ui->term_hide_idle = 0;
    if (ui->destroying || ui->cfg.terminal) return G_SOURCE_REMOVE;
    ui_terminal_destroy(ui);
    return G_SOURCE_REMOVE;
}

static void ui_terminal_revealed_changed(GObject *object, GParamSpec *pspec,
                                         gpointer data) {
    (void)pspec;
    AtxUi *ui = data;
    GtkRevealer *r = GTK_REVEALER(object);
    if (!ui || ui->destroying) return;
    if (gtk_revealer_get_child_revealed(r)) return;
    if (ui->cfg.terminal) return; /* reopened mid-animation */
    if (ui->term_hide_idle) return;
    /* Let the slide-down finish, then tear down the shell and drop the
     * revealer from layout so a hidden panel reserves no space. */
    ui->term_hide_idle = g_idle_add(ui_terminal_hide_idle, ui);
}

static void ui_terminal_exited(AtxTerminal *term, int status, gpointer data) {
    (void)term;
    AtxUi *ui = data;
    if (!ui || ui->destroying) return;
    atx_ui_debug("terminal: shell exited raw_status=%d", status);
    char msg[96];
    if (WIFEXITED(status)) {
        int code = WEXITSTATUS(status);
        if (code == 0)
            snprintf(msg, sizeof msg, "Terminal exited");
        else
            snprintf(msg, sizeof msg, "Terminal exited (%d)", code);
    } else if (WIFSIGNALED(status)) {
        snprintf(msg, sizeof msg, "Terminal stopped");
    } else {
        snprintf(msg, sizeof msg, "Terminal exited");
    }
    ui_set_status(ui, NULL, msg);
}

static void ui_terminal_set_visible(AtxUi *ui, bool visible, const char *cwd,
                                    bool persist) {
    if (!ui || !ui->term_revealer) return;
    if (visible) {
        if (!atx_terminal_available()) {
            atx_ui_debug("terminal: unavailable (built without libvterm)");
            ui->cfg.terminal = false;
            ui_terminal_sync_controls(ui);
            ui_set_status(ui, NULL,
                          "Terminal support unavailable (built without libvterm)");
            return;
        }
        if (!ui->terminal) {
            const char *dir = cwd && cwd[0]
                                  ? cwd
                                  : (ui->nav.current && ui->nav.current[0]
                                         ? ui->nav.current
                                         : ui->dirs.home);
            atx_ui_debug("terminal: spawning shell in %s",
                         dir ? dir : "(null)");
            ui->terminal = atx_terminal_new(&ui->cfg, dir);
            if (!ui->terminal) {
                atx_ui_debug("terminal: spawn failed");
                ui->cfg.terminal = false;
                ui_terminal_sync_controls(ui);
                ui_set_status(ui, NULL, "Could not start terminal");
                return;
            }
            GtkWidget *tw = atx_terminal_widget(ui->terminal);
            if (tw && ui->term_holder) {
                ui->term_widget = tw;
                g_signal_connect(tw, "destroy",
                                 G_CALLBACK(ui_terminal_widget_destroyed), ui);
                gtk_box_pack_start(GTK_BOX(ui->term_holder), tw, TRUE, TRUE, 0);
                gtk_widget_show_all(tw);
            }
            atx_terminal_set_exit_callback(ui->terminal, ui_terminal_exited,
                                           ui);
            atx_terminal_apply_config(ui->terminal, &ui->cfg);
        }
        ui->cfg.terminal = true;
        if (ui->term_hide_idle) {
            g_source_remove(ui->term_hide_idle);
            ui->term_hide_idle = 0;
        }
        gtk_widget_set_visible(ui->term_revealer, TRUE);
        gtk_revealer_set_reveal_child(GTK_REVEALER(ui->term_revealer), TRUE);
        ui_terminal_update_path(ui);
        ui_terminal_sync_controls(ui);
        if (ui->terminal) {
            if (ui->term_widget) gtk_widget_grab_focus(ui->term_widget);
            atx_terminal_focus(ui->terminal);
        }
        if (persist) ui_config_save_quiet(ui);
    } else {
        bool was = ui->terminal != NULL || ui->cfg.terminal ||
                   (ui->term_revealer &&
                    gtk_revealer_get_reveal_child(
                        GTK_REVEALER(ui->term_revealer)));
        if (was) atx_ui_debug("terminal: hiding panel");
        ui->cfg.terminal = false;
        ui_terminal_sync_controls(ui);
        if (ui->term_revealer &&
            gtk_widget_get_visible(ui->term_revealer) && ui->terminal) {
            /* Animate down first; child-revealed removes the terminal and
             * hides the revealer once the slide finishes. */
            gtk_revealer_set_reveal_child(GTK_REVEALER(ui->term_revealer),
                                          FALSE);
        } else {
            ui_terminal_destroy(ui);
        }
        if (was && persist) ui_config_save_quiet(ui);
    }
}

static void ui_terminal_btn_toggled(GtkToggleButton *btn, gpointer data) {
    AtxUi *ui = data;
    if (!ui || ui->syncing_terminal) return;
    ui_terminal_set_visible(ui, gtk_toggle_button_get_active(btn),
                            ui->nav.current, true);
}

static void ui_terminal_menu_toggled(GtkCheckMenuItem *item, gpointer data) {
    AtxUi *ui = data;
    if (!ui || ui->syncing_terminal) return;
    ui_terminal_set_visible(ui, gtk_check_menu_item_get_active(item),
                            ui->nav.current, true);
}

static void ui_settings_terminal_toggled(GtkToggleButton *btn, gpointer data) {
    AtxUi *ui = data;
    if (!ui || ui->settings_syncing || ui->syncing_terminal) return;
    ui_terminal_set_visible(ui, gtk_toggle_button_get_active(btn),
                            ui->nav.current, false);
}

static void ui_terminal_restart_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    AtxUi *ui = data;
    if (!ui || !ui->terminal) return;
    atx_ui_debug("terminal: restarting shell in %s",
                 ui->nav.current ? ui->nav.current : "(null)");
    atx_terminal_restart(ui->terminal, ui->nav.current);
    ui_terminal_update_path(ui);
    atx_terminal_focus(ui->terminal);
}

static void ui_terminal_close_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    ui_terminal_set_visible(data, false, NULL, true);
}

static void ui_spinner_set(AtxUi *ui, bool busy) {
    if (!ui || !ui->status_spinner) return;
    gtk_widget_set_visible(ui->status_spinner, busy);
    if (busy) gtk_spinner_start(GTK_SPINNER(ui->status_spinner));
    else gtk_spinner_stop(GTK_SPINNER(ui->status_spinner));
}

/* Selection totals come from cached listing metadata, never from stat() on
 * the UI thread, so Select All stays instant in huge folders. */
static const char *ui_selection_size_str(AtxUi *ui, size_t *count_out,
                                         uint64_t *bytes_out) {
    size_t n = 0;
    uint64_t bytes = 0;
    bool complete = true;
    if (ui && ui->view)
        atx_file_view_selection_summary(ATX_FILE_VIEW(ui->view), &n, &bytes,
                                        &complete);
    if (count_out) *count_out = n;
    if (bytes_out) *bytes_out = bytes;
    return complete ? NULL : "partial";
}

static void ui_format_size(uint64_t bytes, char *buf, size_t n) {
    atx_format_size(bytes, buf, n);
}

static void ui_format_bytes_exact(uint64_t bytes, char *buf, size_t n) {
    if (!buf || n == 0) return;
    char digits[32];
    int len = snprintf(digits, sizeof digits, "%llu",
                       (unsigned long long)bytes);
    if (len < 0) len = 0;
    char out[64];
    size_t oi = 0;
    for (int i = 0; i < len && oi + 2 < sizeof out; i++) {
        if (i > 0 && (len - i) % 3 == 0) out[oi++] = ',';
        out[oi++] = digits[i];
    }
    out[oi] = '\0';
    char full[128];
    snprintf(full, sizeof full, "%s bytes", out);
    size_t copy = strlen(full);
    if (copy >= n) copy = n - 1;
    memcpy(buf, full, copy);
    buf[copy] = '\0';
}

static char *ui_single_selected_path(AtxUi *ui) {
    if (!ui || !ui->view) return NULL;
    size_t n = 0;
    char **paths =
        atx_file_view_get_selected_paths(ATX_FILE_VIEW(ui->view), &n);
    char *out = (n == 1 && paths && paths[0]) ? g_strdup(paths[0]) : NULL;
    g_strfreev(paths);
    return out;
}

static void ui_update_atfind_indicator(AtxUi *ui) {
    if (!ui || !ui->status_atfind) return;
    char *path = NULL;
    bool present = atx_atfind_index_present(&ui->dirs, &path);
    if (present) {
        gtk_label_set_text(GTK_LABEL(ui->status_atfind), "atfind: index");
        char *disp = display_for_path(path, ui->dirs.home);
        char *tip = g_strdup_printf(
            "ATLAS constellation: status published; recursive search uses the "
            "atfind index at %s",
            disp && disp[0] ? disp : path);
        gtk_widget_set_tooltip_text(ui->status_atfind, tip);
        g_free(tip);
        g_free(disp);
    } else {
        gtk_label_set_text(GTK_LABEL(ui->status_atfind), "atfind: scan");
        gtk_widget_set_tooltip_text(
            ui->status_atfind,
            "ATLAS constellation: status published; no atfind index, so "
            "recursive search scans directly");
    }
    g_free(path);
}

static char *ui_trash_root(AtxUi *ui) {
    if (!ui || !ui->dirs.data_home) return NULL;
    return atx_path_join(ui->dirs.data_home, "Trash", NULL);
}

static bool ui_in_trash(AtxUi *ui) {
    const char *cur = ui ? ui->nav.current : NULL;
    if (!cur || !ui->dirs.data_home) return false;
    char *files = atx_path_join(ui->dirs.data_home, "Trash/files", NULL);
    if (!files) return false;
    size_t fl = strlen(files);
    bool in = strcmp(cur, files) == 0 ||
              (strncmp(cur, files, fl) == 0 && cur[fl] == '/');
    g_free(files);
    return in;
}

static void ui_update_selection(AtxUi *ui) {
    size_t sel_n = 0;
    uint64_t sel_bytes = 0;
    bool loading = atx_file_view_is_loading(ATX_FILE_VIEW(ui->view));
    const char *size_state = ui_selection_size_str(ui, &sel_n, &sel_bytes);
    const AtxDirListing *l = atx_file_view_get_listing(ATX_FILE_VIEW(ui->view));
    size_t total = l ? l->count : 0;
    size_t shown = atx_file_view_visible_count(ATX_FILE_VIEW(ui->view));
    const char *filter = gtk_entry_get_text(GTK_ENTRY(ui->search_entry));
    char buf[384];
    if (ui->search_active && ui->search_busy) {
        snprintf(buf, sizeof buf, "Searching for \xe2\x80\x9c%s\xe2\x80\x9d\xe2\x80\xa6",
                 ui->search_query ? ui->search_query : "");
    } else if (ui->search_active) {
        snprintf(buf, sizeof buf, "%zu match%s for \xe2\x80\x9c%s\xe2\x80\x9d   %s%s",
                 ui->search_count, ui->search_count == 1 ? "" : "es",
                 ui->search_query ? ui->search_query : "",
                 ui->search_source == ATX_SEARCH_SOURCE_ATFIND ? "atfind"
                                                               : "scan",
                 ui->search_truncated ? " (truncated)" : "");
    } else if (loading)
        snprintf(buf, sizeof buf, "Loading folder\xe2\x80\xa6");
    else if (filter && filter[0])
        snprintf(buf, sizeof buf, "%zu of %zu items", shown, total);
    else
        snprintf(buf, sizeof buf, "%zu item%s", shown, shown == 1 ? "" : "s");
    if (!loading && sel_n > 0) {
        size_t used = strlen(buf);
        if (size_state) {
            snprintf(buf + used, sizeof buf - used, "   |   %zu selected",
                     sel_n);
        } else {
            char sz[48];
            ui_format_size(sel_bytes, sz, sizeof sz);
            snprintf(buf + used, sizeof buf - used,
                     "   |   %zu selected (%s)", sel_n, sz);
        }
    }
    gtk_label_set_text(GTK_LABEL(ui->status_left), buf);
    bool has_sel = sel_n > 0;
    if (ui->empty_trash_btn)
        gtk_widget_set_visible(ui->empty_trash_btn, ui_in_trash(ui));
    if (ui->cut_btn) gtk_widget_set_sensitive(ui->cut_btn, has_sel);
    if (ui->copy_btn) gtk_widget_set_sensitive(ui->copy_btn, has_sel);
    if (ui->rename_btn) gtk_widget_set_sensitive(ui->rename_btn, has_sel);
    if (ui->delete_btn) gtk_widget_set_sensitive(ui->delete_btn, has_sel);
    if (ui->extract_btn) {
        char *one = ui_single_selected_path(ui);
        bool can_extract = one && atx_archive_is_supported(one);
        gtk_widget_set_sensitive(ui->extract_btn, can_extract);
        g_free(one);
    }
}

/* ---------------- watch ---------------- */

static void ui_watch_stop(AtxUi *ui) {
    if (ui->watch_timer_tag) {
        g_source_remove(ui->watch_timer_tag);
        ui->watch_timer_tag = 0;
    }
    if (ui->watch_io_tag) {
        g_source_remove(ui->watch_io_tag);
        ui->watch_io_tag = 0;
    }
    if (ui->watch_channel) {
        g_io_channel_unref(ui->watch_channel);
        ui->watch_channel = NULL;
    }
    if (ui->watch_open) {
        atx_watch_close(&ui->watch);
        ui->watch_open = false;
    }
}

static gboolean ui_watch_timer(gpointer data);
static gboolean ui_watch_io(GIOChannel *source, GIOCondition cond,
                            gpointer data);

static void ui_watch_schedule(AtxUi *ui) {
    if (!ui->watch_open) return;
    if (ui->watch_timer_tag) {
        g_source_remove(ui->watch_timer_tag);
        ui->watch_timer_tag = 0;
    }
    int tmo = atx_watch_poll_timeout_ms(&ui->watch);
    if (tmo >= 0) ui->watch_timer_tag = g_timeout_add((guint)tmo, ui_watch_timer, ui);
}

static gboolean ui_watch_timer(gpointer data) {
    AtxUi *ui = data;
    ui->watch_timer_tag = 0;
    if (!ui->watch_open || ui->destroying) return G_SOURCE_REMOVE;
    AtxWatchEvent ev;
    if (atx_watch_take_refresh(&ui->watch, &ev)) {
        bool stale = ev.stale;
        if (stale) {
            char *reason = g_strdup(atx_watch_fallback_reason(&ui->watch));
            ui_watch_stop(ui);
            ui->watch_manual = true;
            char msg[256];
            snprintf(msg, sizeof msg, "Watch unavailable: %s — use Refresh",
                     reason && reason[0] ? reason : "may be stale");
            g_free(reason);
            ui_set_status(ui, NULL, msg);
        }
        ui_reload(ui);
        if (!stale) ui_watch_schedule(ui);
    } else {
        ui_watch_schedule(ui);
    }
    return G_SOURCE_REMOVE;
}

static gboolean ui_watch_io(GIOChannel *source, GIOCondition cond,
                            gpointer data) {
    (void)source;
    (void)cond;
    AtxUi *ui = data;
    if (!ui->watch_open || ui->destroying) return G_SOURCE_REMOVE;
    AtxError err;
    atx_error_clear(&err);
    if (atx_watch_read(&ui->watch, &err) < 0) {
        ui_watch_stop(ui);
        ui->watch_manual = true;
        ui_set_status(ui, NULL, "Watch unavailable — use Refresh");
        ui_reload(ui);
        return G_SOURCE_REMOVE;
    }
    ui_watch_schedule(ui);
    return G_SOURCE_CONTINUE;
}

static void ui_watch_start(AtxUi *ui) {
    ui_watch_stop(ui);
    ui->watch_manual = false;
    if (!ui->cfg.watch || !ui->nav.current) {
        atx_ui_debug("watch: disabled for %s",
                     ui->nav.current ? ui->nav.current : "(none)");
        ui->watch_manual = true;
        return;
    }
    AtxWatchOptions o;
    atx_watch_options_init(&o);
    AtxError err;
    atx_error_clear(&err);
    if (atx_watch_open(&ui->watch, ui->nav.current, &o, &err) != 0) {
        atx_ui_debug("watch: open failed for %s: %s", ui->nav.current,
                     err.message[0] ? err.message : "error");
        ui->watch_manual = true;
        ui_set_status(ui, NULL, "Watch unavailable — use Refresh");
        return;
    }
    if (!atx_watch_is_available(&ui->watch)) {
        char *reason = g_strdup(atx_watch_fallback_reason(&ui->watch));
        atx_ui_debug("watch: fallback for %s: %s", ui->nav.current,
                     reason && reason[0] ? reason : "unavailable");
        atx_watch_close(&ui->watch);
        ui->watch_manual = true;
        char msg[256];
        snprintf(msg, sizeof msg, "Manual refresh (%s)",
                 reason && reason[0] ? reason : "watch unavailable");
        g_free(reason);
        ui_set_status(ui, NULL, msg);
        return;
    }
    atx_ui_debug("watch: inotify active for %s", ui->nav.current);
    ui->watch_open = true;
    int fd = atx_watch_fd(&ui->watch);
    if (fd >= 0) {
        ui->watch_channel = g_io_channel_unix_new(fd);
        ui->watch_io_tag = g_io_add_watch(
            ui->watch_channel, G_IO_IN | G_IO_HUP | G_IO_ERR, ui_watch_io, ui);
        ui_set_status(ui, NULL, "Watching folder");
    }
}

/* ---------------- navigation ---------------- */

static void ui_update_nav_buttons(AtxUi *ui) {
    gtk_widget_set_sensitive(ui->back_btn, atx_nav_can_back(&ui->nav));
    gtk_widget_set_sensitive(ui->fwd_btn, atx_nav_can_forward(&ui->nav));
    bool at_root = ui->nav.current && strcmp(ui->nav.current, "/") == 0;
    gtk_widget_set_sensitive(ui->up_btn, ui->nav.current && !at_root);
}

static void ui_crumb_clicked(GtkButton *btn, gpointer data) {
    AtxUi *ui = data;
    const char *path = g_object_get_data(G_OBJECT(btn), "atx-path");
    if (path) ui_navigate_at(ui, path);
}

static void ui_build_breadcrumbs(AtxUi *ui) {
    GList *children = gtk_container_get_children(GTK_CONTAINER(ui->crumb_box));
    for (GList *l = children; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
    g_list_free(children);
    GtkWidget *home = gtk_button_new_from_icon_name("user-home-symbolic",
                                                    GTK_ICON_SIZE_MENU);
    gtk_button_set_relief(GTK_BUTTON(home), GTK_RELIEF_NONE);
    gtk_widget_set_tooltip_text(home, "Home");
    g_object_set_data_full(G_OBJECT(home), "atx-path",
                           g_strdup(ui->dirs.home), g_free);
    g_signal_connect(home, "clicked", G_CALLBACK(ui_crumb_clicked), ui);
    gtk_box_pack_start(GTK_BOX(ui->crumb_box), home, FALSE, FALSE, 0);
    AtxBreadcrumb crumbs;
    AtxError err;
    atx_error_clear(&err);
    if (!ui->nav.current ||
        atx_breadcrumb_build(ui->nav.current, &crumbs, &err) != 0) {
        gtk_widget_show_all(ui->crumb_box);
        return;
    }
    size_t start = 0;
    if (ui->dirs.home) {
        for (size_t i = 0; i < crumbs.count; i++) {
            if (crumbs.items[i].path &&
                strcmp(crumbs.items[i].path, ui->dirs.home) == 0) {
                start = i;
                break;
            }
        }
    }
    for (size_t i = start; i < crumbs.count; i++) {
        GtkWidget *sep = gtk_label_new("\xe2\x80\xba");
        gtk_style_context_add_class(gtk_widget_get_style_context(sep),
                                    "dim-label");
        gtk_box_pack_start(GTK_BOX(ui->crumb_box), sep, FALSE, FALSE, 4);
        const char *label = crumbs.items[i].label;
        if (i == start && start > 0) label = "Home";
        GtkWidget *btn = gtk_button_new_with_label(label ? label : "/");
        gtk_button_set_relief(GTK_BUTTON(btn), GTK_RELIEF_NONE);
        gtk_widget_set_tooltip_text(btn, crumbs.items[i].path);
        g_object_set_data_full(G_OBJECT(btn), "atx-path",
                               g_strdup(crumbs.items[i].path), g_free);
        g_signal_connect(btn, "clicked", G_CALLBACK(ui_crumb_clicked), ui);
        gtk_box_pack_start(GTK_BOX(ui->crumb_box), btn, FALSE, FALSE, 0);
    }
    gtk_widget_show_all(ui->crumb_box);
    atx_breadcrumb_free(&crumbs);
}

static const char *ui_folder_label(AtxUi *ui, const char *path) {
    if (!path) return "Home";
    if (ui->dirs.home && strcmp(path, ui->dirs.home) == 0) return "Home";
    if (strcmp(path, "/") == 0) return "Filesystem";
    const char *base = strrchr(path, '/');
    return (base && base[1]) ? base + 1 : path;
}

/* Colour icons for sidebar and tab: load the non-symbolic Adwaita icon when
 * available, falling back to the desktop theme and finally the symbolic name.
 * Pixbufs are cached per (size, name) so sidebar rebuilds stay cheap. */
static GdkPixbuf *ui_colour_icon_pixbuf(int pixel_size, const char *icon_name) {
    if (!icon_name || !icon_name[0]) return NULL;
    char *base = NULL;
    if (g_str_has_suffix(icon_name, "-symbolic"))
        base = g_strndup(icon_name, strlen(icon_name) - 9);
    const char *full = base ? base : icon_name;
    GdkPixbuf *pb = NULL;
    GtkIconTheme *adw = gtk_icon_theme_new();
    if (adw) {
        gtk_icon_theme_set_custom_theme(adw, "Adwaita");
        if (gtk_icon_theme_has_icon(adw, full)) {
            GError *err = NULL;
            pb = gtk_icon_theme_load_icon(adw, full, pixel_size,
                                          GTK_ICON_LOOKUP_FORCE_SIZE, &err);
            if (err) g_error_free(err);
        }
        g_object_unref(adw);
    }
    if (!pb) {
        GtkIconTheme *theme = gtk_icon_theme_get_default();
        if (theme && gtk_icon_theme_has_icon(theme, full)) {
            GError *err = NULL;
            pb = gtk_icon_theme_load_icon(theme, full, pixel_size,
                                          GTK_ICON_LOOKUP_FORCE_SIZE, &err);
            if (err) g_error_free(err);
        }
    }
    if (!pb) {
        GtkIconTheme *theme = gtk_icon_theme_get_default();
        if (theme && gtk_icon_theme_has_icon(theme, icon_name)) {
            GError *err = NULL;
            pb = gtk_icon_theme_load_icon(theme, icon_name, pixel_size,
                                          GTK_ICON_LOOKUP_FORCE_SIZE, &err);
            if (err) g_error_free(err);
        }
    }
    g_free(base);
    return pb;
}

static GdkPixbuf *ui_theme_icon(AtxUi *ui, const char *icon_name, int px) {
    if (!ui || !icon_name) return NULL;
    if (!ui->theme_icons)
        ui->theme_icons = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                                 g_object_unref);
    char key[192];
    snprintf(key, sizeof key, "%d:%s", px, icon_name);
    GdkPixbuf *pb = g_hash_table_lookup(ui->theme_icons, key);
    if (pb) return pb;
    pb = ui_colour_icon_pixbuf(px, icon_name);
    if (pb) {
        g_hash_table_insert(ui->theme_icons, g_strdup(key), pb);
        return pb;
    }
    return NULL;
}

static GtkWidget *ui_icon_image(AtxUi *ui, const char *icon_name, int px) {
    GdkPixbuf *pb = ui_theme_icon(ui, icon_name, px);
    if (pb) return gtk_image_new_from_pixbuf(pb);
    return gtk_image_new_from_icon_name(icon_name, GTK_ICON_SIZE_MENU);
}

static void ui_image_set_colour_icon(AtxUi *ui, GtkWidget *img,
                                     const char *icon_name) {
    if (!img) return;
    GdkPixbuf *pb = ui_theme_icon(ui, icon_name, 16);
    if (pb)
        gtk_image_set_from_pixbuf(GTK_IMAGE(img), pb);
    else
        gtk_image_set_from_icon_name(GTK_IMAGE(img), icon_name,
                                     GTK_ICON_SIZE_MENU);
}

static void ui_update_title(AtxUi *ui) {
    const char *label = ui_folder_label(ui, ui->nav.current);
    char title[600];
    snprintf(title, sizeof title, "%s - ATEX", display_for_path(ui->nav.current, ui->dirs.home));
    gtk_window_set_title(GTK_WINDOW(ui->window), title);
    if (ui->tab_label) gtk_label_set_text(GTK_LABEL(ui->tab_label), label);
    if (ui->tab_icon) {
        const char *icon = NULL;
        if (ui->nav.current && ui->dirs.home &&
            strcmp(ui->nav.current, ui->dirs.home) == 0) {
            icon = "user-home-symbolic";
        } else if (ui->nav.current) {
            const char *slash = strrchr(ui->nav.current, '/');
            const char *base = (slash && slash[1]) ? slash + 1 : ui->nav.current;
            icon = atx_folder_symbolic_icon_for_name(base);
        }
        if (!icon) icon = "folder-symbolic";
        ui_image_set_colour_icon(ui, ui->tab_icon, icon);
    }
    if (ui->search_entry) {
        char ph[256];
        snprintf(ph, sizeof ph, "Search %.160s", label);
        gtk_entry_set_placeholder_text(GTK_ENTRY(ui->search_entry), ph);
    }
}

/* Highlight the sidebar row for the current folder (if one matches). */
static void ui_sync_sidebar(AtxUi *ui) {
    if (!ui->sidebar || !ui->nav.current) return;
    GList *rows = gtk_container_get_children(GTK_CONTAINER(ui->sidebar));
    GtkListBoxRow *match = NULL;
    bool cur_is_home = ui->dirs.home &&
                       strcmp(ui->nav.current, ui->dirs.home) == 0;
    for (GList *l = rows; l; l = l->next) {
        GtkListBoxRow *row = GTK_LIST_BOX_ROW(l->data);
        const char *p = g_object_get_data(G_OBJECT(row), "atx-path");
        if (!p || strcmp(p, ui->nav.current) != 0) continue;
        if (cur_is_home) {
            bool full = g_object_get_data(G_OBJECT(row), "atx-home-full") != NULL;
            if (full != ui->home_full) continue;
        }
        match = row;
        break;
    }
    if (match) gtk_list_box_select_row(GTK_LIST_BOX(ui->sidebar), match);
    else gtk_list_box_unselect_all(GTK_LIST_BOX(ui->sidebar));
    g_list_free(rows);
}

static bool ui_home_quick(const AtxUi *ui) {
    return ui->dirs.home && ui->nav.current &&
           strcmp(ui->nav.current, ui->dirs.home) == 0 && !ui->home_full;
}

/* Home/Main Menu always stays on Grid; layout controls apply elsewhere. */
static void ui_update_view_controls(AtxUi *ui) {
    bool forced = ui_home_quick(ui);
    if (ui->view_btn) gtk_widget_set_sensitive(ui->view_btn, !forced);
    if (ui->details_btn) gtk_widget_set_sensitive(ui->details_btn, !forced);
    AtxViewMode mode = forced ? ATX_VIEW_GRID : ui->cfg.view;
    GtkWidget *it = ui->view_btns[(int)mode];
    if (it) {
        ui->syncing_view = true;
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(it), TRUE);
        ui->syncing_view = false;
    }
}

static void ui_install_listing(AtxUi *ui, AtxDirListing *listing) {
    const char *new_path = listing->path;
    if (ui->preview_path) {
        char *pdir = g_path_get_dirname(ui->preview_path);
        bool same = new_path && pdir && strcmp(pdir, new_path) == 0;
        g_free(pdir);
        struct stat pst;
        bool exists = stat(ui->preview_path, &pst) == 0 && S_ISREG(pst.st_mode);
        if (!same || !exists) ui_preview_close(ui);
    }
    const char *old_path = atx_file_view_get_path(ATX_FILE_VIEW(ui->view));
    if (!old_path || strcmp(old_path, new_path) != 0)
        atx_file_view_clear_selection(ATX_FILE_VIEW(ui->view));
    atx_file_view_set_filter(ATX_FILE_VIEW(ui->view),
                             ui->search_active
                                 ? ""
                                 : gtk_entry_get_text(
                                       GTK_ENTRY(ui->search_entry)));
    bool is_home = ui->dirs.home && new_path &&
                   strcmp(new_path, ui->dirs.home) == 0;
    bool quick = !ui->search_active && is_home && !ui->home_full;
    atx_file_view_set_quick_access(ATX_FILE_VIEW(ui->view), quick);
    atx_file_view_set_view_mode(ATX_FILE_VIEW(ui->view),
                                quick ? ATX_VIEW_GRID : ui->cfg.view);
    atx_file_view_set_listing(ATX_FILE_VIEW(ui->view), listing);
    if (ui->pending_select_path) {
        char *pdir = g_path_get_dirname(ui->pending_select_path);
        if (pdir && new_path && strcmp(pdir, new_path) == 0) {
            atx_file_view_select_path(ATX_FILE_VIEW(ui->view),
                                      ui->pending_select_path);
            g_clear_pointer(&ui->pending_select_path, g_free);
        }
        g_free(pdir);
    }
    ui_update_view_controls(ui);
    ui_update_title(ui);
    ui_update_nav_buttons(ui);
    ui_build_breadcrumbs(ui);
    ui_sync_sidebar(ui);
    ui_update_atfind_indicator(ui);
    ui_update_selection(ui);
    ui_publish_status(ui);
}

/* ---------------- async scanning / metadata ---------------- */

typedef struct {
    guint gen;
    char *path;
    AtxDirListing listing;
    AtxDirListing stats_snapshot;
    bool has_snapshot;
    AtxError err;
    bool ok;
    gint64 started_us;
} UiScanResult;

typedef struct {
    guint gen;
    char *path;
    AtxListOptions opts;
    gint64 started_us;
} UiScanJob;

typedef struct {
    guint gen;
    AtxDirListing listing;
} UiStatJob;

typedef struct {
    guint gen;
    char *path;
    AtxDirListing listing;
} UiStatResult;

static void ui_scan_result_free(gpointer ptr) {
    UiScanResult *r = ptr;
    if (!r) return;
    atx_dir_listing_free(&r->listing);
    atx_dir_listing_free(&r->stats_snapshot);
    g_free(r->path);
    g_free(r);
}

static void ui_scan_job_free(gpointer ptr) {
    UiScanJob *job = ptr;
    if (!job) return;
    g_free(job->path);
    g_free(job);
}

static void ui_stat_job_free(gpointer ptr) {
    UiStatJob *job = ptr;
    if (!job) return;
    atx_dir_listing_free(&job->listing);
    g_free(job);
}

static void ui_stat_result_free(gpointer ptr) {
    UiStatResult *r = ptr;
    if (!r) return;
    atx_dir_listing_free(&r->listing);
    g_free(r->path);
    g_free(r);
}

/* Deep-copy names/metadata; runs in the scan worker thread, never on the UI
 * thread, so the UI listing can be shown while metadata loads. */
static bool ui_listing_clone(const AtxDirListing *src, AtxDirListing *dst) {
    memset(dst, 0, sizeof *dst);
    dst->path = src->path ? g_strdup(src->path) : NULL;
    dst->complete = src->complete;
    dst->stat_failures = src->stat_failures;
    if (!dst->path && src->path) return false;
    if (src->count == 0) {
        dst->count = 0;
        return true;
    }
    dst->entries = g_try_new0(AtxEntry, src->count);
    if (!dst->entries) return false;
    for (size_t i = 0; i < src->count; i++) {
        dst->entries[i] = src->entries[i];
        dst->entries[i].name = g_strdup(src->entries[i].name);
        if (!dst->entries[i].name) {
            dst->count = i;
            atx_dir_listing_free(dst);
            return false;
        }
    }
    dst->count = src->count;
    return true;
}

static void ui_scan_thread(GTask *task, gpointer source, gpointer data,
                           GCancellable *cancellable) {
    (void)source;
    (void)cancellable;
    UiScanJob *job = data;
    UiScanResult *r = g_new0(UiScanResult, 1);
    r->gen = job->gen;
    r->path = g_strdup(job->path);
    r->started_us = job->started_us;
    atx_error_clear(&r->err);
    if (atx_dir_scan(job->path, &job->opts, &r->listing, &r->err) == 0) {
        r->ok = true;
        if (r->listing.count > 0) {
            bool need_stats = false;
            for (size_t i = 0; i < r->listing.count; i++) {
                if (!r->listing.entries[i].stat_loaded) {
                    need_stats = true;
                    break;
                }
            }
            if (need_stats &&
                ui_listing_clone(&r->listing, &r->stats_snapshot))
                r->has_snapshot = true;
        }
    }
    g_task_return_pointer(task, r, ui_scan_result_free);
}

static void ui_stat_thread(GTask *task, gpointer source, gpointer data,
                           GCancellable *cancellable) {
    (void)source;
    (void)cancellable;
    UiStatJob *job = data;
    (void)atx_dir_listing_load_stats(&job->listing);
    UiStatResult *r = g_new0(UiStatResult, 1);
    r->gen = job->gen;
    r->path = job->listing.path ? g_strdup(job->listing.path) : NULL;
    r->listing = job->listing;
    memset(&job->listing, 0, sizeof job->listing);
    g_task_return_pointer(task, r, ui_stat_result_free);
}

static void ui_stat_done(GObject *source, GAsyncResult *res, gpointer data) {
    (void)source;
    AtxUi *ui = data;
    UiStatResult *r = g_task_propagate_pointer(G_TASK(res), NULL);
    if (!r) return;
    if (ui->destroying || r->gen != ui->scan_gen) {
        ui_stat_result_free(r);
        return;
    }
    (void)atx_file_view_apply_stats(ATX_FILE_VIEW(ui->view), &r->listing);
    ui_stat_result_free(r);
}

/* ---------------- recursive search (atfind-backed when available) ---------------- */

typedef struct {
    guint gen;
    char *root;
    char *pattern;
    bool hidden;
    gint64 started_us;
} UiSearchJob;

typedef struct {
    guint gen;
    AtxDirListing listing;
    AtxSearchSource source;
    bool truncated;
    bool canceled;
    bool ok;
    AtxError err;
    gint64 started_us;
} UiSearchResult;

static void ui_search_job_free(gpointer ptr) {
    UiSearchJob *job = ptr;
    if (!job) return;
    g_free(job->root);
    g_free(job->pattern);
    g_free(job);
}

static void ui_search_result_free(gpointer ptr) {
    UiSearchResult *r = ptr;
    if (!r) return;
    atx_dir_listing_free(&r->listing);
    g_free(r);
}

static bool ui_search_cancel_cb(void *ud) {
    return ud && g_cancellable_is_cancelled(G_CANCELLABLE(ud));
}

static char *ui_search_relpath(const char *root, const char *path) {
    if (!path || !path[0] || !root || !root[0]) return g_strdup(path ? path : "");
    if (strcmp(root, "/") == 0)
        return g_strdup(path[0] == '/' ? path + 1 : path);
    size_t rl = strlen(root);
    while (rl > 1 && root[rl - 1] == '/') rl--;
    if (strncmp(path, root, rl) == 0) {
        const char *rest = path + rl;
        if (*rest == '/') rest++;
        if (*rest) return g_strdup(rest);
    }
    return g_strdup(path[0] == '/' ? path + 1 : path);
}

static void ui_search_thread(GTask *task, gpointer source, gpointer data,
                             GCancellable *cancellable) {
    (void)source;
    UiSearchJob *job = data;
    UiSearchResult *r = g_new0(UiSearchResult, 1);
    r->gen = job->gen;
    r->listing.path = g_strdup(job->root);
    r->listing.complete = true;
    r->started_us = job->started_us;
    atx_error_clear(&r->err);

    AtxSearchOptions opts;
    atx_search_options_init(&opts);
    opts.backend = ATX_SEARCH_AUTO;
    opts.hidden = job->hidden;
    opts.ignore_case = false;
    opts.max_depth = 32;
    opts.limit = 500;
    opts.root = job->root;
    opts.pattern = job->pattern;
    opts.cancel = ui_search_cancel_cb;
    opts.cancel_ud = cancellable;

    AtxSearch *s = NULL;
    if (atx_search_open(&s, &opts, &r->err) != 0 || !s) {
        r->ok = false;
        r->source = ATX_SEARCH_SOURCE_SCAN;
        g_task_return_pointer(task, r, ui_search_result_free);
        return;
    }

    AtxEntry *entries = NULL;
    size_t count = 0, cap = 0;
    for (;;) {
        char *path = NULL;
        AtxError nerr;
        atx_error_clear(&nerr);
        int rc = atx_search_next(s, &path, &nerr);
        if (rc == 1) {
            if (path) {
                AtxEntry e;
                AtxError serr;
                atx_error_clear(&serr);
                if (atx_stat_path(path, &e, &serr) == 0) {
                    g_free(e.name);
                    e.name = ui_search_relpath(job->root, path);
                    e.hidden = false;
                    if (e.name) {
                        if (count == cap) {
                            size_t ncap = cap ? cap * 2 : 32;
                            AtxEntry *ne =
                                g_try_renew(AtxEntry, entries, ncap);
                            if (ne) {
                                entries = ne;
                                cap = ncap;
                            }
                        }
                        if (count < cap) entries[count++] = e;
                        else atx_entry_clear(&e);
                    } else {
                        atx_entry_clear(&e);
                    }
                }
                g_free(path);
            }
            continue;
        }
        if (rc < 0 && nerr.message[0] && !r->err.message[0])
            r->err = nerr;
        break;
    }
    r->source = atx_search_source(s);
    r->truncated = atx_search_truncated(s);
    r->canceled = atx_search_canceled(s) ||
                  (cancellable && g_cancellable_is_cancelled(cancellable));
    atx_search_close(s);

    r->listing.entries = entries;
    r->listing.count = count;
    AtxListOptions so;
    atx_list_options_init(&so);
    so.show_hidden = true;
    so.dirs_first = false;
    so.sort_key = ATX_SORT_NAME;
    so.sort_descending = false;
    AtxError sort_err;
    atx_error_clear(&sort_err);
    (void)atx_dir_listing_sort(&r->listing, &so, &sort_err);
    r->ok = !r->canceled;
    g_task_return_pointer(task, r, ui_search_result_free);
}

static void ui_search_done(GObject *source, GAsyncResult *res, gpointer data) {
    (void)source;
    AtxUi *ui = data;
    UiSearchResult *r = g_task_propagate_pointer(G_TASK(res), NULL);
    if (!r) {
        if (!ui->destroying) {
            ui->search_busy = false;
            ui_spinner_set(ui, false);
            ui_update_selection(ui);
        }
        return;
    }
    if (ui->destroying || !ui->search_active ||
        r->gen != ui->search_gen) {
        ui_search_result_free(r);
        return;
    }
    g_clear_object(&ui->search_cancel);
    ui->search_busy = false;
    ui_spinner_set(ui, false);
    double search_ms = r->started_us
                           ? (double)(g_get_monotonic_time() -
                                      r->started_us) /
                                 1000.0
                           : 0.0;
    if (r->canceled) {
        atx_ui_debug("search canceled: \"%s\" (%.1f ms)",
                     ui->search_query ? ui->search_query : "", search_ms);
        ui_search_result_free(r);
        return;
    }
    if (!r->ok || !r->listing.path) {
        atx_ui_debug("search failed: \"%s\": %s (%.1f ms)",
                     ui->search_query ? ui->search_query : "",
                     r->err.message[0] ? r->err.message : "error", search_ms);
        char msg[640];
        snprintf(msg, sizeof msg, "%s",
                 r->err.message[0] ? r->err.message : "Search failed");
        char *copy = g_strdup(msg);
        ui_search_result_free(r);
        ui->search_active = false;
        g_clear_pointer(&ui->search_query, g_free);
        g_clear_pointer(&ui->search_root, g_free);
        if (!ui->destroying)
            ui_show_message(ui, GTK_MESSAGE_ERROR, "ATEX", copy);
        g_free(copy);
        ui_reload(ui);
        return;
    }
    atx_ui_debug("search done: \"%s\" root=%s matches=%zu source=%s%s "
                 "(%.1f ms)",
                 ui->search_query ? ui->search_query : "",
                 ui->search_root ? ui->search_root : "(null)",
                 r->listing.count,
                 r->source == ATX_SEARCH_SOURCE_ATFIND ? "atfind" : "scan",
                 r->truncated ? " truncated" : "", search_ms);
    ui->search_source = r->source;
    ui->search_truncated = r->truncated;
    ui->search_count = r->listing.count;
    size_t nres = r->listing.count;
    ui_install_listing(ui, &r->listing);
    if (nres == 0)
        atx_file_view_set_empty_message(ATX_FILE_VIEW(ui->view),
                                        "No matching files or folders");
    ui_update_selection(ui);
    ui_search_result_free(r);
}

static void ui_search_cancel_worker(AtxUi *ui) {
    if (!ui) return;
    ui->search_gen++;
    if (ui->search_cancel) {
        g_cancellable_cancel(ui->search_cancel);
        g_clear_object(&ui->search_cancel);
    }
}

static void ui_search_stop(AtxUi *ui, bool clear_entry) {
    if (!ui) return;
    ui_search_cancel_worker(ui);
    ui->search_active = false;
    ui->search_busy = false;
    ui->search_truncated = false;
    ui->search_count = 0;
    g_clear_pointer(&ui->search_query, g_free);
    g_clear_pointer(&ui->search_root, g_free);
    if (clear_entry && ui->search_entry) {
        ui->syncing_filter = true;
        gtk_entry_set_text(GTK_ENTRY(ui->search_entry), "");
        ui->syncing_filter = false;
    }
}

static void ui_search_start(AtxUi *ui) {
    if (!ui || !ui->search_entry || !ui->nav.current) return;
    const char *query = gtk_entry_get_text(GTK_ENTRY(ui->search_entry));
    if (!query || !query[0]) {
        ui_search_stop(ui, false);
        ui_reload(ui);
        return;
    }
    ui_search_cancel_worker(ui);
    ui->scan_gen++;
    ui->scan_busy = false;
    g_clear_pointer(&ui->search_query, g_free);
    g_clear_pointer(&ui->search_root, g_free);
    ui->search_query = g_strdup(query);
    ui->search_root = g_strdup(ui->nav.current);
    atx_ui_debug("search start: \"%s\" root=%s hidden=%d", query,
                 ui->search_root, ui->cfg.show_hidden ? 1 : 0);
    ui->search_active = true;
    ui->search_busy = true;
    ui->search_truncated = false;
    ui->search_count = 0;
    guint gen = ui->search_gen;
    ui->search_cancel = g_cancellable_new();

    ui_preview_close(ui);
    g_clear_pointer(&ui->pending_select_path, g_free);
    atx_file_view_clear_selection(ATX_FILE_VIEW(ui->view));
    atx_file_view_set_listing(ATX_FILE_VIEW(ui->view), NULL);
    atx_file_view_set_empty_message(ATX_FILE_VIEW(ui->view), NULL);
    atx_file_view_set_loading(ATX_FILE_VIEW(ui->view), true);
    ui_spinner_set(ui, true);
    ui_update_selection(ui);

    UiSearchJob *job = g_new0(UiSearchJob, 1);
    job->gen = gen;
    job->root = g_strdup(ui->search_root);
    job->pattern = g_strdup(ui->search_query);
    job->hidden = ui->cfg.show_hidden;
    job->started_us = g_get_monotonic_time();
    GTask *task = g_task_new(NULL, ui->search_cancel, ui_search_done, ui);
    g_task_set_task_data(task, job, ui_search_job_free);
    g_task_run_in_thread(task, ui_search_thread);
    g_object_unref(task);
}

static void ui_search_activate(GtkEntry *entry, gpointer data) {
    (void)entry;
    ui_search_start(data);
}

static void ui_search_stop_signal(GtkSearchEntry *entry, gpointer data) {
    (void)entry;
    AtxUi *ui = data;
    if (!ui || !ui->search_active) return;
    ui_search_stop(ui, true);
    ui_reload(ui);
}

static void ui_scan_done(GObject *source, GAsyncResult *res, gpointer data) {
    (void)source;
    AtxUi *ui = data;
    UiScanResult *r = g_task_propagate_pointer(G_TASK(res), NULL);
    if (!r) return;
    if (ui->destroying || r->gen != ui->scan_gen) {
        ui_scan_result_free(r);
        return;
    }
    ui->scan_busy = false;
    ui_spinner_set(ui, false);
    double scan_ms = r->started_us
                         ? (double)(g_get_monotonic_time() - r->started_us) /
                               1000.0
                         : 0.0;
    if (!r->ok) {
        AtxError err = r->err;
        atx_ui_debug("scan failed: %s: %s (%.1f ms)",
                     r->path ? r->path : "(null)",
                     err.message[0] ? err.message : "error", scan_ms);
        atx_file_view_set_loading(ATX_FILE_VIEW(ui->view), false);
        if (!atx_file_view_get_listing(ATX_FILE_VIEW(ui->view))) {
            atx_file_view_set_empty_message(
                ATX_FILE_VIEW(ui->view),
                err.message[0] ? err.message : "Cannot open this folder");
        }
        ui_update_selection(ui);
        if (!ui->destroying)
            ui_show_message(ui, GTK_MESSAGE_ERROR, "ATEX",
                            err.message[0] ? err.message
                                           : "Cannot open this folder");
        ui_scan_result_free(r);
        return;
    }
    atx_ui_debug("scan done: %s items=%zu (%.1f ms)",
                 r->path ? r->path : "(null)", r->listing.count, scan_ms);
    ui_install_listing(ui, &r->listing);
    if (r->has_snapshot) {
        UiStatJob *sjob = g_new0(UiStatJob, 1);
        sjob->gen = r->gen;
        sjob->listing = r->stats_snapshot;
        memset(&r->stats_snapshot, 0, sizeof r->stats_snapshot);
        r->has_snapshot = false;
        GTask *stask = g_task_new(NULL, NULL, ui_stat_done, ui);
        g_task_set_task_data(stask, sjob, ui_stat_job_free);
        g_task_run_in_thread(stask, ui_stat_thread);
        g_object_unref(stask);
    }
    ui_scan_result_free(r);
}

static void ui_scan_start(AtxUi *ui, bool clear_view) {
    if (!ui || ui->destroying || !ui->nav.current) return;
    if (ui->search_active || ui->search_busy) ui_search_stop(ui, false);
    guint gen = ++ui->scan_gen;
    if (clear_view) {
        ui_preview_close(ui);
        g_clear_pointer(&ui->pending_select_path, g_free);
        atx_file_view_clear_selection(ATX_FILE_VIEW(ui->view));
        atx_file_view_set_listing(ATX_FILE_VIEW(ui->view), NULL);
        atx_file_view_set_empty_message(ATX_FILE_VIEW(ui->view), NULL);
        atx_file_view_set_loading(ATX_FILE_VIEW(ui->view), true);
        /* Update path chrome immediately so the old folder's title,
         * breadcrumb and sidebar highlight never linger during a slow scan. */
        ui_update_title(ui);
        ui_update_nav_buttons(ui);
        ui_build_breadcrumbs(ui);
        ui_sync_sidebar(ui);
        ui_update_selection(ui);
    } else if (!atx_file_view_get_listing(ATX_FILE_VIEW(ui->view))) {
        atx_file_view_set_loading(ATX_FILE_VIEW(ui->view), true);
        ui_update_selection(ui);
    }
    ui->scan_busy = true;
    ui_spinner_set(ui, true);
    atx_ui_debug("scan start: %s (gen=%u)", ui->nav.current, gen);
    UiScanJob *job = g_new0(UiScanJob, 1);
    job->gen = gen;
    job->path = g_strdup(ui->nav.current);
    job->started_us = g_get_monotonic_time();
    atx_list_options_init(&job->opts);
    job->opts.show_hidden = ui->cfg.show_hidden;
    job->opts.sort_key = ui->cfg.sort_key;
    job->opts.sort_descending = ui->cfg.sort_descending;
    GTask *task = g_task_new(NULL, NULL, ui_scan_done, ui);
    g_task_set_task_data(task, job, ui_scan_job_free);
    g_task_run_in_thread(task, ui_scan_thread);
    g_object_unref(task);
}

static void ui_reload(AtxUi *ui) {
    if (!ui || !ui->nav.current) return;
    atx_ui_debug("reload: %s", ui->nav.current);
    ui_scan_start(ui, false);
}

static char *ui_resolve_input(AtxUi *ui, const char *input, AtxError *err) {
    char *expanded = atx_path_expand_home(input, ui->dirs.home, err);
    if (!expanded) return NULL;
    char *joined = NULL;
    if (expanded[0] == '/') {
        joined = expanded;
    } else {
        const char *base = ui->nav.current;
        char cwd[4096];
        if (!base) {
            if (!getcwd(cwd, sizeof cwd)) {
                int e = errno;
                free(expanded);
                atx_error_set_errno(err, ATX_ERR_IO, e, ".");
                return NULL;
            }
            base = cwd;
        }
        joined = atx_path_join(base, expanded, err);
        free(expanded);
    }
    if (!joined) return NULL;
    char *norm = atx_path_normalize(joined, err);
    free(joined);
    return norm;
}

static void ui_navigate_at_home(AtxUi *ui, const char *input,
                                bool full_home) {
    if (!input || !input[0]) return;
    AtxError err;
    atx_error_clear(&err);
    char *abs = ui_resolve_input(ui, input, &err);
    if (!abs) {
        atx_ui_debug("navigate: invalid path input=%s: %s", input,
                     err.message[0] ? err.message : "error");
        ui_show_error(ui, &err);
        return;
    }
    struct stat st;
    if (stat(abs, &st) != 0) {
        atx_error_set_errno(&err, ATX_ERR_IO, errno, abs);
        ui_show_error(ui, &err);
        free(abs);
        return;
    }
    if (!S_ISDIR(st.st_mode)) {
        atx_error_set(&err, ATX_ERR_NOT_DIR, "%s is not a folder", abs);
        ui_show_error(ui, &err);
        free(abs);
        return;
    }
    if (atx_nav_go(&ui->nav, abs, &err) != 0) {
        ui_show_error(ui, &err);
        free(abs);
        return;
    }
    atx_ui_debug("navigate: %s", ui->nav.current ? ui->nav.current : abs);
    free(abs);
    ui->home_full = full_home;
    ui_loc_popover_hide(ui);
    gtk_widget_set_visible(ui->loc_entry, FALSE);
    gtk_widget_set_visible(ui->crumb_scroll, TRUE);
    ui->syncing_filter = true;
    gtk_entry_set_text(GTK_ENTRY(ui->search_entry), "");
    ui->syncing_filter = false;
    atx_file_view_set_filter(ATX_FILE_VIEW(ui->view), "");
    ui_scan_start(ui, true);
    ui_watch_start(ui);
}

static void ui_navigate_at(AtxUi *ui, const char *input) {
    ui_navigate_at_home(ui, input, false);
}

static void ui_nav_back(GtkButton *btn, gpointer data) {
    (void)btn;
    AtxUi *ui = data;
    ui->home_full = false;
    AtxError err;
    atx_error_clear(&err);
    int r = atx_nav_back(&ui->nav, &err);
    if (r < 0) {
        ui_show_error(ui, &err);
    } else if (r > 0) {
        ui->syncing_filter = true;
        gtk_entry_set_text(GTK_ENTRY(ui->search_entry), "");
        ui->syncing_filter = false;
        ui_reload(ui);
        ui_watch_start(ui);
    }
}

static void ui_nav_forward(GtkButton *btn, gpointer data) {
    (void)btn;
    AtxUi *ui = data;
    ui->home_full = false;
    AtxError err;
    atx_error_clear(&err);
    int r = atx_nav_forward(&ui->nav, &err);
    if (r < 0) {
        ui_show_error(ui, &err);
    } else if (r > 0) {
        ui->syncing_filter = true;
        gtk_entry_set_text(GTK_ENTRY(ui->search_entry), "");
        ui->syncing_filter = false;
        ui_reload(ui);
        ui_watch_start(ui);
    }
}

static void ui_nav_up(GtkButton *btn, gpointer data) {
    (void)btn;
    AtxUi *ui = data;
    ui->home_full = false;
    AtxError err;
    atx_error_clear(&err);
    int r = atx_nav_up(&ui->nav, &err);
    if (r < 0) {
        ui_show_error(ui, &err);
    } else if (r > 0) {
        ui->syncing_filter = true;
        gtk_entry_set_text(GTK_ENTRY(ui->search_entry), "");
        ui->syncing_filter = false;
        ui_reload(ui);
        ui_watch_start(ui);
    }
}

static void ui_refresh(GtkButton *btn, gpointer data) {
    (void)btn;
    ui_reload(data);
}

static void ui_location_submit(GtkEntry *entry, gpointer data);

static void ui_loc_popover_hide(AtxUi *ui) {
    if (ui && ui->loc_popover && gtk_widget_get_visible(ui->loc_popover))
        gtk_popover_popdown(GTK_POPOVER(ui->loc_popover));
}

static void ui_loc_suggestion_clear(AtxUi *ui) {
    if (!ui || !ui->loc_list) return;
    GList *rows = gtk_container_get_children(GTK_CONTAINER(ui->loc_list));
    for (GList *l = rows; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
    g_list_free(rows);
}

static void ui_loc_build_suggest(AtxUi *ui) {
    ui->loc_popover = gtk_popover_new(ui->loc_entry);
    gtk_popover_set_modal(GTK_POPOVER(ui->loc_popover), FALSE);
    gtk_popover_set_position(GTK_POPOVER(ui->loc_popover), GTK_POS_BOTTOM);
    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sw),
                                                     TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(sw), 240);
    gtk_widget_set_size_request(sw, 360, -1);
    ui->loc_list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(ui->loc_list),
                                    GTK_SELECTION_SINGLE);
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(ui->loc_list), TRUE);
    g_signal_connect(ui->loc_list, "row-activated",
                     G_CALLBACK(ui_loc_row_activated), ui);
    gtk_container_add(GTK_CONTAINER(sw), ui->loc_list);
    gtk_container_add(GTK_CONTAINER(ui->loc_popover), sw);
    gtk_widget_show_all(sw);
}

static void ui_loc_apply_row(AtxUi *ui, GtkListBoxRow *row, bool navigate) {
    const char *path = g_object_get_data(G_OBJECT(row), "atx-suggest");
    if (!path) return;
    gtk_entry_set_text(GTK_ENTRY(ui->loc_entry), path);
    ui_loc_popover_hide(ui);
    if (navigate) {
        ui_location_submit(GTK_ENTRY(ui->loc_entry), ui);
    } else {
        gtk_widget_grab_focus(ui->loc_entry);
        gtk_editable_set_position(GTK_EDITABLE(ui->loc_entry), -1);
    }
}

static void ui_loc_row_activated(GtkListBox *box, GtkListBoxRow *row,
                                 gpointer data) {
    (void)box;
    AtxUi *ui = data;
    if (row) ui_loc_apply_row(ui, row, true);
}

static gint ui_loc_cmp(gconstpointer a, gconstpointer b) {
    return g_ascii_strcasecmp(*(char *const *)a, *(char *const *)b);
}

/* Build path suggestions for the typed location under the entry. Only
 * directories are suggested; hidden folders appear when the prefix starts
 * with '.' or Show hidden files is on. */
static void ui_loc_update_suggest(AtxUi *ui, const char *text) {
    if (!ui->loc_popover || !ui->loc_entry ||
        !gtk_widget_get_visible(ui->loc_entry) || !text || !text[0]) {
        ui_loc_popover_hide(ui);
        return;
    }
    char *typed_dir = NULL;
    char *scan_dir = NULL;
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
    AtxError err;
    atx_error_clear(&err);
    if (absolute) {
        scan_dir = atx_path_expand_home(typed_dir, ui->dirs.home, &err);
    } else if (!typed_dir[0]) {
        char cwd[4096];
        const char *base_abs = ui->nav.current;
        if (!base_abs && !getcwd(cwd, sizeof cwd)) base_abs = NULL;
        if (!base_abs) base_abs = ui->dirs.home ? ui->dirs.home : "/";
        scan_dir = g_strdup(base_abs);
    } else {
        char cwd[4096];
        const char *base_abs = ui->nav.current;
        if (!base_abs && !getcwd(cwd, sizeof cwd)) base_abs = NULL;
        if (!base_abs) base_abs = ui->dirs.home ? ui->dirs.home : "/";
        size_t tl = strlen(typed_dir);
        if (tl > 1 && typed_dir[tl - 1] == '/')
            typed_dir[tl - 1] = '\0';
        scan_dir = g_build_filename(base_abs, typed_dir, NULL);
    }
    if (!scan_dir) {
        g_free(typed_dir);
        ui_loc_popover_hide(ui);
        return;
    }

    GPtrArray *sugs = g_ptr_array_new_with_free_func(g_free);
    DIR *d = opendir(scan_dir);
    if (d) {
        size_t blen = strlen(base);
        bool allow_hidden = ui->cfg.show_hidden || (blen > 0 && base[0] == '.');
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            const char *name = de->d_name;
            if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
            if (name[0] == '.' && !allow_hidden) continue;
            if (blen > 0 && g_ascii_strncasecmp(name, base, blen) != 0)
                continue;
            char *full = g_build_filename(scan_dir, name, NULL);
            struct stat st;
            bool is_dir = full && stat(full, &st) == 0 && S_ISDIR(st.st_mode);
            g_free(full);
            if (!is_dir) continue;
            g_ptr_array_add(sugs, g_strdup_printf("%s%s/", typed_dir, name));
            if (sugs->len >= 64) break;
        }
        closedir(d);
    }
    g_free(scan_dir);
    g_free(typed_dir);

    ui_loc_suggestion_clear(ui);
    if (sugs->len == 0) {
        g_ptr_array_free(sugs, TRUE);
        ui_loc_popover_hide(ui);
        return;
    }
    g_ptr_array_sort(sugs, ui_loc_cmp);
    guint n = sugs->len > 12 ? 12 : sugs->len;
    for (guint i = 0; i < n; i++) {
        const char *sug = g_ptr_array_index(sugs, i);
        GtkWidget *row = gtk_list_box_row_new();
        GtkWidget *lbl = gtk_label_new(sug);
        gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_MIDDLE);
        gtk_widget_set_margin_start(lbl, 8);
        gtk_widget_set_margin_end(lbl, 8);
        gtk_widget_set_margin_top(lbl, 5);
        gtk_widget_set_margin_bottom(lbl, 5);
        gtk_container_add(GTK_CONTAINER(row), lbl);
        g_object_set_data_full(G_OBJECT(row), "atx-suggest", g_strdup(sug),
                               g_free);
        gtk_widget_show_all(row);
        gtk_container_add(GTK_CONTAINER(ui->loc_list), row);
    }
    g_ptr_array_free(sugs, TRUE);

    if (!gtk_widget_get_visible(ui->loc_popover))
        gtk_popover_popup(GTK_POPOVER(ui->loc_popover));
    else
        gtk_widget_queue_resize(ui->loc_popover);
    gtk_widget_grab_focus(ui->loc_entry);
}

static void ui_location_changed(GtkEntry *entry, gpointer data) {
    AtxUi *ui = data;
    ui_loc_update_suggest(ui, gtk_entry_get_text(entry));
}

static void ui_loc_move_selection(AtxUi *ui, bool down) {
    GList *rows = gtk_container_get_children(GTK_CONTAINER(ui->loc_list));
    guint n = g_list_length(rows);
    if (n == 0) {
        g_list_free(rows);
        return;
    }
    GtkListBoxRow *sel =
        gtk_list_box_get_selected_row(GTK_LIST_BOX(ui->loc_list));
    int idx = -1;
    for (guint i = 0; i < n; i++) {
        if (g_list_nth_data(rows, i) == sel) {
            idx = (int)i;
            break;
        }
    }
    int nidx = down ? (idx + 1 < (int)n ? idx + 1 : 0)
                    : (idx <= 0 ? (int)n - 1 : idx - 1);
    gtk_list_box_select_row(GTK_LIST_BOX(ui->loc_list),
                            GTK_LIST_BOX_ROW(g_list_nth_data(rows, nidx)));
    g_list_free(rows);
}

static GtkListBoxRow *ui_loc_first_row(AtxUi *ui) {
    GList *rows = gtk_container_get_children(GTK_CONTAINER(ui->loc_list));
    GtkListBoxRow *row = rows ? GTK_LIST_BOX_ROW(rows->data) : NULL;
    g_list_free(rows);
    return row;
}

static void ui_location_submit(GtkEntry *entry, gpointer data) {
    AtxUi *ui = data;
    ui_loc_popover_hide(ui);
    const char *text = gtk_entry_get_text(entry);
    if (!text || !text[0]) {
        gtk_widget_set_visible(ui->loc_entry, FALSE);
        gtk_widget_set_visible(ui->crumb_scroll, TRUE);
        return;
    }
    char *copy = g_strdup(text);
    gtk_widget_set_visible(ui->loc_entry, FALSE);
    gtk_widget_set_visible(ui->crumb_scroll, TRUE);
    ui_navigate_at(ui, copy);
    g_free(copy);
}

static gboolean ui_location_key(GtkWidget *w, GdkEventKey *ev, gpointer data) {
    (void)w;
    AtxUi *ui = data;
    bool pop = ui->loc_popover && gtk_widget_get_visible(ui->loc_popover);
    if (pop && (ev->keyval == GDK_KEY_Down || ev->keyval == GDK_KEY_Up)) {
        ui_loc_move_selection(ui, ev->keyval == GDK_KEY_Down);
        return TRUE;
    }
    if (pop && ev->keyval == GDK_KEY_Tab) {
        GtkListBoxRow *row =
            gtk_list_box_get_selected_row(GTK_LIST_BOX(ui->loc_list));
        if (!row) row = ui_loc_first_row(ui);
        if (row) {
            ui_loc_apply_row(ui, row, false);
            return TRUE;
        }
    }
    if (pop &&
        (ev->keyval == GDK_KEY_Return || ev->keyval == GDK_KEY_KP_Enter)) {
        GtkListBoxRow *row =
            gtk_list_box_get_selected_row(GTK_LIST_BOX(ui->loc_list));
        if (row) {
            ui_loc_apply_row(ui, row, true);
            return TRUE;
        }
    }
    if (ev->keyval == GDK_KEY_Escape) {
        if (pop) {
            ui_loc_popover_hide(ui);
            return TRUE;
        }
        gtk_widget_set_visible(ui->loc_entry, FALSE);
        gtk_widget_set_visible(ui->crumb_scroll, TRUE);
        gtk_widget_grab_focus(ui->view);
        return TRUE;
    }
    return FALSE;
}

static void ui_location_edit(GtkButton *btn, gpointer data) {
    (void)btn;
    AtxUi *ui = data;
    ui_loc_popover_hide(ui);
    gtk_entry_set_text(GTK_ENTRY(ui->loc_entry), ui->nav.current ? ui->nav.current : "");
    gtk_widget_set_visible(ui->crumb_scroll, FALSE);
    gtk_widget_set_visible(ui->loc_entry, TRUE);
    gtk_widget_grab_focus(ui->loc_entry);
    gtk_editable_select_region(GTK_EDITABLE(ui->loc_entry), 0, -1);
}

/* Clicking empty space anywhere on the breadcrumb bar turns it into the
 * editable location entry, so the pencil button is optional. */
static gboolean ui_addr_bar_press(GtkWidget *widget, GdkEventButton *ev,
                                  gpointer data) {
    (void)widget;
    if (ev->type != GDK_BUTTON_PRESS || ev->button != 1) return FALSE;
    ui_location_edit(NULL, data);
    return TRUE;
}

static void ui_filter_changed(GtkEditable *editable, gpointer data) {
    AtxUi *ui = data;
    if (ui->syncing_filter) return;
    const char *text = gtk_entry_get_text(GTK_ENTRY(editable));
    if (ui->search_active || ui->search_busy) {
        ui_search_stop(ui, false);
        atx_file_view_set_filter(ATX_FILE_VIEW(ui->view), text);
        ui_reload(ui);
        return;
    }
    atx_file_view_set_filter(ATX_FILE_VIEW(ui->view), text);
    ui_update_selection(ui);
}

/* ---------------- image preview sidebar ---------------- */

static void ui_lookup_color(GtkWidget *w, const char *name,
                            const GdkRGBA *fallback, GdkRGBA *out) {
    GtkStyleContext *sc = w ? gtk_widget_get_style_context(w) : NULL;
    if (sc && gtk_style_context_lookup_color(sc, name, out)) return;
    *out = *fallback;
}

static void ui_round_rect(cairo_t *cr, double x, double y, double w,
                          double h, double r) {
    if (r > w / 2.0) r = w / 2.0;
    if (r > h / 2.0) r = h / 2.0;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2.0, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2.0);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2.0, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3.0 * G_PI / 2.0);
    cairo_close_path(cr);
}

static double ui_ease_out(double t) {
    if (t <= 0.0) return 0.0;
    if (t >= 1.0) return 1.0;
    double inv = 1.0 - t;
    return 1.0 - inv * inv * inv;
}

static gboolean ui_preview_tick(gpointer data) {
    AtxUi *ui = data;
    if (!ui || ui->destroying) return G_SOURCE_REMOVE;
    gint64 now = g_get_monotonic_time();
    double dt = (double)(now - ui->preview_anim_last) / 1e6;
    ui->preview_anim_last = now;
    if (dt < 0.0 || dt > 0.12) dt = 0.03;
    if (ui->preview_loading) {
        ui->preview_phase += dt * 4.2;
        if (ui->preview_phase > 6.283185307) ui->preview_phase -= 6.283185307;
    }
    if (ui->preview_anim < 1.0) {
        ui->preview_anim += dt / 0.18;
        if (ui->preview_anim > 1.0) ui->preview_anim = 1.0;
    }
    if (ui->preview_image) gtk_widget_queue_draw(ui->preview_image);
    if (!ui->preview_loading && ui->preview_anim >= 1.0) {
        ui->preview_timer = 0;
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static void ui_preview_timer_stop(AtxUi *ui) {
    if (ui && ui->preview_timer) {
        g_source_remove(ui->preview_timer);
        ui->preview_timer = 0;
    }
}

static void ui_preview_timer_sync(AtxUi *ui) {
    if (!ui) return;
    if (ui->preview_timer) return;
    ui->preview_anim_last = g_get_monotonic_time();
    ui->preview_timer = g_timeout_add(16, ui_preview_tick, ui);
}

static void ui_preview_reset(AtxUi *ui) {
    if (!ui) return;
    ui->preview_gen++;
    ui_preview_timer_stop(ui);
    ui->preview_loading = false;
    ui->preview_anim = 1.0;
    ui->preview_phase = 0.0;
    g_clear_pointer(&ui->preview_pixbuf, g_object_unref);
    g_clear_pointer(&ui->preview_path, g_free);
    g_clear_pointer(&ui->preview_error, g_free);
    ui->preview_orig_w = 0;
    ui->preview_orig_h = 0;
    ui->preview_hover = false;
    ui->preview_fs_hover = false;
    if (ui->preview_image) {
        GdkWindow *win = gtk_widget_get_window(ui->preview_image);
        if (win) gdk_window_set_cursor(win, NULL);
    }
    if (ui->preview_meta_grid) {
        GList *children = gtk_container_get_children(
            GTK_CONTAINER(ui->preview_meta_grid));
        for (GList *l = children; l; l = l->next)
            gtk_widget_destroy(GTK_WIDGET(l->data));
        g_list_free(children);
    }
    if (ui->preview_title) gtk_label_set_text(GTK_LABEL(ui->preview_title), "Preview");
    if (ui->preview_image) gtk_widget_queue_draw(ui->preview_image);
}

static void ui_preview_close(AtxUi *ui) {
    if (!ui) return;
    if (ui->preview_revealer)
        gtk_revealer_set_reveal_child(GTK_REVEALER(ui->preview_revealer),
                                      FALSE);
    ui->fullscreen_gen++;
    if (ui->preview_fullscreen) {
        GtkWidget *fw = ui->preview_fullscreen;
        ui->preview_fullscreen = NULL;
        ui->preview_fs_area = NULL;
        gtk_widget_destroy(fw);
    }
    ui_preview_reset(ui);
}

static void ui_preview_close_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    ui_preview_close(data);
}

static bool ui_preview_fs_rect(AtxUi *ui, int *x, int *y, int *w, int *h) {
    if (!ui || !ui->preview_image || !ui->preview_pixbuf) return false;
    int aw = gtk_widget_get_allocated_width(ui->preview_image);
    int bw = 116, bh = 30, m = 10;
    int bx = aw - bw - m;
    if (bx < 6) bx = 6;
    if (x) *x = bx;
    if (y) *y = m;
    if (w) *w = bw;
    if (h) *h = bh;
    return true;
}

static gboolean ui_preview_draw(GtkWidget *widget, cairo_t *cr,
                                gpointer data) {
    AtxUi *ui = data;
    int w = gtk_widget_get_allocated_width(widget);
    int h = gtk_widget_get_allocated_height(widget);
    if (w <= 0 || h <= 0) return TRUE;
    GdkRGBA fb_bg = {0.90, 0.91, 0.93, 1.0}, bg;
    ui_lookup_color(widget, "atex_header_color", &fb_bg, &bg);
    cairo_set_source_rgb(cr, bg.red, bg.green, bg.blue);
    cairo_paint(cr);
    if (ui && ui->preview_loading && !ui->preview_pixbuf) {
        GdkRGBA fb_accent = {0.25, 0.48, 0.85, 1.0}, accent;
        ui_lookup_color(widget, "atex_selection_color", &fb_accent, &accent);
        double cx = w / 2.0;
        double cy = h / 2.0 - 14.0;
        cairo_save(cr);
        cairo_set_line_width(cr, 2.6);
        GdkRGBA track = accent;
        track.alpha = 0.16;
        cairo_set_source_rgba(cr, track.red, track.green, track.blue,
                              track.alpha);
        cairo_arc(cr, cx, cy, 13.0, 0.0, 6.283185307);
        cairo_stroke(cr);
        cairo_set_source_rgba(cr, accent.red, accent.green, accent.blue, 1.0);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_arc(cr, cx, cy, 13.0, ui->preview_phase,
                  ui->preview_phase + 1.7);
        cairo_stroke(cr);
        cairo_restore(cr);
        GdkRGBA fb_text = {0.15, 0.16, 0.20, 1.0}, text;
        ui_lookup_color(widget, "atex_text_color", &fb_text, &text);
        PangoLayout *layout = pango_cairo_create_layout(cr);
        PangoFontDescription *fd = pango_font_description_from_string("Sans 9");
        pango_layout_set_font_description(layout, fd);
        pango_font_description_free(fd);
        pango_layout_set_text(layout, "Loading preview\xe2\x80\xa6", -1);
        PangoRectangle logical;
        pango_layout_get_pixel_extents(layout, NULL, &logical);
        cairo_set_source_rgba(cr, text.red, text.green, text.blue, 0.65);
        cairo_move_to(cr, cx - logical.width / 2.0, cy + 26.0);
        pango_cairo_show_layout(cr, layout);
        g_object_unref(layout);
    } else if (ui && ui->preview_pixbuf) {
        GdkPixbuf *pb = ui->preview_pixbuf;
        int pw = gdk_pixbuf_get_width(pb);
        int ph = gdk_pixbuf_get_height(pb);
        if (pw > 0 && ph > 0) {
            double avail_w = w - 24.0;
            double avail_h = h - 24.0;
            if (avail_w < 12.0) avail_w = 12.0;
            if (avail_h < 12.0) avail_h = 12.0;
            double sx = avail_w / (double)pw;
            double sy = avail_h / (double)ph;
            double scale = sx < sy ? sx : sy;
            double dw = pw * scale, dh = ph * scale;
            cairo_save(cr);
            cairo_translate(cr, (w - dw) / 2.0, (h - dh) / 2.0);
            cairo_scale(cr, scale, scale);
            gdk_cairo_set_source_pixbuf(cr, pb, 0, 0);
            cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
            double alpha = ui_ease_out(ui->preview_anim);
            cairo_paint_with_alpha(cr, alpha);
            cairo_restore(cr);
        }
        if (ui->preview_hover && ui_ease_out(ui->preview_anim) > 0.98) {
            int bx, by, bw, bh;
            if (ui_preview_fs_rect(ui, &bx, &by, &bw, &bh)) {
                GdkRGBA fb_menu = {0.98, 0.98, 0.99, 1.0}, menu;
                GdkRGBA fb_hover = {0.85, 0.90, 0.98, 1.0}, hover;
                GdkRGBA fb_border = {0.72, 0.75, 0.80, 1.0}, border;
                GdkRGBA fb_text = {0.12, 0.13, 0.15, 1.0}, text;
                ui_lookup_color(widget, "atex_menu_color", &fb_menu, &menu);
                ui_lookup_color(widget, "atex_hover_color", &fb_hover, &hover);
                ui_lookup_color(widget, "atex_border_color", &fb_border,
                                &border);
                ui_lookup_color(widget, "atex_text_color", &fb_text, &text);
                GdkRGBA fill = ui->preview_fs_hover ? hover : menu;
                cairo_set_source_rgba(cr, fill.red, fill.green, fill.blue, 0.96);
                ui_round_rect(cr, bx, by, bw, bh, 8.0);
                cairo_fill_preserve(cr);
                cairo_set_source_rgba(cr, border.red, border.green, border.blue,
                                      0.90);
                cairo_set_line_width(cr, 1.0);
                cairo_stroke(cr);
                PangoLayout *layout = pango_cairo_create_layout(cr);
                PangoFontDescription *fd =
                    pango_font_description_from_string("Sans 9");
                pango_layout_set_font_description(layout, fd);
                pango_font_description_free(fd);
                pango_layout_set_text(layout, "Fullscreen", -1);
                PangoRectangle logical;
                pango_layout_get_pixel_extents(layout, NULL, &logical);
                cairo_set_source_rgb(cr, text.red, text.green, text.blue);
                cairo_move_to(cr, bx + (bw - logical.width) / 2.0,
                              by + (bh - logical.height) / 2.0);
                pango_cairo_show_layout(cr, layout);
                g_object_unref(layout);
            }
        }
    } else {
        const char *msg =
            (ui && ui->preview_error)
                ? ui->preview_error
                : "Select an image and press Enter to preview";
        PangoLayout *layout = pango_cairo_create_layout(cr);
        PangoFontDescription *fd =
            pango_font_description_from_string("Sans 10");
        pango_layout_set_font_description(layout, fd);
        pango_font_description_free(fd);
        pango_layout_set_width(layout, (w - 40) * PANGO_SCALE);
        pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
        pango_layout_set_alignment(layout, PANGO_ALIGN_CENTER);
        pango_layout_set_text(layout, msg, -1);
        GdkRGBA fb_text = {0.15, 0.16, 0.20, 1.0}, text;
        ui_lookup_color(widget, "atex_text_color", &fb_text, &text);
        cairo_set_source_rgba(cr, text.red, text.green, text.blue, 0.72);
        int tw, th;
        pango_layout_get_pixel_size(layout, &tw, &th);
        cairo_move_to(cr, (w - tw) / 2.0, (h - th) / 2.0);
        pango_cairo_show_layout(cr, layout);
        g_object_unref(layout);
    }
    return TRUE;
}

static gboolean ui_preview_enter(GtkWidget *widget, GdkEventCrossing *ev,
                                 gpointer data) {
    (void)widget;
    (void)ev;
    AtxUi *ui = data;
    if (ui) {
        ui->preview_hover = true;
        if (ui->preview_image) gtk_widget_queue_draw(ui->preview_image);
    }
    return FALSE;
}

static gboolean ui_preview_leave(GtkWidget *widget, GdkEventCrossing *ev,
                                 gpointer data) {
    (void)ev;
    AtxUi *ui = data;
    if (ui) {
        ui->preview_hover = false;
        ui->preview_fs_hover = false;
        GdkWindow *win = gtk_widget_get_window(widget);
        if (win) gdk_window_set_cursor(win, NULL);
        gtk_widget_queue_draw(widget);
    }
    return FALSE;
}

static gboolean ui_preview_motion(GtkWidget *widget, GdkEventMotion *ev,
                                  gpointer data) {
    AtxUi *ui = data;
    if (!ui) return FALSE;
    int x, y, bw, bh;
    bool over = false;
    if (ui_preview_fs_rect(ui, &x, &y, &bw, &bh))
        over = ev->x >= x && ev->x < x + bw && ev->y >= y && ev->y < y + bh;
    if (over != ui->preview_fs_hover) {
        ui->preview_fs_hover = over;
        GdkWindow *win = gtk_widget_get_window(widget);
        if (win) {
            if (over) {
                if (!ui->preview_hand_cursor) {
                    GdkDisplay *disp = gdk_window_get_display(win);
                    ui->preview_hand_cursor =
                        gdk_cursor_new_for_display(disp, GDK_HAND2);
                }
                gdk_window_set_cursor(win, ui->preview_hand_cursor);
            } else {
                gdk_window_set_cursor(win, NULL);
            }
        }
        gtk_widget_queue_draw(widget);
    }
    return FALSE;
}

static gboolean ui_fullscreen_draw(GtkWidget *widget, cairo_t *cr,
                                   gpointer data) {
    (void)data;
    int w = gtk_widget_get_allocated_width(widget);
    int h = gtk_widget_get_allocated_height(widget);
    if (w <= 0 || h <= 0) return TRUE;
    cairo_set_source_rgb(cr, 0.0, 0.0, 0.0);
    cairo_paint(cr);
    GdkPixbuf *pb =
        g_object_get_data(G_OBJECT(widget), "atx-fullscreen-pixbuf");
    if (!pb) return TRUE;
    int pw = gdk_pixbuf_get_width(pb);
    int ph = gdk_pixbuf_get_height(pb);
    if (pw <= 0 || ph <= 0) return TRUE;
    double sx = (double)w / (double)pw;
    double sy = (double)h / (double)ph;
    double scale = sx < sy ? sx : sy;
    double dw = pw * scale, dh = ph * scale;
    cairo_save(cr);
    cairo_translate(cr, (w - dw) / 2.0, (h - dh) / 2.0);
    cairo_scale(cr, scale, scale);
    gdk_cairo_set_source_pixbuf(cr, pb, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
    cairo_paint(cr);
    cairo_restore(cr);
    return TRUE;
}

static gboolean ui_fullscreen_key(GtkWidget *widget, GdkEventKey *ev,
                                  gpointer data) {
    (void)data;
    if (ev->keyval == GDK_KEY_Escape || ev->keyval == GDK_KEY_q ||
        ev->keyval == GDK_KEY_Q || ev->keyval == GDK_KEY_F11) {
        gtk_widget_destroy(widget);
        return TRUE;
    }
    return FALSE;
}

static void ui_fullscreen_destroy(GtkWidget *widget, gpointer data) {
    (void)widget;
    AtxUi *ui = data;
    if (ui) {
        ui->preview_fullscreen = NULL;
        ui->preview_fs_area = NULL;
        ui->fullscreen_gen++;
    }
}

typedef struct {
    char *path;
    int width;
    int height;
    AtxUi *ui;
    guint gen;
} UiFsJob;

static void ui_fs_job_free(gpointer ptr) {
    UiFsJob *job = ptr;
    if (!job) return;
    g_free(job->path);
    g_free(job);
}

static void ui_fullscreen_decode_thread(GTask *task, gpointer source,
                                        gpointer data, GCancellable *cancellable) {
    (void)source;
    (void)cancellable;
    UiFsJob *job = data;
    GdkPixbuf *pb = NULL;
    struct stat st;
    if (job && job->path && stat(job->path, &st) == 0 &&
        (uint64_t)st.st_size <= UI_PREVIEW_MAX_FILE) {
        GError *err = NULL;
        pb = gdk_pixbuf_new_from_file_at_scale(job->path, job->width,
                                               job->height, TRUE, &err);
        if (err) g_error_free(err);
    }
    g_task_return_pointer(task, pb, (GDestroyNotify)g_object_unref);
}

static void ui_fullscreen_decode_done(GObject *source, GAsyncResult *res,
                                      gpointer data) {
    (void)source;
    (void)data;
    GTask *task = G_TASK(res);
    UiFsJob *job = g_task_get_task_data(task);
    AtxUi *ui = job ? job->ui : NULL;
    guint gen = job ? job->gen : 0;
    GdkPixbuf *pb = g_task_propagate_pointer(task, NULL);
    if (pb && ui && !ui->destroying && gen == ui->fullscreen_gen &&
        ui->preview_fs_area) {
        g_object_set_data_full(G_OBJECT(ui->preview_fs_area),
                               "atx-fullscreen-pixbuf", pb, g_object_unref);
        gtk_widget_queue_draw(ui->preview_fs_area);
    } else if (pb) {
        g_object_unref(pb);
    }
}

static void ui_preview_fullscreen_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    AtxUi *ui = data;
    if (!ui || !ui->preview_path) return;
    if (ui->preview_fullscreen) {
        gtk_window_present(GTK_WINDOW(ui->preview_fullscreen));
        return;
    }
    GdkDisplay *disp = gtk_widget_get_display(ui->window);
    GdkMonitor *mon =
        disp ? gdk_display_get_primary_monitor(disp) : NULL;
    if (!mon && disp) mon = gdk_display_get_monitor(disp, 0);
    GdkRectangle geom = {0, 0, 1920, 1080};
    if (mon) gdk_monitor_get_geometry(mon, &geom);
    int sw = geom.width > 0 ? geom.width : 1920;
    int sh = geom.height > 0 ? geom.height : 1080;
    GdkPixbuf *initial = ui->preview_pixbuf
                             ? g_object_ref(ui->preview_pixbuf)
                             : NULL;
    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(win), "ATEX Image Preview");
    gtk_window_set_transient_for(GTK_WINDOW(win), GTK_WINDOW(ui->window));
    gtk_window_set_destroy_with_parent(GTK_WINDOW(win), TRUE);
    gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
    gtk_window_set_default_size(GTK_WINDOW(win), sw, sh);
    gtk_window_move(GTK_WINDOW(win), geom.x, geom.y);
    gtk_style_context_add_class(gtk_widget_get_style_context(win),
                                "atex-fullscreen");
    GtkWidget *overlay = gtk_overlay_new();
    GtkWidget *area = gtk_drawing_area_new();
    gtk_widget_set_hexpand(area, TRUE);
    gtk_widget_set_vexpand(area, TRUE);
    if (initial)
        g_object_set_data_full(G_OBJECT(area), "atx-fullscreen-pixbuf",
                               initial, g_object_unref);
    g_signal_connect(area, "draw", G_CALLBACK(ui_fullscreen_draw), NULL);
    gtk_container_add(GTK_CONTAINER(overlay), area);
    GtkWidget *exit_btn = gtk_button_new_with_label("Exit fullscreen (Esc)");
    gtk_style_context_add_class(gtk_widget_get_style_context(exit_btn),
                                "atex-fullscreen-exit");
    gtk_widget_set_halign(exit_btn, GTK_ALIGN_END);
    gtk_widget_set_valign(exit_btn, GTK_ALIGN_START);
    gtk_widget_set_margin_end(exit_btn, 18);
    gtk_widget_set_margin_top(exit_btn, 18);
    g_signal_connect_swapped(exit_btn, "clicked",
                             G_CALLBACK(gtk_widget_destroy), win);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), exit_btn);
    gtk_container_add(GTK_CONTAINER(win), overlay);
    g_signal_connect(win, "key-press-event", G_CALLBACK(ui_fullscreen_key),
                     ui);
    g_signal_connect(win, "destroy", G_CALLBACK(ui_fullscreen_destroy), ui);
    ui->preview_fullscreen = win;
    ui->preview_fs_area = area;
    gtk_widget_show_all(win);
    gtk_window_resize(GTK_WINDOW(win), sw, sh);
    gtk_window_move(GTK_WINDOW(win), geom.x, geom.y);
    gtk_window_fullscreen(GTK_WINDOW(win));
    gtk_window_present(GTK_WINDOW(win));

    guint fsgen = ++ui->fullscreen_gen;
    UiFsJob *job = g_new0(UiFsJob, 1);
    job->path = g_strdup(ui->preview_path);
    job->width = sw;
    job->height = sh;
    job->ui = ui;
    job->gen = fsgen;
    GTask *task = g_task_new(NULL, NULL, ui_fullscreen_decode_done, NULL);
    g_task_set_task_data(task, job, ui_fs_job_free);
    g_task_run_in_thread(task, ui_fullscreen_decode_thread);
    g_object_unref(task);
}

static gboolean ui_preview_button(GtkWidget *widget, GdkEventButton *ev,
                                  gpointer data) {
    (void)widget;
    AtxUi *ui = data;
    if (!ui || ev->button != 1) return FALSE;
    int x, y, bw, bh;
    if (ui_preview_fs_rect(ui, &x, &y, &bw, &bh) && ev->x >= x &&
        ev->x < x + bw && ev->y >= y && ev->y < y + bh) {
        if (ev->type == GDK_BUTTON_PRESS) {
            ui_preview_fullscreen_clicked(NULL, ui);
            return TRUE;
        }
    }
    if (ev->type == GDK_2BUTTON_PRESS && ui->preview_pixbuf) {
        ui_preview_fullscreen_clicked(NULL, ui);
        return TRUE;
    }
    return FALSE;
}

static void ui_preview_add_row(GtkWidget *grid, int row, const char *key,
                               const char *value) {
    GtkWidget *k = gtk_label_new(key);
    gtk_label_set_xalign(GTK_LABEL(k), 0.0f);
    gtk_widget_set_valign(k, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(k),
                                "atex-preview-key");
    GtkWidget *v = gtk_label_new(value ? value : "");
    gtk_label_set_xalign(GTK_LABEL(v), 0.0f);
    gtk_label_set_line_wrap(GTK_LABEL(v), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(v), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(v), 28);
    gtk_label_set_selectable(GTK_LABEL(v), TRUE);
    gtk_widget_set_hexpand(v, TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(v),
                                "atex-preview-val");
    gtk_grid_attach(GTK_GRID(grid), k, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), v, 1, row, 1, 1);
    gtk_widget_show(k);
    gtk_widget_show(v);
}

typedef struct {
    guint gen;
    char *path;
    GdkPixbuf *pixbuf;
    char *error;
    char *fmt_desc;
    int ow;
    int oh;
    bool have_st;
    struct stat st;
} UiPreviewResult;

typedef struct {
    guint gen;
    char *path;
} UiPreviewJob;

static void ui_preview_job_free(gpointer ptr) {
    UiPreviewJob *job = ptr;
    if (!job) return;
    g_free(job->path);
    g_free(job);
}

static void ui_preview_result_free(gpointer ptr) {
    UiPreviewResult *r = ptr;
    if (!r) return;
    g_clear_pointer(&r->pixbuf, g_object_unref);
    g_free(r->path);
    g_free(r->error);
    g_free(r->fmt_desc);
    g_free(r);
}

static void ui_preview_thread(GTask *task, gpointer source, gpointer data,
                              GCancellable *cancellable) {
    (void)source;
    (void)cancellable;
    UiPreviewJob *job = data;
    UiPreviewResult *r = g_new0(UiPreviewResult, 1);
    r->gen = job ? job->gen : 0;
    r->path = (job && job->path) ? g_strdup(job->path) : NULL;
    const char *path = r->path;
    if (!path) {
        r->error = g_strdup("No image selected");
        g_task_return_pointer(task, r, ui_preview_result_free);
        return;
    }
    struct stat st;
    memset(&st, 0, sizeof st);
    r->have_st = stat(path, &st) == 0;
    int ow = 0, oh = 0;
    GdkPixbufFormat *fmt = gdk_pixbuf_get_file_info(path, &ow, &oh);
    r->fmt_desc = fmt ? gdk_pixbuf_format_get_description(fmt) : NULL;
    bool too_big =
        r->have_st && (uint64_t)st.st_size > (uint64_t)UI_PREVIEW_MAX_FILE;
    if (too_big) {
        r->error = g_strdup("Image is too large to preview");
    } else {
        GError *err = NULL;
        GdkPixbuf *pb =
            gdk_pixbuf_new_from_file_at_scale(path, 900, 900, TRUE, &err);
        if (!pb) {
            r->error = g_strdup_printf(
                "Cannot preview image%s%s",
                (err && err->message) ? ": " : "",
                (err && err->message) ? err->message : "");
            if (err) g_error_free(err);
        } else {
            r->pixbuf = pb;
            if (ow <= 0) ow = gdk_pixbuf_get_width(pb);
            if (oh <= 0) oh = gdk_pixbuf_get_height(pb);
        }
    }
    r->ow = ow;
    r->oh = oh;
    r->st = st;
    g_task_return_pointer(task, r, ui_preview_result_free);
}

static void ui_preview_decode_done(GObject *source, GAsyncResult *res,
                                   gpointer data) {
    (void)source;
    AtxUi *ui = data;
    UiPreviewResult *r = g_task_propagate_pointer(G_TASK(res), NULL);
    if (!r) return;
    if (!ui || ui->destroying || r->gen != ui->preview_gen) {
        ui_preview_result_free(r);
        return;
    }
    ui->preview_loading = false;
    ui->preview_pixbuf = r->pixbuf;
    r->pixbuf = NULL;
    ui->preview_error = r->error;
    r->error = NULL;
    ui->preview_orig_w = r->ow;
    ui->preview_orig_h = r->oh;
    ui->preview_anim = 0.0;
    ui_preview_timer_sync(ui);

    GtkWidget *grid = ui->preview_meta_grid;
    char *base = r->path ? g_path_get_basename(r->path) : NULL;
    const char *path = r->path;
    if (grid && path) {
        int row = 0;
        if (base && base[0]) ui_preview_add_row(grid, row++, "Name", base);
        if (r->have_st) {
            char type[96];
            atx_entry_type_label(path, atx_entry_kind_from_mode(r->st.st_mode),
                                 true, type, sizeof type);
            ui_preview_add_row(grid, row++, "Type", type);
        }
        if (r->fmt_desc && r->fmt_desc[0])
            ui_preview_add_row(grid, row++, "Format", r->fmt_desc);
        if (r->ow > 0 && r->oh > 0) {
            double mp = ((double)r->ow * (double)r->oh) / 1000000.0;
            char dim[96];
            snprintf(dim, sizeof dim, "%d \xC3\x97 %d (%.1f MP)", r->ow,
                     r->oh, mp);
            ui_preview_add_row(grid, row++, "Dimensions", dim);
        } else {
            ui_preview_add_row(grid, row++, "Dimensions", "Unknown");
        }
        if (ui->preview_pixbuf) {
            int nch = gdk_pixbuf_get_n_channels(ui->preview_pixbuf);
            bool alpha = gdk_pixbuf_get_has_alpha(ui->preview_pixbuf);
            const char *color;
            if (nch >= 4) color = alpha ? "RGBA" : "RGB";
            else if (nch == 3) color = "RGB";
            else if (nch == 2) color = "Grayscale + alpha";
            else color = "Grayscale";
            char cbuf[64];
            snprintf(cbuf, sizeof cbuf, "%s (%d-bit)", color, nch * 8);
            ui_preview_add_row(grid, row++, "Colour", cbuf);
        }
        if (r->have_st && !S_ISDIR(r->st.st_mode)) {
            uint64_t bytes = (uint64_t)r->st.st_size;
            char human[48], exact[64], sz[160];
            ui_format_size(bytes, human, sizeof human);
            ui_format_bytes_exact(bytes, exact, sizeof exact);
            snprintf(sz, sizeof sz, "%s (%s)", human, exact);
            ui_preview_add_row(grid, row++, "Size", sz);
        }
        if (r->have_st) {
            char modified[64] = "", accessed[64] = "";
            struct tm tm;
            if (localtime_r(&r->st.st_mtime, &tm))
                strftime(modified, sizeof modified, "%Y-%m-%d %H:%M:%S", &tm);
            if (localtime_r(&r->st.st_atime, &tm))
                strftime(accessed, sizeof accessed, "%Y-%m-%d %H:%M:%S", &tm);
            if (modified[0])
                ui_preview_add_row(grid, row++, "Modified", modified);
            if (accessed[0])
                ui_preview_add_row(grid, row++, "Accessed", accessed);
            char *loc = g_path_get_dirname(path);
            if (loc) {
                ui_preview_add_row(grid, row++, "Location", loc);
                g_free(loc);
            }
        }
    }
    g_free(base);
    ui_preview_result_free(r);
    if (ui->preview_image) gtk_widget_queue_draw(ui->preview_image);
}

static void ui_preview_open(AtxUi *ui, const char *path) {
    if (!ui || !path || !ui->preview_revealer || !ui->preview_image) return;
    ui_preview_reset(ui);
    ui->preview_path = g_strdup(path);
    char *base = g_path_get_basename(path);
    if (ui->preview_title)
        gtk_label_set_text(GTK_LABEL(ui->preview_title),
                           (base && base[0]) ? base : "Preview");
    g_free(base);
    if (ui->preview_panel) gtk_widget_set_tooltip_text(ui->preview_panel, path);
    ui->preview_loading = true;
    ui->preview_phase = 0.0;
    ui->preview_anim = 1.0;
    ui->preview_gen++;
    guint gen = ui->preview_gen;
    ui_preview_timer_sync(ui);
    gtk_widget_queue_draw(ui->preview_image);
    gtk_revealer_set_reveal_child(GTK_REVEALER(ui->preview_revealer), TRUE);
    UiPreviewJob *job = g_new0(UiPreviewJob, 1);
    job->gen = gen;
    job->path = g_strdup(path);
    GTask *task = g_task_new(NULL, NULL, ui_preview_decode_done, ui);
    g_task_set_task_data(task, job, ui_preview_job_free);
    g_task_run_in_thread(task, ui_preview_thread);
    g_object_unref(task);
}

static void ui_build_preview(AtxUi *ui) {
    GtkWidget *panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    ui->preview_panel = panel;
    gtk_style_context_add_class(gtk_widget_get_style_context(panel),
                                "atex-preview");
    gtk_widget_set_size_request(panel, 360, -1);
    gtk_widget_set_hexpand(panel, TRUE);
    gtk_widget_set_vexpand(panel, TRUE);

    GtkWidget *hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_style_context_add_class(gtk_widget_get_style_context(hdr),
                                "atex-preview-header");
    ui->preview_title = gtk_label_new("Preview");
    gtk_label_set_xalign(GTK_LABEL(ui->preview_title), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(ui->preview_title), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(ui->preview_title, TRUE);
    gtk_box_pack_start(GTK_BOX(hdr), ui->preview_title, TRUE, TRUE, 0);
    GtkWidget *close = gtk_button_new_from_icon_name("window-close-symbolic",
                                                     GTK_ICON_SIZE_MENU);
    gtk_button_set_relief(GTK_BUTTON(close), GTK_RELIEF_NONE);
    gtk_style_context_add_class(gtk_widget_get_style_context(close),
                                "atex-preview-close");
    gtk_widget_set_tooltip_text(close, "Close preview (Esc)");
    g_signal_connect(close, "clicked", G_CALLBACK(ui_preview_close_clicked),
                     ui);
    gtk_box_pack_end(GTK_BOX(hdr), close, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(panel), hdr, FALSE, FALSE, 0);

    ui->preview_image = gtk_drawing_area_new();
    gtk_widget_set_size_request(ui->preview_image, 340, 270);
    gtk_widget_set_hexpand(ui->preview_image, TRUE);
    gtk_widget_add_events(ui->preview_image,
                          GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK |
                              GDK_POINTER_MOTION_MASK |
                              GDK_BUTTON_PRESS_MASK);
    g_signal_connect(ui->preview_image, "draw", G_CALLBACK(ui_preview_draw),
                     ui);
    g_signal_connect(ui->preview_image, "enter-notify-event",
                     G_CALLBACK(ui_preview_enter), ui);
    g_signal_connect(ui->preview_image, "leave-notify-event",
                     G_CALLBACK(ui_preview_leave), ui);
    g_signal_connect(ui->preview_image, "motion-notify-event",
                     G_CALLBACK(ui_preview_motion), ui);
    g_signal_connect(ui->preview_image, "button-press-event",
                     G_CALLBACK(ui_preview_button), ui);
    gtk_box_pack_start(GTK_BOX(panel), ui->preview_image, FALSE, FALSE, 0);

    GtkWidget *sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_style_context_add_class(gtk_widget_get_style_context(sep),
                                "atex-preview-sep");
    gtk_box_pack_start(GTK_BOX(panel), sep, FALSE, FALSE, 0);

    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_style_context_add_class(gtk_widget_get_style_context(scroll),
                                "atex-preview-meta");
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scroll, TRUE);
    GtkWidget *vp = gtk_viewport_new(NULL, NULL);
    gtk_style_context_add_class(gtk_widget_get_style_context(vp),
                                "atex-preview-meta");
    GtkWidget *grid = gtk_grid_new();
    ui->preview_meta_grid = grid;
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    gtk_container_set_border_width(GTK_CONTAINER(grid), 14);
    gtk_container_add(GTK_CONTAINER(vp), grid);
    gtk_container_add(GTK_CONTAINER(scroll), vp);
    gtk_box_pack_start(GTK_BOX(panel), scroll, TRUE, TRUE, 0);
    gtk_widget_show_all(panel);

    GtkWidget *revealer = gtk_revealer_new();
    ui->preview_revealer = revealer;
    gtk_revealer_set_transition_type(GTK_REVEALER(revealer),
                                     GTK_REVEALER_TRANSITION_TYPE_SLIDE_LEFT);
    gtk_revealer_set_transition_duration(GTK_REVEALER(revealer), 220);
    gtk_widget_set_halign(revealer, GTK_ALIGN_END);
    gtk_widget_set_valign(revealer, GTK_ALIGN_FILL);
    gtk_container_add(GTK_CONTAINER(revealer), panel);
    gtk_widget_set_no_show_all(revealer, TRUE);
    gtk_revealer_set_reveal_child(GTK_REVEALER(revealer), FALSE);
    gtk_widget_show(revealer);
}

/* ---------------- selection / activation ---------------- */

static bool ui_content_type_is_text(const char *ctype) {
    if (!ctype || !*ctype) return false;
    if (g_str_has_prefix(ctype, "text/")) return true;
    if (g_content_type_is_a(ctype, "text/plain")) return true;
    static const char *const extras[] = {
        "application/json", "application/xml", "application/javascript",
        "application/x-shellscript", "application/x-perl",
        "application/x-python", "application/x-zerosize",
        "application/x-desktop", "application/x-yaml", "application/toml"
    };
    for (size_t i = 0; i < G_N_ELEMENTS(extras); i++)
        if (g_content_type_equals(ctype, extras[i])) return true;
    return false;
}

static bool ui_path_is_text_file(const char *path) {
    char *ctype = ui_content_type_for_path(path);
    bool is_text = ui_content_type_is_text(ctype);
    g_free(ctype);
    return is_text;
}

/* Resolve the configured terminal preference: a discovered terminal entry,
 * the embedded panel, or NULL when nothing is available. terms must be
 * zero-initialized; the caller owns clearing it. */
static const AtxAppEntry *ui_resolve_terminal(AtxUi *ui, AtxAppList *terms,
                                              bool *use_embedded) {
    atx_apps_discover(ATX_APP_TERMINAL, terms);
    *use_embedded = false;
    const char *pref = ui->cfg.terminal_app;
    bool embedded_ok = atx_terminal_available() && ui->term_revealer;
    if (pref && strcmp(pref, "embedded") == 0) {
        if (embedded_ok) {
            *use_embedded = true;
            return NULL;
        }
        pref = "atlas";
    }
    if (!pref || !*pref || strcmp(pref, "atlas") == 0) {
        const AtxAppEntry *atlas = atx_apps_find(terms, "atlas-terminal");
        if (atlas) return atlas;
        if (embedded_ok) {
            *use_embedded = true;
            return NULL;
        }
        return terms->count > 0 ? &terms->items[0] : NULL;
    }
    const AtxAppEntry *entry = atx_apps_find(terms, pref);
    if (entry) return entry;
    const AtxAppEntry *atlas = atx_apps_find(terms, "atlas-terminal");
    if (atlas) return atlas;
    if (embedded_ok) {
        *use_embedded = true;
        return NULL;
    }
    return terms->count > 0 ? &terms->items[0] : NULL;
}

/* Id that should be selected in the Settings terminal list. */
static const char *ui_terminal_active_id(AtxUi *ui, const AtxAppList *terms) {
    const char *pref = ui->cfg.terminal_app;
    bool embedded_ok = atx_terminal_available() && ui->term_revealer;
    if (!pref || !*pref || strcmp(pref, "atlas") == 0) {
        if (atx_apps_find(terms, "atlas-terminal")) return "atlas-terminal";
        if (embedded_ok) return "embedded";
        return terms->count > 0 ? terms->items[0].id : "atlas";
    }
    if (strcmp(pref, "embedded") == 0) {
        if (embedded_ok) return "embedded";
        if (atx_apps_find(terms, "atlas-terminal")) return "atlas-terminal";
        return terms->count > 0 ? terms->items[0].id : "embedded";
    }
    if (atx_apps_find(terms, pref)) return pref;
    if (atx_apps_find(terms, "atlas-terminal")) return "atlas-terminal";
    if (embedded_ok) return "embedded";
    return terms->count > 0 ? terms->items[0].id : pref;
}

/* First-open picker listing every available editor, with Lyra first/default.
 * Returns the selected app id, or NULL when the user cancels. */
static char *ui_choose_editor_dialog(AtxUi *ui, const char *path,
                                     const AtxAppList *editors) {
    GtkWidget *d = gtk_dialog_new_with_buttons(
        "Open text file", GTK_WINDOW(ui->window),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        "_Cancel", GTK_RESPONSE_CANCEL,
        "_Open", GTK_RESPONSE_OK, NULL);
    ui_tag_dialog(d);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_OK);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(d));
    gtk_container_set_border_width(GTK_CONTAINER(area), 14);
    gtk_box_set_spacing(GTK_BOX(area), 10);

    char *base = g_path_get_basename(path);
    char *msg = g_strdup_printf(
        "Lyra (atlas-edit) is available.\nOpen \"%s\" with:",
        (base && base[0]) ? base : path);
    GtkWidget *label = gtk_label_new(msg);
    gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 48);
    gtk_box_pack_start(GTK_BOX(area), label, FALSE, FALSE, 0);

    GtkListStore *store = gtk_list_store_new(2, G_TYPE_STRING, G_TYPE_STRING);
    GtkTreeIter it;
    int default_idx = -1;
    for (size_t i = 0; i < editors->count; i++) {
        const AtxAppEntry *e = &editors->items[i];
        char *lab = e->terminal
                        ? g_strdup_printf("%s (in terminal)", e->name)
                        : g_strdup(e->name);
        gtk_list_store_append(store, &it);
        gtk_list_store_set(store, &it, 0, e->id, 1, lab, -1);
        g_free(lab);
        if (strcmp(e->id, "atlas-edit") == 0) default_idx = (int)i;
    }
    GtkWidget *combo = gtk_combo_box_new_with_model(GTK_TREE_MODEL(store));
    g_object_unref(store);
    GtkCellRenderer *cell = gtk_cell_renderer_text_new();
    gtk_cell_layout_pack_start(GTK_CELL_LAYOUT(combo), cell, TRUE);
    gtk_cell_layout_add_attribute(GTK_CELL_LAYOUT(combo), cell, "text", 1);
    if (default_idx < 0 && editors->count > 0) default_idx = 0;
    if (default_idx >= 0)
        gtk_combo_box_set_active(GTK_COMBO_BOX(combo), default_idx);
    gtk_widget_set_hexpand(combo, TRUE);
    gtk_box_pack_start(GTK_BOX(area), combo, FALSE, FALSE, 0);

    GtkWidget *hint = gtk_label_new(
        "This choice is remembered for all text files; change it later in "
        "ATEX Settings.");
    gtk_label_set_line_wrap(GTK_LABEL(hint), TRUE);
    gtk_label_set_xalign(GTK_LABEL(hint), 0.0f);
    gtk_label_set_max_width_chars(GTK_LABEL(hint), 48);
    gtk_style_context_add_class(gtk_widget_get_style_context(hint),
                                "dim-label");
    gtk_box_pack_start(GTK_BOX(area), hint, FALSE, FALSE, 0);

    gtk_widget_show_all(d);
    char *chosen = NULL;
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_OK) {
        GtkTreeIter sel;
        if (gtk_combo_box_get_active_iter(GTK_COMBO_BOX(combo), &sel)) {
            GtkTreeModel *model = gtk_combo_box_get_model(GTK_COMBO_BOX(combo));
            gtk_tree_model_get(model, &sel, 0, &chosen, -1);
        }
    }
    gtk_widget_destroy(d);
    g_free(msg);
    g_free(base);
    return chosen;
}

static bool ui_launch_editor_entry(AtxUi *ui, const AtxAppEntry *entry,
                                   const char *path) {
    if (!entry) return false;
    char *term_id = NULL;
    char *term_exe = NULL;
    AtxAppList terms;
    memset(&terms, 0, sizeof terms);
    if (entry->terminal) {
        bool embedded = false;
        const AtxAppEntry *term = ui_resolve_terminal(ui, &terms, &embedded);
        if (!term || !atx_apps_terminal_runs_commands(term->id)) {
            /* Prefer a terminal that can launch a command with arguments. */
            const AtxAppEntry *alt = NULL;
            for (size_t i = 0; i < terms.count; i++) {
                if (atx_apps_terminal_runs_commands(terms.items[i].id)) {
                    alt = &terms.items[i];
                    break;
                }
            }
            if (alt) {
                term = alt;
            } else {
                ui_set_status(
                    ui, NULL,
                    "No terminal emulator can launch this editor directly");
                atx_apps_clear(&terms);
                return false;
            }
        }
        term_id = g_strdup(term->id);
        term_exe = g_strdup(term->exe);
    }
    GError *gerr = NULL;
    bool ok = atx_apps_launch_editor(entry, path, term_id, term_exe, &gerr);
    if (ok) {
        ui_record_recent(ui, path);
        char *status = g_strdup_printf("Opened in %s", entry->name);
        ui_set_status(ui, NULL, status);
        g_free(status);
    } else {
        char msg[512];
        snprintf(msg, sizeof msg, "Cannot open in %s: %s", entry->name,
                 gerr ? gerr->message : "launch failed");
        ui_show_message(ui, GTK_MESSAGE_WARNING, "ATEX", msg);
    }
    if (gerr) g_error_free(gerr);
    g_free(term_id);
    g_free(term_exe);
    atx_apps_clear(&terms);
    return ok;
}

static void ui_launch_default_app(AtxUi *ui, const char *path) {
    GError *gerr = NULL;
    char *uri = g_filename_to_uri(path, NULL, &gerr);
    if (!uri) {
        if (gerr) {
            AtxError err;
            atx_error_set(&err, ATX_ERR_IO, "%s", gerr->message);
            ui_show_error(ui, &err);
            g_error_free(gerr);
        }
        return;
    }
    if (!g_app_info_launch_default_for_uri(uri, NULL, &gerr)) {
        char msg[512];
        snprintf(msg, sizeof msg, "Cannot open %s: %s", path,
                 gerr ? gerr->message : "no default application");
        ui_show_message(ui, GTK_MESSAGE_ERROR, "ATEX", msg);
        if (gerr) g_error_free(gerr);
    } else {
        ui_record_recent(ui, path);
    }
    g_free(uri);
}

static void ui_activate_path(AtxUi *ui, const char *path) {
    struct stat st;
    bool have = stat(path, &st) == 0;
    if (have && S_ISDIR(st.st_mode)) {
        ui_navigate_at(ui, path);
        return;
    }
    if (have && S_ISREG(st.st_mode) && atx_entry_is_image_name(path)) {
        ui_preview_open(ui, path);
        return;
    }
    if (have && S_ISREG(st.st_mode) && ui_path_is_text_file(path)) {
        AtxAppList editors;
        memset(&editors, 0, sizeof editors);
        atx_apps_discover(ATX_APP_EDITOR, &editors);
        const char *pref = ui->cfg.editor[0] ? ui->cfg.editor : "ask";
        if (strcmp(pref, "ask") == 0) {
            if (atx_apps_find(&editors, "atlas-edit")) {
                char *chosen = ui_choose_editor_dialog(ui, path, &editors);
                if (!chosen) {
                    atx_apps_clear(&editors);
                    return;
                }
                const AtxAppEntry *entry = atx_apps_find(&editors, chosen);
                if (entry && strlen(chosen) < sizeof ui->cfg.editor) {
                    snprintf(ui->cfg.editor, sizeof ui->cfg.editor, "%s",
                             chosen);
                    ui_config_save_quiet(ui);
                    if (ui->settings_dialog) ui_settings_sync_controls(ui);
                }
                bool ok = false;
                if (entry) ok = ui_launch_editor_entry(ui, entry, path);
                g_free(chosen);
                atx_apps_clear(&editors);
                if (ok) return;
                ui_launch_default_app(ui, path);
                return;
            }
            /* No Lyra installed: fall back to the system handler. */
        } else {
            const AtxAppEntry *entry = atx_apps_find(&editors, pref);
            if (entry) {
                bool ok = ui_launch_editor_entry(ui, entry, path);
                atx_apps_clear(&editors);
                if (ok) return;
                ui_launch_default_app(ui, path);
                return;
            }
            char status[160];
            snprintf(status, sizeof status, "%s is not installed", pref);
            ui_set_status(ui, NULL, status);
        }
        atx_apps_clear(&editors);
    }
    ui_launch_default_app(ui, path);
}

static void ui_on_activate(AtxFileView *view, const char *path, gpointer data) {
    (void)view;
    ui_activate_path(data, path);
}

static void ui_on_selection_changed(AtxFileView *view, gpointer data) {
    (void)view;
    ui_update_selection(data);
}

static void ui_on_sort_changed(AtxFileView *view, int sort_key, gpointer data) {
    (void)view;
    AtxUi *ui = data;
    AtxSortKey key = (AtxSortKey)sort_key;
    if (key == ui->cfg.sort_key)
        ui->cfg.sort_descending = !ui->cfg.sort_descending;
    else {
        ui->cfg.sort_key = key;
        ui->cfg.sort_descending = false;
    }
    atx_file_view_set_sort(ATX_FILE_VIEW(ui->view), ui->cfg.sort_key,
                           ui->cfg.sort_descending);
    ui_reload(ui);
}

/* ---------------- operations ---------------- */

static void ui_clear_clipboard(AtxUi *ui) {
    for (size_t i = 0; i < ui->clip_count; i++) g_free(ui->clip_paths[i]);
    g_free(ui->clip_paths);
    ui->clip_paths = NULL;
    ui->clip_count = 0;
    ui->clip_cut = false;
}

static void ui_set_clipboard(AtxUi *ui, bool cut) {
    size_t n = 0;
    char **paths = atx_file_view_get_selected_paths(ATX_FILE_VIEW(ui->view), &n);
    if (n == 0) {
        g_strfreev(paths);
        return;
    }
    ui_clear_clipboard(ui);
    ui->clip_paths = paths;
    ui->clip_count = n;
    ui->clip_cut = cut;
    GString *text = g_string_new(NULL);
    for (size_t i = 0; i < n; i++) {
        if (i > 0) g_string_append_c(text, '\n');
        g_string_append(text, ui->clip_paths[i]);
    }
    gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD),
                           text->str, (gint)text->len);
    g_string_free(text, TRUE);
    ui_set_status(ui, NULL, cut ? "Cut to clipboard" : "Copied to clipboard");
}

static void ui_copy_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    ui_set_clipboard(data, false);
}

static void ui_cut_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    ui_set_clipboard(data, true);
}

static char *ui_input_dialog(AtxUi *ui, const char *title, const char *prompt,
                             const char *initial) {
    GtkWidget *d = gtk_dialog_new_with_buttons(
        title, GTK_WINDOW(ui->window),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, "_Cancel",
        GTK_RESPONSE_CANCEL, "_OK", GTK_RESPONSE_OK, NULL);
    ui_tag_dialog(d);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_OK);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(d));
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(box), 10);
    GtkWidget *lbl = gtk_label_new(prompt);
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    GtkWidget *entry = gtk_entry_new();
    if (initial) gtk_entry_set_text(GTK_ENTRY(entry), initial);
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    gtk_box_pack_start(GTK_BOX(box), lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), entry, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(area), box);
    gtk_widget_show_all(d);
    char *result = NULL;
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_OK) {
        const char *t = gtk_entry_get_text(GTK_ENTRY(entry));
        if (t && t[0]) result = g_strdup(t);
    }
    gtk_widget_destroy(d);
    return result;
}

static bool ui_valid_name(const char *name) {
    if (!name || !name[0]) return false;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) return false;
    if (strchr(name, '/') != NULL) return false;
    return true;
}

static void ui_new_folder(GtkButton *btn, gpointer data) {
    (void)btn;
    AtxUi *ui = data;
    if (!ui->nav.current) return;
    char *name = ui_input_dialog(ui, "New Folder", "Folder name:", "New folder");
    if (!name) return;
    if (!ui_valid_name(name)) {
        ui_show_message(ui, GTK_MESSAGE_ERROR, "ATEX",
                        "Invalid folder name.");
        g_free(name);
        return;
    }
    AtxError err;
    atx_error_clear(&err);
    char *path = atx_path_join(ui->nav.current, name, &err);
    if (path) {
        if (atx_op_mkdir(path, false, &err) != 0) {
            ui_show_error(ui, &err);
        } else {
            ui_reload(ui);
            /* Ensure view knows the new listing before selecting. */
            atx_file_view_select_path(ATX_FILE_VIEW(ui->view), path);
        }
        g_free(path);
    } else {
        ui_show_error(ui, &err);
    }
    g_free(name);
    gtk_widget_grab_focus(ui->view);
}

static void ui_new_file(GtkButton *btn, gpointer data) {
    (void)btn;
    AtxUi *ui = data;
    if (!ui->nav.current) return;
    char *name = ui_input_dialog(ui, "New File", "File name:", "New file.txt");
    if (!name) return;
    if (!ui_valid_name(name)) {
        ui_show_message(ui, GTK_MESSAGE_ERROR, "ATEX",
                        "Invalid file name.");
        g_free(name);
        return;
    }
    AtxError err;
    atx_error_clear(&err);
    char *path = atx_path_join(ui->nav.current, name, &err);
    if (path) {
        if (atx_op_create_file(path, &err) != 0) {
            ui_show_error(ui, &err);
        } else {
            ui_reload(ui);
            atx_file_view_select_path(ATX_FILE_VIEW(ui->view), path);
            ui_set_status(ui, NULL, "File created");
        }
        g_free(path);
    } else {
        ui_show_error(ui, &err);
    }
    g_free(name);
    gtk_widget_grab_focus(ui->view);
}

static void ui_rename_selected(GtkButton *btn, gpointer data) {
    (void)btn;
    AtxUi *ui = data;
    size_t n = 0;
    char **paths = atx_file_view_get_selected_paths(ATX_FILE_VIEW(ui->view), &n);
    if (n == 1)
        atx_file_view_begin_rename(ATX_FILE_VIEW(ui->view), paths[0]);
    g_strfreev(paths);
}

static void ui_on_rename_committed(AtxFileView *view, const char *old_path,
                                   const char *new_name, gpointer data) {
    (void)view;
    AtxUi *ui = data;
    if (!ui_valid_name(new_name)) {
        ui_show_message(ui, GTK_MESSAGE_ERROR, "ATEX",
                        "Invalid file name.");
        return;
    }
    AtxError err;
    atx_error_clear(&err);
    char *parent = atx_path_dirname_dup(old_path, &err);
    if (!parent) {
        ui_show_error(ui, &err);
        return;
    }
    char *dst = atx_path_join(parent, new_name, &err);
    g_free(parent);
    if (!dst) {
        ui_show_error(ui, &err);
        return;
    }
    if (atx_op_rename(old_path, dst, ATX_CONFLICT_FAIL, &err) != 0) {
        ui_show_error(ui, &err);
    } else {
        AtxError derr;
        atx_error_clear(&derr);
        (void)atx_desc_rename(&ui->desc, &ui->dirs, old_path, dst, &derr);
        ui_reload(ui);
        atx_file_view_select_path(ATX_FILE_VIEW(ui->view), dst);
    }
    g_free(dst);
}

static void ui_delete_selected(AtxUi *ui, bool permanent) {
    size_t n = 0;
    char **paths = atx_file_view_get_selected_paths(ATX_FILE_VIEW(ui->view), &n);
    if (n == 0) {
        g_strfreev(paths);
        return;
    }
    if (ui->cfg.confirm_delete) {
        char msg[256];
        if (permanent)
            snprintf(msg, sizeof msg,
                     "Permanently delete %zu item%s? This cannot be undone.",
                     n, n == 1 ? "" : "s");
        else
            snprintf(msg, sizeof msg, "Move %zu item%s to Trash?",
                     n, n == 1 ? "" : "s");
        GtkWidget *d = gtk_message_dialog_new(
            GTK_WINDOW(ui->window),
            GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
            permanent ? GTK_MESSAGE_WARNING : GTK_MESSAGE_QUESTION,
            GTK_BUTTONS_YES_NO, "%s", msg);
        ui_tag_dialog(d);
        gtk_window_set_title(GTK_WINDOW(d),
                             permanent ? "Delete Permanently" : "Move to Trash");
        gtk_dialog_set_default_response(GTK_DIALOG(d),
                                        permanent ? GTK_RESPONSE_NO
                                                  : GTK_RESPONSE_YES);
        int resp = gtk_dialog_run(GTK_DIALOG(d));
        gtk_widget_destroy(d);
        if (resp != GTK_RESPONSE_YES) {
            g_strfreev(paths);
            return;
        }
    }
    AtxDeleteOptions opts;
    atx_delete_options_init(&opts);
    opts.recursive = true;
    opts.permanent = permanent;
    char first_err[512] = "";
    int failures = 0;
    for (size_t i = 0; i < n; i++) {
        AtxError err;
        atx_error_clear(&err);
        if (atx_op_delete(paths[i], &opts, NULL, &ui->dirs, &err) != 0) {
            failures++;
            if (!first_err[0])
                snprintf(first_err, sizeof first_err, "%s",
                         err.message[0] ? err.message
                                        : atx_error_code_name(err.code));
        } else {
            AtxError derr;
            atx_error_clear(&derr);
            (void)atx_desc_remove(&ui->desc, &ui->dirs, paths[i], &derr);
        }
    }
    g_strfreev(paths);
    ui_reload(ui);
    if (failures > 0) ui_show_message(ui, GTK_MESSAGE_ERROR, "ATEX", first_err);
}

static void ui_delete_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    ui_delete_selected(data, false);
}

/* Remove every entry in Trash/files permanently, along with Trash/info
 * metadata. Only runs when the user is viewing the Trash folder. */
static void ui_empty_trash_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    AtxUi *ui = data;
    if (!ui || ui->destroying || !ui_in_trash(ui)) return;
    char *root = ui_trash_root(ui);
    char *files = root ? atx_path_join(root, "files", NULL) : NULL;
    char *info = root ? atx_path_join(root, "info", NULL) : NULL;
    if (!files || !info || !g_file_test(files, G_FILE_TEST_IS_DIR)) {
        ui_set_status(ui, NULL, "Trash is not available");
        g_free(files);
        g_free(info);
        g_free(root);
        return;
    }
    DIR *d = opendir(files);
    size_t n = 0;
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0)
                continue;
            n++;
        }
        closedir(d);
    }
    if (n == 0) {
        ui_set_status(ui, NULL, "Trash is already empty");
        g_free(files);
        g_free(info);
        g_free(root);
        return;
    }
    if (ui->cfg.confirm_delete) {
        char msg[256];
        snprintf(msg, sizeof msg,
                 "Permanently delete %zu item%s from Trash? This cannot be "
                 "undone.",
                 n, n == 1 ? "" : "s");
        GtkWidget *dlg = gtk_message_dialog_new(
            GTK_WINDOW(ui->window),
            GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
            GTK_MESSAGE_WARNING, GTK_BUTTONS_YES_NO, "%s", msg);
        ui_tag_dialog(dlg);
        gtk_window_set_title(GTK_WINDOW(dlg), "Empty Trash");
        gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_NO);
        int resp = gtk_dialog_run(GTK_DIALOG(dlg));
        gtk_widget_destroy(dlg);
        if (resp != GTK_RESPONSE_YES) {
            g_free(files);
            g_free(info);
            g_free(root);
            return;
        }
    }
    AtxDeleteOptions opts;
    atx_delete_options_init(&opts);
    opts.recursive = true;
    opts.permanent = true;
    char first_err[512] = "";
    int failures = 0;
    size_t done = 0;
    d = opendir(files);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0)
                continue;
            char *path = atx_path_join(files, de->d_name, NULL);
            if (!path) continue;
            AtxError err;
            atx_error_clear(&err);
            if (atx_op_delete(path, &opts, NULL, &ui->dirs, &err) != 0) {
                failures++;
                if (!first_err[0])
                    snprintf(first_err, sizeof first_err, "%s",
                             err.message[0] ? err.message
                                            : atx_error_code_name(err.code));
            } else {
                char *iname =
                    g_strdup_printf("%s.trashinfo", de->d_name);
                char *ipath = atx_path_join(info, iname, NULL);
                if (ipath) (void)unlink(ipath);
                g_free(ipath);
                g_free(iname);
                done++;
            }
            g_free(path);
        }
        closedir(d);
    }
    /* Drop leftover metadata whose file is already gone. */
    d = opendir(info);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            size_t nl = strlen(de->d_name);
            if (nl <= strlen(".trashinfo") ||
                strcmp(de->d_name + nl - strlen(".trashinfo"), ".trashinfo") != 0)
                continue;
            char *base = g_strndup(de->d_name, nl - strlen(".trashinfo"));
            char *fpath = atx_path_join(files, base, NULL);
            struct stat st;
            if (fpath && lstat(fpath, &st) != 0 && errno == ENOENT) {
                char *ipath = atx_path_join(info, de->d_name, NULL);
                if (ipath) (void)unlink(ipath);
                g_free(ipath);
            }
            g_free(fpath);
            g_free(base);
        }
        closedir(d);
    }
    g_free(files);
    g_free(info);
    g_free(root);
    ui_reload(ui);
    if (failures > 0) {
        ui_show_message(ui, GTK_MESSAGE_ERROR, "ATEX",
                        first_err[0] ? first_err : "Could not empty Trash");
    } else if (done > 0) {
        char msg[96];
        snprintf(msg, sizeof msg, "Emptied %zu item%s from Trash", done,
                 done == 1 ? "" : "s");
        ui_set_status(ui, NULL, msg);
    }
}

static int ui_choose_conflict(AtxUi *ui, bool move, const AtxPreflight *pf,
                              size_t nsrcs, const char *dst) {
    GtkWidget *d = gtk_dialog_new_with_buttons(
        "File conflict", GTK_WINDOW(ui->window),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, "_Cancel",
        GTK_RESPONSE_CANCEL, NULL);
    gtk_dialog_add_button(GTK_DIALOG(d), "_Skip", 1);
    gtk_dialog_add_button(GTK_DIALOG(d), "Keep _both", 2);
    gtk_dialog_add_button(GTK_DIALOG(d), "_Replace", 3);
    if (!move) gtk_dialog_add_button(GTK_DIALOG(d), "_Merge", 4);
    ui_tag_dialog(d);
    gtk_dialog_set_default_response(GTK_DIALOG(d), 2);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(d));

    GString *msg = g_string_new(NULL);
    if (pf) {
        g_string_append_printf(
            msg,
            "Preflight found %llu conflicting item%s in the destination.\n",
            (unsigned long long)pf->conflicts,
            pf->conflicts == 1 ? "" : "s");
        char need[48] = "0 B", freeb[48] = "unknown";
        ui_format_size(pf->needed_bytes, need, sizeof need);
        if (pf->free_known)
            ui_format_size(pf->free_bytes, freeb, sizeof freeb);
        g_string_append_printf(
            msg, "%s %zu item%s: %llu file%s, %llu folder%s, %s.\n",
            move ? "Moving" : "Copying", nsrcs, nsrcs == 1 ? "" : "s",
            (unsigned long long)pf->files, pf->files == 1 ? "" : "s",
            (unsigned long long)pf->dirs, pf->dirs == 1 ? "" : "s", need);
        g_string_append_printf(
            msg, "Free space: %s%s\n", freeb,
            pf->free_known && !pf->enough_space ? " (not enough)" : "");
        if (pf->missing || pf->unreadable) {
            g_string_append_printf(msg, "Unavailable sources: %llu missing, "
                                        "%llu unreadable.\n",
                                   (unsigned long long)pf->missing,
                                   (unsigned long long)pf->unreadable);
        }
    } else {
        g_string_append(msg, "The destination already contains an item with "
                             "this name.\n");
    }
    if (dst && dst[0])
        g_string_append_printf(msg, "Destination: %s\n", dst);
    g_string_append(msg, "Choose how to continue.");

    GtkWidget *lbl = gtk_label_new(msg->str);
    g_string_free(msg, TRUE);
    gtk_label_set_line_wrap(GTK_LABEL(lbl), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(lbl), 64);
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_widget_set_margin_start(lbl, 14);
    gtk_widget_set_margin_end(lbl, 14);
    gtk_widget_set_margin_top(lbl, 14);
    gtk_widget_set_margin_bottom(lbl, 10);
    gtk_container_add(GTK_CONTAINER(area), lbl);
    gtk_widget_show_all(d);
    int resp = gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
    switch (resp) {
        case 1: return ATX_CONFLICT_SKIP;
        case 2: return ATX_CONFLICT_KEEP_BOTH;
        case 3: return ATX_CONFLICT_REPLACE;
        case 4: return ATX_CONFLICT_MERGE;
        default: return -1;
    }
}

typedef struct {
    guint gen;
    char **srcs;
    size_t nsrcs;
    char *dst;
    bool cut;
    bool clear_clip;
    bool recursive;
    bool follow;
} UiPasteJob;

typedef struct {
    guint gen;
    char **srcs;
    size_t nsrcs;
    char *dst;
    bool cut;
    bool clear_clip;
    AtxPreflight pf;
    bool ok;
    AtxError err;
} UiPasteCheck;

static void ui_paste_job_free(gpointer ptr) {
    UiPasteJob *job = ptr;
    if (!job) return;
    g_strfreev(job->srcs);
    g_free(job->dst);
    g_free(job);
}

static void ui_paste_check_free(gpointer ptr) {
    UiPasteCheck *r = ptr;
    if (!r) return;
    g_strfreev(r->srcs);
    g_free(r->dst);
    g_free(r);
}

static void ui_paste_preflight_thread(GTask *task, gpointer source,
                                      gpointer data, GCancellable *cancellable) {
    (void)source;
    (void)cancellable;
    UiPasteJob *job = data;
    UiPasteCheck *r = g_new0(UiPasteCheck, 1);
    r->gen = job->gen;
    r->srcs = job->srcs;
    job->srcs = NULL;
    r->nsrcs = job->nsrcs;
    r->dst = job->dst;
    job->dst = NULL;
    r->cut = job->cut;
    r->clear_clip = job->clear_clip;
    atx_error_clear(&r->err);
    AtxPreflightRequest req;
    memset(&req, 0, sizeof req);
    req.srcs = (const char *const *)r->srcs;
    req.nsrcs = r->nsrcs;
    req.dst = r->dst;
    req.move = r->cut;
    req.recursive = job->recursive;
    req.follow_symlinks = job->follow;
    req.conflict = ATX_CONFLICT_FAIL;
    r->ok = atx_op_preflight(&req, &r->pf, &r->err) == 0;
    if (r->ok)
        atx_ui_debug("preflight: %s %zu item%s -> %s conflicts=%llu "
                     "files=%llu dirs=%llu need=%llu free_known=%d "
                     "enough_space=%d",
                     r->cut ? "move" : "copy", r->nsrcs,
                     r->nsrcs == 1 ? "" : "s", r->dst ? r->dst : "(null)",
                     (unsigned long long)r->pf.conflicts,
                     (unsigned long long)r->pf.files,
                     (unsigned long long)r->pf.dirs,
                     (unsigned long long)r->pf.needed_bytes,
                     r->pf.free_known ? 1 : 0, r->pf.enough_space ? 1 : 0);
    else
        atx_ui_debug("preflight failed: %s",
                     r->err.message[0] ? r->err.message : "error");
    g_task_return_pointer(task, r, ui_paste_check_free);
}

static void ui_paste_execute(AtxUi *ui, char **internal, size_t internal_n,
                             bool cut, AtxConflictPolicy policy,
                             const char *dst, bool clear_clip) {
    if (!dst) {
        g_strfreev(internal);
        return;
    }
    atx_ui_debug("file op execute: %s %zu item%s -> %s policy=%d",
                 cut ? "move" : "copy", internal_n, internal_n == 1 ? "" : "s",
                 dst, (int)policy);
    char first_err[512] = "";
    int failures = 0;
    bool any_ok = false;
    size_t done = 0;
    for (size_t i = 0; i < internal_n; i++) {
        if (!g_file_test(internal[i], G_FILE_TEST_EXISTS)) continue;
        AtxError err;
        atx_error_clear(&err);
        int r;
        if (cut) {
            AtxMoveOptions mo;
            atx_move_options_init(&mo);
            mo.conflict = policy;
            mo.durable = ui->cfg.durable_copies;
            mo.follow_symlinks = ui->cfg.follow_symlinks;
            r = atx_op_move(internal[i], dst, &mo, NULL, &err);
        } else {
            AtxCopyOptions co;
            atx_copy_options_init(&co);
            co.recursive = true;
            co.conflict = policy;
            co.durable = ui->cfg.durable_copies;
            co.follow_symlinks = ui->cfg.follow_symlinks;
            r = atx_op_copy(internal[i], dst, &co, NULL, &err);
        }
        if (r != 0) {
            failures++;
            if (!first_err[0])
                snprintf(first_err, sizeof first_err, "%s",
                         err.message[0] ? err.message
                                        : atx_error_code_name(err.code));
        } else {
            any_ok = true;
            done++;
            if (cut) {
                AtxError derr;
                atx_error_clear(&derr);
                const char *bn = strrchr(internal[i], '/');
                bn = bn ? bn + 1 : internal[i];
                char *dest = atx_path_join(dst, bn, &derr);
                if (dest) {
                    atx_error_clear(&derr);
                    (void)atx_desc_rename(&ui->desc, &ui->dirs, internal[i],
                                          dest, &derr);
                    g_free(dest);
                }
            }
        }
    }
    if (clear_clip && any_ok && cut) ui_clear_clipboard(ui);
    g_strfreev(internal);
    atx_ui_debug("file op finished: failures=%d", failures);
    ui_reload(ui);
    if (failures > 0) {
        ui_show_message(ui, GTK_MESSAGE_ERROR, "ATEX", first_err);
    } else if (done > 0) {
        char msg[96];
        snprintf(msg, sizeof msg, "%s %zu item%s",
                 cut ? "Moved" : "Copied", done, done == 1 ? "" : "s");
        ui_set_status(ui, NULL, msg);
    }
}

static void ui_paste_preflight_done(GObject *source, GAsyncResult *res,
                                    gpointer data) {
    (void)source;
    AtxUi *ui = data;
    UiPasteCheck *r = g_task_propagate_pointer(G_TASK(res), NULL);
    if (!r) return;
    if (ui->destroying || r->gen != ui->paste_gen) {
        ui_paste_check_free(r);
        return;
    }
    ui->paste_busy = false;
    if (!r->ok) {
        char msg[640];
        snprintf(msg, sizeof msg, "%s",
                 r->err.message[0] ? r->err.message : "Preflight failed");
        char *copy = g_strdup(msg);
        ui_paste_check_free(r);
        if (!ui->destroying)
            ui_show_message(ui, GTK_MESSAGE_ERROR, "ATEX", copy);
        g_free(copy);
        return;
    }
    AtxConflictPolicy policy = ATX_CONFLICT_FAIL;
    if (r->pf.conflicts > 0) {
        int choice = ui_choose_conflict(ui, r->cut, &r->pf, r->nsrcs, r->dst);
        if (choice < 0) {
            atx_ui_debug("paste: canceled at conflict dialog");
            ui_paste_check_free(r);
            return;
        }
        policy = (AtxConflictPolicy)choice;
        if (r->cut && policy == ATX_CONFLICT_MERGE)
            policy = ATX_CONFLICT_KEEP_BOTH;
        atx_ui_debug("paste: conflict policy=%d", (int)policy);
    }
    char **srcs = r->srcs;
    r->srcs = NULL;
    size_t n = r->nsrcs;
    bool cut = r->cut;
    bool clear_clip = r->clear_clip;
    char *dst = r->dst;
    r->dst = NULL;
    ui_paste_check_free(r);
    ui_paste_execute(ui, srcs, n, cut, policy, dst, clear_clip);
    g_free(dst);
}

/* Start an async preflight + copy/move into dest. Takes ownership of srcs and
 * frees them when the operation cannot start. Returns true when queued. */
static bool ui_start_operation(AtxUi *ui, char **srcs, size_t n,
                               const char *dest, bool cut, bool clear_clip) {
    if (!ui || !dest || !dest[0] || n == 0 || !srcs) {
        g_strfreev(srcs);
        return false;
    }
    if (ui->paste_busy) {
        ui_set_status(ui, NULL, "Another file operation is still running");
        g_strfreev(srcs);
        return false;
    }
    ui->paste_busy = true;
    UiPasteJob *job = g_new0(UiPasteJob, 1);
    job->gen = ++ui->paste_gen;
    job->srcs = srcs;
    job->nsrcs = n;
    job->dst = g_strdup(dest);
    job->cut = cut;
    job->clear_clip = clear_clip;
    job->recursive = true;
    job->follow = ui->cfg.follow_symlinks;
    GTask *task = g_task_new(NULL, NULL, ui_paste_preflight_done, ui);
    g_task_set_task_data(task, job, ui_paste_job_free);
    g_task_run_in_thread(task, ui_paste_preflight_thread);
    g_object_unref(task);
    return true;
}

static void ui_paste(GtkButton *btn, gpointer data) {
    (void)btn;
    AtxUi *ui = data;
    if (!ui->nav.current || ui->paste_busy) return;
    char **internal = NULL;
    size_t internal_n = 0;
    bool cut = false;
    if (ui->clip_count > 0) {
        internal = g_new0(char *, ui->clip_count + 1);
        for (size_t i = 0; i < ui->clip_count; i++)
            internal[i] = g_strdup(ui->clip_paths[i]);
        internal_n = ui->clip_count;
        cut = ui->clip_cut;
    } else {
        gchar *text = gtk_clipboard_wait_for_text(
            gtk_clipboard_get(GDK_SELECTION_CLIPBOARD));
        if (text && text[0]) {
            char **parts = g_strsplit(text, "\n", -1);
            for (size_t i = 0; parts[i]; i++) {
                g_strstrip(parts[i]);
                if (parts[i][0] && parts[i][0] == '/') {
                    internal = g_renew(char *, internal, internal_n + 2);
                    internal[internal_n++] = g_strdup(parts[i]);
                    internal[internal_n] = NULL;
                }
            }
            g_strfreev(parts);
        }
        g_free(text);
    }
    if (internal_n == 0) {
        g_strfreev(internal);
        return;
    }
    ui_start_operation(ui, internal, internal_n, ui->nav.current, cut, true);
}

static char **ui_parse_drop_data(GtkSelectionData *sel, size_t *count_out) {
    if (count_out) *count_out = 0;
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
    if (count_out) *count_out = paths->len;
    g_ptr_array_add(paths, NULL);
    return (char **)g_ptr_array_free(paths, FALSE);
}

static bool ui_drop_parent_is(const char *path, const char *dir) {
    char *parent = g_path_get_dirname(path);
    bool same = parent && strcmp(parent, dir) == 0;
    g_free(parent);
    return same;
}

static bool ui_drop_is_inside(const char *dir, const char *path) {
    size_t dl = strlen(dir);
    if (dl == 0) return false;
    if (strcmp(dir, path) == 0) return true;
    if (dl == 1 && dir[0] == '/') return path[0] == '/';
    return strncmp(dir, path, dl) == 0 && path[dl] == '/';
}

/* Copy or move local paths dropped onto dest (copy=true copies, false moves).
 * Invalid sources and no-op moves already inside dest are skipped safely. */
static bool ui_drop_paths(AtxUi *ui, char **srcs, const char *dest, bool copy) {
    if (!ui || ui->destroying || !dest || !dest[0] || !srcs) return false;
    atx_ui_debug("drop paths dest=%s copy=%d first=%s", dest, copy ? 1 : 0,
                 srcs[0] ? srcs[0] : "(null)");
    AtxError err;
    atx_error_clear(&err);
    char *dnorm = atx_path_normalize(dest, &err);
    if (!dnorm) {
        ui_show_error(ui, &err);
        return false;
    }
    /* Dropping onto the sidebar Trash goes through the freedesktop trash so
     * the item gets a .trashinfo record and can be restored. The Trash folder
     * may not exist yet on a fresh profile, so skip the directory check. */
    char *trash_root = ui_trash_root(ui);
    bool into_trash = trash_root && strcmp(dnorm, trash_root) == 0;
    g_free(trash_root);
    if (!into_trash) {
        struct stat dst_st;
        if (stat(dnorm, &dst_st) != 0 || !S_ISDIR(dst_st.st_mode)) {
            ui_set_status(ui, NULL, "Drop target is not a folder");
            g_free(dnorm);
            return false;
        }
    }
    GPtrArray *valid = g_ptr_array_new_with_free_func(g_free);
    for (size_t i = 0; srcs[i]; i++) {
        if (!srcs[i] || srcs[i][0] != '/') continue;
        AtxError nerr;
        atx_error_clear(&nerr);
        char *norm = atx_path_normalize(srcs[i], &nerr);
        if (!norm) continue;
        struct stat st;
        if (lstat(norm, &st) != 0) {
            g_free(norm);
            continue;
        }
        if (strcmp(norm, dnorm) == 0) {
            g_free(norm);
            continue;
        }
        if (S_ISDIR(st.st_mode) && ui_drop_is_inside(norm, dnorm)) {
            /* Never copy/move a folder into itself or a subfolder. */
            g_free(norm);
            continue;
        }
        if (!copy && ui_drop_parent_is(norm, dnorm)) {
            /* Already in this folder: moving is a no-op. */
            g_free(norm);
            continue;
        }
        g_ptr_array_add(valid, norm);
    }
    size_t n = valid->len;
    if (n == 0) {
        g_ptr_array_free(valid, TRUE);
        ui_set_status(ui, NULL, copy ? "Nothing to copy here" : "Nothing to move here");
        g_free(dnorm);
        return false;
    }
    if (into_trash) {
        AtxDeleteOptions topts;
        atx_delete_options_init(&topts);
        topts.recursive = true;
        topts.permanent = false;
        char first_err[512] = "";
        int failures = 0;
        size_t done = 0;
        for (size_t i = 0; i < n; i++) {
            const char *src = g_ptr_array_index(valid, i);
            AtxError terr;
            atx_error_clear(&terr);
            if (atx_op_delete(src, &topts, NULL, &ui->dirs, &terr) != 0) {
                failures++;
                if (!first_err[0])
                    snprintf(first_err, sizeof first_err, "%s",
                             terr.message[0] ? terr.message
                                             : atx_error_code_name(terr.code));
            } else {
                done++;
            }
        }
        g_ptr_array_free(valid, TRUE);
        g_free(dnorm);
        ui_reload(ui);
        if (failures > 0)
            ui_show_message(ui, GTK_MESSAGE_ERROR, "ATEX", first_err);
        else if (done > 0) {
            char msg[96];
            snprintf(msg, sizeof msg, "Moved %zu item%s to Trash", done,
                     done == 1 ? "" : "s");
            ui_set_status(ui, NULL, msg);
        }
        return true;
    }
    g_ptr_array_add(valid, NULL);
    char **owned = (char **)g_ptr_array_free(valid, FALSE);
    bool started = ui_start_operation(ui, owned, n, dnorm, !copy, false);
    g_free(dnorm);
    return started;
}

static void ui_on_paths_dropped(AtxFileView *view, char **srcs,
                                const char *dest, gboolean copy,
                                gpointer data) {
    (void)view;
    ui_drop_paths(data, srcs, dest, copy != FALSE);
}

/* ---------------- context menu ---------------- */

static void ui_ctx_open(GtkMenuItem *item, gpointer data) {
    (void)item;
    AtxUi *ui = data;
    size_t n = 0;
    char **paths = atx_file_view_get_selected_paths(ATX_FILE_VIEW(ui->view), &n);
    if (n == 1) ui_activate_path(ui, paths[0]);
    g_strfreev(paths);
}

static void ui_ctx_cut(GtkMenuItem *item, gpointer data) {
    (void)item;
    ui_set_clipboard(data, true);
}

static void ui_ctx_copy(GtkMenuItem *item, gpointer data) {
    (void)item;
    ui_set_clipboard(data, false);
}

static void ui_ctx_paste(GtkMenuItem *item, gpointer data) {
    (void)item;
    ui_paste(NULL, data);
}

static void ui_ctx_rename(GtkMenuItem *item, gpointer data) {
    (void)item;
    ui_rename_selected(NULL, data);
}

static void ui_ctx_delete(GtkMenuItem *item, gpointer data) {
    (void)item;
    ui_delete_selected(data, false);
}

static void ui_ctx_delete_perm(GtkMenuItem *item, gpointer data) {
    (void)item;
    ui_delete_selected(data, true);
}

static void ui_ctx_new_folder(GtkMenuItem *item, gpointer data) {
    (void)item;
    ui_new_folder(NULL, data);
}

static void ui_desc_counter_changed(GtkEditable *editable, gpointer data) {
    (void)data;
    GtkWidget *counter =
        g_object_get_data(G_OBJECT(editable), "atx-desc-counter");
    if (!counter) return;
    const char *text = gtk_entry_get_text(GTK_ENTRY(editable));
    char buf[64];
    snprintf(buf, sizeof buf, "%zu / %d",
             atx_desc_char_count(text ? text : ""), ATX_DESC_MAX_CHARS);
    gtk_label_set_text(GTK_LABEL(counter), buf);
}

/* Returns the new text (possibly "") on OK, NULL on cancel. */
static char *ui_desc_dialog(AtxUi *ui, const char *initial) {
    GtkWidget *d = gtk_dialog_new_with_buttons(
        "Description", GTK_WINDOW(ui->window),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, "_Cancel",
        GTK_RESPONSE_CANCEL, "_Save", GTK_RESPONSE_OK, NULL);
    ui_tag_dialog(d);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_OK);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(d));
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(box), 12);
    GtkWidget *lbl =
        gtk_label_new("Description (optional, shown in Grid and Details):");
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    GtkWidget *entry = gtk_entry_new();
    gtk_entry_set_width_chars(GTK_ENTRY(entry), 42);
    gtk_entry_set_max_length(GTK_ENTRY(entry), ATX_DESC_MAX_CHARS);
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry),
                                   "Add a short description");
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    if (initial) gtk_entry_set_text(GTK_ENTRY(entry), initial);
    GtkWidget *counter = gtk_label_new("");
    gtk_widget_set_halign(counter, GTK_ALIGN_END);
    gtk_style_context_add_class(gtk_widget_get_style_context(counter),
                                "dim-label");
    g_object_set_data(G_OBJECT(entry), "atx-desc-counter", counter);
    g_signal_connect(entry, "changed", G_CALLBACK(ui_desc_counter_changed),
                     NULL);
    ui_desc_counter_changed(GTK_EDITABLE(entry), NULL);
    gtk_box_pack_start(GTK_BOX(box), lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), entry, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), counter, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(area), box);
    gtk_widget_show_all(d);
    gtk_widget_grab_focus(entry);
    char *result = NULL;
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_OK)
        result = g_strdup(gtk_entry_get_text(GTK_ENTRY(entry)));
    gtk_widget_destroy(d);
    return result;
}

static void ui_ctx_edit_desc(GtkMenuItem *item, gpointer data) {
    (void)item;
    AtxUi *ui = data;
    if (!ui->ctx_target) return;
    const char *current = atx_desc_get(&ui->desc, ui->ctx_target);
    char *text = ui_desc_dialog(ui, current ? current : "");
    if (!text) return;
    AtxError err;
    atx_error_clear(&err);
    if (atx_desc_set(&ui->desc, &ui->dirs, ui->ctx_target, text, &err) != 0) {
        ui_show_error(ui, &err);
    } else {
        atx_file_view_refresh(ATX_FILE_VIEW(ui->view));
        bool has = atx_desc_get(&ui->desc, ui->ctx_target) != NULL;
        ui_set_status(ui, NULL,
                      has ? "Description saved" : "Description removed");
    }
    g_free(text);
}

static void ui_ctx_remove_desc(GtkMenuItem *item, gpointer data) {
    (void)item;
    AtxUi *ui = data;
    if (!ui->ctx_target) return;
    AtxError err;
    atx_error_clear(&err);
    if (atx_desc_remove(&ui->desc, &ui->dirs, ui->ctx_target, &err) != 0) {
        ui_show_error(ui, &err);
        return;
    }
    atx_file_view_refresh(ATX_FILE_VIEW(ui->view));
    ui_set_status(ui, NULL, "Description removed");
}

static bool ui_home_child(AtxUi *ui, const char *path) {
    if (!ui->dirs.home || !path) return false;
    AtxError err;
    atx_error_clear(&err);
    char *dir = atx_path_dirname_dup(path, &err);
    bool ok = dir && strcmp(dir, ui->dirs.home) == 0;
    free(dir);
    return ok;
}

static void ui_pin_toggle_path(AtxUi *ui, const char *path) {
    if (!path) return;
    AtxError err;
    atx_error_clear(&err);
    if (atx_pin_contains(&ui->pins, path)) {
        if (atx_pin_remove(&ui->pins, &ui->dirs, path, &err) != 0) {
            ui_show_error(ui, &err);
            return;
        }
        ui_set_status(ui, NULL, "Unpinned from Quick access");
    } else {
        if (atx_pin_add(&ui->pins, &ui->dirs, path, &err) != 0) {
            ui_show_error(ui, &err);
            return;
        }
        ui_set_status(ui, NULL, "Pinned to Quick access");
    }
    atx_file_view_refresh_pins(ATX_FILE_VIEW(ui->view));
}

static void ui_on_pin_clicked(AtxFileView *view, const char *path,
                              gpointer data) {
    (void)view;
    ui_pin_toggle_path(data, path);
}

static void ui_ctx_pin_toggle(GtkMenuItem *item, gpointer data) {
    AtxUi *ui = data;
    const char *path = g_object_get_data(G_OBJECT(item), "atx-pin-path");
    ui_pin_toggle_path(ui, path ? path : ui->ctx_target);
}

static void ui_favorite_toggle_path(AtxUi *ui, const char *path) {
    if (!path) return;
    AtxError err;
    atx_error_clear(&err);
    if (atx_fav_contains(&ui->fav, path)) {
        if (atx_fav_remove(&ui->fav, &ui->dirs, path, &err) != 0) {
            ui_show_error(ui, &err);
            return;
        }
        ui_set_status(ui, NULL, "Removed from Favorites");
    } else {
        if (atx_fav_add(&ui->fav, &ui->dirs, path, &err) != 0) {
            ui_show_error(ui, &err);
            return;
        }
        ui_set_status(ui, NULL, "Added to Favorites");
    }
    atx_file_view_refresh_quick_lists(ATX_FILE_VIEW(ui->view));
}

static void ui_ctx_fav_toggle(GtkMenuItem *item, gpointer data) {
    AtxUi *ui = data;
    const char *path = g_object_get_data(G_OBJECT(item), "atx-fav-path");
    ui_favorite_toggle_path(ui, path ? path : ui->ctx_target);
}

static void ui_extra_ctx_open(GtkMenuItem *item, gpointer data) {
    (void)item;
    AtxUi *ui = data;
    if (ui->ctx_target) ui_activate_path(ui, ui->ctx_target);
}

static void ui_extra_ctx_copy_path(GtkMenuItem *item, gpointer data) {
    (void)item;
    AtxUi *ui = data;
    if (!ui->ctx_target) return;
    GtkClipboard *cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    if (cb) gtk_clipboard_set_text(cb, ui->ctx_target, -1);
}

static void ui_extra_ctx_remove_fav(GtkMenuItem *item, gpointer data) {
    (void)item;
    AtxUi *ui = data;
    if (!ui->ctx_target) return;
    AtxError err;
    atx_error_clear(&err);
    if (atx_fav_remove(&ui->fav, &ui->dirs, ui->ctx_target, &err) != 0) {
        ui_show_error(ui, &err);
        return;
    }
    atx_file_view_refresh_quick_lists(ATX_FILE_VIEW(ui->view));
    ui_set_status(ui, NULL, "Removed from Favorites");
}

static void ui_extra_ctx_remove_recent(GtkMenuItem *item, gpointer data) {
    (void)item;
    AtxUi *ui = data;
    if (!ui->ctx_target) return;
    AtxError err;
    atx_error_clear(&err);
    if (atx_recent_remove(&ui->recent, &ui->dirs, ui->ctx_target, &err) != 0) {
        ui_show_error(ui, &err);
        return;
    }
    atx_file_view_refresh_quick_lists(ATX_FILE_VIEW(ui->view));
    ui_set_status(ui, NULL, "Removed from Recent");
}

static void ui_extra_ctx_clear_recent(GtkMenuItem *item, gpointer data) {
    (void)item;
    AtxUi *ui = data;
    AtxError err;
    atx_error_clear(&err);
    atx_recent_clear(&ui->recent);
    if (atx_recent_save(&ui->recent, &ui->dirs, &err) != 0) {
        ui_show_error(ui, &err);
        return;
    }
    atx_file_view_refresh_quick_lists(ATX_FILE_VIEW(ui->view));
    ui_set_status(ui, NULL, "Recent cleared");
}

static void ui_on_extra_context_menu(AtxFileView *view, const char *path,
                                     int section, double x, double y,
                                     gpointer data) {
    (void)view;
    AtxUi *ui = data;
    if (!path) return;
    g_free(ui->ctx_target);
    ui->ctx_target = g_strdup(path);
    GtkWidget *menu = gtk_menu_new();
    GtkWidget *open = gtk_menu_item_new_with_label("Open");
    g_signal_connect(open, "activate", G_CALLBACK(ui_extra_ctx_open), ui);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), open);
    GtkWidget *copy_path = gtk_menu_item_new_with_label("Copy Path");
    g_signal_connect(copy_path, "activate",
                     G_CALLBACK(ui_extra_ctx_copy_path), ui);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), copy_path);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu),
                          gtk_separator_menu_item_new());
    const char *cur_desc = atx_desc_get(&ui->desc, path);
    GtkWidget *desc = gtk_menu_item_new_with_label(
        cur_desc ? "Edit Description\xe2\x80\xa6" : "Add Description\xe2\x80\xa6");
    g_signal_connect(desc, "activate", G_CALLBACK(ui_ctx_edit_desc), ui);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), desc);
    GtkWidget *rmdesc = gtk_menu_item_new_with_label("Remove Description");
    gtk_widget_set_sensitive(rmdesc, cur_desc != NULL);
    g_signal_connect(rmdesc, "activate", G_CALLBACK(ui_ctx_remove_desc), ui);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), rmdesc);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu),
                          gtk_separator_menu_item_new());
    if (section == 0) {
        GtkWidget *rm = gtk_menu_item_new_with_label("Remove from Favorites");
        g_signal_connect(rm, "activate",
                         G_CALLBACK(ui_extra_ctx_remove_fav), ui);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), rm);
    } else {
        GtkWidget *rm = gtk_menu_item_new_with_label("Remove from Recent");
        g_signal_connect(rm, "activate",
                         G_CALLBACK(ui_extra_ctx_remove_recent), ui);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), rm);
        GtkWidget *clr = gtk_menu_item_new_with_label("Clear Recent");
        g_signal_connect(clr, "activate",
                         G_CALLBACK(ui_extra_ctx_clear_recent), ui);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), clr);
    }
    gtk_widget_show_all(menu);
    gtk_menu_attach_to_widget(GTK_MENU(menu), ui->window, NULL);
    gtk_menu_popup_at_pointer(GTK_MENU(menu), NULL);
    (void)x;
    (void)y;
}

static void ui_record_recent(AtxUi *ui, const char *path) {
    if (!ui || !path) return;
    AtxError rerr;
    atx_error_clear(&rerr);
    if (atx_recent_add(&ui->recent, &ui->dirs, path, &rerr) == 0)
        atx_file_view_refresh_quick_lists(ATX_FILE_VIEW(ui->view));
}

static void ui_ctx_new_file(GtkMenuItem *item, gpointer data) {
    (void)item;
    ui_new_file(NULL, data);
}

static void ui_ctx_select_all(GtkMenuItem *item, gpointer data) {
    (void)item;
    AtxUi *ui = data;
    atx_file_view_select_all(ATX_FILE_VIEW(ui->view));
}

static void ui_ctx_view_mode(GtkMenuItem *item, gpointer data) {
    AtxUi *ui = data;
    if (ui_home_quick(ui)) return;
    int mode = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(item), "atx-mode"));
    if (mode < 0 || mode > 2) return;
    if (ui->view_btns[mode]) {
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(ui->view_btns[mode]),
                                       TRUE);
    } else {
        ui->cfg.view = (AtxViewMode)mode;
        atx_file_view_set_view_mode(ATX_FILE_VIEW(ui->view), ui->cfg.view);
    }
}

static void ui_ctx_sort_key(GtkMenuItem *item, gpointer data) {
    AtxUi *ui = data;
    int key = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(item), "atx-key"));
    ui_on_sort_changed(NULL, key, ui);
}

static void ui_ctx_hidden_toggled(GtkCheckMenuItem *item, gpointer data) {
    AtxUi *ui = data;
    bool active = gtk_check_menu_item_get_active(item);
    if (active == ui->cfg.show_hidden) return;
    ui->syncing_hidden = true;
    ui->cfg.show_hidden = active;
    if (ui->hidden_item)
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(ui->hidden_item),
                                       active);
    if (ui->hidden_btn)
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui->hidden_btn), active);
    if (ui->settings_hidden_check)
        gtk_toggle_button_set_active(
            GTK_TOGGLE_BUTTON(ui->settings_hidden_check), active);
    ui->syncing_hidden = false;
    ui_reload(ui);
}

static void ui_ctx_copy_path(GtkMenuItem *item, gpointer data) {
    (void)item;
    AtxUi *ui = data;
    const char *path = ui->ctx_target ? ui->ctx_target : ui->nav.current;
    if (!path) return;
    GtkClipboard *cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    if (cb) gtk_clipboard_set_text(cb, path, -1);
    ui_set_status(ui, NULL, "Path copied to clipboard");
}

static void ui_ctx_refresh(GtkMenuItem *item, gpointer data) {
    (void)item;
    ui_reload(data);
}

static void ui_ctx_open_admin(GtkMenuItem *item, gpointer data) {
    AtxUi *ui = data;
    const char *path = NULL;
    if (item)
        path = g_object_get_data(G_OBJECT(item), "atx-admin-path");
    if (!path && ui) path = ui->ctx_target;
    if (!path && ui) path = ui->nav.current;
    if (ui && path) ui_open_admin_window(ui, path);
}

static void ui_ctx_open_terminal(GtkMenuItem *item, gpointer data) {
    (void)item;
    AtxUi *ui = data;
    if (!ui) return;
    const char *dir = ui->nav.current;
    struct stat st;
    if (ui->ctx_target && stat(ui->ctx_target, &st) == 0 &&
        S_ISDIR(st.st_mode))
        dir = ui->ctx_target;
    if (!dir || !dir[0]) dir = ui->dirs.home;
    if (!dir || !dir[0]) return;

    AtxAppList terms;
    memset(&terms, 0, sizeof terms);
    bool use_embedded = false;
    const AtxAppEntry *term = ui_resolve_terminal(ui, &terms, &use_embedded);
    if (use_embedded) {
        atx_apps_clear(&terms);
        ui_terminal_set_visible(ui, true, dir, true);
        return;
    }
    if (!term) {
        atx_apps_clear(&terms);
        ui_set_status(ui, NULL, "No terminal emulator found");
        return;
    }
    char *term_id = g_strdup(term->id);
    char *term_exe = g_strdup(term->exe);
    char *term_name = g_strdup(term->name);
    atx_apps_clear(&terms);
    GError *gerr = NULL;
    bool ok = atx_apps_spawn_terminal(term_exe, term_id, dir, &gerr);
    if (!ok) {
        if (atx_terminal_available() && ui->term_revealer) {
            if (gerr) g_error_free(gerr);
            g_free(term_id);
            g_free(term_exe);
            g_free(term_name);
            ui_terminal_set_visible(ui, true, dir, true);
            return;
        }
        char msg[512];
        snprintf(msg, sizeof msg, "Cannot open %s: %s", term_name,
                 gerr ? gerr->message : "unknown error");
        ui_show_message(ui, GTK_MESSAGE_ERROR, "ATEX", msg);
        if (gerr) g_error_free(gerr);
    }
    g_free(term_id);
    g_free(term_exe);
    g_free(term_name);
}

static void ui_ctx_properties(GtkMenuItem *item, gpointer data) {
    (void)item;
    AtxUi *ui = data;
    const char *path = ui->ctx_target ? ui->ctx_target : ui->nav.current;
    if (!path) return;
    struct stat st, lst;
    AtxError err;
    atx_error_clear(&err);
    if (stat(path, &st) != 0) {
        atx_error_set_errno(&err, ATX_ERR_IO, errno, path);
        ui_show_error(ui, &err);
        return;
    }
    bool is_link = lstat(path, &lst) == 0 && S_ISLNK(lst.st_mode);
    char *base = atx_path_basename_dup(path, &err);
    if (!base) base = g_strdup(path);
    char *loc = atx_path_dirname_dup(path, &err);
    if (!loc) loc = g_strdup("");
    char type[96];
    if (is_link) snprintf(type, sizeof type, "Symbolic link");
    else atx_entry_type_label(base, atx_entry_kind_from_mode(st.st_mode),
                              true, type, sizeof type);
    char size[160] = "—";
    char size_disk[160] = "—";
    char contents[96] = "";
    if (!S_ISDIR(st.st_mode)) {
        char human[48], exact[64], disk_h[48], disk_e[64];
        uint64_t bytes = (uint64_t)st.st_size;
        ui_format_size(bytes, human, sizeof human);
        ui_format_bytes_exact(bytes, exact, sizeof exact);
        snprintf(size, sizeof size, "%s (%s)", human, exact);
        uint64_t disk = (uint64_t)st.st_blocks * 512u;
        if (disk > 0) {
            ui_format_size(disk, disk_h, sizeof disk_h);
            ui_format_bytes_exact(disk, disk_e, sizeof disk_e);
            snprintf(size_disk, sizeof size_disk, "%s (%s)", disk_h, disk_e);
        }
    } else {
        size_t n_items = 0;
        DIR *dir = opendir(path);
        if (dir) {
            struct dirent *de;
            while ((de = readdir(dir)) != NULL) {
                if (strcmp(de->d_name, ".") != 0 &&
                    strcmp(de->d_name, "..") != 0)
                    n_items++;
            }
            closedir(dir);
        }
        snprintf(contents, sizeof contents, "%zu item%s", n_items,
                 n_items == 1 ? "" : "s");
    }
    char perms[16];
    mode_t mode = is_link ? lst.st_mode : st.st_mode;
    static const char rwx[] = "rwxrwxrwx";
    for (int i = 0; i < 9; i++)
        perms[i] = (mode & (1 << (8 - i))) ? rwx[i] : '-';
    perms[9] = 0;
    char modified[64] = "";
    struct tm tm;
    if (localtime_r(&st.st_mtime, &tm))
        strftime(modified, sizeof modified, "%Y-%m-%d %H:%M:%S", &tm);

    char title[512];
    snprintf(title, sizeof title, "Properties — %s", base);
    GtkWidget *d = gtk_dialog_new_with_buttons(
        title, GTK_WINDOW(ui->window),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, "_Close",
        GTK_RESPONSE_CLOSE, NULL);
    ui_tag_dialog(d);
    gtk_window_set_default_size(GTK_WINDOW(d), 500, -1);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(d));
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 14);
    gtk_container_set_border_width(GTK_CONTAINER(grid), 16);
    const char *keys[12];
    const char *vals[12];
    int nrows = 0;
    keys[nrows] = "Name"; vals[nrows++] = base;
    keys[nrows] = "Location"; vals[nrows++] = loc;
    keys[nrows] = "Type"; vals[nrows++] = type;
    keys[nrows] = "Size"; vals[nrows++] = size;
    keys[nrows] = "Size on disk"; vals[nrows++] = size_disk;
    if (S_ISDIR(st.st_mode)) {
        keys[nrows] = "Contents"; vals[nrows++] = contents;
    }
    keys[nrows] = "Modified"; vals[nrows++] = modified;
    keys[nrows] = "Permissions"; vals[nrows++] = perms;
    keys[nrows] = "Full path"; vals[nrows++] = path;
    for (int i = 0; i < nrows; i++) {
        GtkWidget *k = gtk_label_new(keys[i]);
        gtk_widget_set_halign(k, GTK_ALIGN_START);
        GtkWidget *v = gtk_label_new(vals[i]);
        gtk_widget_set_halign(v, GTK_ALIGN_START);
        gtk_label_set_selectable(GTK_LABEL(v), TRUE);
        gtk_label_set_line_wrap(GTK_LABEL(v), TRUE);
        gtk_label_set_max_width_chars(GTK_LABEL(v), 52);
        if (i == 0) {
            char *markup = g_markup_printf_escaped("<b>%s</b>", vals[i]);
            gtk_label_set_markup(GTK_LABEL(v), markup);
            g_free(markup);
        }
        gtk_grid_attach(GTK_GRID(grid), k, 0, i, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), v, 1, i, 1, 1);
    }
    gtk_container_add(GTK_CONTAINER(area), grid);
    gtk_widget_show_all(d);
    gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
    g_free(base);
    g_free(loc);
}

static char *ui_content_type_for_path(const char *path) {
    GFile *file = g_file_new_for_path(path);
    GFileInfo *info = g_file_query_info(
        file, G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE,
        G_FILE_QUERY_INFO_NONE, NULL, NULL);
    char *ctype = NULL;
    if (info) {
        const char *ct = g_file_info_get_content_type(info);
        if (ct && *ct) ctype = g_strdup(ct);
        g_object_unref(info);
    }
    g_object_unref(file);

    /* Fall back to sniffing a small prefix when the filesystem/extension
       lookup only yields the generic binary type. */
    if (!ctype || g_strcmp0(ctype, "application/octet-stream") == 0) {
        g_free(ctype);
        ctype = g_content_type_guess(path, NULL, 0, NULL);
        if (!ctype || g_strcmp0(ctype, "application/octet-stream") == 0) {
            GFile *f = g_file_new_for_path(path);
            GFileInputStream *in = g_file_read(f, NULL, NULL);
            if (in) {
                guchar buf[4096];
                gssize n = g_input_stream_read(G_INPUT_STREAM(in), buf,
                                               sizeof buf, NULL, NULL);
                g_input_stream_close(G_INPUT_STREAM(in), NULL, NULL);
                g_object_unref(in);
                if (n > 0) {
                    char *sniffed = g_content_type_guess(
                        path, buf, (gsize)n, NULL);
                    if (sniffed) {
                        g_free(ctype);
                        ctype = sniffed;
                    }
                }
            }
            g_object_unref(f);
        }
    }
    if (!ctype) ctype = g_strdup("application/octet-stream");
    return ctype;
}

static void ui_ctx_open_with(GtkMenuItem *item, gpointer data) {
    (void)item;
    AtxUi *ui = data;
    if (!ui->ctx_target) return;
    char *path = g_strdup(ui->ctx_target);
    char *ctype = ui_content_type_for_path(path);
    GtkWidget *d = gtk_dialog_new_with_buttons(
        "Open With", GTK_WINDOW(ui->window),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, "_Cancel",
        GTK_RESPONSE_CANCEL, "_Open", GTK_RESPONSE_OK, NULL);
    ui_tag_dialog(d);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_OK);
    gtk_window_set_default_size(GTK_WINDOW(d), 440, 400);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(d));
    GtkWidget *chooser = gtk_app_chooser_widget_new(ctype);
    GtkAppChooserWidget *acw = GTK_APP_CHOOSER_WIDGET(chooser);
    gtk_app_chooser_widget_set_show_default(acw, TRUE);
    gtk_app_chooser_widget_set_show_recommended(acw, TRUE);
    gtk_app_chooser_widget_set_show_fallback(acw, TRUE);
    gtk_app_chooser_widget_set_show_other(acw, TRUE);
    gtk_app_chooser_widget_set_show_all(acw, TRUE);
    gtk_widget_set_vexpand(chooser, TRUE);
    gtk_container_add(GTK_CONTAINER(area), chooser);
    gtk_widget_show_all(d);
    GAppInfo *app = NULL;
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_OK)
        app = gtk_app_chooser_get_app_info(GTK_APP_CHOOSER(chooser));
    gtk_widget_destroy(d);
    g_free(ctype);
    if (!app) {
        g_free(path);
        return;
    }
    GFile *file = g_file_new_for_path(path);
    GList *files = g_list_append(NULL, file);
    GError *gerr = NULL;
    if (!g_app_info_launch(app, files, NULL, &gerr)) {
        char msg[512];
        snprintf(msg, sizeof msg, "Cannot open %s: %s", path,
                 gerr ? gerr->message : "unknown error");
        ui_show_message(ui, GTK_MESSAGE_ERROR, "ATEX", msg);
        if (gerr) g_error_free(gerr);
    } else {
        ui_record_recent(ui, path);
    }
    g_list_free(files);
    g_object_unref(file);
    g_object_unref(app);
    g_free(path);
}

/* ---- archive extraction ---- */

static char *archive_stem_dup(const char *base) {
    static const char *const exts[] = {
        ".tar.gz", ".tar.bz2", ".tar.xz", ".tgz", ".tbz2", ".txz",
        ".zip", ".tar"
    };
    size_t blen = strlen(base);
    for (size_t i = 0; i < G_N_ELEMENTS(exts); i++) {
        size_t elen = strlen(exts[i]);
        if (blen > elen && g_ascii_strcasecmp(base + blen - elen, exts[i]) == 0)
            return g_strndup(base, blen - elen);
    }
    return g_strdup_printf("%s extracted", base);
}

static void ui_extract_do(AtxUi *ui, const char *archive, const char *dest) {
    if (!archive || !dest) return;
    AtxError err;
    atx_error_clear(&err);
    int r = atx_op_extract(archive, dest, false, &err);
    if (r != 0 && err.code == ATX_ERR_EXISTS) {
        GtkWidget *d = gtk_message_dialog_new(
            GTK_WINDOW(ui->window),
            GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
            GTK_MESSAGE_QUESTION, GTK_BUTTONS_YES_NO,
            "Some files already exist in the destination. Replace them?");
        ui_tag_dialog(d);
        gtk_window_set_title(GTK_WINDOW(d), "Extract Archive");
        gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_NO);
        int resp = gtk_dialog_run(GTK_DIALOG(d));
        gtk_widget_destroy(d);
        if (resp != GTK_RESPONSE_YES) return;
        atx_error_clear(&err);
        r = atx_op_extract(archive, dest, true, &err);
    }
    if (r != 0) {
        ui_show_error(ui, &err);
        return;
    }
    if (ui->nav.current) {
        size_t clen = strlen(ui->nav.current);
        if (strcmp(dest, ui->nav.current) == 0 ||
            (strncmp(dest, ui->nav.current, clen) == 0 &&
             dest[clen] == '/')) {
            ui_reload(ui);
        }
    }
    ui_set_status(ui, NULL, "Extraction complete");
}

static void ui_ctx_extract_here(GtkMenuItem *item, gpointer data) {
    (void)item;
    AtxUi *ui = data;
    if (!ui->ctx_target) return;
    AtxError err;
    atx_error_clear(&err);
    char *dir = atx_path_dirname_dup(ui->ctx_target, &err);
    if (!dir) {
        ui_show_error(ui, &err);
        return;
    }
    ui_extract_do(ui, ui->ctx_target, dir);
    g_free(dir);
}

static void ui_ctx_extract_subfolder(GtkMenuItem *item, gpointer data) {
    (void)item;
    AtxUi *ui = data;
    if (!ui->ctx_target) return;
    AtxError err;
    atx_error_clear(&err);
    char *dir = atx_path_dirname_dup(ui->ctx_target, &err);
    char *base = atx_path_basename_dup(ui->ctx_target, &err);
    if (!dir || !base) {
        g_free(dir);
        g_free(base);
        ui_show_error(ui, &err);
        return;
    }
    char *stem = archive_stem_dup(base);
    char *dest = atx_path_join(dir, stem, &err);
    if (dest) ui_extract_do(ui, ui->ctx_target, dest);
    else ui_show_error(ui, &err);
    g_free(dest);
    g_free(stem);
    g_free(base);
    g_free(dir);
}

static void ui_ctx_extract_choose(GtkMenuItem *item, gpointer data) {
    (void)item;
    AtxUi *ui = data;
    if (!ui->ctx_target) return;
    char *dest = atx_chooser_run(GTK_WINDOW(ui->window), &ui->dirs, &ui->cfg,
                                 "Extract to Folder", ui->nav.current,
                                 ATX_CHOOSER_FOLDER, "_Select");
    if (dest) ui_extract_do(ui, ui->ctx_target, dest);
    g_free(dest);
}

static void ui_toolbar_extract(GtkMenuItem *item, gpointer data) {
    (void)item;
    AtxUi *ui = data;
    char *one = ui_single_selected_path(ui);
    if (!one) return;
    g_free(ui->ctx_target);
    ui->ctx_target = one;
    int which = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(item), "atx-extract"));
    if (which == 0) ui_ctx_extract_here(NULL, ui);
    else if (which == 1) ui_ctx_extract_subfolder(NULL, ui);
    else ui_ctx_extract_choose(NULL, ui);
}

static GtkWidget *ui_add_submenu(GtkWidget *menu, const char *label) {
    GtkWidget *item = gtk_menu_item_new_with_label(label);
    GtkWidget *sub = gtk_menu_new();
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(item), sub);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
    return sub;
}

static void ui_show_empty_context_menu(AtxUi *ui) {
    GtkWidget *menu = gtk_menu_new();
    bool forced = ui_home_quick(ui);

    GtkWidget *view_item = gtk_menu_item_new_with_label("View");
    GtkWidget *vsub = gtk_menu_new();
    static const char *const vlabels[3] = {"Details", "List", "Grid"};
    for (int i = 0; i < 3; i++) {
        GtkWidget *it = gtk_menu_item_new_with_label(vlabels[i]);
        g_object_set_data(G_OBJECT(it), "atx-mode", GINT_TO_POINTER(i));
        g_signal_connect(it, "activate", G_CALLBACK(ui_ctx_view_mode), ui);
        gtk_menu_shell_append(GTK_MENU_SHELL(vsub), it);
    }
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(view_item), vsub);
    gtk_widget_set_sensitive(view_item, !forced);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), view_item);

    GtkWidget *sort_item = gtk_menu_item_new_with_label("Sort by");
    GtkWidget *ssub = gtk_menu_new();
    static const struct {
        const char *label;
        int key;
    } sort_items[4] = {
        {"Name", ATX_SORT_NAME},
        {"Date modified", ATX_SORT_MODIFIED},
        {"Type", ATX_SORT_TYPE},
        {"Size", ATX_SORT_SIZE},
    };
    for (int i = 0; i < 4; i++) {
        GtkWidget *it = gtk_menu_item_new_with_label(sort_items[i].label);
        g_object_set_data(G_OBJECT(it), "atx-key",
                          GINT_TO_POINTER(sort_items[i].key));
        g_signal_connect(it, "activate", G_CALLBACK(ui_ctx_sort_key), ui);
        gtk_menu_shell_append(GTK_MENU_SHELL(ssub), it);
    }
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(sort_item), ssub);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), sort_item);

    GtkWidget *new_sub = ui_add_submenu(menu, "New");
    ui_menu_add(new_sub, "Folder", G_CALLBACK(ui_ctx_new_folder), ui);
    ui_menu_add(new_sub, "File", G_CALLBACK(ui_ctx_new_file), ui);
    ui_menu_sep(menu);

    GtkWidget *paste = gtk_menu_item_new_with_label("Paste");
    g_signal_connect(paste, "activate", G_CALLBACK(ui_ctx_paste), ui);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), paste);

    GtkWidget *selall = gtk_menu_item_new_with_label("Select All");
    g_signal_connect(selall, "activate", G_CALLBACK(ui_ctx_select_all), ui);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), selall);
    ui_menu_sep(menu);

    GtkWidget *copy_path = gtk_menu_item_new_with_label("Copy Folder Path");
    g_signal_connect(copy_path, "activate", G_CALLBACK(ui_ctx_copy_path), ui);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), copy_path);

    GtkWidget *term = gtk_menu_item_new_with_label("Open in Terminal");
    g_signal_connect(term, "activate", G_CALLBACK(ui_ctx_open_terminal), ui);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), term);

    GtkWidget *admin = gtk_menu_item_new_with_label("Open as Administrator");
    g_signal_connect(admin, "activate", G_CALLBACK(ui_ctx_open_admin), ui);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), admin);

    GtkWidget *hidden = gtk_check_menu_item_new_with_label("Show Hidden Files");
    gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(hidden),
                                   ui->cfg.show_hidden);
    g_signal_connect(hidden, "toggled", G_CALLBACK(ui_ctx_hidden_toggled), ui);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), hidden);

    GtkWidget *refresh = gtk_menu_item_new_with_label("Refresh");
    g_signal_connect(refresh, "activate", G_CALLBACK(ui_ctx_refresh), ui);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), refresh);
    ui_menu_sep(menu);

    GtkWidget *props = gtk_menu_item_new_with_label("Properties");
    g_signal_connect(props, "activate", G_CALLBACK(ui_ctx_properties), ui);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), props);

    gtk_widget_show_all(menu);
    gtk_menu_attach_to_widget(GTK_MENU(menu), ui->window, NULL);
    gtk_menu_popup_at_pointer(GTK_MENU(menu), NULL);
}

static void ui_show_context_menu(AtxUi *ui, double x, double y,
                                 const char *target_path) {
    size_t n = 0;
    char **paths = atx_file_view_get_selected_paths(ATX_FILE_VIEW(ui->view), &n);
    g_strfreev(paths);
    g_free(ui->ctx_target);
    ui->ctx_target = target_path ? g_strdup(target_path) : NULL;
    (void)x;
    (void)y;
    if (!target_path) {
        ui_show_empty_context_menu(ui);
        return;
    }
    bool has_target = n > 0;
    GtkWidget *menu = gtk_menu_new();
    if (has_target) {
        GtkWidget *open = gtk_menu_item_new_with_label("Open");
        g_signal_connect(open, "activate", G_CALLBACK(ui_ctx_open), ui);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), open);
        struct stat pst;
        bool is_dir = stat(ui->ctx_target, &pst) == 0 &&
                      S_ISDIR(pst.st_mode);
        if (!is_dir) {
            GtkWidget *open_with = gtk_menu_item_new_with_label(
                "Open With\xe2\x80\xa6");
            g_signal_connect(open_with, "activate",
                             G_CALLBACK(ui_ctx_open_with), ui);
            gtk_menu_shell_append(GTK_MENU_SHELL(menu), open_with);
        }
        if (!is_dir && atx_archive_is_supported(ui->ctx_target)) {
            GtkWidget *extract = gtk_menu_item_new_with_label("Extract");
            GtkWidget *esub = gtk_menu_new();
            GtkWidget *here = gtk_menu_item_new_with_label("Extract Here");
            g_signal_connect(here, "activate",
                             G_CALLBACK(ui_ctx_extract_here), ui);
            gtk_menu_shell_append(GTK_MENU_SHELL(esub), here);
            AtxError serr;
            atx_error_clear(&serr);
            char *base = atx_path_basename_dup(ui->ctx_target, &serr);
            char *stem = base ? archive_stem_dup(base) : NULL;
            if (stem) {
                char *label = g_strdup_printf("Extract to \"%s/\"", stem);
                GtkWidget *to_folder = gtk_menu_item_new_with_label(label);
                g_free(label);
                g_signal_connect(to_folder, "activate",
                                 G_CALLBACK(ui_ctx_extract_subfolder), ui);
                gtk_menu_shell_append(GTK_MENU_SHELL(esub), to_folder);
            }
            g_free(stem);
            g_free(base);
            GtkWidget *choose = gtk_menu_item_new_with_label(
                "Extract to\xe2\x80\xa6");
            g_signal_connect(choose, "activate",
                             G_CALLBACK(ui_ctx_extract_choose), ui);
            gtk_menu_shell_append(GTK_MENU_SHELL(esub), choose);
            gtk_menu_item_set_submenu(GTK_MENU_ITEM(extract), esub);
            gtk_menu_shell_append(GTK_MENU_SHELL(menu), extract);
        }
        if (is_dir) {
            GtkWidget *admin = gtk_menu_item_new_with_label(
                "Open as Administrator");
            g_object_set_data_full(G_OBJECT(admin), "atx-admin-path",
                                   g_strdup(ui->ctx_target), g_free);
            g_signal_connect(admin, "activate",
                             G_CALLBACK(ui_ctx_open_admin), ui);
            gtk_menu_shell_append(GTK_MENU_SHELL(menu), admin);
        }
        GtkWidget *sep = gtk_separator_menu_item_new();
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), sep);
        GtkWidget *cut = gtk_menu_item_new_with_label("Cut");
        g_signal_connect(cut, "activate", G_CALLBACK(ui_ctx_cut), ui);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), cut);
        GtkWidget *copy = gtk_menu_item_new_with_label("Copy");
        g_signal_connect(copy, "activate", G_CALLBACK(ui_ctx_copy), ui);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), copy);
        GtkWidget *ren = gtk_menu_item_new_with_label("Rename");
        g_signal_connect(ren, "activate", G_CALLBACK(ui_ctx_rename), ui);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), ren);
        GtkWidget *cpy_path = gtk_menu_item_new_with_label("Copy Path");
        g_signal_connect(cpy_path, "activate", G_CALLBACK(ui_ctx_copy_path), ui);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), cpy_path);
        if (ui_home_child(ui, ui->ctx_target) && is_dir) {
            bool pinned = atx_pin_contains(&ui->pins, ui->ctx_target);
            GtkWidget *pin = gtk_menu_item_new_with_label(
                pinned ? "Unpin from Quick access" : "Pin to Quick access");
            g_object_set_data_full(G_OBJECT(pin), "atx-pin-path",
                                   g_strdup(ui->ctx_target), g_free);
            g_signal_connect(pin, "activate", G_CALLBACK(ui_ctx_pin_toggle),
                             ui);
            gtk_menu_shell_append(GTK_MENU_SHELL(menu), pin);
        }
        {
            bool fav = atx_fav_contains(&ui->fav, ui->ctx_target);
            GtkWidget *favitem = gtk_menu_item_new_with_label(
                fav ? "Remove from Favorites" : "Add to Favorites");
            g_object_set_data_full(G_OBJECT(favitem), "atx-fav-path",
                                   g_strdup(ui->ctx_target), g_free);
            g_signal_connect(favitem, "activate",
                             G_CALLBACK(ui_ctx_fav_toggle), ui);
            gtk_menu_shell_append(GTK_MENU_SHELL(menu), favitem);
        }
        const char *cur_desc = atx_desc_get(&ui->desc, ui->ctx_target);
        GtkWidget *desc = gtk_menu_item_new_with_label(
            cur_desc ? "Edit Description\xe2\x80\xa6"
                     : "Add Description\xe2\x80\xa6");
        g_signal_connect(desc, "activate", G_CALLBACK(ui_ctx_edit_desc), ui);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), desc);
        GtkWidget *rmdesc = gtk_menu_item_new_with_label("Remove Description");
        gtk_widget_set_sensitive(rmdesc, cur_desc != NULL);
        g_signal_connect(rmdesc, "activate", G_CALLBACK(ui_ctx_remove_desc),
                         ui);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), rmdesc);
        GtkWidget *props = gtk_menu_item_new_with_label("Properties");
        g_signal_connect(props, "activate", G_CALLBACK(ui_ctx_properties), ui);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), props);
        GtkWidget *del = gtk_menu_item_new_with_label("Delete (Trash)");
        g_signal_connect(del, "activate", G_CALLBACK(ui_ctx_delete), ui);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), del);
        GtkWidget *delp = gtk_menu_item_new_with_label("Delete Permanently");
        g_signal_connect(delp, "activate", G_CALLBACK(ui_ctx_delete_perm), ui);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), delp);
    }
    GtkWidget *sep2 = gtk_separator_menu_item_new();
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), sep2);
    GtkWidget *paste = gtk_menu_item_new_with_label("Paste");
    g_signal_connect(paste, "activate", G_CALLBACK(ui_ctx_paste), ui);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), paste);
    GtkWidget *new_sub = ui_add_submenu(menu, "New");
    ui_menu_add(new_sub, "Folder", G_CALLBACK(ui_ctx_new_folder), ui);
    ui_menu_add(new_sub, "File", G_CALLBACK(ui_ctx_new_file), ui);
    gtk_widget_show_all(menu);
    gtk_menu_attach_to_widget(GTK_MENU(menu), ui->window, NULL);
    gtk_menu_popup_at_pointer(GTK_MENU(menu), NULL);
}

static void ui_on_context_menu(AtxFileView *view, const char *path, double x,
                               double y, gpointer data) {
    (void)view;
    AtxUi *ui = data;
    ui_show_context_menu(ui, x, y, path);
}

/* ---------------- keyboard ---------------- */

static gboolean ui_key_press(GtkWidget *widget, GdkEventKey *ev,
                             gpointer data) {
    (void)widget;
    AtxUi *ui = data;
    if (atx_file_view_is_renaming(ATX_FILE_VIEW(ui->view))) return FALSE;
    if (ev->keyval == GDK_KEY_Escape && ui->preview_revealer &&
        gtk_revealer_get_reveal_child(GTK_REVEALER(ui->preview_revealer))) {
        ui_preview_close(ui);
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_Escape &&
        (ui->search_active || ui->search_busy)) {
        ui_search_stop(ui, true);
        ui_reload(ui);
        return TRUE;
    }
    bool ctrl = (ev->state & GDK_CONTROL_MASK) != 0;
    bool shift = (ev->state & GDK_SHIFT_MASK) != 0;
    if (ui->term_widget && gtk_widget_has_focus(ui->term_widget)) {
        if (ctrl && shift && (ev->keyval == GDK_KEY_t ||
                              ev->keyval == GDK_KEY_T) &&
            !(ev->state & GDK_MOD1_MASK)) {
            ui_terminal_set_visible(ui, !ui->cfg.terminal, ui->nav.current,
                                    true);
            return TRUE;
        }
        /* Let the terminal own copy/paste, Delete, Ctrl+C and other shell
         * keys instead of triggering file-view shortcuts. */
        return FALSE;
    }
    if (ctrl && (ev->keyval == GDK_KEY_l || ev->keyval == GDK_KEY_L)) {
        gtk_entry_set_text(GTK_ENTRY(ui->loc_entry),
                           ui->nav.current ? ui->nav.current : "");
        gtk_widget_set_visible(ui->crumb_scroll, FALSE);
        gtk_widget_set_visible(ui->loc_entry, TRUE);
        gtk_widget_grab_focus(ui->loc_entry);
        gtk_editable_select_region(GTK_EDITABLE(ui->loc_entry), 0, -1);
        return TRUE;
    }
    if (ctrl && (ev->keyval == GDK_KEY_r || ev->keyval == GDK_KEY_R)) {
        ui_reload(ui);
        return TRUE;
    }
    if (ctrl && shift && (ev->keyval == GDK_KEY_n || ev->keyval == GDK_KEY_N)) {
        ui_new_folder(NULL, ui);
        return TRUE;
    }
    if (ctrl && (ev->state & GDK_MOD1_MASK) &&
        (ev->keyval == GDK_KEY_n || ev->keyval == GDK_KEY_N)) {
        ui_new_file(NULL, ui);
        return TRUE;
    }
    if (ctrl && !(ev->state & GDK_MOD1_MASK) &&
        (ev->keyval == GDK_KEY_a || ev->keyval == GDK_KEY_A)) {
        GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(ui->window));
        if (focus == ui->search_entry || focus == ui->loc_entry) return FALSE;
        atx_file_view_select_all(ATX_FILE_VIEW(ui->view));
        return TRUE;
    }
    if (ctrl && (ev->keyval == GDK_KEY_f || ev->keyval == GDK_KEY_F)) {
        gtk_widget_grab_focus(ui->search_entry);
        return TRUE;
    }
    if (ctrl && (ev->keyval == GDK_KEY_c || ev->keyval == GDK_KEY_C ||
                 ev->keyval == GDK_KEY_Insert)) {
        ui_set_clipboard(ui, false);
        return TRUE;
    }
    if (ctrl && (ev->keyval == GDK_KEY_x || ev->keyval == GDK_KEY_X)) {
        ui_set_clipboard(ui, true);
        return TRUE;
    }
    if (ctrl && (ev->keyval == GDK_KEY_v || ev->keyval == GDK_KEY_V ||
                 (shift && ev->keyval == GDK_KEY_Insert))) {
        ui_paste(NULL, ui);
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_Delete) {
        if (shift) ui_delete_selected(ui, true);
        else ui_delete_selected(ui, false);
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_F2) {
        ui_rename_selected(NULL, ui);
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_F5) {
        ui_reload(ui);
        return TRUE;
    }
    if (ctrl && shift && (ev->keyval == GDK_KEY_t || ev->keyval == GDK_KEY_T) &&
        !(ev->state & GDK_MOD1_MASK)) {
        ui_terminal_set_visible(ui, !ui->cfg.terminal, ui->nav.current, true);
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_BackSpace || ev->keyval == GDK_KEY_Alt_L ||
        ev->keyval == GDK_KEY_Alt_R)
        return FALSE;
    if (ev->state & GDK_MOD1_MASK) {
        if (ev->keyval == GDK_KEY_Left) {
            ui_nav_back(NULL, ui);
            return TRUE;
        }
        if (ev->keyval == GDK_KEY_Right) {
            ui_nav_forward(NULL, ui);
            return TRUE;
        }
        if (ev->keyval == GDK_KEY_Up) {
            ui_nav_up(NULL, ui);
            return TRUE;
        }
    }
    return FALSE;
}

/* ---------------- privileged actions ---------------- */

typedef struct {
    AtxUi *ui;
    char *device;
    char *fstype;
    char *target;
    bool via_udisks;
} UiMountTask;

static void ui_mount_task_free(UiMountTask *t) {
    if (!t) return;
    g_free(t->device);
    g_free(t->fstype);
    g_free(t->target);
    g_free(t);
}

static void ui_rebuild_places(AtxUi *ui) {
    if (!ui) return;
    AtxError err;
    atx_error_clear(&err);
    AtxPlaces fresh;
    memset(&fresh, 0, sizeof fresh);
    if (atx_places_build(&ui->dirs, &fresh, &err) == 0) {
        atx_places_free(&ui->places);
        ui->places = fresh;
    } else {
        atx_error_clear(&err);
    }
    ui_sidebar_populate(ui);
}

static const AtxPlace *ui_place_for_device(const AtxUi *ui, const char *device) {
    if (!ui || !device) return NULL;
    for (size_t i = 0; i < ui->places.count; i++) {
        const AtxPlace *p = &ui->places.items[i];
        if (p->mounted && p->device && strcmp(p->device, device) == 0)
            return p;
    }
    return NULL;
}

static void ui_mount_child(GPid pid, gint status, gpointer data);

static bool ui_spawn_mount(const UiMountTask *task, bool via_udisks) {
    AtxUi *ui = task->ui;
    if (!ui || !task->device) return false;
    GPtrArray *argv = g_ptr_array_new_with_free_func(g_free);
    if (via_udisks) {
        char *ud = g_find_program_in_path("udisksctl");
        if (!ud) {
            g_ptr_array_free(argv, TRUE);
            return false;
        }
        g_ptr_array_add(argv, ud);
        g_ptr_array_add(argv, g_strdup("mount"));
        g_ptr_array_add(argv, g_strdup("-b"));
        g_ptr_array_add(argv, g_strdup(task->device));
    } else {
        char *pk = g_find_program_in_path("pkexec");
        char *mp = g_find_program_in_path("mount");
        if (!pk || !mp) {
            g_free(pk);
            g_free(mp);
            g_ptr_array_free(argv, TRUE);
            return false;
        }
        if (!task->target || !g_file_test(task->target, G_FILE_TEST_IS_DIR)) {
            g_free(pk);
            g_free(mp);
            g_ptr_array_free(argv, TRUE);
            return false;
        }
        g_ptr_array_add(argv, pk);
        g_ptr_array_add(argv, mp);
        g_ptr_array_add(argv, g_strdup("-t"));
        g_ptr_array_add(argv, g_strdup(task->fstype && task->fstype[0]
                                           ? task->fstype
                                           : "auto"));
        g_ptr_array_add(argv, g_strdup(task->device));
        g_ptr_array_add(argv, g_strdup(task->target));
    }
    g_ptr_array_add(argv, NULL);
    GError *gerr = NULL;
    GPid pid = 0;
    if (!g_spawn_async(NULL, (char **)argv->pdata, NULL,
                       G_SPAWN_DO_NOT_REAP_CHILD, NULL, NULL, &pid, &gerr)) {
        if (gerr) g_error_free(gerr);
        g_ptr_array_free(argv, TRUE);
        return false;
    }
    g_ptr_array_free(argv, TRUE);
    UiMountTask *watch = g_new0(UiMountTask, 1);
    watch->ui = task->ui;
    watch->device = g_strdup(task->device);
    watch->fstype = g_strdup(task->fstype);
    watch->target = g_strdup(task->target);
    watch->via_udisks = via_udisks;
    g_child_watch_add(pid, ui_mount_child, watch);
    return true;
}

static void ui_mount_child(GPid pid, gint status, gpointer data) {
    UiMountTask *task = data;
    AtxUi *ui = task->ui;
    g_spawn_close_pid(pid);
    bool ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
    if (!ok && task->via_udisks) {
        /* udisksctl may be installed without udisksd; try pkexec mount. */
        UiMountTask fallback = *task;
        fallback.via_udisks = false;
        if (ui_spawn_mount(&fallback, false)) {
            ui_set_status(ui, NULL, "Waiting for administrator authentication");
            ui_mount_task_free(task);
            return;
        }
    }
    if (ui && !ui->destroying) {
        if (ok) {
            ui_rebuild_places(ui);
            const AtxPlace *mounted = ui_place_for_device(ui, task->device);
            if (mounted) {
                ui_navigate_at(ui, mounted->path);
                ui_set_status(ui, NULL, "Partition mounted");
            } else {
                ui_reload(ui);
                ui_set_status(ui, NULL, "Partition mounted");
            }
        } else {
            char msg[512];
            snprintf(msg, sizeof msg,
                     "Could not mount %s. Administrator authentication may "
                     "have been cancelled, or the filesystem is not supported.",
                     task->device ? task->device : "the partition");
            ui_show_message(ui, GTK_MESSAGE_ERROR, "ATEX", msg);
            ui_set_status(ui, NULL, "Mount failed");
        }
    }
    ui_mount_task_free(task);
}

static void ui_mount_device(AtxUi *ui, const char *device, const char *fstype,
                            const char *target) {
    if (!ui || !device || !device[0]) return;
    UiMountTask *task = g_new0(UiMountTask, 1);
    task->ui = ui;
    task->device = g_strdup(device);
    task->fstype = g_strdup(fstype ? fstype : "");
    task->target = g_strdup(target ? target : "");
    char *ud = g_find_program_in_path("udisksctl");
    bool have_ud = ud != NULL;
    g_free(ud);
    task->via_udisks = have_ud;
    if (task->target[0] && !g_file_test(task->target, G_FILE_TEST_IS_DIR))
        g_mkdir_with_parents(task->target, 0755);
    if (!ui_spawn_mount(task, have_ud)) {
        if (have_ud && ui_spawn_mount(task, false)) {
            task->via_udisks = false;
        } else {
            ui_mount_task_free(task);
            ui_show_message(ui, GTK_MESSAGE_ERROR, "ATEX",
                            "Cannot start mounting: udisksctl or pkexec is "
                            "not available.");
            return;
        }
    }
    ui_mount_task_free(task);
    ui_set_status(ui, NULL, "Mounting partition…");
}

/* Run the GUI executable with the given directory. Signals are inherited
 * by G_SPAWN_DEFAULT (we add our child watch ourselves). */
static bool ui_spawn_elevated(AtxUi *ui, const char *path, bool report) {
    char exe[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n <= 0) {
        if (report)
            ui_show_message(ui, GTK_MESSAGE_ERROR, "ATEX",
                            "Cannot locate the ATEX executable.");
        return false;
    }
    exe[n] = 0;
    const char *dir = (path && path[0]) ? path : (ui && ui->nav.current ? ui->nav.current : "/");
    GPtrArray *argv = g_ptr_array_new();
    if (geteuid() == 0) {
        g_ptr_array_add(argv, g_strdup(exe));
        g_ptr_array_add(argv, g_strdup(dir));
    } else {
        char *pk = g_find_program_in_path("pkexec");
        if (!pk) {
            g_ptr_array_free(argv, TRUE);
            if (report)
                ui_show_message(ui, GTK_MESSAGE_ERROR, "ATEX",
                                "Administrator access needs pkexec (polkit).");
            return false;
        }
        char *envbin = g_find_program_in_path("env");
        if (!envbin) {
            g_free(pk);
            g_ptr_array_free(argv, TRUE);
            if (report)
                ui_show_message(ui, GTK_MESSAGE_ERROR, "ATEX",
                                "Administrator access requires env and pkexec.");
            return false;
        }
        g_ptr_array_add(argv, pk);
        g_ptr_array_add(argv, envbin);
        static const char *const env_names[] = {
            "DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "XDG_RUNTIME_DIR",
            "DBUS_SESSION_BUS_ADDRESS", "XDG_CONFIG_HOME", "XDG_DATA_HOME",
            "LANG", "LC_ALL"
        };
        for (size_t i = 0; i < G_N_ELEMENTS(env_names); i++) {
            const char *v = getenv(env_names[i]);
            if (v && v[0])
                g_ptr_array_add(argv, g_strdup_printf("%s=%s", env_names[i], v));
        }
        g_ptr_array_add(argv, g_strdup(exe));
        g_ptr_array_add(argv, g_strdup(dir));
    }
    g_ptr_array_add(argv, NULL);
    GError *gerr = NULL;
    gboolean ok = g_spawn_async(dir, (char **)argv->pdata, NULL,
                                G_SPAWN_DEFAULT, NULL, NULL, NULL, &gerr);
    g_ptr_array_free(argv, TRUE);
    if (!ok) {
        char msg[512];
        snprintf(msg, sizeof msg, "Cannot open administrator window: %s",
                 gerr ? gerr->message : "unknown error");
        if (report) ui_show_message(ui, GTK_MESSAGE_ERROR, "ATEX", msg);
        if (gerr) g_error_free(gerr);
        return false;
    }
    if (ui) ui_set_status(ui, NULL, "Opened administrator window");
    return true;
}

static void ui_open_admin_window(AtxUi *ui, const char *path) {
    (void)ui_spawn_elevated(ui, path, true);
}

/* ---------------- sidebar ---------------- */

static void ui_sidebar_activate(GtkListBox *box, GtkListBoxRow *row,
                                gpointer data) {
    (void)box;
    AtxUi *ui = data;
    const char *path = g_object_get_data(G_OBJECT(row), "atx-path");
    if (!path) return;
    if (g_object_get_data(G_OBJECT(row), "atx-unmounted")) {
        ui_mount_device(
            ui, g_object_get_data(G_OBJECT(row), "atx-mount-device"),
            g_object_get_data(G_OBJECT(row), "atx-mount-fstype"),
            g_object_get_data(G_OBJECT(row), "atx-mount-target"));
        return;
    }
    AtxPlaceKind kind =
        (AtxPlaceKind)GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "atx-kind"));
    bool full_home = g_object_get_data(G_OBJECT(row), "atx-home-full") != NULL;
    if (kind == ATX_PLACE_TRASH) {
        char *files = atx_path_join(path, "files", NULL);
        if (files && g_file_test(files, G_FILE_TEST_IS_DIR)) {
            ui_navigate_at(ui, files);
            g_free(files);
            return;
        }
        g_free(files);
    }
    if (full_home) ui_navigate_at_home(ui, path, true);
    else ui_navigate_at(ui, path);
}

static const char *place_icon(AtxPlaceKind kind) {
    switch (kind) {
        case ATX_PLACE_HOME: return "user-home-symbolic";
        case ATX_PLACE_TRASH: return "user-trash-symbolic";
        case ATX_PLACE_ROOT: return "drive-harddisk-symbolic";
        case ATX_PLACE_MOUNT: return "drive-removable-media-symbolic";
        case ATX_PLACE_BOOKMARK: return "folder-symbolic";
        case ATX_PLACE_XDG: return "folder-symbolic";
    }
    return "folder-symbolic";
}

static const char *xdg_icon_for_label(const char *label) {
    if (!label) return "folder-symbolic";
    const char *mapped = atx_folder_symbolic_icon_for_name(label);
    if (mapped) return mapped;
    if (strstr(label, "Desktop")) return "user-desktop-symbolic";
    if (strstr(label, "Download")) return "folder-download-symbolic";
    if (strstr(label, "Document")) return "folder-documents-symbolic";
    if (strstr(label, "Picture")) return "folder-pictures-symbolic";
    if (strstr(label, "Music")) return "folder-music-symbolic";
    if (strstr(label, "Video")) return "folder-videos-symbolic";
    if (strstr(label, "Template")) return "folder-templates-symbolic";
    return "folder-symbolic";
}

typedef struct {
    char *path;
    char *label;
    char *icon;
    char *device;
    char *fstype;
    AtxPlaceKind kind;
    int def_cat;
    bool mounted;
} SbCatItem;

static void sb_item_free(gpointer p) {
    SbCatItem *it = p;
    if (!it) return;
    g_free(it->path);
    g_free(it->label);
    g_free(it->icon);
    g_free(it->device);
    g_free(it->fstype);
    g_free(it);
}

static bool ui_path_is_dir(const char *path) {
    if (!path || !path[0]) return false;
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static SbCatItem *sb_catalog_find(GPtrArray *items, const char *path) {
    for (guint i = 0; i < items->len; i++) {
        SbCatItem *it = g_ptr_array_index(items, i);
        if (strcmp(it->path, path) == 0) return it;
    }
    return NULL;
}

static SbCatItem *sb_catalog_add(GPtrArray *items, const char *path,
                                 const char *label, const char *icon,
                                 AtxPlaceKind kind, int def_cat) {
    if (!path || !path[0]) return NULL;
    SbCatItem *existing = sb_catalog_find(items, path);
    if (existing) return existing;
    SbCatItem *it = g_new0(SbCatItem, 1);
    it->path = g_strdup(path);
    it->label = g_strdup(label && label[0] ? label : path);
    it->icon = g_strdup(icon ? icon : "folder-symbolic");
    it->kind = kind;
    it->def_cat = def_cat;
    it->mounted = true;
    g_ptr_array_add(items, it);
    return it;
}

static int ui_cmp_str(gconstpointer a, gconstpointer b) {
    const char *sa = *(const char *const *)a;
    const char *sb = *(const char *const *)b;
    return strcmp(sa ? sa : "", sb ? sb : "");
}

/* gvfs mount names encode the backend before ':'. Treat remote filesystems
 * as Network and local-device backends (MTP, cameras, iOS) as Other devices. */
static bool gvfs_name_is_network(const char *name) {
    if (!name) return false;
    static const char *const local[] = {
        "mtp", "gphoto2", "afc", "ipod", "kindle", "android", "cdda",
        "burn", "computer",
    };
    for (size_t i = 0; i < G_N_ELEMENTS(local); i++) {
        if (g_str_has_prefix(name, local[i])) return false;
    }
    static const char *const remote[] = {
        "sftp", "smb", "dav", "ftp", "afp", "nfs", "network", "webdav",
        "google-drive", "owncloud", "nextcloud", "gdrive", "onedrive",
        "dropbox", "box", "sharepoint",
    };
    for (size_t i = 0; i < G_N_ELEMENTS(remote); i++) {
        if (g_str_has_prefix(name, remote[i])) return true;
    }
    return true;
}

static void ui_sidebar_catalog_gvfs(GPtrArray *items, bool network,
                                    const char *icon, int cat) {
    char dir[PATH_MAX];
    const char *rt = getenv("XDG_RUNTIME_DIR");
    if (rt && rt[0]) {
        snprintf(dir, sizeof dir, "%s/gvfs", rt);
    } else {
        snprintf(dir, sizeof dir, "/run/user/%u/gvfs", (unsigned)getuid());
    }
    DIR *d = opendir(dir);
    if (!d) return;
    GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        if (gvfs_name_is_network(de->d_name) != network) continue;
        g_ptr_array_add(names, g_strdup(de->d_name));
    }
    closedir(d);
    g_ptr_array_sort(names, ui_cmp_str);
    for (guint i = 0; i < names->len; i++) {
        const char *name = g_ptr_array_index(names, i);
        char *path = g_build_filename(dir, name, NULL);
        if (path && ui_path_is_dir(path))
            sb_catalog_add(items, path, name, icon, ATX_PLACE_MOUNT, cat);
        g_free(path);
    }
    g_ptr_array_free(names, TRUE);
}

/* Built-in movable entries: XDG folders, bookmarks, mounts and gvfs mounts. */
static GPtrArray *ui_sidebar_catalog(AtxUi *ui) {
    GPtrArray *items = g_ptr_array_new_with_free_func(sb_item_free);
    if (ui->dirs.home && ui_path_is_dir(ui->dirs.home))
        sb_catalog_add(items, ui->dirs.home, "Home", "user-home-symbolic",
                       ATX_PLACE_HOME, ATX_SB_CAT_THISPC);
    for (size_t i = 0; i < ui->places.count; i++) {
        const AtxPlace *p = &ui->places.items[i];
        if (!p->path) continue;
        if (p->kind == ATX_PLACE_XDG || p->kind == ATX_PLACE_BOOKMARK) {
            const char *icon = p->kind == ATX_PLACE_XDG
                                   ? xdg_icon_for_label(p->label)
                                   : place_icon(p->kind);
            sb_catalog_add(items, p->path, p->label, icon, p->kind,
                           ATX_SB_CAT_MAIN);
        } else if (p->kind == ATX_PLACE_MOUNT) {
            SbCatItem *it = sb_catalog_add(
                items, p->path, p->label,
                p->mounted ? "drive-removable-media-symbolic"
                           : "drive-harddisk-symbolic",
                ATX_PLACE_MOUNT,
                p->external ? ATX_SB_CAT_EXTERNAL : ATX_SB_CAT_THISPC);
            if (it) {
                it->mounted = p->mounted;
                it->device = g_strdup(p->device);
                it->fstype = g_strdup(p->fstype);
            }
        }
    }
    ui_sidebar_catalog_gvfs(items, false, "multimedia-player-symbolic",
                            ATX_SB_CAT_DEVICES);
    ui_sidebar_catalog_gvfs(items, true, "folder-remote-symbolic",
                            ATX_SB_CAT_NETWORK);
    return items;
}

static char ui_side_mime_sidebar[] = "application/x-atex-sidebar";
static char ui_side_mime_path[] = "application/x-atex-path";
static char ui_side_mime_uri[] = "text/uri-list";
static char ui_side_mime_text[] = "text/plain;charset=utf-8";
static char ui_side_mime_plain[] = "text/plain";
static GtkTargetEntry ui_side_targets[] = {
    {ui_side_mime_sidebar, 0, 0},
};
static GtkTargetEntry ui_side_drop_targets[] = {
    {ui_side_mime_sidebar, 0, 0},
    {ui_side_mime_path, 0, 1},
    {ui_side_mime_uri, 0, 2},
    {ui_side_mime_text, 0, 3},
    {ui_side_mime_plain, 0, 4},
};
static GdkAtom ui_side_atom(void) {
    return gdk_atom_intern_static_string("application/x-atex-sidebar");
}

static void ui_sidebar_drag_data_get(GtkWidget *widget, GdkDragContext *ctx,
                                     GtkSelectionData *sel, guint info,
                                     guint time, gpointer data) {
    (void)ctx;
    (void)info;
    (void)time;
    (void)data;
    const char *path = g_object_get_data(G_OBJECT(widget), "atx-drag-path");
    if (!path) return;
    gtk_selection_data_set(sel, gtk_selection_data_get_target(sel), 8,
                           (const guchar *)path, (int)strlen(path));
}

static GtkWidget *ui_sidebar_add_row(AtxUi *ui, const char *label,
                                     const char *icon, const char *path,
                                     AtxPlaceKind kind, bool child,
                                     bool strong, int cat, bool movable,
                                     bool full_home, int drop_role) {
    GtkWidget *row = gtk_list_box_row_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(box), 4);
    if (child) gtk_widget_set_margin_start(box, 18);
    GtkWidget *img = ui_icon_image(ui, icon, 16);
    GtkWidget *lbl = gtk_label_new(label);
    gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    if (strong)
        gtk_style_context_add_class(gtk_widget_get_style_context(lbl),
                                    "atex-side-head");
    gtk_box_pack_start(GTK_BOX(box), img, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), lbl, TRUE, TRUE, 0);
    if (movable && path) {
        GtkWidget *eb = gtk_event_box_new();
        gtk_event_box_set_visible_window(GTK_EVENT_BOX(eb), FALSE);
        gtk_container_add(GTK_CONTAINER(eb), box);
        gtk_container_add(GTK_CONTAINER(row), eb);
        g_object_set_data_full(G_OBJECT(eb), "atx-drag-path", g_strdup(path),
                               g_free);
        gtk_drag_source_set(eb, GDK_BUTTON1_MASK, ui_side_targets,
                            G_N_ELEMENTS(ui_side_targets),
                            GDK_ACTION_MOVE | GDK_ACTION_COPY);
        g_signal_connect(eb, "drag-data-get",
                         G_CALLBACK(ui_sidebar_drag_data_get), ui);
    } else {
        gtk_container_add(GTK_CONTAINER(row), box);
    }
    gtk_widget_set_tooltip_text(row, path);
    if (path) {
        g_object_set_data_full(G_OBJECT(row), "atx-path", g_strdup(path),
                               g_free);
        g_object_set_data(G_OBJECT(row), "atx-kind",
                          GINT_TO_POINTER((int)kind));
    } else {
        gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(row), FALSE);
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
    }
    if (cat >= 0)
        g_object_set_data(G_OBJECT(row), "atx-cat", GINT_TO_POINTER(cat));
    if (movable) g_object_set_data(G_OBJECT(row), "atx-movable",
                                   GINT_TO_POINTER(1));
    if (full_home)
        g_object_set_data(G_OBJECT(row), "atx-home-full", GINT_TO_POINTER(1));
    if (drop_role)
        g_object_set_data(G_OBJECT(row), "atx-drop-role",
                          GINT_TO_POINTER(drop_role));
    gtk_container_add(GTK_CONTAINER(ui->sidebar), row);
    return row;
}

static GtkWidget *ui_sidebar_section_row(AtxUi *ui, const char *label,
                                         const char *icon, int cat) {
    GtkWidget *row = gtk_list_box_row_new();
    gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(row), FALSE);
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(box), 4);
    gtk_widget_set_margin_top(box, 4);
    GtkWidget *img = ui_icon_image(ui, icon, 16);
    GtkWidget *lbl = gtk_label_new(label);
    gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(lbl),
                                "atex-side-head");
    gtk_box_pack_start(GTK_BOX(box), img, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), lbl, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(row), box);
    g_object_set_data(G_OBJECT(row), "atx-cat", GINT_TO_POINTER(cat));
    gtk_container_add(GTK_CONTAINER(ui->sidebar), row);
    return row;
}

static GtkWidget *ui_sidebar_placeholder_row(AtxUi *ui, const char *text,
                                             int cat) {
    GtkWidget *row = gtk_list_box_row_new();
    gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(row), FALSE);
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
    GtkWidget *lbl = gtk_label_new(text);
    gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    gtk_widget_set_margin_start(lbl, 26);
    gtk_style_context_add_class(gtk_widget_get_style_context(lbl),
                                "dim-label");
    gtk_container_add(GTK_CONTAINER(row), lbl);
    g_object_set_data(G_OBJECT(row), "atx-cat", GINT_TO_POINTER(cat));
    gtk_container_add(GTK_CONTAINER(ui->sidebar), row);
    return row;
}

static void ui_sidebar_sep_row(AtxUi *ui) {
    GtkWidget *row = gtk_list_box_row_new();
    gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(row), FALSE);
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
    GtkWidget *sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_margin_top(sep, 6);
    gtk_widget_set_margin_bottom(sep, 6);
    gtk_widget_set_margin_start(sep, 8);
    gtk_widget_set_margin_end(sep, 8);
    gtk_container_add(GTK_CONTAINER(row), sep);
    g_object_set_data(G_OBJECT(row), "atx-cat", GINT_TO_POINTER(-1));
    g_object_set_data(G_OBJECT(row), "atx-drop-role", GINT_TO_POINTER(3));
    gtk_container_add(GTK_CONTAINER(ui->sidebar), row);
}

static void ui_sidebar_clear_drop_marks(AtxUi *ui) {
    if (!ui) return;
    if (ui->sb_drop_row) {
        GtkStyleContext *sc = gtk_widget_get_style_context(ui->sb_drop_row);
        gtk_style_context_remove_class(sc, "drop-above");
        gtk_style_context_remove_class(sc, "drop-below");
        gtk_style_context_remove_class(sc, "drop-into");
        ui->sb_drop_row = NULL;
    }
    ui->sb_drop_mode = 0;
}

static void ui_sidebar_drop_compute(AtxUi *ui, int sy, int *cat_out,
                                    size_t *idx_out, int *mode_out,
                                    GtkWidget **row_out) {
    *cat_out = -1;
    *idx_out = 0;
    *mode_out = 0;
    *row_out = NULL;
    GList *rows = gtk_container_get_children(GTK_CONTAINER(ui->sidebar));
    if (!rows) return;
    GtkWidget *first = NULL, *last = NULL, *target = NULL;
    GtkAllocation fa = {0, 0, 0, 0}, la = {0, 0, 0, 0}, ta = {0, 0, 0, 0};
    for (GList *l = rows; l; l = l->next) {
        GtkWidget *w = GTK_WIDGET(l->data);
        if (!gtk_widget_get_visible(w)) continue;
        GtkAllocation a;
        gtk_widget_get_allocation(w, &a);
        if (!first) {
            first = w;
            fa = a;
        }
        last = w;
        la = a;
        if (sy >= a.y && sy < a.y + a.height) {
            target = w;
            ta = a;
            break;
        }
    }
    if (!target) {
        if (sy < fa.y) {
            target = first;
            ta = fa;
        } else {
            target = last;
            ta = la;
        }
    }
    if (!target) {
        g_list_free(rows);
        return;
    }
    int cat = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(target), "atx-cat"));
    bool movable = g_object_get_data(G_OBJECT(target), "atx-movable") != NULL;
    int role = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(target),
                                                 "atx-drop-role"));
    int total = 0, before = 0;
    bool seen = false;
    if (cat >= 0) {
        for (GList *l = rows; l; l = l->next) {
            GtkWidget *w = GTK_WIDGET(l->data);
            if (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "atx-cat")) !=
                cat)
                continue;
            if (!g_object_get_data(G_OBJECT(w), "atx-movable")) continue;
            if (w == target) {
                before = total;
                seen = true;
            }
            total++;
        }
    }
    int mode = 3;
    size_t idx = 0;
    if (role == 3) {
        /* Separator between Main Menu and This PC. */
        if (sy < ta.y + ta.height / 2) {
            cat = ATX_SB_CAT_MAIN;
            idx = 0;
            for (GList *l = rows; l; l = l->next) {
                GtkWidget *w = GTK_WIDGET(l->data);
                if (GPOINTER_TO_INT(
                        g_object_get_data(G_OBJECT(w), "atx-cat")) ==
                        ATX_SB_CAT_MAIN &&
                    g_object_get_data(G_OBJECT(w), "atx-movable"))
                    idx++;
            }
        } else {
            cat = ATX_SB_CAT_THISPC;
            idx = 0;
        }
    } else if (cat >= 0 && movable) {
        idx = (size_t)before + (sy > ta.y + ta.height / 2 ? 1 : 0);
        (void)seen;
        mode = sy > ta.y + ta.height / 2 ? 2 : 1;
    } else if (cat >= 0 && role == 1) {
        idx = 0;
    } else if (cat >= 0) {
        idx = (size_t)total;
    }
    g_list_free(rows);
    if (cat < 0 || cat >= ATX_SB_CAT_COUNT) return;
    *cat_out = cat;
    *idx_out = idx;
    *mode_out = mode;
    *row_out = target;
}

static gboolean ui_sidebar_populate_idle(gpointer data) {
    AtxUi *ui = data;
    ui->sb_idle = 0;
    ui_sidebar_populate(ui);
    return G_SOURCE_REMOVE;
}

static bool ui_sidebar_apply_drop(AtxUi *ui, const char *path,
                                  size_t drop_cat, size_t drop_idx) {
    AtxError err;
    atx_error_clear(&err);
    char *norm = atx_path_normalize(path, &err);
    if (!norm) {
        ui_show_error(ui, &err);
        return false;
    }
    if (!ui_path_is_dir(norm)) {
        g_free(norm);
        return false;
    }
    /* Materialize the current visible order (defaults + saved layout). */
    AtxSidebarLayout next;
    atx_sidebar_init(&next);
    for (size_t hi = 0; hi < ui->sb_layout.hidden_count; hi++) {
        AtxError herr;
        atx_error_clear(&herr);
        if (atx_sidebar_hide(&next, ui->sb_layout.hidden[hi], &herr) < 0) {
            atx_sidebar_free(&next);
            g_free(norm);
            return false;
        }
    }
    GList *rows = gtk_container_get_children(GTK_CONTAINER(ui->sidebar));
    bool source_same_cat = false;
    size_t source_index = 0;
    size_t seen_src = 0;
    for (GList *l = rows; l; l = l->next) {
        GtkWidget *w = GTK_WIDGET(l->data);
        const char *p = g_object_get_data(G_OBJECT(w), "atx-path");
        bool movable = g_object_get_data(G_OBJECT(w), "atx-movable") != NULL;
        int cat = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "atx-cat"));
        if (movable && p && cat >= 0) {
            if (strcmp(p, norm) == 0) {
                source_same_cat = ((size_t)cat == drop_cat);
                source_index = seen_src;
            }
            if (atx_sidebar_insert(&next, cat, (size_t)-1, p, &err) != 0 &&
                err.code != 0) {
                /* Layout limit reached; stop gracefully. */
                g_list_free(rows);
                atx_sidebar_free(&next);
                g_free(norm);
                return false;
            }
            if ((size_t)cat == drop_cat) seen_src++;
        }
    }
    g_list_free(rows);
    size_t idx = drop_idx;
    if (source_same_cat && source_index < idx) idx--;
    if (atx_sidebar_insert(&next, (int)drop_cat, idx, norm, &err) < 0) {
        atx_sidebar_free(&next);
        ui_show_error(ui, &err);
        g_free(norm);
        return false;
    }
    if (atx_sidebar_save(&next, &ui->dirs, &err) != 0) {
        atx_sidebar_free(&next);
        ui_show_error(ui, &err);
        g_free(norm);
        return false;
    }
    atx_sidebar_free(&ui->sb_layout);
    ui->sb_layout = next;
    g_free(norm);
    if (!ui->sb_idle)
        ui->sb_idle = g_idle_add(ui_sidebar_populate_idle, ui);
    ui_set_status(ui, NULL, "Sidebar updated");
    return true;
}

/* A sidebar row accepts file drops when it is an existing folder, or the
 * Trash row (whose backing folder may not exist until the first delete). */
static const char *ui_sidebar_drop_dir(GtkWidget *row) {
    if (!row) return NULL;
    const char *path = g_object_get_data(G_OBJECT(row), "atx-path");
    if (!path || !path[0]) return NULL;
    int kind = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "atx-kind"));
    if (kind == ATX_PLACE_TRASH || ui_path_is_dir(path)) return path;
    return NULL;
}

static bool ui_ctrl_down(void) {
    GdkKeymap *km = gdk_keymap_get_for_display(gdk_display_get_default());
    if (km && (gdk_keymap_get_modifier_state(km) & GDK_CONTROL_MASK) != 0)
        return true;
    GdkModifierType st = 0;
    return gtk_get_current_event_state(&st) && (st & GDK_CONTROL_MASK) != 0;
}

static bool ui_sidebar_drop_copy(GdkAtom target) {
    if (target == gdk_atom_intern_static_string("application/x-atex-path"))
        return ui_ctrl_down();
    return true;
}

static gboolean ui_sidebar_drag_motion(GtkWidget *widget, GdkDragContext *ctx,
                                       gint x, gint y, guint time,
                                       gpointer data) {
    AtxUi *ui = data;
    GdkAtom target = gtk_drag_dest_find_target(widget, ctx, NULL);
    atx_ui_debug("sidebar drag motion x=%d y=%d target=%s", x, y,
                 target == GDK_NONE ? "(none)" : gdk_atom_name(target));
    if (target == GDK_NONE) {
        ui_sidebar_clear_drop_marks(ui);
        gdk_drag_status(ctx, 0, time);
        return FALSE;
    }
    bool reorder = target == ui_side_atom();
    int sx, sy;
    gtk_widget_translate_coordinates(widget, ui->sidebar, x, y, &sx, &sy);
    int cat, mode;
    size_t idx;
    GtkWidget *row = NULL;
    ui_sidebar_drop_compute(ui, sy, &cat, &idx, &mode, &row);
    ui_sidebar_clear_drop_marks(ui);
    if (!reorder) {
        const char *path = ui_sidebar_drop_dir(row);
        if (!path) {
            gdk_drag_status(ctx, 0, time);
            return FALSE;
        }
        ui->sb_drop_row = row;
        ui->sb_drop_mode = 3;
        GtkStyleContext *sc = gtk_widget_get_style_context(row);
        gtk_style_context_add_class(sc, "drop-into");
        bool copy = ui_sidebar_drop_copy(target);
        gdk_drag_status(ctx, copy ? GDK_ACTION_COPY : GDK_ACTION_MOVE, time);
        return TRUE;
    }
    if (cat >= 0 && row) {
        ui->sb_drop_row = row;
        ui->sb_drop_mode = mode;
        GtkStyleContext *sc = gtk_widget_get_style_context(row);
        gtk_style_context_add_class(
            sc, mode == 1 ? "drop-above" : (mode == 2 ? "drop-below" : "drop-into"));
        gdk_drag_status(ctx, GDK_ACTION_MOVE, time);
        return TRUE;
    }
    gdk_drag_status(ctx, 0, time);
    return FALSE;
}

static void ui_sidebar_drag_leave(GtkWidget *widget, GdkDragContext *ctx,
                                  guint time, gpointer data) {
    (void)widget;
    (void)ctx;
    (void)time;
    ui_sidebar_clear_drop_marks(data);
}

static gboolean ui_sidebar_drag_drop(GtkWidget *widget, GdkDragContext *ctx,
                                     gint x, gint y, guint time,
                                     gpointer data) {
    AtxUi *ui = data;
    GdkAtom target = gtk_drag_dest_find_target(widget, ctx, NULL);
    if (target == GDK_NONE) {
        ui_sidebar_clear_drop_marks(ui);
        gtk_drag_finish(ctx, FALSE, FALSE, time);
        return FALSE;
    }
    bool reorder = target == ui_side_atom();
    atx_ui_debug("sidebar drag drop target=%s reorder=%d",
                 gdk_atom_name(target), reorder ? 1 : 0);
    int sx, sy;
    gtk_widget_translate_coordinates(widget, ui->sidebar, x, y, &sx, &sy);
    int cat, mode;
    size_t idx;
    GtkWidget *row = NULL;
    ui_sidebar_drop_compute(ui, sy, &cat, &idx, &mode, &row);
    ui_sidebar_clear_drop_marks(ui);
    g_clear_pointer(&ui->sb_pending_dest, g_free);
    ui->sb_pending_internal = false;
    if (!reorder) {
        const char *path = ui_sidebar_drop_dir(row);
        if (!path) {
            gtk_drag_finish(ctx, FALSE, FALSE, time);
            return FALSE;
        }
        ui->sb_pending_dest = g_strdup(path);
        ui->sb_pending_copy = ui_sidebar_drop_copy(target);
        gtk_drag_get_data(widget, ctx, target, time);
        return TRUE;
    }
    if (cat < 0 || !row) {
        gtk_drag_finish(ctx, FALSE, FALSE, time);
        return FALSE;
    }
    ui->sb_pending_cat = cat;
    ui->sb_pending_idx = idx;
    ui->sb_pending_internal = true;
    gtk_drag_get_data(widget, ctx, target, time);
    return TRUE;
}

static void ui_sidebar_drag_data_received(GtkWidget *widget,
                                          GdkDragContext *ctx, gint x, gint y,
                                          GtkSelectionData *sel, guint info,
                                          guint time, gpointer data) {
    (void)widget;
    (void)x;
    (void)y;
    (void)info;
    AtxUi *ui = data;
    bool ok = false;
    if (ui->sb_pending_internal && ui->sb_pending_cat >= 0) {
        const guchar *raw = gtk_selection_data_get_data(sel);
        int len = gtk_selection_data_get_length(sel);
        if (raw && len > 0 && len < PATH_MAX) {
            char *path = g_strndup((const char *)raw, (gsize)len);
            /* Strip a trailing newline from plain-text targets. */
            size_t pl = strlen(path);
            while (pl > 0 && (path[pl - 1] == '\n' || path[pl - 1] == '\r'))
                path[--pl] = '\0';
            ok = ui_sidebar_apply_drop(ui, path, (size_t)ui->sb_pending_cat,
                                       ui->sb_pending_idx);
            g_free(path);
        }
        ui->sb_pending_internal = false;
        ui->sb_pending_cat = -1;
    } else if (ui->sb_pending_dest) {
        size_t n = 0;
        char **paths = ui_parse_drop_data(sel, &n);
        atx_ui_debug("sidebar drop data dest=%s n=%zu first=%s",
                     ui->sb_pending_dest, n, n ? paths[0] : "(null)");
        if (n > 0)
            ok = ui_drop_paths(ui, paths, ui->sb_pending_dest,
                               ui->sb_pending_copy);
        g_strfreev(paths);
        g_clear_pointer(&ui->sb_pending_dest, g_free);
    }
    gtk_drag_finish(ctx, ok, FALSE, time);
}

static GPtrArray **ui_sidebar_ordered(AtxUi *ui, GPtrArray *items) {
    GPtrArray **lists = g_new0(GPtrArray *, ATX_SB_CAT_COUNT);
    for (int c = 0; c < ATX_SB_CAT_COUNT; c++)
        lists[c] = g_ptr_array_new();
    GHashTable *placed = g_hash_table_new(g_str_hash, g_str_equal);
    for (size_t i = 0; i < ui->sb_layout.count; i++) {
        AtxSidebarItem *si = &ui->sb_layout.items[i];
        SbCatItem *it = sb_catalog_find(items, si->path);
        if (!it) {
            if (!ui_path_is_dir(si->path)) continue;
            const char *base = strrchr(si->path, '/');
            base = base ? base + 1 : si->path;
            it = sb_catalog_add(items, si->path, base,
                                xdg_icon_for_label(base), ATX_PLACE_BOOKMARK,
                                si->cat);
        }
        if (!it || (it->mounted ? !ui_path_is_dir(it->path)
                                : !(it->device && it->device[0])))
            continue;
        if (g_hash_table_contains(placed, it->path)) continue;
        if (atx_sidebar_is_hidden(&ui->sb_layout, it->path)) continue;
        g_ptr_array_add(lists[si->cat], it);
        g_hash_table_add(placed, it->path);
    }
    for (guint i = 0; i < items->len; i++) {
        SbCatItem *it = g_ptr_array_index(items, i);
        if (g_hash_table_contains(placed, it->path)) continue;
        if (it->def_cat < 0 || it->def_cat >= ATX_SB_CAT_COUNT) continue;
        if (it->mounted ? !ui_path_is_dir(it->path)
                        : !(it->device && it->device[0]))
            continue;
        if (atx_sidebar_is_hidden(&ui->sb_layout, it->path)) continue;
        g_ptr_array_add(lists[it->def_cat], it);
        g_hash_table_add(placed, it->path);
    }
    g_hash_table_destroy(placed);
    return lists;
}

static void ui_sidebar_add_item_row(AtxUi *ui, SbCatItem *it, int cat) {
    bool is_home = it->kind == ATX_PLACE_HOME;
    GtkWidget *row = ui_sidebar_add_row(
        ui, it->label, it->icon, it->path, it->kind, true, false, cat,
        it->mounted, is_home, is_home ? 1 : 0);
    if (!it->mounted && it->device && it->device[0]) {
        g_object_set_data(G_OBJECT(row), "atx-unmounted", GINT_TO_POINTER(1));
        g_object_set_data_full(G_OBJECT(row), "atx-mount-device",
                               g_strdup(it->device), g_free);
        g_object_set_data_full(G_OBJECT(row), "atx-mount-fstype",
                               g_strdup(it->fstype ? it->fstype : ""),
                               g_free);
        g_object_set_data_full(G_OBJECT(row), "atx-mount-target",
                               g_strdup(it->path), g_free);
        char *tip = g_strdup_printf("Unmounted %s (%s) \xe2\x80\x94 click to mount",
                                    it->device,
                                    (it->fstype && it->fstype[0])
                                        ? it->fstype
                                        : "unknown filesystem");
        gtk_widget_set_tooltip_text(row, tip);
        g_free(tip);
    }
}

static void ui_sidebar_populate(AtxUi *ui) {
    if (!ui->sidebar) return;
    ui_sidebar_clear_drop_marks(ui);
    GList *old = gtk_container_get_children(GTK_CONTAINER(ui->sidebar));
    for (GList *l = old; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
    g_list_free(old);

    const AtxPlace *home = NULL, *trash = NULL;
    for (size_t i = 0; i < ui->places.count; i++) {
        const AtxPlace *p = &ui->places.items[i];
        if (p->kind == ATX_PLACE_HOME && !home) home = p;
        else if (p->kind == ATX_PLACE_TRASH && !trash) trash = p;
    }
    GPtrArray *items = ui_sidebar_catalog(ui);
    GPtrArray **lists = ui_sidebar_ordered(ui, items);

    /* Main Menu section. */
    if (home)
        ui_sidebar_add_row(ui, "Main Menu", "user-home-symbolic", home->path,
                           ATX_PLACE_HOME, false, true, ATX_SB_CAT_MAIN,
                           false, false, 0);
    for (guint i = 0; i < lists[ATX_SB_CAT_MAIN]->len; i++)
        ui_sidebar_add_item_row(ui, g_ptr_array_index(lists[ATX_SB_CAT_MAIN], i),
                                ATX_SB_CAT_MAIN);
    ui_sidebar_sep_row(ui);

    /* This PC section: Home shows the full home folder. */
    ui_sidebar_add_row(ui, "This PC", "computer-symbolic", "/",
                       ATX_PLACE_ROOT, false, true, ATX_SB_CAT_THISPC, false,
                       false, 0);
    for (guint i = 0; i < lists[ATX_SB_CAT_THISPC]->len; i++)
        ui_sidebar_add_item_row(
            ui, g_ptr_array_index(lists[ATX_SB_CAT_THISPC], i),
            ATX_SB_CAT_THISPC);
    if (trash)
        ui_sidebar_add_row(ui, trash->label ? trash->label : "Trash",
                           "user-trash-symbolic",
                           trash->path ? trash->path : "", ATX_PLACE_TRASH,
                           true, false, ATX_SB_CAT_THISPC, false, false, 2);

    /* Drop-friendly slots: External storage, Other devices, Network. */
    static const int slot_cats[3] = {ATX_SB_CAT_EXTERNAL, ATX_SB_CAT_DEVICES,
                                     ATX_SB_CAT_NETWORK};
    static const char *slot_labels[3] = {"External storage", "Other devices",
                                         "Network"};
    static const char *slot_icons[3] = {"drive-removable-media-symbolic",
                                        "multimedia-player-symbolic",
                                        "network-workgroup-symbolic"};
    static const char *slot_empty[3] = {"No external devices", "No devices",
                                        "No network locations"};
    for (int c = 0; c < 3; c++) {
        int cat = slot_cats[c];
        ui_sidebar_section_row(ui, slot_labels[c], slot_icons[c], cat);
        for (guint i = 0; i < lists[cat]->len; i++)
            ui_sidebar_add_item_row(ui, g_ptr_array_index(lists[cat], i), cat);
        if (lists[cat]->len == 0)
            ui_sidebar_placeholder_row(ui, slot_empty[c], cat);
    }

    for (int c = 0; c < ATX_SB_CAT_COUNT; c++) g_ptr_array_free(lists[c], TRUE);
    g_free(lists);
    g_ptr_array_free(items, TRUE);
    gtk_widget_show_all(ui->sidebar);
    ui_sync_sidebar(ui);
}

static void ui_sidebar_ctx_open(GtkMenuItem *item, gpointer data) {
    AtxUi *ui = data;
    const char *path = g_object_get_data(G_OBJECT(item), "atx-open-path");
    if (!path) return;
    AtxPlaceKind kind = (AtxPlaceKind)GPOINTER_TO_INT(
        g_object_get_data(G_OBJECT(item), "atx-open-kind"));
    if (kind == ATX_PLACE_TRASH) {
        char *files = atx_path_join(path, "files", NULL);
        if (files && g_file_test(files, G_FILE_TEST_IS_DIR)) {
            ui_navigate_at(ui, files);
            g_free(files);
            return;
        }
        g_free(files);
    }
    if (g_object_get_data(G_OBJECT(item), "atx-open-full"))
        ui_navigate_at_home(ui, path, true);
    else
        ui_navigate_at(ui, path);
}

static void ui_sidebar_ctx_copy_path(GtkMenuItem *item, gpointer data) {
    (void)data;
    const char *path = g_object_get_data(G_OBJECT(item), "atx-copy-path");
    if (!path) return;
    GtkClipboard *cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    if (cb) gtk_clipboard_set_text(cb, path, -1);
}

static void ui_sidebar_ctx_remove(GtkMenuItem *item, gpointer data) {
    AtxUi *ui = data;
    const char *path = g_object_get_data(G_OBJECT(item), "atx-remove-path");
    if (!path) return;
    AtxError err;
    atx_error_clear(&err);
    if (atx_sidebar_hide(&ui->sb_layout, path, &err) < 0) {
        ui_show_error(ui, &err);
        return;
    }
    if (atx_sidebar_save(&ui->sb_layout, &ui->dirs, &err) != 0) {
        ui_show_error(ui, &err);
        return;
    }
    if (!ui->sb_idle)
        ui->sb_idle = g_idle_add(ui_sidebar_populate_idle, ui);
    ui_set_status(ui, NULL, "Removed from sidebar");
}

static void ui_more_reset_sidebar(GtkMenuItem *item, gpointer data) {
    (void)item;
    AtxUi *ui = data;
    atx_sidebar_clear(&ui->sb_layout);
    AtxError err;
    atx_error_clear(&err);
    if (atx_sidebar_save(&ui->sb_layout, &ui->dirs, &err) != 0) {
        ui_show_error(ui, &err);
        return;
    }
    if (!ui->sb_idle)
        ui->sb_idle = g_idle_add(ui_sidebar_populate_idle, ui);
    ui_set_status(ui, NULL, "Sidebar reset");
}

static void ui_sidebar_ctx_mount(GtkMenuItem *item, gpointer data) {
    AtxUi *ui = data;
    if (!item) return;
    ui_mount_device(ui, g_object_get_data(G_OBJECT(item), "atx-mount-device"),
                    g_object_get_data(G_OBJECT(item), "atx-mount-fstype"),
                    g_object_get_data(G_OBJECT(item), "atx-mount-target"));
}

static gboolean ui_sidebar_context(GtkWidget *widget, GdkEventButton *ev,
                                   gpointer data) {
    AtxUi *ui = data;
    if (ev->type != GDK_BUTTON_PRESS || ev->button != 3) return FALSE;
    /* The press is propagated from a child window, so ev->y is not in
     * sidebar coordinates; locate the pointer inside the sidebar instead. */
    int px = 0, py = 0, sx = 0, sy = 0;
    GdkWindow *win = gtk_widget_get_window(widget);
    GdkSeat *seat =
        gdk_display_get_default_seat(gdk_display_get_default());
    GdkDevice *ptr = seat ? gdk_seat_get_pointer(seat) : NULL;
    if (win && ptr)
        gdk_window_get_device_position(win, ptr, &px, &py, NULL);
    gtk_widget_translate_coordinates(widget, ui->sidebar, px, py, &sx, &sy);
    GtkListBoxRow *row =
        gtk_list_box_get_row_at_y(GTK_LIST_BOX(ui->sidebar), sy);
    if (!row) return FALSE;
    const char *path = g_object_get_data(G_OBJECT(row), "atx-path");
    if (!path) return FALSE;
    AtxPlaceKind kind = (AtxPlaceKind)GPOINTER_TO_INT(
        g_object_get_data(G_OBJECT(row), "atx-kind"));
    bool movable = g_object_get_data(G_OBJECT(row), "atx-movable") != NULL;
    bool full_home = g_object_get_data(G_OBJECT(row), "atx-home-full") != NULL;
    bool unmounted = g_object_get_data(G_OBJECT(row), "atx-unmounted") != NULL;
    g_free(ui->ctx_target);
    ui->ctx_target = g_strdup(path);

    GtkWidget *menu = gtk_menu_new();
    if (unmounted) {
        const char *device = g_object_get_data(G_OBJECT(row),
                                               "atx-mount-device");
        const char *fstype = g_object_get_data(G_OBJECT(row),
                                               "atx-mount-fstype");
        const char *target = g_object_get_data(G_OBJECT(row),
                                               "atx-mount-target");
        char *label = g_strdup_printf("Mount %s",
                                      device ? device : path);
        GtkWidget *mount = gtk_menu_item_new_with_label(label);
        g_free(label);
        g_object_set_data_full(G_OBJECT(mount), "atx-mount-device",
                               g_strdup(device ? device : ""), g_free);
        g_object_set_data_full(G_OBJECT(mount), "atx-mount-fstype",
                               g_strdup(fstype ? fstype : ""), g_free);
        g_object_set_data_full(G_OBJECT(mount), "atx-mount-target",
                               g_strdup(target ? target : ""), g_free);
        g_signal_connect(mount, "activate",
                         G_CALLBACK(ui_sidebar_ctx_mount), ui);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), mount);
        GtkWidget *copy_path = gtk_menu_item_new_with_label("Copy Mount Path");
        g_object_set_data_full(G_OBJECT(copy_path), "atx-copy-path",
                               g_strdup(path), g_free);
        g_signal_connect(copy_path, "activate",
                         G_CALLBACK(ui_sidebar_ctx_copy_path), ui);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), copy_path);
        gtk_widget_show_all(menu);
        gtk_menu_attach_to_widget(GTK_MENU(menu), widget, NULL);
        gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)ev);
        return TRUE;
    }
    GtkWidget *open = gtk_menu_item_new_with_label("Open");
    g_object_set_data_full(G_OBJECT(open), "atx-open-path", g_strdup(path),
                           g_free);
    g_object_set_data(G_OBJECT(open), "atx-open-kind",
                      GINT_TO_POINTER((int)kind));
    if (full_home)
        g_object_set_data(G_OBJECT(open), "atx-open-full", GINT_TO_POINTER(1));
    g_signal_connect(open, "activate", G_CALLBACK(ui_sidebar_ctx_open), ui);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), open);
    GtkWidget *copy_path = gtk_menu_item_new_with_label("Copy Path");
    g_object_set_data_full(G_OBJECT(copy_path), "atx-copy-path",
                           g_strdup(path), g_free);
    g_signal_connect(copy_path, "activate",
                     G_CALLBACK(ui_sidebar_ctx_copy_path), ui);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), copy_path);

    struct stat st;
    bool is_dir = stat(path, &st) == 0 && S_ISDIR(st.st_mode);
    if (is_dir && ui_home_child(ui, path)) {
        gtk_menu_shell_append(GTK_MENU_SHELL(menu),
                              gtk_separator_menu_item_new());
        bool pinned = atx_pin_contains(&ui->pins, path);
        GtkWidget *pin = gtk_menu_item_new_with_label(
            pinned ? "Unpin from Quick access" : "Pin to Quick access");
        g_object_set_data_full(G_OBJECT(pin), "atx-pin-path", g_strdup(path),
                               g_free);
        g_signal_connect(pin, "activate", G_CALLBACK(ui_ctx_pin_toggle), ui);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), pin);
    }
    if (is_dir && kind != ATX_PLACE_TRASH) {
        GtkWidget *admin = gtk_menu_item_new_with_label("Open as Administrator");
        g_object_set_data_full(G_OBJECT(admin), "atx-admin-path",
                               g_strdup(path), g_free);
        g_signal_connect(admin, "activate",
                         G_CALLBACK(ui_ctx_open_admin), ui);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), admin);
        bool fav = atx_fav_contains(&ui->fav, path);
        GtkWidget *favitem = gtk_menu_item_new_with_label(
            fav ? "Remove from Favorites" : "Add to Favorites");
        g_object_set_data_full(G_OBJECT(favitem), "atx-fav-path",
                               g_strdup(path), g_free);
        g_signal_connect(favitem, "activate", G_CALLBACK(ui_ctx_fav_toggle),
                         ui);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), favitem);
    }

    gtk_menu_shell_append(GTK_MENU_SHELL(menu),
                          gtk_separator_menu_item_new());
    const char *cur_desc = atx_desc_get(&ui->desc, path);
    GtkWidget *desc = gtk_menu_item_new_with_label(
        cur_desc ? "Edit Description\xe2\x80\xa6" : "Add Description\xe2\x80\xa6");
    g_signal_connect(desc, "activate", G_CALLBACK(ui_ctx_edit_desc), ui);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), desc);
    GtkWidget *rmdesc = gtk_menu_item_new_with_label("Remove Description");
    gtk_widget_set_sensitive(rmdesc, cur_desc != NULL);
    g_signal_connect(rmdesc, "activate", G_CALLBACK(ui_ctx_remove_desc), ui);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), rmdesc);

    if (movable) {
        gtk_menu_shell_append(GTK_MENU_SHELL(menu),
                              gtk_separator_menu_item_new());
        GtkWidget *rm = gtk_menu_item_new_with_label("Remove from Sidebar");
        g_object_set_data_full(G_OBJECT(rm), "atx-remove-path",
                               g_strdup(path), g_free);
        g_signal_connect(rm, "activate", G_CALLBACK(ui_sidebar_ctx_remove),
                         ui);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), rm);
    }
    gtk_widget_show_all(menu);
    gtk_menu_attach_to_widget(GTK_MENU(menu), widget, NULL);
    gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)ev);
    return TRUE;
}

static void ui_build_sidebar(AtxUi *ui) {
    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    ui->sidebar_scroll = scroll;
    gtk_style_context_add_class(gtk_widget_get_style_context(scroll),
                                "atex-sidebar-scroll");
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_size_request(scroll, 214, -1);
    ui->sidebar = gtk_list_box_new();
    gtk_style_context_add_class(gtk_widget_get_style_context(ui->sidebar),
                                "atex-sidebar");
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(ui->sidebar),
                                    GTK_SELECTION_SINGLE);
    gtk_widget_set_size_request(ui->sidebar, 210, -1);
    g_signal_connect(ui->sidebar, "row-activated",
                     G_CALLBACK(ui_sidebar_activate), ui);
    gtk_widget_add_events(scroll, GDK_BUTTON_PRESS_MASK);
    g_signal_connect(scroll, "button-press-event",
                     G_CALLBACK(ui_sidebar_context), ui);
    gtk_drag_dest_set(scroll, 0, ui_side_drop_targets,
                      G_N_ELEMENTS(ui_side_drop_targets),
                      GDK_ACTION_MOVE | GDK_ACTION_COPY);
    g_signal_connect(scroll, "drag-motion",
                     G_CALLBACK(ui_sidebar_drag_motion), ui);
    g_signal_connect(scroll, "drag-leave",
                     G_CALLBACK(ui_sidebar_drag_leave), ui);
    g_signal_connect(scroll, "drag-drop", G_CALLBACK(ui_sidebar_drag_drop), ui);
    g_signal_connect(scroll, "drag-data-received",
                     G_CALLBACK(ui_sidebar_drag_data_received), ui);
    ui_sidebar_populate(ui);
    gtk_container_add(GTK_CONTAINER(scroll), ui->sidebar);
    g_object_set_data(G_OBJECT(ui->sidebar), "atx-scroll", scroll);
}

static GtkWidget *ui_icon_button(const char *icon_name, const char *fallback,
                                 const char *tooltip) {
    GtkWidget *btn = gtk_button_new();
    GtkIconTheme *theme = gtk_icon_theme_get_default();
    if (theme && gtk_icon_theme_has_icon(theme, icon_name)) {
        GtkWidget *img = gtk_image_new_from_icon_name(icon_name,
                                                      GTK_ICON_SIZE_BUTTON);
        gtk_container_add(GTK_CONTAINER(btn), img);
    } else {
        gtk_button_set_label(GTK_BUTTON(btn), fallback);
    }
    gtk_button_set_relief(GTK_BUTTON(btn), GTK_RELIEF_NONE);
    gtk_widget_set_tooltip_text(btn, tooltip);
    return btn;
}

static void ui_menu_add(GtkWidget *menu, const char *label, GCallback cb,
                        gpointer data) {
    GtkWidget *item = gtk_menu_item_new_with_label(label);
    if (cb) g_signal_connect(item, "activate", cb, data);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
}

static void ui_menu_sep(GtkWidget *menu) {
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
}

static gboolean ui_menu_hover_open(gpointer data) {
    GtkWidget *btn = data;
    g_object_set_data(G_OBJECT(btn), "atx-hover-id", NULL);
    if (!gtk_widget_get_mapped(btn) || !gtk_widget_get_sensitive(btn))
        return G_SOURCE_REMOVE;
    GtkWidget *menu = g_object_get_data(G_OBJECT(btn), "atx-menu");
    GdkWindow *win = gtk_widget_get_window(btn);
    if (menu && win && !gtk_widget_get_visible(menu)) {
        GdkEvent *ev = gdk_event_new(GDK_BUTTON_PRESS);
        ev->button.window = g_object_ref(win);
        ev->button.send_event = TRUE;
        ev->button.time = GDK_CURRENT_TIME;
        GdkSeat *seat =
            gdk_display_get_default_seat(gtk_widget_get_display(btn));
        GdkDevice *ptr = seat ? gdk_seat_get_pointer(seat) : NULL;
        if (ptr) gdk_event_set_device(ev, ptr);
        gtk_menu_popup_at_widget(GTK_MENU(menu), btn, GDK_GRAVITY_SOUTH_WEST,
                                 GDK_GRAVITY_NORTH_WEST, ev);
        gdk_event_free(ev);
    }
    return G_SOURCE_REMOVE;
}

static void ui_menu_hover_cancel(GtkWidget *btn) {
    guint id = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(btn),
                                                  "atx-hover-id"));
    if (id) {
        g_source_remove(id);
        g_object_set_data(G_OBJECT(btn), "atx-hover-id", NULL);
    }
}

static gboolean ui_menu_hover_enter(GtkWidget *w, GdkEventCrossing *ev,
                                    gpointer data) {
    (void)ev;
    (void)data;
    if (ev->detail == GDK_NOTIFY_INFERIOR) return FALSE;
    if (!gtk_widget_get_sensitive(w)) return FALSE;
    if (g_object_get_data(G_OBJECT(w), "atx-hover-id")) return FALSE;
    guint id = g_timeout_add(240, ui_menu_hover_open, w);
    g_object_set_data(G_OBJECT(w), "atx-hover-id", GUINT_TO_POINTER(id));
    return FALSE;
}

static gboolean ui_menu_hover_leave(GtkWidget *w, GdkEventCrossing *ev,
                                    gpointer data) {
    (void)ev;
    (void)data;
    ui_menu_hover_cancel(w);
    return FALSE;
}

static void ui_menu_hover_destroy(GtkWidget *w, gpointer data) {
    (void)data;
    ui_menu_hover_cancel(w);
}

static GtkWidget *ui_menu_button(const char *icon_name, const char *label,
                                 GtkWidget *menu) {
    GtkWidget *mb = gtk_menu_button_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    GtkIconTheme *theme = gtk_icon_theme_get_default();
    if (icon_name && theme && gtk_icon_theme_has_icon(theme, icon_name)) {
        gtk_box_pack_start(GTK_BOX(box),
                           gtk_image_new_from_icon_name(icon_name,
                                                        GTK_ICON_SIZE_MENU),
                           FALSE, FALSE, 0);
    }
    if (label) gtk_box_pack_start(GTK_BOX(box), gtk_label_new(label), FALSE,
                                  FALSE, 0);
    gtk_widget_show_all(box);
    gtk_container_add(GTK_CONTAINER(mb), box);
    gtk_menu_button_set_popup(GTK_MENU_BUTTON(mb), menu);
    gtk_widget_set_tooltip_text(mb, label);
    g_object_set_data(G_OBJECT(mb), "atx-menu", menu);
    gtk_widget_add_events(mb, GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
    g_signal_connect(mb, "enter-notify-event", G_CALLBACK(ui_menu_hover_enter),
                     NULL);
    g_signal_connect(mb, "leave-notify-event", G_CALLBACK(ui_menu_hover_leave),
                     NULL);
    g_signal_connect(mb, "destroy", G_CALLBACK(ui_menu_hover_destroy), NULL);
    return mb;
}

static gboolean ui_window_focus_in(GtkWidget *widget, GdkEventFocus *ev,
                                   gpointer data) {
    (void)widget;
    (void)ev;
    AtxUi *ui = data;
    if (ui->watch_manual && ui->nav.current) ui_reload(ui);
    return FALSE;
}

/* ---- command bar menu callbacks ---- */

static void ui_sort_item(GtkMenuItem *item, gpointer data) {
    AtxUi *ui = data;
    int key = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(item), "atx-key"));
    ui_on_sort_changed(NULL, key, ui);
}

static void ui_view_menu_toggled(GtkCheckMenuItem *item, gpointer data) {
    AtxUi *ui = data;
    if (ui->syncing_view) return;
    if (!gtk_check_menu_item_get_active(item)) return;
    if (ui_home_quick(ui)) {
        ui_update_view_controls(ui);
        return;
    }
    int mode = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(item), "atx-mode"));
    if (ui->cfg.view == (AtxViewMode)mode) return;
    ui->cfg.view = (AtxViewMode)mode;
    atx_file_view_set_view_mode(ATX_FILE_VIEW(ui->view), ui->cfg.view);
}

static void ui_hidden_apply(AtxUi *ui, bool active) {
    if (active == ui->cfg.show_hidden) return;
    ui->syncing_hidden = true;
    ui->cfg.show_hidden = active;
    if (ui->hidden_item)
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(ui->hidden_item),
                                       active);
    if (ui->hidden_btn)
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui->hidden_btn), active);
    ui->syncing_hidden = false;
    ui_reload(ui);
}

static void ui_hidden_menu_toggled(GtkCheckMenuItem *item, gpointer data) {
    AtxUi *ui = data;
    if (ui->syncing_hidden) return;
    ui_hidden_apply(ui, gtk_check_menu_item_get_active(item));
}

static void ui_hidden_btn_toggled(GtkToggleButton *btn, gpointer data) {
    AtxUi *ui = data;
    if (ui->syncing_hidden) return;
    ui_hidden_apply(ui, gtk_toggle_button_get_active(btn));
}

static void ui_filter_clear_item(GtkMenuItem *item, gpointer data) {
    (void)item;
    AtxUi *ui = data;
    gtk_entry_set_text(GTK_ENTRY(ui->search_entry), "");
}

static void ui_details_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    AtxUi *ui = data;
    if (ui_home_quick(ui)) {
        ui_update_view_controls(ui);
        return;
    }
    if (ui->cfg.view == ATX_VIEW_DETAILS) return;
    ui->cfg.view = ATX_VIEW_DETAILS;
    atx_file_view_set_view_mode(ATX_FILE_VIEW(ui->view), ATX_VIEW_DETAILS);
    if (ui->view_btns[0])
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(ui->view_btns[0]),
                                       TRUE);
}

static GtkWidget *ui_combo_new(const char *const ids[],
                               const char *const labels[], int count,
                               const char *active_id) {
    GtkListStore *store = gtk_list_store_new(2, G_TYPE_STRING, G_TYPE_STRING);
    for (int i = 0; i < count; i++) {
        GtkTreeIter it;
        gtk_list_store_append(store, &it);
        gtk_list_store_set(store, &it, 0, ids[i], 1, labels[i], -1);
    }
    GtkWidget *combo = gtk_combo_box_new_with_model(GTK_TREE_MODEL(store));
    g_object_unref(store);
    GtkCellRenderer *cell = gtk_cell_renderer_text_new();
    gtk_cell_layout_pack_start(GTK_CELL_LAYOUT(combo), cell, TRUE);
    gtk_cell_layout_add_attribute(GTK_CELL_LAYOUT(combo), cell, "text", 1);
    for (int i = 0; i < count; i++) {
        if (active_id && strcmp(ids[i], active_id) == 0) {
            gtk_combo_box_set_active(GTK_COMBO_BOX(combo), i);
            break;
        }
    }
    return combo;
}

static char *ui_combo_get_id(GtkWidget *combo) {
    if (!combo) return NULL;
    GtkTreeIter it;
    if (!gtk_combo_box_get_active_iter(GTK_COMBO_BOX(combo), &it)) return NULL;
    GtkTreeModel *model = gtk_combo_box_get_model(GTK_COMBO_BOX(combo));
    char *id = NULL;
    gtk_tree_model_get(model, &it, 0, &id, -1);
    return id;
}

static void ui_combo_set_id(GtkWidget *combo, const char *id) {
    if (!combo || !id) return;
    GtkTreeModel *model = gtk_combo_box_get_model(GTK_COMBO_BOX(combo));
    GtkTreeIter it;
    int idx = 0;
    gboolean ok = gtk_tree_model_get_iter_first(model, &it);
    while (ok) {
        char *cur = NULL;
        gtk_tree_model_get(model, &it, 0, &cur, -1);
        bool match = cur && strcmp(cur, id) == 0;
        g_free(cur);
        if (match) {
            gtk_combo_box_set_active(GTK_COMBO_BOX(combo), idx);
            return;
        }
        idx++;
        ok = gtk_tree_model_iter_next(model, &it);
    }
}

/* Color slots: window, surface, sidebar, header, text, accent, selection
 * text, border. */
enum {
    UI_COLOR_BG = 0,
    UI_COLOR_SURFACE,
    UI_COLOR_SIDEBAR,
    UI_COLOR_HEADER,
    UI_COLOR_TEXT,
    UI_COLOR_ACCENT,
    UI_COLOR_SEL_TEXT,
    UI_COLOR_BORDER,
    UI_COLOR_HOVER,
    UI_COLOR_SELECTION,
    UI_COLOR_TEXT_DIM,
    UI_COLOR_MENU,
    UI_COLOR_TAB,
    UI_COLOR_STATUS,
    UI_COLOR_SCROLLBAR,
    UI_COLOR_FIELD,
    UI_COLOR_COUNT
};

static const char *const ui_color_labels[UI_COLOR_COUNT] = {
    "Window background", "Content background", "Sidebar background",
    "Header / toolbar",   "Text",               "Accent / selection",
    "Selection text",     "Borders",            "Hover / highlight",
    "Selected item",      "Secondary text",     "Menus / popups",
    "Tab / title tab",    "Status bar",         "Scrollbar",
    "Field / button",
};

static const char *const ui_color_theme_names[UI_COLOR_COUNT] = {
    "theme_bg_color",       "theme_base_color",
    "theme_bg_color",       "theme_bg_color",
    "theme_fg_color",       "theme_selected_bg_color",
    "theme_selected_fg_color", "borders",
    "theme_selected_bg_color", "theme_selected_bg_color",
    "theme_fg_color",       "theme_base_color",
    "theme_base_color",     "theme_bg_color",
    "theme_fg_color",       "theme_base_color",
};

static char *ui_cfg_color_slot(AtxConfig *cfg, int slot) {
    switch (slot) {
        case UI_COLOR_BG: return cfg->color_bg;
        case UI_COLOR_SURFACE: return cfg->color_surface;
        case UI_COLOR_SIDEBAR: return cfg->color_sidebar;
        case UI_COLOR_HEADER: return cfg->color_header;
        case UI_COLOR_TEXT: return cfg->color_text;
        case UI_COLOR_ACCENT: return cfg->color_accent;
        case UI_COLOR_SEL_TEXT: return cfg->color_selection_text;
        case UI_COLOR_BORDER: return cfg->color_border;
        case UI_COLOR_HOVER: return cfg->color_hover;
        case UI_COLOR_SELECTION: return cfg->color_selection;
        case UI_COLOR_TEXT_DIM: return cfg->color_text_dim;
        case UI_COLOR_MENU: return cfg->color_menu;
        case UI_COLOR_TAB: return cfg->color_tab;
        case UI_COLOR_STATUS: return cfg->color_status;
        case UI_COLOR_SCROLLBAR: return cfg->color_scrollbar;
        case UI_COLOR_FIELD: return cfg->color_field;
        default: return NULL;
    }
}

static const char *ui_preset_color_value(const AtxThemePreset *p, int slot) {
    if (!p) return NULL;
    switch (slot) {
        case UI_COLOR_BG: return p->bg;
        case UI_COLOR_SURFACE: return p->surface;
        case UI_COLOR_SIDEBAR: return p->sidebar;
        case UI_COLOR_HEADER: return p->header;
        case UI_COLOR_TEXT: return p->text;
        case UI_COLOR_ACCENT: return p->accent;
        case UI_COLOR_SEL_TEXT: return p->selection_text;
        case UI_COLOR_BORDER: return p->border;
        case UI_COLOR_HOVER: return p->hover;
        case UI_COLOR_SELECTION: return p->selection;
        case UI_COLOR_TEXT_DIM: return p->text_dim;
        case UI_COLOR_MENU: return p->menu;
        case UI_COLOR_TAB: return p->tab;
        case UI_COLOR_STATUS: return p->status;
        case UI_COLOR_SCROLLBAR: return p->scrollbar;
        case UI_COLOR_FIELD: return p->field;
        default: return NULL;
    }
}

static void ui_copy_color(char *dst, const char *hex) {
    char norm[ATX_COLOR_LEN];
    if (atx_color_parse_hex(hex, norm))
        memcpy(dst, norm, ATX_COLOR_LEN);
    else
        dst[0] = '\0';
}

static void ui_apply_preset(AtxConfig *cfg, const AtxThemePreset *p) {
    if (!cfg || !p) return;
    snprintf(cfg->theme, sizeof cfg->theme, "%s", p->id);
    for (int i = 0; i < UI_COLOR_COUNT; i++)
        ui_copy_color(ui_cfg_color_slot(cfg, i), ui_preset_color_value(p, i));
}

static void ui_rgba_to_hex(const GdkRGBA *c, char out[ATX_COLOR_LEN]) {
    int r = (int)(c->red * 255.0 + 0.5);
    int g = (int)(c->green * 255.0 + 0.5);
    int b = (int)(c->blue * 255.0 + 0.5);
    if (r < 0) r = 0;
    if (r > 255) r = 255;
    if (g < 0) g = 0;
    if (g > 255) g = 255;
    if (b < 0) b = 0;
    if (b > 255) b = 255;
    snprintf(out, ATX_COLOR_LEN, "#%02x%02x%02x", r, g, b);
}

static void ui_set_color_button(GtkWidget *btn, const char *hex) {
    if (!btn || !hex || !hex[0]) return;
    GdkRGBA c;
    if (gdk_rgba_parse(&c, hex)) {
        c.alpha = 1.0;
        gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(btn), &c);
    }
}

static void ui_system_color(const AtxUi *ui, int slot,
                            char out[ATX_COLOR_LEN]) {
    const AtxThemePreset *fb = atx_theme_find("light");
    const char *fallback = fb ? ui_preset_color_value(fb, slot) : "#808080";
    GdkRGBA c;
    GtkWidget *w = ui && ui->window ? ui->window
                                    : (ui ? ui->view : NULL);
    if (w && slot >= 0 && slot < UI_COLOR_COUNT &&
        gtk_style_context_lookup_color(gtk_widget_get_style_context(w),
                                       ui_color_theme_names[slot], &c)) {
        ui_rgba_to_hex(&c, out);
        return;
    }
    ui_copy_color(out, fallback);
}

static void ui_settings_sync_colors(AtxUi *ui) {
    if (!ui || !ui->settings_dialog) return;
    bool system = strcmp(ui->cfg.theme, "system") == 0;
    for (int i = 0; i < UI_COLOR_COUNT; i++) {
        char hex[ATX_COLOR_LEN];
        if (system) {
            ui_system_color(ui, i, hex);
        } else {
            snprintf(hex, sizeof hex, "%s", ui_cfg_color_slot(&ui->cfg, i));
        }
        ui_set_color_button(ui->settings_colors[i], hex);
    }
}

static GtkWidget *ui_combo_from_store(GtkListStore *store,
                                     const char *active_id) {
    GtkWidget *combo = gtk_combo_box_new_with_model(GTK_TREE_MODEL(store));
    g_object_unref(store);
    GtkCellRenderer *cell = gtk_cell_renderer_text_new();
    gtk_cell_layout_pack_start(GTK_CELL_LAYOUT(combo), cell, TRUE);
    gtk_cell_layout_add_attribute(GTK_CELL_LAYOUT(combo), cell, "text", 1);
    if (active_id && *active_id) ui_combo_set_id(combo, active_id);
    if (gtk_combo_box_get_active(GTK_COMBO_BOX(combo)) < 0)
        gtk_combo_box_set_active(GTK_COMBO_BOX(combo), 0);
    return combo;
}

static GtkWidget *ui_editor_combo_new(const AtxAppList *editors,
                                      const char *active_id) {
    GtkListStore *store = gtk_list_store_new(2, G_TYPE_STRING, G_TYPE_STRING);
    GtkTreeIter it;
    gtk_list_store_append(store, &it);
    gtk_list_store_set(store, &it, 0, "ask", 1,
                       "Ask once (suggest Lyra)", -1);
    bool found = active_id && strcmp(active_id, "ask") == 0;
    for (size_t i = 0; i < editors->count; i++) {
        const AtxAppEntry *e = &editors->items[i];
        char *label = e->terminal
                          ? g_strdup_printf("%s (in terminal)", e->name)
                          : g_strdup(e->name);
        gtk_list_store_append(store, &it);
        gtk_list_store_set(store, &it, 0, e->id, 1, label, -1);
        g_free(label);
        if (active_id && strcmp(active_id, e->id) == 0) found = true;
    }
    if (active_id && *active_id && !found) {
        char *label = g_strdup_printf("%s (not installed)", active_id);
        gtk_list_store_append(store, &it);
        gtk_list_store_set(store, &it, 0, active_id, 1, label, -1);
        g_free(label);
    }
    return ui_combo_from_store(store, active_id);
}

static GtkWidget *ui_terminal_combo_new(const AtxAppList *terms,
                                        const char *active_id) {
    GtkListStore *store = gtk_list_store_new(2, G_TYPE_STRING, G_TYPE_STRING);
    GtkTreeIter it;
    bool found = false;
    for (size_t i = 0; i < terms->count; i++) {
        const AtxAppEntry *e = &terms->items[i];
        gtk_list_store_append(store, &it);
        gtk_list_store_set(store, &it, 0, e->id, 1, e->name, -1);
        if (active_id && strcmp(active_id, e->id) == 0) found = true;
    }
    if (atx_terminal_available()) {
        gtk_list_store_append(store, &it);
        gtk_list_store_set(store, &it, 0, "embedded", 1,
                           "Embedded terminal panel", -1);
        if (active_id && strcmp(active_id, "embedded") == 0) found = true;
    }
    if (active_id && *active_id && !found) {
        char *label = g_strdup_printf("%s (not installed)", active_id);
        gtk_list_store_append(store, &it);
        gtk_list_store_set(store, &it, 0, active_id, 1, label, -1);
        g_free(label);
    }
    return ui_combo_from_store(store, active_id);
}

static void ui_settings_sync_controls(AtxUi *ui) {
    if (!ui || !ui->settings_dialog) return;
    bool old = ui->settings_syncing;
    ui->settings_syncing = true;
    if (ui->settings_scale) {
        gtk_range_set_value(GTK_RANGE(ui->settings_scale), ui->cfg.icon_size);
    }
    if (ui->settings_value) {
        char buf[32];
        snprintf(buf, sizeof buf, "%d px", ui->cfg.icon_size);
        gtk_label_set_text(GTK_LABEL(ui->settings_value), buf);
    }
    ui_combo_set_id(ui->settings_theme_combo, ui->cfg.theme);
    const char *density = ui->cfg.density == ATX_DENSITY_COMPACT
                              ? "compact"
                              : (ui->cfg.density == ATX_DENSITY_COMFORTABLE
                                     ? "comfortable"
                                     : "normal");
    ui_combo_set_id(ui->settings_density_combo, density);
    if (ui->settings_sidebar_scale) {
        int w = ui->cfg.sidebar_width;
        if (w < 160) w = 160;
        if (w > 400) w = 400;
        gtk_range_set_value(GTK_RANGE(ui->settings_sidebar_scale), w);
        if (ui->settings_sidebar_value) {
            char buf[32];
            snprintf(buf, sizeof buf, "%d px", w);
            gtk_label_set_text(GTK_LABEL(ui->settings_sidebar_value), buf);
        }
    }
    const char *view = ui->cfg.view == ATX_VIEW_DETAILS
                           ? "details"
                           : (ui->cfg.view == ATX_VIEW_LIST ? "list" : "grid");
    ui_combo_set_id(ui->settings_view_combo, view);
    if (ui->settings_editor_combo) {
        const char *eid = ui->cfg.editor[0] ? ui->cfg.editor : "ask";
        ui_combo_set_id(ui->settings_editor_combo, eid);
    }
    if (ui->settings_terminal_combo) {
        AtxAppList terms;
        memset(&terms, 0, sizeof terms);
        atx_apps_discover(ATX_APP_TERMINAL, &terms);
        const char *tid = ui_terminal_active_id(ui, &terms);
        ui_combo_set_id(ui->settings_terminal_combo, tid);
        atx_apps_clear(&terms);
    }
    if (ui->settings_hidden_check) {
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui->settings_hidden_check),
                                     ui->cfg.show_hidden);
    }
    if (ui->settings_terminal_check) {
        gtk_toggle_button_set_active(
            GTK_TOGGLE_BUTTON(ui->settings_terminal_check), ui->cfg.terminal);
    }
    if (ui->settings_transparency_scale) {
        int t = ui->cfg.header_transparency;
        if (t < 0) t = 0;
        if (t > 80) t = 80;
        gtk_range_set_value(GTK_RANGE(ui->settings_transparency_scale), t);
        if (ui->settings_transparency_value) {
            char buf[32];
            snprintf(buf, sizeof buf, "%d%%", t);
            gtk_label_set_text(GTK_LABEL(ui->settings_transparency_value), buf);
        }
    }
    if (ui->settings_blur_check) {
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui->settings_blur_check),
                                     ui->cfg.header_blur);
    }
    if (ui->settings_sidebar_transparency_scale) {
        int t = ui->cfg.sidebar_transparency;
        if (t < 0) t = 0;
        if (t > 80) t = 80;
        gtk_range_set_value(GTK_RANGE(ui->settings_sidebar_transparency_scale),
                            t);
        if (ui->settings_sidebar_transparency_value) {
            char buf[32];
            snprintf(buf, sizeof buf, "%d%%", t);
            gtk_label_set_text(
                GTK_LABEL(ui->settings_sidebar_transparency_value), buf);
        }
    }
    if (ui->settings_sidebar_blur_check) {
        gtk_toggle_button_set_active(
            GTK_TOGGLE_BUTTON(ui->settings_sidebar_blur_check),
            ui->cfg.sidebar_blur);
    }
    ui_settings_sync_colors(ui);
    ui->settings_syncing = old;
}

static void ui_settings_size_changed(GtkRange *range, gpointer data) {
    AtxUi *ui = data;
    int px = (int)(gtk_range_get_value(range) + 0.5);
    ui->cfg.icon_size = px;
    if (ui->settings_value) {
        char buf[32];
        snprintf(buf, sizeof buf, "%d px", px);
        gtk_label_set_text(GTK_LABEL(ui->settings_value), buf);
    }
    if (ui->view)
        atx_file_view_set_icon_size(ATX_FILE_VIEW(ui->view), px);
}

static void ui_settings_theme_changed(GtkComboBox *combo, gpointer data) {
    AtxUi *ui = data;
    if (ui->settings_syncing) return;
    char *id = ui_combo_get_id(GTK_WIDGET(combo));
    if (!id) return;
    if (strcmp(id, "system") == 0) {
        snprintf(ui->cfg.theme, sizeof ui->cfg.theme, "%s", "system");
        for (int i = 0; i < UI_COLOR_COUNT; i++) {
            char *slot = ui_cfg_color_slot(&ui->cfg, i);
            if (slot) memset(slot, 0, ATX_COLOR_LEN);
        }
    } else if (strcmp(id, "custom") == 0) {
        snprintf(ui->cfg.theme, sizeof ui->cfg.theme, "%s", "custom");
        for (int i = 0; i < UI_COLOR_COUNT; i++) {
            GdkRGBA c = {0, 0, 0, 1};
            if (ui->settings_colors[i])
                gtk_color_chooser_get_rgba(
                    GTK_COLOR_CHOOSER(ui->settings_colors[i]), &c);
            ui_rgba_to_hex(&c, ui_cfg_color_slot(&ui->cfg, i));
        }
    } else {
        const AtxThemePreset *p = atx_theme_find(id);
        if (!p) {
            g_free(id);
            return;
        }
        ui_apply_preset(&ui->cfg, p);
    }
    g_free(id);
    ui_apply_appearance(ui);
    ui->settings_syncing = true;
    ui_settings_sync_colors(ui);
    ui->settings_syncing = false;
}

static void ui_settings_color_changed(GtkColorButton *btn, gpointer data) {
    (void)btn;
    AtxUi *ui = data;
    if (ui->settings_syncing || !ui->settings_dialog) return;
    for (int i = 0; i < UI_COLOR_COUNT; i++) {
        if (!ui->settings_colors[i]) continue;
        GdkRGBA c = {0, 0, 0, 1};
        gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(ui->settings_colors[i]),
                                   &c);
        ui_rgba_to_hex(&c, ui_cfg_color_slot(&ui->cfg, i));
    }
    snprintf(ui->cfg.theme, sizeof ui->cfg.theme, "%s", "custom");
    ui->settings_syncing = true;
    ui_combo_set_id(ui->settings_theme_combo, "custom");
    ui->settings_syncing = false;
    ui_apply_appearance(ui);
}

static void ui_settings_density_changed(GtkComboBox *combo, gpointer data) {
    AtxUi *ui = data;
    if (ui->settings_syncing) return;
    char *id = ui_combo_get_id(GTK_WIDGET(combo));
    if (!id) return;
    if (strcmp(id, "compact") == 0)
        ui->cfg.density = ATX_DENSITY_COMPACT;
    else if (strcmp(id, "comfortable") == 0)
        ui->cfg.density = ATX_DENSITY_COMFORTABLE;
    else
        ui->cfg.density = ATX_DENSITY_NORMAL;
    g_free(id);
    ui_apply_appearance(ui);
}

static void ui_settings_sidebar_changed(GtkRange *range, gpointer data) {
    AtxUi *ui = data;
    int px = (int)(gtk_range_get_value(range) + 0.5);
    if (px < 160) px = 160;
    if (px > 400) px = 400;
    ui->cfg.sidebar_width = px;
    if (ui->settings_sidebar_value) {
        char buf[32];
        snprintf(buf, sizeof buf, "%d px", px);
        gtk_label_set_text(GTK_LABEL(ui->settings_sidebar_value), buf);
    }
    ui_apply_sidebar_width(ui);
}

static void ui_apply_default_view(AtxUi *ui) {
    if (!ui || !ui->view) return;
    if (!ui_home_quick(ui))
        atx_file_view_set_view_mode(ATX_FILE_VIEW(ui->view), ui->cfg.view);
    if (ui->view_btns[(int)ui->cfg.view]) {
        ui->syncing_view = true;
        gtk_check_menu_item_set_active(
            GTK_CHECK_MENU_ITEM(ui->view_btns[(int)ui->cfg.view]), TRUE);
        ui->syncing_view = false;
    }
    ui_update_view_controls(ui);
}

static void ui_settings_view_changed(GtkComboBox *combo, gpointer data) {
    AtxUi *ui = data;
    if (ui->settings_syncing) return;
    char *id = ui_combo_get_id(GTK_WIDGET(combo));
    if (!id) return;
    if (strcmp(id, "details") == 0)
        ui->cfg.view = ATX_VIEW_DETAILS;
    else if (strcmp(id, "list") == 0)
        ui->cfg.view = ATX_VIEW_LIST;
    else
        ui->cfg.view = ATX_VIEW_GRID;
    g_free(id);
    ui_apply_default_view(ui);
}

static void ui_settings_editor_changed(GtkComboBox *combo, gpointer data) {
    AtxUi *ui = data;
    if (ui->settings_syncing) return;
    char *id = ui_combo_get_id(GTK_WIDGET(combo));
    if (!id) return;
    if (*id && strlen(id) < sizeof ui->cfg.editor)
        snprintf(ui->cfg.editor, sizeof ui->cfg.editor, "%s", id);
    g_free(id);
}

static void ui_settings_terminal_app_changed(GtkComboBox *combo,
                                             gpointer data) {
    AtxUi *ui = data;
    if (ui->settings_syncing) return;
    char *id = ui_combo_get_id(GTK_WIDGET(combo));
    if (!id) return;
    if (*id && strlen(id) < sizeof ui->cfg.terminal_app)
        snprintf(ui->cfg.terminal_app, sizeof ui->cfg.terminal_app, "%s", id);
    g_free(id);
}

static void ui_settings_hidden_toggled(GtkToggleButton *btn, gpointer data) {
    AtxUi *ui = data;
    if (ui->settings_syncing || ui->syncing_hidden) return;
    ui_hidden_apply(ui, gtk_toggle_button_get_active(btn));
}

static void ui_settings_transparency_changed(GtkRange *range, gpointer data) {
    AtxUi *ui = data;
    int pct = (int)(gtk_range_get_value(range) + 0.5);
    if (pct < 0) pct = 0;
    if (pct > 80) pct = 80;
    ui->cfg.header_transparency = pct;
    if (ui->settings_transparency_value) {
        char buf[32];
        snprintf(buf, sizeof buf, "%d%%", pct);
        gtk_label_set_text(GTK_LABEL(ui->settings_transparency_value), buf);
    }
    if (!ui->settings_syncing) ui_apply_appearance(ui);
}

static void ui_settings_blur_toggled(GtkToggleButton *btn, gpointer data) {
    AtxUi *ui = data;
    if (ui->settings_syncing) return;
    ui->cfg.header_blur = gtk_toggle_button_get_active(btn);
    ui_apply_appearance(ui);
}

static void ui_settings_sidebar_transparency_changed(GtkRange *range,
                                                     gpointer data) {
    AtxUi *ui = data;
    int pct = (int)(gtk_range_get_value(range) + 0.5);
    if (pct < 0) pct = 0;
    if (pct > 80) pct = 80;
    ui->cfg.sidebar_transparency = pct;
    if (ui->settings_sidebar_transparency_value) {
        char buf[32];
        snprintf(buf, sizeof buf, "%d%%", pct);
        gtk_label_set_text(GTK_LABEL(ui->settings_sidebar_transparency_value),
                           buf);
    }
    if (!ui->settings_syncing) ui_apply_appearance(ui);
}

static void ui_settings_sidebar_blur_toggled(GtkToggleButton *btn,
                                             gpointer data) {
    AtxUi *ui = data;
    if (ui->settings_syncing) return;
    ui->cfg.sidebar_blur = gtk_toggle_button_get_active(btn);
    ui_apply_appearance(ui);
}

static void ui_settings_reset_theme(GtkButton *btn, gpointer data) {
    (void)btn;
    AtxUi *ui = data;
    snprintf(ui->cfg.theme, sizeof ui->cfg.theme, "%s", "system");
    memset(ui->cfg.color_bg, 0, sizeof ui->cfg.color_bg);
    memset(ui->cfg.color_surface, 0, sizeof ui->cfg.color_surface);
    memset(ui->cfg.color_sidebar, 0, sizeof ui->cfg.color_sidebar);
    memset(ui->cfg.color_header, 0, sizeof ui->cfg.color_header);
    memset(ui->cfg.color_text, 0, sizeof ui->cfg.color_text);
    memset(ui->cfg.color_accent, 0, sizeof ui->cfg.color_accent);
    memset(ui->cfg.color_selection_text, 0,
           sizeof ui->cfg.color_selection_text);
    memset(ui->cfg.color_border, 0, sizeof ui->cfg.color_border);
    ui->cfg.header_transparency = 0;
    ui->cfg.header_blur = false;
    ui->cfg.sidebar_transparency = 0;
    ui->cfg.sidebar_blur = false;
    ui_apply_appearance(ui);
    ui_settings_sync_controls(ui);
}

static void ui_settings_reset_layout(GtkButton *btn, gpointer data) {
    (void)btn;
    AtxUi *ui = data;
    if (ui->cfg.show_hidden) ui_hidden_apply(ui, false);
    if (ui->cfg.terminal || ui->terminal)
        ui_terminal_set_visible(ui, false, NULL, false);
    ui->cfg.icon_size = 88;
    ui->cfg.density = ATX_DENSITY_NORMAL;
    ui->cfg.sidebar_width = 214;
    ui->cfg.view = ATX_VIEW_GRID;
    snprintf(ui->cfg.editor, sizeof ui->cfg.editor, "%s", "ask");
    snprintf(ui->cfg.terminal_app, sizeof ui->cfg.terminal_app, "%s", "atlas");
    if (ui->view) {
        atx_file_view_set_icon_size(ATX_FILE_VIEW(ui->view),
                                    ui->cfg.icon_size);
        atx_file_view_set_density(ATX_FILE_VIEW(ui->view), ui->cfg.density);
    }
    ui_apply_appearance(ui);
    ui_apply_default_view(ui);
    ui_settings_sync_controls(ui);
}

static void ui_settings_response(GtkDialog *dlg, gint response, gpointer data) {
    (void)response;
    AtxUi *ui = data;
    AtxError err;
    atx_error_clear(&err);
    if (atx_config_save(&ui->cfg, &ui->dirs, &err) != 0) {
        char msg[640];
        snprintf(msg, sizeof msg, "Could not save settings: %s",
                 err.message[0] ? err.message : "unknown error");
        ui_show_message(ui, GTK_MESSAGE_WARNING, "ATEX", msg);
    }
    gtk_widget_destroy(GTK_WIDGET(dlg));
}

static void ui_settings_destroyed(GtkWidget *widget, gpointer data) {
    (void)widget;
    AtxUi *ui = data;
    ui->settings_dialog = NULL;
    ui->settings_scale = NULL;
    ui->settings_value = NULL;
    ui->settings_theme_combo = NULL;
    for (int i = 0; i < UI_COLOR_COUNT; i++) ui->settings_colors[i] = NULL;
    ui->settings_density_combo = NULL;
    ui->settings_sidebar_scale = NULL;
    ui->settings_sidebar_value = NULL;
    ui->settings_view_combo = NULL;
    ui->settings_editor_combo = NULL;
    ui->settings_terminal_combo = NULL;
    ui->settings_hidden_check = NULL;
    ui->settings_terminal_check = NULL;
    ui->settings_transparency_scale = NULL;
    ui->settings_transparency_value = NULL;
    ui->settings_blur_check = NULL;
    ui->settings_sidebar_transparency_scale = NULL;
    ui->settings_sidebar_transparency_value = NULL;
    ui->settings_sidebar_blur_check = NULL;
    ui->settings_syncing = false;
}

static GtkWidget *ui_settings_page(GtkWidget *notebook, const char *title) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(page), 14);
    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(scroll), page);
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), scroll,
                             gtk_label_new(title));
    return page;
}

static void ui_settings_heading(GtkWidget *page, const char *text) {
    GtkWidget *lbl = gtk_label_new(NULL);
    char *markup = g_markup_printf_escaped("<b>%s</b>", text);
    gtk_label_set_markup(GTK_LABEL(lbl), markup);
    g_free(markup);
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(page), lbl, FALSE, FALSE, 0);
}

static void ui_settings_row(GtkWidget *page, const char *label,
                            GtkWidget *control) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    GtkWidget *lbl = gtk_label_new(label);
    gtk_label_set_width_chars(GTK_LABEL(lbl), 19);
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(row), lbl, FALSE, FALSE, 0);
    if (control) gtk_box_pack_start(GTK_BOX(row), control, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(page), row, FALSE, FALSE, 0);
}

static void ui_settings_open(GtkMenuItem *item, gpointer data) {
    (void)item;
    AtxUi *ui = data;
    if (ui->settings_dialog) {
        gtk_window_present(GTK_WINDOW(ui->settings_dialog));
        return;
    }
    GtkWidget *dlg = gtk_dialog_new_with_buttons(
        "ATEX Settings", GTK_WINDOW(ui->window),
        GTK_DIALOG_DESTROY_WITH_PARENT, "Close", GTK_RESPONSE_CLOSE, NULL);
    ui_tag_dialog(dlg);
    gtk_window_set_default_size(GTK_WINDOW(dlg), 600, 620);
    gtk_window_set_modal(GTK_WINDOW(dlg), FALSE);
    ui->settings_dialog = dlg;
    ui->settings_syncing = true;

    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
    GtkWidget *notebook = gtk_notebook_new();
    gtk_container_set_border_width(GTK_CONTAINER(notebook), 8);
    gtk_box_pack_start(GTK_BOX(area), notebook, TRUE, TRUE, 0);

    /* Theme tab */
    GtkWidget *theme_page = ui_settings_page(notebook, "Theme");
    const char *theme_ids[32];
    const char *theme_labels[32];
    int nthemes = 0;
    theme_ids[nthemes] = "system";
    theme_labels[nthemes++] = "System (GTK theme)";
    for (size_t i = 0; i < atx_theme_count() && nthemes < 30; i++) {
        const AtxThemePreset *p = atx_theme_at(i);
        theme_ids[nthemes] = p->id;
        theme_labels[nthemes++] = p->label;
    }
    theme_ids[nthemes] = "custom";
    theme_labels[nthemes++] = "Custom";
    ui->settings_theme_combo =
        ui_combo_new(theme_ids, theme_labels, nthemes, ui->cfg.theme);
    ui_settings_row(theme_page, "Theme preset", ui->settings_theme_combo);
    ui_settings_heading(theme_page, "Colors");
    GtkWidget *color_hint = gtk_label_new(
        "Pick any color to start a custom palette. Every part of ATEX follows "
        "these colors.");
    gtk_label_set_line_wrap(GTK_LABEL(color_hint), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(color_hint), 46);
    gtk_widget_set_halign(color_hint, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(color_hint),
                                "dim-label");
    gtk_box_pack_start(GTK_BOX(theme_page), color_hint, FALSE, FALSE, 0);
    for (int i = 0; i < UI_COLOR_COUNT; i++) {
        GtkWidget *btn = gtk_color_button_new();
        gtk_color_chooser_set_use_alpha(GTK_COLOR_CHOOSER(btn), FALSE);
        gtk_widget_set_tooltip_text(btn, ui_color_labels[i]);
        gtk_widget_set_halign(btn, GTK_ALIGN_START);
        ui->settings_colors[i] = btn;
        ui_settings_row(theme_page, ui_color_labels[i], btn);
        g_signal_connect(btn, "color-set",
                         G_CALLBACK(ui_settings_color_changed), ui);
    }
    ui_settings_heading(theme_page, "Panel glass");
    GtkWidget *glass_hint = gtk_label_new(
        "Transparency and blur apply only to the title/tab bar, address/name "
        "bar, command bar and sidebar. Individual tabs, the file view, "
        "preview, terminal and status bar stay solid. Blur is provided by "
        "your compositor when it supports the blur hint; without a "
        "compositor the panels stay solid.");
    gtk_label_set_line_wrap(GTK_LABEL(glass_hint), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(glass_hint), 46);
    gtk_widget_set_halign(glass_hint, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(glass_hint),
                                "dim-label");
    gtk_box_pack_start(GTK_BOX(theme_page), glass_hint, FALSE, FALSE, 2);
    GtkWidget *trans_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    GtkWidget *trans_scale = gtk_scale_new_with_range(
        GTK_ORIENTATION_HORIZONTAL, 0, 80, 5);
    gtk_scale_set_value_pos(GTK_SCALE(trans_scale), GTK_POS_RIGHT);
    gtk_range_set_value(GTK_RANGE(trans_scale), ui->cfg.header_transparency);
    gtk_widget_set_hexpand(trans_scale, TRUE);
    GtkWidget *trans_val = gtk_label_new(NULL);
    {
        char vbuf[32];
        snprintf(vbuf, sizeof vbuf, "%d%%", ui->cfg.header_transparency);
        gtk_label_set_text(GTK_LABEL(trans_val), vbuf);
    }
    gtk_label_set_width_chars(GTK_LABEL(trans_val), 6);
    gtk_widget_set_halign(trans_val, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(trans_row), trans_scale, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(trans_row), trans_val, FALSE, FALSE, 0);
    ui_settings_row(theme_page, "Header transparency", trans_row);
    ui->settings_transparency_scale = trans_scale;
    ui->settings_transparency_value = trans_val;
    GtkWidget *blur = gtk_check_button_new_with_label(
        "Blur behind header bars (compositor)");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(blur),
                                 ui->cfg.header_blur);
    gtk_widget_set_halign(blur, GTK_ALIGN_START);
    ui_settings_row(theme_page, "Header blur", blur);
    ui->settings_blur_check = blur;

    GtkWidget *strans_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    GtkWidget *strans_scale = gtk_scale_new_with_range(
        GTK_ORIENTATION_HORIZONTAL, 0, 80, 5);
    gtk_scale_set_value_pos(GTK_SCALE(strans_scale), GTK_POS_RIGHT);
    gtk_range_set_value(GTK_RANGE(strans_scale),
                        ui->cfg.sidebar_transparency);
    gtk_widget_set_hexpand(strans_scale, TRUE);
    GtkWidget *strans_val = gtk_label_new(NULL);
    {
        char vbuf[32];
        snprintf(vbuf, sizeof vbuf, "%d%%", ui->cfg.sidebar_transparency);
        gtk_label_set_text(GTK_LABEL(strans_val), vbuf);
    }
    gtk_label_set_width_chars(GTK_LABEL(strans_val), 6);
    gtk_widget_set_halign(strans_val, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(strans_row), strans_scale, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(strans_row), strans_val, FALSE, FALSE, 0);
    ui_settings_row(theme_page, "Sidebar transparency", strans_row);
    ui->settings_sidebar_transparency_scale = strans_scale;
    ui->settings_sidebar_transparency_value = strans_val;
    GtkWidget *sblur = gtk_check_button_new_with_label(
        "Blur behind sidebar (compositor)");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(sblur),
                                 ui->cfg.sidebar_blur);
    gtk_widget_set_halign(sblur, GTK_ALIGN_START);
    ui_settings_row(theme_page, "Sidebar blur", sblur);
    ui->settings_sidebar_blur_check = sblur;

    GtkWidget *reset_theme = gtk_button_new_with_label("Reset to system theme");
    gtk_widget_set_halign(reset_theme, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(theme_page), reset_theme, FALSE, FALSE, 4);
    g_signal_connect(reset_theme, "clicked",
                     G_CALLBACK(ui_settings_reset_theme), ui);

    /* Layout tab */
    GtkWidget *layout_page = ui_settings_page(notebook, "Layout");
    ui_settings_heading(layout_page, "Spacing and views");
    GtkWidget *size_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    GtkWidget *size_scale = gtk_scale_new_with_range(
        GTK_ORIENTATION_HORIZONTAL, 48, 128, 4);
    gtk_scale_set_value_pos(GTK_SCALE(size_scale), GTK_POS_RIGHT);
    gtk_range_set_value(GTK_RANGE(size_scale), ui->cfg.icon_size);
    gtk_widget_set_hexpand(size_scale, TRUE);
    gtk_widget_set_tooltip_text(
        size_scale, "Grid icon size for folders and files (Home uses fixed tiles)");
    GtkWidget *size_val = gtk_label_new(NULL);
    {
        char vbuf[32];
        snprintf(vbuf, sizeof vbuf, "%d px", ui->cfg.icon_size);
        gtk_label_set_text(GTK_LABEL(size_val), vbuf);
    }
    gtk_label_set_width_chars(GTK_LABEL(size_val), 6);
    gtk_widget_set_halign(size_val, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(size_row), size_scale, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(size_row), size_val, FALSE, FALSE, 0);
    ui_settings_row(layout_page, "Icon size", size_row);
    ui->settings_scale = size_scale;
    ui->settings_value = size_val;

    static const char *const density_ids[] = {"compact", "normal",
                                              "comfortable"};
    static const char *const density_labels[] = {"Compact", "Normal",
                                                 "Comfortable"};
    ui->settings_density_combo = ui_combo_new(
        density_ids, density_labels, 3,
        ui->cfg.density == ATX_DENSITY_COMPACT
            ? "compact"
            : (ui->cfg.density == ATX_DENSITY_COMFORTABLE ? "comfortable"
                                                          : "normal"));
    ui_settings_row(layout_page, "Row density", ui->settings_density_combo);

    GtkWidget *sb_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    GtkWidget *sb_scale = gtk_scale_new_with_range(
        GTK_ORIENTATION_HORIZONTAL, 160, 400, 4);
    gtk_scale_set_value_pos(GTK_SCALE(sb_scale), GTK_POS_RIGHT);
    int sbw = ui->cfg.sidebar_width;
    if (sbw < 160) sbw = 160;
    if (sbw > 400) sbw = 400;
    gtk_range_set_value(GTK_RANGE(sb_scale), sbw);
    gtk_widget_set_hexpand(sb_scale, TRUE);
    GtkWidget *sb_val = gtk_label_new(NULL);
    {
        char vbuf[32];
        snprintf(vbuf, sizeof vbuf, "%d px", sbw);
        gtk_label_set_text(GTK_LABEL(sb_val), vbuf);
    }
    gtk_label_set_width_chars(GTK_LABEL(sb_val), 6);
    gtk_widget_set_halign(sb_val, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(sb_row), sb_scale, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(sb_row), sb_val, FALSE, FALSE, 0);
    ui_settings_row(layout_page, "Sidebar width", sb_row);
    ui->settings_sidebar_scale = sb_scale;
    ui->settings_sidebar_value = sb_val;

    static const char *const view_ids[] = {"details", "list", "grid"};
    static const char *const view_labels[] = {"Details", "List", "Grid"};
    ui->settings_view_combo = ui_combo_new(
        view_ids, view_labels, 3,
        ui->cfg.view == ATX_VIEW_DETAILS
            ? "details"
            : (ui->cfg.view == ATX_VIEW_LIST ? "list" : "grid"));
    ui_settings_row(layout_page, "Default view", ui->settings_view_combo);

    GtkWidget *hidden = gtk_check_button_new_with_label(
        "Show hidden files in folders");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(hidden),
                                 ui->cfg.show_hidden);
    gtk_widget_set_halign(hidden, GTK_ALIGN_START);
    ui_settings_row(layout_page, "Hidden files", hidden);
    ui->settings_hidden_check = hidden;

    GtkWidget *term_check = gtk_check_button_new_with_label(
        "Show embedded terminal panel (Ctrl+Shift+T)");
    if (!atx_terminal_available()) {
        gtk_widget_set_sensitive(term_check, FALSE);
        gtk_widget_set_tooltip_text(
            term_check, "Built without libvterm — terminal panel unavailable");
    }
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(term_check),
                                 ui->cfg.terminal);
    gtk_widget_set_halign(term_check, GTK_ALIGN_START);
    ui_settings_row(layout_page, "Terminal", term_check);
    ui->settings_terminal_check = term_check;

    ui_settings_heading(layout_page, "Default applications");
    AtxAppList editors;
    memset(&editors, 0, sizeof editors);
    atx_apps_discover(ATX_APP_EDITOR, &editors);
    ui->settings_editor_combo = ui_editor_combo_new(
        &editors, ui->cfg.editor[0] ? ui->cfg.editor : "ask");
    atx_apps_clear(&editors);
    gtk_widget_set_tooltip_text(
        ui->settings_editor_combo,
        "Application used to open text-like files. Every installed text "
        "editor is listed; choosing one in the first-open prompt updates "
        "this setting.");
    ui_settings_row(layout_page, "Text files", ui->settings_editor_combo);

    AtxAppList terms;
    memset(&terms, 0, sizeof terms);
    atx_apps_discover(ATX_APP_TERMINAL, &terms);
    ui->settings_terminal_combo = ui_terminal_combo_new(
        &terms, ui_terminal_active_id(ui, &terms));
    atx_apps_clear(&terms);
    gtk_widget_set_tooltip_text(
        ui->settings_terminal_combo,
        "Terminal emulator used by Open in Terminal. Every installed "
        "terminal is listed, plus the embedded panel when available; if the "
        "chosen one is missing ATEX falls back gracefully.");
    ui_settings_row(layout_page, "Open in Terminal",
                    ui->settings_terminal_combo);

    GtkWidget *reset_layout = gtk_button_new_with_label("Reset layout defaults");
    gtk_widget_set_halign(reset_layout, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(layout_page), reset_layout, FALSE, FALSE, 4);
    g_signal_connect(reset_layout, "clicked",
                     G_CALLBACK(ui_settings_reset_layout), ui);

    /* Folders tab */
    GtkWidget *folder_page = ui_settings_page(notebook, "Folder icons");
    ui_settings_heading(folder_page, "Dedicated folder icons");
    GtkWidget *folder_text = gtk_label_new(
        "Folders whose name matches one of these show a dedicated colourful "
        "Adwaita icon anywhere they appear (matching ignores case):\n\n"
        "Desktop  \xe2\x80\xa2  Documents  \xe2\x80\xa2  Downloads  \xe2\x80\xa2  Music\n"
        "Pictures  \xe2\x80\xa2  Videos  \xe2\x80\xa2  Projects  \xe2\x80\xa2  Public\n"
        "Templates  \xe2\x80\xa2  Home  \xe2\x80\xa2  Trash  \xe2\x80\xa2  Bookmarks\n\n"
        "Common aliases also work: Document, Download, Picture, Photo(s), "
        "Video, Movie(s), Project and Template. Other folders keep the "
        "standard folder icon. Sidebar entries and the window title use the "
        "matching symbolic icon, and the Cairo fallback glyph is used when an "
        "icon is unavailable.");
    gtk_label_set_line_wrap(GTK_LABEL(folder_text), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(folder_text), 52);
    gtk_widget_set_halign(folder_text, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(folder_page), folder_text, FALSE, FALSE, 0);

    g_signal_connect(size_scale, "value-changed",
                     G_CALLBACK(ui_settings_size_changed), ui);
    g_signal_connect(ui->settings_theme_combo, "changed",
                     G_CALLBACK(ui_settings_theme_changed), ui);
    g_signal_connect(ui->settings_density_combo, "changed",
                     G_CALLBACK(ui_settings_density_changed), ui);
    g_signal_connect(sb_scale, "value-changed",
                     G_CALLBACK(ui_settings_sidebar_changed), ui);
    g_signal_connect(ui->settings_view_combo, "changed",
                     G_CALLBACK(ui_settings_view_changed), ui);
    g_signal_connect(ui->settings_editor_combo, "changed",
                     G_CALLBACK(ui_settings_editor_changed), ui);
    g_signal_connect(ui->settings_terminal_combo, "changed",
                     G_CALLBACK(ui_settings_terminal_app_changed), ui);
    g_signal_connect(hidden, "toggled",
                     G_CALLBACK(ui_settings_hidden_toggled), ui);
    g_signal_connect(term_check, "toggled",
                     G_CALLBACK(ui_settings_terminal_toggled), ui);
    g_signal_connect(trans_scale, "value-changed",
                     G_CALLBACK(ui_settings_transparency_changed), ui);
    g_signal_connect(blur, "toggled",
                     G_CALLBACK(ui_settings_blur_toggled), ui);
    g_signal_connect(strans_scale, "value-changed",
                     G_CALLBACK(ui_settings_sidebar_transparency_changed), ui);
    g_signal_connect(sblur, "toggled",
                     G_CALLBACK(ui_settings_sidebar_blur_toggled), ui);
    g_signal_connect(dlg, "response", G_CALLBACK(ui_settings_response), ui);
    g_signal_connect(dlg, "destroy", G_CALLBACK(ui_settings_destroyed), ui);
    ui_settings_sync_controls(ui);
    ui->settings_syncing = false;
    gtk_widget_show_all(dlg);
}

static void ui_more_edit_location(GtkMenuItem *item, gpointer data) {
    (void)item;
    ui_location_edit(NULL, data);
}

static void ui_more_refresh(GtkMenuItem *item, gpointer data) {
    (void)item;
    ui_reload(data);
}

static void ui_new_window(GtkButton *btn, gpointer data) {
    (void)btn;
    AtxUi *ui = data;
    char exe[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n <= 0) return;
    exe[n] = 0;
    static char root[] = "/";
    char *cur = ui->nav.current ? ui->nav.current : root;
    gchar *args[3] = {exe, cur, NULL};
    GError *gerr = NULL;
    if (!g_spawn_async(NULL, args, NULL, G_SPAWN_DEFAULT, NULL, NULL,
                       NULL, &gerr)) {
        AtxError err;
        atx_error_set(&err, ATX_ERR_IO, "%s",
                      gerr ? gerr->message : "cannot open window");
        ui_show_error(ui, &err);
        if (gerr) g_error_free(gerr);
    }
}

static void ui_more_new_window(GtkMenuItem *item, gpointer data) {
    (void)item;
    ui_new_window(NULL, data);
}

static void ui_more_open_admin(GtkMenuItem *item, gpointer data) {
    (void)item;
    AtxUi *ui = data;
    if (ui) ui_open_admin_window(ui, ui->nav.current);
}

static void ui_more_properties(GtkMenuItem *item, gpointer data) {
    (void)item;
    AtxUi *ui = data;
    if (!ui) return;
    char *one = ui_single_selected_path(ui);
    const char *path = one ? one : ui->nav.current;
    if (path) {
        g_free(ui->ctx_target);
        ui->ctx_target = g_strdup(path);
        ui_ctx_properties(NULL, ui);
    }
    g_free(one);
}

static void ui_more_about(GtkMenuItem *item, gpointer data) {
    (void)item;
    ui_show_message(data, GTK_MESSAGE_INFO, "ATEX",
                    "ATEX — lightweight file manager.\n"
                    "C99 core, Cairo file view, virtualized listing.");
}

static void ui_tab_close(GtkButton *btn, gpointer data) {
    (void)btn;
    AtxUi *ui = data;
    if (ui->window) gtk_widget_destroy(ui->window);
}

static GtkCssProvider *g_css_provider = NULL;

static bool ui_is_composited(const AtxUi *ui) {
    GdkScreen *scr = (ui && ui->window) ? gtk_widget_get_screen(ui->window)
                                        : gdk_screen_get_default();
    if (!scr || !gdk_screen_is_composited(scr)) return false;
    return gdk_screen_get_rgba_visual(scr) != NULL;
}

/* Ask a compositor to blur only the chrome panels (title/tab bar, nav bar,
 * command bar and sidebar) via the widely supported
 * _KDE_NET_WM_BLUR_BEHIND_REGION hint. Unsupported compositors simply ignore
 * the property. */
static void ui_update_blur_region(AtxUi *ui) {
#ifdef GDK_WINDOWING_X11
    if (!ui || !ui->window) return;
    GdkWindow *gw = gtk_widget_get_window(ui->window);
    if (!gw || !GDK_IS_X11_WINDOW(gw)) return;
    Display *dpy = GDK_WINDOW_XDISPLAY(gw);
    Window xid = GDK_WINDOW_XID(gw);
    Atom atom = XInternAtom(dpy, "_KDE_NET_WM_BLUR_BEHIND_REGION", False);
    if (!atom) return;
    bool composited = ui_is_composited(ui);
    bool hdr = composited && ui->cfg.header_blur &&
               ui->cfg.header_transparency > 0;
    bool side = composited && ui->cfg.sidebar_blur &&
                ui->cfg.sidebar_transparency > 0;
    if (!hdr && !side) {
        if (ui->blur_region_set) {
            XDeleteProperty(dpy, xid, atom);
            XFlush(dpy);
            ui->blur_region_set = false;
        }
        return;
    }
    GtkWidget *bars[4] = {ui->headerbar, ui->navrow, ui->cmdbar,
                          ui->sidebar_scroll};
    bool wants[4] = {hdr, hdr, hdr, side};
    unsigned long rects[16];
    int n = 0;
    for (int i = 0; i < 4; i++) {
        if (!wants[i]) continue;
        GtkWidget *w = bars[i];
        if (!w || !gtk_widget_get_visible(w)) continue;
        int width = gtk_widget_get_allocated_width(w);
        int height = gtk_widget_get_allocated_height(w);
        if (width <= 0 || height <= 0) continue;
        int x = 0, y = 0;
        if (!gtk_widget_translate_coordinates(w, ui->window, 0, 0, &x, &y))
            continue;
        if (x < 0) {
            width += x;
            x = 0;
        }
        if (y < 0) {
            height += y;
            y = 0;
        }
        if (width <= 0 || height <= 0) continue;
        rects[n * 4 + 0] = (unsigned long)x;
        rects[n * 4 + 1] = (unsigned long)y;
        rects[n * 4 + 2] = (unsigned long)width;
        rects[n * 4 + 3] = (unsigned long)height;
        n++;
    }
    if (n <= 0) {
        if (ui->blur_region_set) {
            XDeleteProperty(dpy, xid, atom);
            XFlush(dpy);
            ui->blur_region_set = false;
        }
        return;
    }
    XChangeProperty(dpy, xid, atom, XA_CARDINAL, 32, PropModeReplace,
                    (unsigned char *)rects, n * 4);
    XFlush(dpy);
    ui->blur_region_set = true;
#else
    (void)ui;
#endif
}

static void ui_pick_color(const char *value, const char *fallback,
                          char out[ATX_COLOR_LEN]) {
    char norm[ATX_COLOR_LEN];
    if (atx_color_parse_hex(value, norm))
        memcpy(out, norm, ATX_COLOR_LEN);
    else if (atx_color_parse_hex(fallback, norm))
        memcpy(out, norm, ATX_COLOR_LEN);
    else
        out[0] = '\0';
}

static void ui_reload_css(const AtxUi *ui) {
    if (!g_css_provider) return;
    const AtxConfig *cfg = ui ? &ui->cfg : NULL;
    bool custom = cfg && cfg->theme[0] && strcmp(cfg->theme, "system") != 0;
    int transp = cfg ? cfg->header_transparency : 0;
    if (transp < 0) transp = 0;
    if (transp > 80) transp = 80;
    int stransp = cfg ? cfg->sidebar_transparency : 0;
    if (stransp < 0) stransp = 0;
    if (stransp > 80) stransp = 80;
    bool composited = ui_is_composited(ui);
    bool hdr_glass = composited && transp > 0;
    bool side_glass = composited && stransp > 0;
    bool any_glass = hdr_glass || side_glass;
    char bar_bg[96], side_bg[96], win_bg[96];
    if (hdr_glass) {
        double alpha = (double)(100 - transp) / 100.0;
        snprintf(bar_bg, sizeof bar_bg, "alpha(@atex_header_color, %.3f)",
                 alpha);
    } else {
        snprintf(bar_bg, sizeof bar_bg, "%s", "@atex_header_color");
    }
    if (side_glass) {
        double alpha = (double)(100 - stransp) / 100.0;
        snprintf(side_bg, sizeof side_bg, "alpha(@atex_sidebar_color, %.3f)",
                 alpha);
    } else {
        snprintf(side_bg, sizeof side_bg, "%s", "@atex_sidebar_color");
    }
    snprintf(win_bg, sizeof win_bg, "%s",
             any_glass ? "transparent" : "@atex_bg_color");
    GString *css = g_string_new(NULL);
    if (custom) {
        const AtxThemePreset *fb = atx_theme_find("light");
        const char *fb_bg = fb ? fb->bg : "#eef1f5";
        const char *fb_surface = fb ? fb->surface : "#ffffff";
        const char *fb_sidebar = fb ? fb->sidebar : "#e2e7ee";
        const char *fb_header = fb ? fb->header : "#e6eaf0";
        const char *fb_text = fb ? fb->text : "#1b2230";
        const char *fb_accent = fb ? fb->accent : "#2563eb";
        const char *fb_sel = fb ? fb->selection_text : "#ffffff";
        const char *fb_border = fb ? fb->border : "#c4ccd8";
        const char *fb_hover = fb ? fb->hover : "#dbe5f5";
        const char *fb_selection = fb ? fb->selection : "#2563eb";
        const char *fb_dim = fb ? fb->text_dim : "#5c6677";
        const char *fb_menu = fb ? fb->menu : "#ffffff";
        const char *fb_tab = fb ? fb->tab : "#ffffff";
        const char *fb_status = fb ? fb->status : "#e6eaf0";
        const char *fb_scroll = fb ? fb->scrollbar : "#9aa6b8";
        const char *fb_field = fb ? fb->field : "#ffffff";
        char bg[ATX_COLOR_LEN], surface[ATX_COLOR_LEN];
        char sidebar[ATX_COLOR_LEN], header[ATX_COLOR_LEN];
        char text[ATX_COLOR_LEN], accent[ATX_COLOR_LEN];
        char sel[ATX_COLOR_LEN], border[ATX_COLOR_LEN];
        char hover[ATX_COLOR_LEN], selection[ATX_COLOR_LEN];
        char dim[ATX_COLOR_LEN], menu[ATX_COLOR_LEN], tab[ATX_COLOR_LEN];
        char status[ATX_COLOR_LEN], scroll[ATX_COLOR_LEN], field[ATX_COLOR_LEN];
        ui_pick_color(cfg->color_bg, fb_bg, bg);
        ui_pick_color(cfg->color_surface, fb_surface, surface);
        ui_pick_color(cfg->color_sidebar, fb_sidebar, sidebar);
        ui_pick_color(cfg->color_header, fb_header, header);
        ui_pick_color(cfg->color_text, fb_text, text);
        ui_pick_color(cfg->color_accent, fb_accent, accent);
        ui_pick_color(cfg->color_selection_text, fb_sel, sel);
        ui_pick_color(cfg->color_border, fb_border, border);
        ui_pick_color(cfg->color_hover, fb_hover, hover);
        ui_pick_color(cfg->color_selection, fb_selection, selection);
        ui_pick_color(cfg->color_text_dim, fb_dim, dim);
        ui_pick_color(cfg->color_menu, fb_menu, menu);
        ui_pick_color(cfg->color_tab, fb_tab, tab);
        ui_pick_color(cfg->color_status, fb_status, status);
        ui_pick_color(cfg->color_scrollbar, fb_scroll, scroll);
        ui_pick_color(cfg->color_field, fb_field, field);
        g_string_append_printf(
            css,
            "@define-color atex_bg_color %s;\n"
            "@define-color atex_surface_color %s;\n"
            "@define-color atex_sidebar_color %s;\n"
            "@define-color atex_header_color %s;\n"
            "@define-color atex_text_color %s;\n"
            "@define-color atex_accent_color %s;\n"
            "@define-color atex_selection_text_color %s;\n"
            "@define-color atex_border_color %s;\n"
            "@define-color atex_hover_color %s;\n"
            "@define-color atex_selection_color %s;\n"
            "@define-color atex_text_dim_color %s;\n"
            "@define-color atex_menu_color %s;\n"
            "@define-color atex_tab_color %s;\n"
            "@define-color atex_status_color %s;\n"
            "@define-color atex_scrollbar_color %s;\n"
            "@define-color atex_field_color %s;\n"
            "@define-color theme_bg_color %s;\n"
            "@define-color theme_base_color %s;\n"
            "@define-color theme_fg_color %s;\n"
            "@define-color theme_text_color %s;\n"
            "@define-color theme_selected_bg_color %s;\n"
            "@define-color theme_selected_fg_color %s;\n"
            "@define-color theme_unfocused_bg_color %s;\n"
            "@define-color theme_unfocused_base_color %s;\n"
            "@define-color theme_unfocused_fg_color %s;\n"
            "@define-color theme_unfocused_text_color %s;\n"
            "@define-color theme_unfocused_selected_bg_color %s;\n"
            "@define-color theme_unfocused_selected_fg_color %s;\n"
            "@define-color borders %s;\n",
            bg, surface, sidebar, header, text, accent, sel, border, hover,
            selection, dim, menu, tab, status, scroll, field, bg, surface,
            text, text, accent, sel, bg, surface, text, text, accent, sel,
            border);
    } else {
        g_string_append(
            css,
            "@define-color atex_bg_color @theme_bg_color;\n"
            "@define-color atex_surface_color @theme_base_color;\n"
            "@define-color atex_sidebar_color @theme_bg_color;\n"
            "@define-color atex_header_color @theme_bg_color;\n"
            "@define-color atex_text_color @theme_fg_color;\n"
            "@define-color atex_accent_color @theme_selected_bg_color;\n"
            "@define-color atex_selection_text_color @theme_selected_fg_color;\n"
            "@define-color atex_border_color @borders;\n"
            "@define-color atex_hover_color alpha(@theme_selected_bg_color, 0.18);\n"
            "@define-color atex_selection_color @theme_selected_bg_color;\n"
            "@define-color atex_text_dim_color alpha(@theme_fg_color, 0.65);\n"
            "@define-color atex_menu_color @theme_base_color;\n"
            "@define-color atex_tab_color @theme_base_color;\n"
            "@define-color atex_status_color @theme_bg_color;\n"
            "@define-color atex_scrollbar_color alpha(@theme_fg_color, 0.30);\n"
            "@define-color atex_field_color @theme_base_color;\n");
    }
    g_string_append_printf(
        css,
        "window.atex-window, window.atex-window.background, .atex-window { background-color: %s; background-image: none; color: @atex_text_color; }\n"
        ".atex-window > box { background-color: %s; }\n"
        ".atex-window paned, .atex-window paned > box { background-color: transparent; }\n"
        "headerbar.atex-header { min-height: 36px; padding: 4px 8px 0 8px; background-color: %s; background-image: none; color: @atex_text_color; border: none; border-bottom: 1px solid alpha(@atex_border_color, 0.45); box-shadow: none; }\n"
        ".atex-tab { background: @atex_tab_color; color: @atex_text_color; border: 1px solid alpha(@atex_border_color, 0.80); border-bottom: none; border-radius: 8px 8px 0 0; padding: 3px 6px; }\n"
        ".atex-tab button { padding: 2px 6px; min-height: 20px; background: transparent; border: none; box-shadow: none; color: @atex_text_color; }\n"
        ".atex-tab button:hover { background: @atex_hover_color; border-radius: 5px; }\n"
        ".atex-tab-close { padding: 2px 4px; min-width: 16px; min-height: 16px; }\n"
        ".atex-navrow { padding: 6px 8px 4px 8px; background-color: %s; background-image: none; color: @atex_text_color; border: none; box-shadow: none; }\n"
        ".atex-navrow button { padding: 4px; min-width: 22px; min-height: 22px; background-image: none; background-color: transparent; color: @atex_text_color; border: none; box-shadow: none; text-shadow: none; -gtk-icon-shadow: none; }\n"
        ".atex-navrow button:hover { background-color: @atex_hover_color; border-radius: 6px; }\n"
        ".atex-addr { background: @atex_field_color; color: @atex_text_color; border: 1px solid alpha(@atex_border_color, 0.90); border-radius: 8px; padding: 0 4px; min-height: 30px; }\n"
        ".atex-addr scrolledwindow, .atex-addr viewport { background: transparent; border: none; }\n"
        ".atex-addr scrolledwindow button, .atex-addr button { padding: 2px 6px; min-height: 22px; background: transparent; border: none; box-shadow: none; color: @atex_text_color; }\n"
        ".atex-addr button:hover { background: @atex_hover_color; border-radius: 5px; }\n"
        ".atex-cmdbar { padding: 4px 8px 6px 8px; background-color: %s; background-image: none; color: @atex_text_color; border: none; border-bottom: 1px solid alpha(@atex_border_color, 0.45); box-shadow: none; }\n"
        ".atex-cmdbar button, .atex-cmdbar menubutton > button { padding: 4px 8px; min-height: 22px; border-radius: 6px; background-image: none; background-color: @atex_field_color; color: @atex_text_color; border: 1px solid alpha(@atex_border_color, 0.80); box-shadow: none; text-shadow: none; -gtk-icon-shadow: none; }\n"
        ".atex-cmdbar button label, .atex-cmdbar menubutton > button label { color: @atex_text_color; }\n"
        ".atex-cmdbar button:hover, .atex-cmdbar menubutton > button:hover { background-color: @atex_hover_color; }\n"
        ".atex-cmdbar button:checked, .atex-cmdbar button:active, .atex-cmdbar menubutton > button:checked, .atex-cmdbar menubutton > button:active { background-color: alpha(@atex_accent_color, 0.38); color: @atex_text_color; }\n"
        ".atex-cmdbar button:disabled, .atex-cmdbar menubutton > button:disabled { color: alpha(@atex_text_color, 0.45); background-color: alpha(@atex_surface_color, 0.55); border-color: alpha(@atex_border_color, 0.45); }\n"
        ".atex-cmdbar button:disabled label { color: alpha(@atex_text_color, 0.45); }\n"
        ".atex-cmdbar menubutton arrow { color: @atex_text_color; }\n"
        ".atex-cmdbar separator { background-color: alpha(@atex_border_color, 0.6); }\n"
        ".atex-sidebar-scroll { background-color: %s; background-image: none; border: none; box-shadow: none; }\n"
        ".atex-sidebar-scroll viewport, .atex-sidebar-scroll list { background-color: %s; background-image: none; }\n"
        ".atex-sidebar { background-color: %s; background-image: none; color: @atex_text_color; padding: 4px 0; border: none; }\n"
        ".atex-sidebar row { background-color: transparent; background-image: none; border: none; box-shadow: none; padding: 0; margin: 0 6px; border-radius: 6px; color: @atex_text_color; }\n"
        ".atex-sidebar row:hover { background-color: @atex_hover_color; color: @atex_text_color; }\n"
        ".atex-sidebar row:selected { background-color: alpha(@atex_selection_color, 0.16); color: @atex_text_color; box-shadow: inset 2px 0 0 0 @atex_accent_color; }\n"
        ".atex-sidebar row:selected:hover { background-color: alpha(@atex_selection_color, 0.22); color: @atex_text_color; }\n"
        ".atex-sidebar row label { color: @atex_text_color; }\n"
        ".atex-sidebar row:selected label { color: @atex_text_color; }\n"
        ".atex-sidebar separator { background-color: alpha(@atex_border_color, 0.55); background-image: none; min-height: 1px; margin: 4px 12px; }\n"
        ".atex-sidebar scrolledwindow, .atex-sidebar viewport { background: transparent; }\n"
        ".atex-side-head { font-weight: bold; }\n"
        ".atex-sidebar row.drop-above { box-shadow: inset 0 2px 0 0 @atex_accent_color; }\n"
        ".atex-sidebar row.drop-below { box-shadow: inset 0 -2px 0 0 @atex_accent_color; }\n"
        ".atex-sidebar row.drop-into { background: @atex_hover_color; }\n"
        ".atex-window paned > separator { min-width: 1px; background-color: @atex_border_color; background-image: none; border: none; }\n"
        ".atex-status { padding: 3px 10px; background-color: @atex_status_color; background-image: none; color: @atex_text_color; border: none; border-top: 1px solid alpha(@atex_border_color, 0.45); box-shadow: none; }\n"
        ".atex-window scrollbar, .atex-sidebar-scroll scrollbar { background-color: transparent; border: none; box-shadow: none; }\n"
        ".atex-window scrollbar slider, .atex-sidebar-scroll scrollbar slider { background-color: @atex_scrollbar_color; border: none; border-radius: 999px; min-width: 6px; min-height: 24px; margin: 3px; }\n"
        ".atex-window scrollbar slider:hover, .atex-sidebar-scroll scrollbar slider:hover { background-color: @atex_accent_color; }\n"
        ".atex-search { min-width: 200px; background-image: none; background-color: @atex_field_color; color: @atex_text_color; border: 1px solid alpha(@atex_border_color, 0.90); box-shadow: none; }\n"
        ".atex-search image { color: @atex_text_dim_color; }\n"
        ".atex-search placeholder, .atex-search entry placeholder { color: @atex_text_dim_color; }\n"
        ".atex-dialog { background-color: @atex_bg_color; color: @atex_text_color; }\n"
        ".atex-dialog label { color: @atex_text_color; }\n"
        ".atex-dialog .dim-label { color: @atex_text_dim_color; }\n"
        ".atex-dialog notebook { background-color: @atex_surface_color; color: @atex_text_color; border: 1px solid alpha(@atex_border_color, 0.8); border-radius: 8px; }\n"
        ".atex-dialog notebook > header { background-color: @atex_header_color; border-bottom: 1px solid alpha(@atex_border_color, 0.6); }\n"
        ".atex-dialog notebook tab { background-color: transparent; color: @atex_text_color; border: none; box-shadow: none; padding: 6px 12px; }\n"
        ".atex-dialog notebook tab:checked { box-shadow: inset 0 -2px 0 0 @atex_accent_color; color: @atex_text_color; }\n"
        ".atex-dialog notebook stack, .atex-dialog scrolledwindow, .atex-dialog viewport { background-color: @atex_surface_color; color: @atex_text_color; }\n"
        ".atex-dialog treeview.view { background-color: @atex_surface_color; color: @atex_text_color; }\n"
        ".atex-dialog treeview.view:selected { background-color: alpha(@atex_selection_color, 0.16); color: @atex_text_color; }\n"
        ".atex-dialog entry { background-color: @atex_field_color; color: @atex_text_color; border: 1px solid alpha(@atex_border_color, 0.9); box-shadow: none; }\n"
        ".atex-dialog button { background-image: none; background-color: @atex_field_color; color: @atex_text_color; border: 1px solid alpha(@atex_border_color, 0.9); box-shadow: none; text-shadow: none; }\n"
        ".atex-dialog button:hover { background-color: @atex_hover_color; }\n"
        ".atex-dialog button:checked { background-color: alpha(@atex_accent_color, 0.35); }\n"
        ".atex-chooser paned > separator { background-color: alpha(@atex_border_color, 0.55); min-width: 1px; }\n"
        ".atex-chooser-bar { padding: 8px 8px 6px 8px; background-color: @atex_header_color; border-bottom: 1px solid alpha(@atex_border_color, 0.45); }\n"
        ".atex-chooser-footer { padding: 6px 12px; background-color: @atex_surface_color; border-top: 1px solid alpha(@atex_border_color, 0.45); }\n"
        ".atex-chooser-footer label { color: @atex_text_dim_color; }\n"
        ".atex-dialog colorbutton button { padding: 2px; }\n"
        "menu, .menu, .context-menu { background-color: @atex_menu_color; color: @atex_text_color; border: 1px solid alpha(@atex_border_color, 0.9); border-radius: 8px; padding: 5px; box-shadow: 0 6px 20px alpha(@atex_text_color, 0.18); }\n"
        "menu menuitem { background-color: transparent; background-image: none; color: @atex_text_color; padding: 6px 12px; margin: 1px 0; border-radius: 5px; box-shadow: none; text-shadow: none; }\n"
        "menu menuitem label { color: @atex_text_color; }\n"
        "menu menuitem:hover, menu menuitem:selected, menu menuitem:focus { background-color: @atex_hover_color; color: @atex_text_color; }\n"
        "menu menuitem:hover label, menu menuitem:selected label, menu menuitem:focus label { color: @atex_text_color; }\n"
        "menu menuitem:disabled, menu menuitem:disabled label { color: @atex_text_dim_color; }\n"
        "menu menuitem arrow { color: @atex_text_color; }\n"
        "menu menuitem check, menu menuitem radio { color: @atex_text_color; }\n"
        "menu separator { background-color: alpha(@atex_border_color, 0.55); background-image: none; min-height: 1px; margin: 4px 8px; }\n"
        "popover.background, popover { background-color: @atex_menu_color; color: @atex_text_color; border: 1px solid alpha(@atex_border_color, 0.9); border-radius: 10px; box-shadow: 0 6px 20px alpha(@atex_text_color, 0.18); }\n"
        "popover.background > box, popover.background > stack, popover.background scrolledwindow, popover.background viewport, popover scrolledwindow, popover viewport { background-color: transparent; color: @atex_text_color; }\n"
        "popover list, popover listbox { background-color: transparent; color: @atex_text_color; }\n"
        "popover row { background-color: transparent; color: @atex_text_color; padding: 6px 10px; border-radius: 6px; }\n"
        "popover row:hover { background-color: @atex_hover_color; color: @atex_text_color; }\n"
        "popover row:selected { background-color: alpha(@atex_selection_color, 0.16); color: @atex_text_color; }\n"
        "popover row label, popover row:hover label { color: @atex_text_color; }\n"
        "popover row:selected label { color: @atex_text_color; }\n"
        "popover separator { background-color: alpha(@atex_border_color, 0.55); min-height: 1px; }\n"
        "combobox window.popup, window.popup, .popup-menu { background-color: @atex_menu_color; color: @atex_text_color; border: 1px solid alpha(@atex_border_color, 0.9); border-radius: 8px; }\n"
        "combobox window.popup menuitem, window.popup menuitem { padding: 6px 10px; color: @atex_text_color; }\n"
        "tooltip, tooltip.background { background-color: @atex_menu_color; color: @atex_text_color; border: 1px solid alpha(@atex_border_color, 0.8); border-radius: 6px; }\n"
        "tooltip label, tooltip * { color: @atex_text_color; }\n"
        ".atex-terminal-panel { background-color: @atex_bg_color; color: @atex_text_color; border-top: 1px solid alpha(@atex_border_color, 0.80); }\n"
        ".atex-terminal-header { padding: 4px 8px; background-color: @atex_status_color; border-bottom: 1px solid alpha(@atex_border_color, 0.45); }\n"
        ".atex-terminal-header label { font-weight: bold; color: @atex_text_color; }\n"
        ".atex-terminal-header label.atex-terminal-path { font-weight: normal; color: @atex_text_dim_color; }\n"
        ".atex-terminal-header button { padding: 2px 5px; min-height: 20px; min-width: 20px; background-image: none; background-color: transparent; border: none; box-shadow: none; color: @atex_text_color; text-shadow: none; -gtk-icon-shadow: none; }\n"
        ".atex-terminal-header button:hover { background-color: @atex_hover_color; border-radius: 5px; }\n"
        ".atex-terminal-view { background-color: @atex_bg_color; }\n"
        ".atex-preview { background-color: @atex_surface_color; color: @atex_text_color; border-left: 1px solid alpha(@atex_border_color, 0.85); box-shadow: -6px 0 18px alpha(@atex_text_color, 0.16); }\n"
        ".atex-preview-header { padding: 7px 8px 7px 14px; background-color: @atex_tab_color; color: @atex_text_color; border-bottom: 1px solid alpha(@atex_border_color, 0.45); }\n"
        ".atex-preview-header label { font-weight: bold; color: @atex_text_color; }\n"
        ".atex-preview-header button { padding: 3px; min-width: 22px; min-height: 22px; background: transparent; border: none; box-shadow: none; color: @atex_text_color; border-radius: 5px; }\n"
        ".atex-preview-header button:hover { background-color: @atex_hover_color; }\n"
        ".atex-preview-sep { background-color: alpha(@atex_border_color, 0.80); background-image: none; min-height: 1px; margin: 0; }\n"
        ".atex-preview-meta, .atex-preview-meta viewport { background-color: @atex_surface_color; color: @atex_text_color; }\n"
        ".atex-preview-key { color: @atex_text_dim_color; }\n"
        ".atex-preview-val { color: @atex_text_color; }\n"
        "window.atex-fullscreen, window.atex-fullscreen.background { background-color: #000000; }\n"
        ".atex-fullscreen-exit { padding: 6px 12px; background-image: none; background-color: alpha(#000000, 0.65); color: #ffffff; border: 1px solid alpha(#ffffff, 0.35); border-radius: 8px; box-shadow: none; text-shadow: none; }\n"
        ".atex-fullscreen-exit:hover { background-color: alpha(#ffffff, 0.22); }\n"
        ".atex-fullscreen-exit label { color: #ffffff; }\n"
        "button, menubutton > button, row, menuitem, scrollbar slider { transition: background-color 130ms ease-out, color 130ms ease-out, border-color 130ms ease-out, box-shadow 130ms ease-out; }\n"
        ".atex-cmdbar button:active, .atex-navrow button:active { box-shadow: inset 0 1px 2px alpha(#000000, 0.18); }\n"
        ".atex-status spinner { color: @atex_accent_color; }\n"
        ".atex-tab button, .atex-preview-header button, .atex-fullscreen-exit { transition: background-color 130ms ease-out, color 130ms ease-out, box-shadow 130ms ease-out; }\n",
        win_bg, win_bg, bar_bg, bar_bg, bar_bg, side_bg, side_bg, side_bg);
    if (cfg && cfg->density == ATX_DENSITY_COMPACT) {
        g_string_append(
            css,
            ".atex-navrow { padding: 3px 8px 2px 8px; }\n"
            ".atex-cmdbar { padding: 2px 8px 3px 8px; }\n"
            ".atex-status { padding: 1px 10px; }\n"
            ".atex-sidebar row { min-height: 22px; }\n");
    } else if (cfg && cfg->density == ATX_DENSITY_COMFORTABLE) {
        g_string_append(
            css,
            ".atex-navrow { padding: 8px 8px 7px 8px; }\n"
            ".atex-cmdbar { padding: 8px 8px 9px 8px; }\n"
            ".atex-status { padding: 5px 10px; }\n"
            ".atex-sidebar row { min-height: 32px; }\n");
    }
    GError *err = NULL;
    if (!gtk_css_provider_load_from_data(g_css_provider, css->str, -1, &err)) {
        if (err) {
            g_warning("ATEX theme CSS: %s", err->message);
            g_error_free(err);
        }
    }
    g_string_free(css, TRUE);
}

static void ui_install_css(const AtxUi *ui) {
    if (!g_css_provider) {
        g_css_provider = gtk_css_provider_new();
        gtk_style_context_add_provider_for_screen(
            gdk_screen_get_default(), GTK_STYLE_PROVIDER(g_css_provider),
            GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    }
    ui_reload_css(ui);
}

void atx_ui_install_theme(const AtxConfig *cfg) {
    AtxUi tmp;
    memset(&tmp, 0, sizeof tmp);
    if (cfg) tmp.cfg = *cfg;
    else atx_config_init(&tmp.cfg);
    ui_install_css(&tmp);
}

static void ui_apply_sidebar_width(AtxUi *ui) {
    if (!ui) return;
    int w = ui->cfg.sidebar_width;
    if (w < 160) w = 160;
    if (w > 400) w = 400;
    if (ui->sidebar_scroll) gtk_widget_set_size_request(ui->sidebar_scroll, w, -1);
    if (ui->sidebar)
        gtk_widget_set_size_request(ui->sidebar, w > 124 ? w - 4 : 120, -1);
    if (ui->paned) gtk_paned_set_position(GTK_PANED(ui->paned), w);
}

static void ui_apply_appearance(AtxUi *ui) {
    if (!ui) return;
    atx_ui_debug("appearance: theme=%s density=%d sidebar=%d transparency=%d "
                 "blur=%d sidebar_transparency=%d sidebar_blur=%d "
                 "composited=%d terminal=%d",
                 ui->cfg.theme[0] ? ui->cfg.theme : "system", (int)ui->cfg.density,
                 ui->cfg.sidebar_width, ui->cfg.header_transparency,
                 ui->cfg.header_blur ? 1 : 0, ui->cfg.sidebar_transparency,
                 ui->cfg.sidebar_blur ? 1 : 0, ui_is_composited(ui) ? 1 : 0,
                 ui->cfg.terminal ? 1 : 0);
    ui_reload_css(ui);
    ui_update_blur_region(ui);
    if (ui->view) {
        atx_file_view_set_density(ATX_FILE_VIEW(ui->view), ui->cfg.density);
        atx_file_view_refresh(ATX_FILE_VIEW(ui->view));
    }
    if (ui->terminal) atx_terminal_apply_config(ui->terminal, &ui->cfg);
    ui_apply_sidebar_width(ui);
}

static GtkWidget *ui_build_tabbar(AtxUi *ui) {
    GtkWidget *bar = gtk_header_bar_new();
    ui->headerbar = bar;
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(bar), TRUE);
    gtk_header_bar_set_title(GTK_HEADER_BAR(bar), "");
    gtk_style_context_add_class(gtk_widget_get_style_context(bar),
                                "atex-header");

    GtkWidget *tab = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_style_context_add_class(gtk_widget_get_style_context(tab), "atex-tab");
    ui->tab_btn = gtk_button_new();
    gtk_button_set_relief(GTK_BUTTON(ui->tab_btn), GTK_RELIEF_NONE);
    GtkWidget *tb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    ui->tab_icon = ui_icon_image(ui, "user-home-symbolic", 16);
    ui->tab_label = gtk_label_new("Home");
    gtk_box_pack_start(GTK_BOX(tb), ui->tab_icon, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(tb), ui->tab_label, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(ui->tab_btn), tb);
    gtk_widget_set_tooltip_text(ui->tab_btn, "Edit location (Ctrl+L)");
    g_signal_connect(ui->tab_btn, "clicked", G_CALLBACK(ui_location_edit), ui);
    GtkWidget *close = gtk_button_new_from_icon_name("window-close-symbolic",
                                                     GTK_ICON_SIZE_MENU);
    gtk_button_set_relief(GTK_BUTTON(close), GTK_RELIEF_NONE);
    gtk_style_context_add_class(gtk_widget_get_style_context(close),
                                "atex-tab-close");
    gtk_widget_set_tooltip_text(close, "Close window");
    g_signal_connect(close, "clicked", G_CALLBACK(ui_tab_close), ui);
    gtk_box_pack_start(GTK_BOX(tab), ui->tab_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(tab), close, FALSE, FALSE, 0);

    ui->add_btn = gtk_button_new_from_icon_name("list-add-symbolic",
                                                GTK_ICON_SIZE_MENU);
    gtk_button_set_relief(GTK_BUTTON(ui->add_btn), GTK_RELIEF_NONE);
    gtk_widget_set_tooltip_text(ui->add_btn, "New window");
    g_signal_connect(ui->add_btn, "clicked", G_CALLBACK(ui_new_window), ui);

    gtk_header_bar_pack_start(GTK_HEADER_BAR(bar), tab);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(bar), ui->add_btn);
    return bar;
}

static gboolean ui_window_size_allocate(GtkWidget *widget,
                                        GdkRectangle *allocation, gpointer data) {
    (void)widget;
    (void)allocation;
    ui_update_blur_region(data);
    return FALSE;
}

static void ui_build_window(AtxUi *ui) {
    ui_install_css(ui);
    ui->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_style_context_add_class(gtk_widget_get_style_context(ui->window),
                                "atex-window");
    {
        GdkScreen *scr = gtk_widget_get_screen(ui->window);
        if (scr && gdk_screen_is_composited(scr)) {
            GdkVisual *visual = gdk_screen_get_rgba_visual(scr);
            if (visual) {
                gtk_widget_set_visual(ui->window, visual);
                gtk_widget_set_app_paintable(ui->window, TRUE);
            }
        }
    }
    gtk_window_set_default_size(GTK_WINDOW(ui->window), 1160, 740);
    gtk_window_set_title(GTK_WINDOW(ui->window), "ATEX");
    g_signal_connect(ui->window, "destroy",
                     G_CALLBACK(ui_on_window_destroy), ui);
    g_signal_connect(ui->window, "key-press-event", G_CALLBACK(ui_key_press), ui);
    g_signal_connect(ui->window, "focus-in-event",
                     G_CALLBACK(ui_window_focus_in), ui);
    gtk_window_set_titlebar(GTK_WINDOW(ui->window), ui_build_tabbar(ui));

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(ui->window), vbox);

    /* Row 2: navigation arrows + breadcrumb address bar + search */
    GtkWidget *nav = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    ui->navrow = nav;
    gtk_style_context_add_class(gtk_widget_get_style_context(nav),
                                "atex-navrow");
    ui->back_btn = ui_icon_button("go-previous-symbolic", "<", "Back (Alt+Left)");
    ui->fwd_btn = ui_icon_button("go-next-symbolic", ">", "Forward (Alt+Right)");
    ui->up_btn = ui_icon_button("go-up-symbolic", "^", "Up (Alt+Up)");
    ui->refresh_btn = ui_icon_button("view-refresh-symbolic", "R", "Refresh (F5)");
    g_signal_connect(ui->back_btn, "clicked", G_CALLBACK(ui_nav_back), ui);
    g_signal_connect(ui->fwd_btn, "clicked", G_CALLBACK(ui_nav_forward), ui);
    g_signal_connect(ui->up_btn, "clicked", G_CALLBACK(ui_nav_up), ui);
    g_signal_connect(ui->refresh_btn, "clicked", G_CALLBACK(ui_refresh), ui);
    gtk_box_pack_start(GTK_BOX(nav), ui->back_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(nav), ui->fwd_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(nav), ui->up_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(nav), ui->refresh_btn, FALSE, FALSE, 0);

    GtkWidget *addr_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_widget_set_hexpand(addr_box, TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(addr_box),
                                "atex-addr");
    GtkWidget *addr_overlay = gtk_overlay_new();
    gtk_widget_set_hexpand(addr_overlay, TRUE);
    ui->crumb_scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(ui->crumb_scroll),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
    gtk_widget_set_size_request(ui->crumb_scroll, -1, 30);
    ui->crumb_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_container_set_border_width(GTK_CONTAINER(ui->crumb_box), 2);
    gtk_container_add(GTK_CONTAINER(ui->crumb_scroll), ui->crumb_box);
    gtk_container_add(GTK_CONTAINER(addr_overlay), ui->crumb_scroll);
    ui->loc_entry = gtk_entry_new();
    gtk_widget_set_no_show_all(ui->loc_entry, TRUE);
    gtk_widget_set_visible(ui->loc_entry, FALSE);
    gtk_widget_set_hexpand(ui->loc_entry, TRUE);
    g_signal_connect(ui->loc_entry, "activate",
                     G_CALLBACK(ui_location_submit), ui);
    g_signal_connect(ui->loc_entry, "key-press-event",
                     G_CALLBACK(ui_location_key), ui);
    g_signal_connect(ui->loc_entry, "changed",
                     G_CALLBACK(ui_location_changed), ui);
    gtk_overlay_add_overlay(GTK_OVERLAY(addr_overlay), ui->loc_entry);
    ui_loc_build_suggest(ui);
    gtk_box_pack_start(GTK_BOX(addr_box), addr_overlay, TRUE, TRUE, 0);
    gtk_widget_add_events(ui->crumb_scroll, GDK_BUTTON_PRESS_MASK);
    g_signal_connect(ui->crumb_scroll, "button-press-event",
                     G_CALLBACK(ui_addr_bar_press), ui);
    gtk_widget_add_events(ui->crumb_box, GDK_BUTTON_PRESS_MASK);
    g_signal_connect(ui->crumb_box, "button-press-event",
                     G_CALLBACK(ui_addr_bar_press), ui);
    gtk_widget_add_events(addr_box, GDK_BUTTON_PRESS_MASK);
    g_signal_connect(addr_box, "button-press-event",
                     G_CALLBACK(ui_addr_bar_press), ui);
    ui->loc_button = ui_icon_button("document-edit-symbolic", "/",
                                    "Edit location (Ctrl+L)");
    g_signal_connect(ui->loc_button, "clicked", G_CALLBACK(ui_location_edit), ui);
    gtk_box_pack_start(GTK_BOX(addr_box), ui->loc_button, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(nav), addr_box, TRUE, TRUE, 4);

    ui->search_entry = gtk_search_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(ui->search_entry), "Search Home");
    gtk_style_context_add_class(gtk_widget_get_style_context(ui->search_entry),
                                "atex-search");
    gtk_widget_set_size_request(ui->search_entry, 220, -1);
    gtk_widget_set_tooltip_text(
        ui->search_entry,
        "Filter names in the current folder (Ctrl+F); press Enter to search "
        "recursively");
    g_signal_connect(ui->search_entry, "changed",
                     G_CALLBACK(ui_filter_changed), ui);
    g_signal_connect(ui->search_entry, "activate",
                     G_CALLBACK(ui_search_activate), ui);
    g_signal_connect(ui->search_entry, "stop-search",
                     G_CALLBACK(ui_search_stop_signal), ui);
    gtk_box_pack_start(GTK_BOX(nav), ui->search_entry, FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(vbox), nav, FALSE, FALSE, 0);

    /* Row 3: command bar */
    GtkWidget *cmd = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    ui->cmdbar = cmd;
    gtk_style_context_add_class(gtk_widget_get_style_context(cmd),
                                "atex-cmdbar");

    GtkWidget *new_menu = gtk_menu_new();
    ui_menu_add(new_menu, "New folder", G_CALLBACK(ui_new_folder), ui);
    ui_menu_add(new_menu, "New file", G_CALLBACK(ui_new_file), ui);
    gtk_widget_show_all(new_menu);
    ui->new_btn = ui_menu_button("list-add-symbolic", "New", new_menu);
    gtk_box_pack_start(GTK_BOX(cmd), ui->new_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(cmd), gtk_separator_new(GTK_ORIENTATION_VERTICAL),
                       FALSE, FALSE, 2);

    ui->cut_btn = ui_icon_button("edit-cut-symbolic", "Cut", "Cut (Ctrl+X)");
    ui->copy_btn = ui_icon_button("edit-copy-symbolic", "Copy", "Copy (Ctrl+C)");
    ui->paste_btn = ui_icon_button("edit-paste-symbolic", "Paste", "Paste (Ctrl+V)");
    ui->rename_btn = ui_icon_button("document-edit-symbolic", "Rename",
                                    "Rename (F2)");
    ui->delete_btn = ui_icon_button("user-trash-symbolic", "Delete",
                                    "Move to Trash (Delete); Shift+Delete to delete permanently");
    g_signal_connect(ui->cut_btn, "clicked", G_CALLBACK(ui_cut_clicked), ui);
    g_signal_connect(ui->copy_btn, "clicked", G_CALLBACK(ui_copy_clicked), ui);
    g_signal_connect(ui->paste_btn, "clicked", G_CALLBACK(ui_paste), ui);
    g_signal_connect(ui->rename_btn, "clicked", G_CALLBACK(ui_rename_selected), ui);
    g_signal_connect(ui->delete_btn, "clicked", G_CALLBACK(ui_delete_clicked), ui);
    gtk_box_pack_start(GTK_BOX(cmd), ui->cut_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(cmd), ui->copy_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(cmd), ui->paste_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(cmd), ui->rename_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(cmd), ui->delete_btn, FALSE, FALSE, 0);
    ui->empty_trash_btn = ui_icon_button(
        "edit-clear-all-symbolic", "Empty Trash",
        "Permanently delete everything in Trash");
    gtk_widget_set_no_show_all(ui->empty_trash_btn, TRUE);
    gtk_widget_set_visible(ui->empty_trash_btn, FALSE);
    g_signal_connect(ui->empty_trash_btn, "clicked",
                     G_CALLBACK(ui_empty_trash_clicked), ui);
    gtk_box_pack_start(GTK_BOX(cmd), ui->empty_trash_btn, FALSE, FALSE, 0);

    GtkWidget *extract_menu = gtk_menu_new();
    static const char *const extract_labels[3] = {
        "Extract Here", "Extract to Folder", "Extract to\xe2\x80\xa6"
    };
    for (int i = 0; i < 3; i++) {
        GtkWidget *it = gtk_menu_item_new_with_label(extract_labels[i]);
        g_object_set_data(G_OBJECT(it), "atx-extract", GINT_TO_POINTER(i));
        g_signal_connect(it, "activate", G_CALLBACK(ui_toolbar_extract), ui);
        gtk_menu_shell_append(GTK_MENU_SHELL(extract_menu), it);
    }
    gtk_widget_show_all(extract_menu);
    ui->extract_btn = ui_menu_button("archive-extract-symbolic", "Extract",
                                     extract_menu);
    gtk_widget_set_tooltip_text(ui->extract_btn,
                                "Extract the selected archive");
    gtk_widget_set_sensitive(ui->extract_btn, FALSE);
    gtk_box_pack_start(GTK_BOX(cmd), ui->extract_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(cmd), gtk_separator_new(GTK_ORIENTATION_VERTICAL),
                       FALSE, FALSE, 2);

    GtkWidget *sort_menu = gtk_menu_new();
    static const struct {
        const char *label;
        int key;
    } sort_items[4] = {
        {"Name", ATX_SORT_NAME},
        {"Date modified", ATX_SORT_MODIFIED},
        {"Type", ATX_SORT_TYPE},
        {"Size", ATX_SORT_SIZE},
    };
    for (int i = 0; i < 4; i++) {
        GtkWidget *it = gtk_menu_item_new_with_label(sort_items[i].label);
        g_object_set_data(G_OBJECT(it), "atx-key",
                          GINT_TO_POINTER(sort_items[i].key));
        g_signal_connect(it, "activate", G_CALLBACK(ui_sort_item), ui);
        gtk_menu_shell_append(GTK_MENU_SHELL(sort_menu), it);
    }
    gtk_widget_show_all(sort_menu);
    ui->sort_btn = ui_menu_button("view-sort-ascending-symbolic", "Sort",
                                  sort_menu);
    gtk_box_pack_start(GTK_BOX(cmd), ui->sort_btn, FALSE, FALSE, 0);

    GtkWidget *view_menu = gtk_menu_new();
    GSList *group = NULL;
    static const char *vlabels[3] = {"Details", "List", "Grid"};
    for (int i = 0; i < 3; i++) {
        GtkWidget *it = gtk_radio_menu_item_new_with_label(group, vlabels[i]);
        group = gtk_radio_menu_item_get_group(GTK_RADIO_MENU_ITEM(it));
        g_object_set_data(G_OBJECT(it), "atx-mode", GINT_TO_POINTER(i));
        gtk_menu_shell_append(GTK_MENU_SHELL(view_menu), it);
        ui->view_btns[i] = it;
    }
    gtk_check_menu_item_set_active(
        GTK_CHECK_MENU_ITEM(ui->view_btns[(int)ui->cfg.view]), TRUE);
    for (int i = 0; i < 3; i++)
        g_signal_connect(ui->view_btns[i], "toggled",
                         G_CALLBACK(ui_view_menu_toggled), ui);
    gtk_widget_show_all(view_menu);
    ui->view_btn = ui_menu_button("view-grid-symbolic", "View", view_menu);
    gtk_box_pack_start(GTK_BOX(cmd), ui->view_btn, FALSE, FALSE, 0);

    GtkWidget *filter_menu = gtk_menu_new();
    ui->hidden_item = gtk_check_menu_item_new_with_label("Show hidden files");
    gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(ui->hidden_item),
                                   ui->cfg.show_hidden);
    g_signal_connect(ui->hidden_item, "toggled",
                     G_CALLBACK(ui_hidden_menu_toggled), ui);
    gtk_menu_shell_append(GTK_MENU_SHELL(filter_menu), ui->hidden_item);
    ui_menu_sep(filter_menu);
    ui_menu_add(filter_menu, "Clear filter", G_CALLBACK(ui_filter_clear_item),
                ui);
    gtk_widget_show_all(filter_menu);
    ui->filter_btn = ui_menu_button("view-filter-symbolic", "Filter",
                                    filter_menu);
    gtk_box_pack_start(GTK_BOX(cmd), ui->filter_btn, FALSE, FALSE, 0);

    ui->hidden_btn = gtk_toggle_button_new();
    {
        GtkWidget *hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
        GtkIconTheme *theme = gtk_icon_theme_get_default();
        if (theme &&
            gtk_icon_theme_has_icon(theme, "view-reveal-symbolic"))
            gtk_box_pack_start(GTK_BOX(hb),
                               gtk_image_new_from_icon_name(
                                   "view-reveal-symbolic", GTK_ICON_SIZE_MENU),
                               FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(hb), gtk_label_new("Hidden"), FALSE, FALSE,
                           0);
        gtk_widget_show_all(hb);
        gtk_container_add(GTK_CONTAINER(ui->hidden_btn), hb);
    }
    gtk_button_set_relief(GTK_BUTTON(ui->hidden_btn), GTK_RELIEF_NONE);
    gtk_widget_set_tooltip_text(ui->hidden_btn, "Show hidden files");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui->hidden_btn),
                                 ui->cfg.show_hidden);
    g_signal_connect(ui->hidden_btn, "toggled",
                     G_CALLBACK(ui_hidden_btn_toggled), ui);
    gtk_box_pack_start(GTK_BOX(cmd), ui->hidden_btn, FALSE, FALSE, 0);

    ui->term_btn = gtk_toggle_button_new();
    {
        GtkWidget *tb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
        GtkIconTheme *theme = gtk_icon_theme_get_default();
        const char *icon = NULL;
        if (theme && gtk_icon_theme_has_icon(
                         theme, "utilities-terminal-symbolic"))
            icon = "utilities-terminal-symbolic";
        else if (theme &&
                 gtk_icon_theme_has_icon(theme, "utilities-terminal"))
            icon = "utilities-terminal";
        if (icon)
            gtk_box_pack_start(GTK_BOX(tb),
                               gtk_image_new_from_icon_name(
                                   icon, GTK_ICON_SIZE_MENU),
                               FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(tb), gtk_label_new("Terminal"), FALSE,
                           FALSE, 0);
        gtk_widget_show_all(tb);
        gtk_container_add(GTK_CONTAINER(ui->term_btn), tb);
    }
    gtk_button_set_relief(GTK_BUTTON(ui->term_btn), GTK_RELIEF_NONE);
    gtk_widget_set_tooltip_text(
        ui->term_btn, "Show/hide embedded terminal (Ctrl+Shift+T)");
    if (!atx_terminal_available()) gtk_widget_set_sensitive(ui->term_btn, FALSE);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui->term_btn),
                                 ui->cfg.terminal && atx_terminal_available());
    g_signal_connect(ui->term_btn, "toggled",
                     G_CALLBACK(ui_terminal_btn_toggled), ui);
    gtk_box_pack_start(GTK_BOX(cmd), ui->term_btn, FALSE, FALSE, 0);

    GtkWidget *more_menu = gtk_menu_new();
    ui_menu_add(more_menu, "Edit location", G_CALLBACK(ui_more_edit_location),
                ui);
    ui_menu_add(more_menu, "Refresh", G_CALLBACK(ui_more_refresh), ui);
    ui_menu_add(more_menu, "Reset Sidebar", G_CALLBACK(ui_more_reset_sidebar),
                ui);
    ui_menu_add(more_menu, "New window", G_CALLBACK(ui_more_new_window), ui);
    ui_menu_add(more_menu, "Open as Administrator",
                G_CALLBACK(ui_more_open_admin), ui);
    ui_menu_add(more_menu, "Properties", G_CALLBACK(ui_more_properties), ui);
    ui->term_item = gtk_check_menu_item_new_with_label("Show terminal panel");
    gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(ui->term_item),
                                   ui->cfg.terminal &&
                                       atx_terminal_available());
    if (!atx_terminal_available()) gtk_widget_set_sensitive(ui->term_item, FALSE);
    g_signal_connect(ui->term_item, "toggled",
                     G_CALLBACK(ui_terminal_menu_toggled), ui);
    gtk_menu_shell_append(GTK_MENU_SHELL(more_menu), ui->term_item);
    ui_menu_add(more_menu, "Settings", G_CALLBACK(ui_settings_open), ui);
    ui_menu_sep(more_menu);
    ui_menu_add(more_menu, "About ATEX", G_CALLBACK(ui_more_about), ui);
    gtk_widget_show_all(more_menu);
    ui->more_btn = ui_menu_button("view-more-symbolic", NULL, more_menu);
    gtk_box_pack_start(GTK_BOX(cmd), ui->more_btn, FALSE, FALSE, 0);

    ui->details_btn = gtk_button_new();
    {
        GtkWidget *db = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
        GtkIconTheme *theme = gtk_icon_theme_get_default();
        if (theme &&
            gtk_icon_theme_has_icon(theme, "view-list-symbolic")) {
            gtk_box_pack_start(GTK_BOX(db),
                               gtk_image_new_from_icon_name(
                                   "view-list-symbolic", GTK_ICON_SIZE_MENU),
                               FALSE, FALSE, 0);
        }
        gtk_box_pack_start(GTK_BOX(db), gtk_label_new("Details"), FALSE,
                           FALSE, 0);
        gtk_container_add(GTK_CONTAINER(ui->details_btn), db);
    }
    gtk_button_set_relief(GTK_BUTTON(ui->details_btn), GTK_RELIEF_NONE);
    gtk_widget_set_tooltip_text(ui->details_btn, "Details view");
    g_signal_connect(ui->details_btn, "clicked", G_CALLBACK(ui_details_clicked),
                     ui);
    gtk_box_pack_end(GTK_BOX(cmd), ui->details_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), cmd, FALSE, FALSE, 0);

    /* Main paned: sidebar + file view */
    GtkWidget *paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_vexpand(paned, TRUE);
    ui_build_sidebar(ui);
    GtkWidget *sidebar_scroll = g_object_get_data(G_OBJECT(ui->sidebar), "atx-scroll");
    gtk_paned_pack1(GTK_PANED(paned), sidebar_scroll, FALSE, FALSE);

    ui->view = atx_file_view_new();
    atx_file_view_set_descriptions(ATX_FILE_VIEW(ui->view), &ui->desc);
    atx_file_view_set_pins(ATX_FILE_VIEW(ui->view), &ui->pins);
    atx_file_view_set_favorites(ATX_FILE_VIEW(ui->view), &ui->fav);
    atx_file_view_set_recent(ATX_FILE_VIEW(ui->view), &ui->recent);
    atx_file_view_set_home_dir(ATX_FILE_VIEW(ui->view), ui->dirs.home);
    g_signal_connect(ui->view, "activate", G_CALLBACK(ui_on_activate), ui);
    g_signal_connect(ui->view, "extra-context-menu",
                     G_CALLBACK(ui_on_extra_context_menu), ui);
    g_signal_connect(ui->view, "pin-clicked", G_CALLBACK(ui_on_pin_clicked),
                     ui);
    g_signal_connect(ui->view, "selection-changed",
                     G_CALLBACK(ui_on_selection_changed), ui);
    g_signal_connect(ui->view, "sort-changed", G_CALLBACK(ui_on_sort_changed), ui);
    g_signal_connect(ui->view, "context-menu", G_CALLBACK(ui_on_context_menu), ui);
    g_signal_connect(ui->view, "rename-committed",
                     G_CALLBACK(ui_on_rename_committed), ui);
    g_signal_connect(ui->view, "paths-dropped",
                     G_CALLBACK(ui_on_paths_dropped), ui);
    gtk_paned_pack2(GTK_PANED(paned), ui->view, TRUE, FALSE);
    gtk_paned_set_position(GTK_PANED(paned), 214);
    ui->paned = paned;
    ui_apply_sidebar_width(ui);
    GtkWidget *content_overlay = gtk_overlay_new();
    ui->content_overlay = content_overlay;
    gtk_widget_set_vexpand(content_overlay, TRUE);
    gtk_container_add(GTK_CONTAINER(content_overlay), paned);
    ui_build_preview(ui);
    gtk_overlay_add_overlay(GTK_OVERLAY(content_overlay), ui->preview_revealer);
    gtk_box_pack_start(GTK_BOX(vbox), content_overlay, TRUE, TRUE, 0);

    /* Embedded terminal panel (created on demand, hidden by default) */
    ui->term_revealer = gtk_revealer_new();
    gtk_revealer_set_transition_type(GTK_REVEALER(ui->term_revealer),
                                     GTK_REVEALER_TRANSITION_TYPE_SLIDE_UP);
    gtk_revealer_set_transition_duration(GTK_REVEALER(ui->term_revealer), 140);
    gtk_revealer_set_reveal_child(GTK_REVEALER(ui->term_revealer), FALSE);
    /* Explicitly opt out of vertical expansion: GtkRevealer otherwise
     * inherits vexpand from its child and GtkBox centres the panel in the
     * leftover space, leaving gaps above and below it. */
    gtk_widget_set_vexpand(ui->term_revealer, FALSE);
    g_signal_connect(ui->term_revealer, "notify::child-revealed",
                     G_CALLBACK(ui_terminal_revealed_changed), ui);
    GtkWidget *term_panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(term_panel),
                                "atex-terminal-panel");
    gtk_widget_set_size_request(term_panel, -1, 230);
    GtkWidget *term_header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_style_context_add_class(gtk_widget_get_style_context(term_header),
                                "atex-terminal-header");
    GtkWidget *term_label = gtk_label_new("Terminal");
    gtk_box_pack_start(GTK_BOX(term_header), term_label, FALSE, FALSE, 0);
    ui->term_path = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(ui->term_path),
                                "atex-terminal-path");
    gtk_label_set_ellipsize(GTK_LABEL(ui->term_path), PANGO_ELLIPSIZE_MIDDLE);
    gtk_widget_set_hexpand(ui->term_path, TRUE);
    gtk_widget_set_halign(ui->term_path, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(term_header), ui->term_path, TRUE, TRUE, 0);
    GtkWidget *term_restart =
        ui_icon_button("view-refresh-symbolic", "Restart", "Restart shell");
    g_signal_connect(term_restart, "clicked",
                     G_CALLBACK(ui_terminal_restart_clicked), ui);
    GtkWidget *term_close =
        ui_icon_button("window-close-symbolic", "Hide", "Hide terminal");
    g_signal_connect(term_close, "clicked",
                     G_CALLBACK(ui_terminal_close_clicked), ui);
    gtk_box_pack_end(GTK_BOX(term_header), term_close, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(term_header), term_restart, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(term_panel), term_header, FALSE, FALSE, 0);
    ui->term_holder = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_vexpand(ui->term_holder, TRUE);
    gtk_box_pack_start(GTK_BOX(term_panel), ui->term_holder, TRUE, TRUE, 0);
    gtk_widget_show_all(term_panel);
    gtk_container_add(GTK_CONTAINER(ui->term_revealer), term_panel);
    gtk_widget_set_no_show_all(ui->term_revealer, TRUE);
    gtk_box_pack_start(GTK_BOX(vbox), ui->term_revealer, FALSE, FALSE, 0);

    /* Status bar */
    GtkWidget *status = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_style_context_add_class(gtk_widget_get_style_context(status),
                                "atex-status");
    ui->status_left = gtk_label_new("Ready");
    gtk_widget_set_halign(ui->status_left, GTK_ALIGN_START);
    ui->status_right = gtk_label_new("");
    gtk_widget_set_halign(ui->status_right, GTK_ALIGN_END);
    gtk_widget_set_hexpand(ui->status_right, TRUE);
    gtk_label_set_ellipsize(GTK_LABEL(ui->status_right), PANGO_ELLIPSIZE_END);
    gtk_style_context_add_class(gtk_widget_get_style_context(ui->status_right),
                                "dim-label");
    ui->status_atfind = gtk_label_new("atfind: scan");
    gtk_style_context_add_class(gtk_widget_get_style_context(ui->status_atfind),
                                "dim-label");
    gtk_widget_set_tooltip_text(
        ui->status_atfind, "ATLAS constellation status and search backend");
    ui->status_spinner = gtk_spinner_new();
    gtk_widget_set_no_show_all(ui->status_spinner, TRUE);
    gtk_widget_set_visible(ui->status_spinner, FALSE);
    gtk_widget_set_size_request(ui->status_spinner, 16, 16);
    gtk_widget_set_tooltip_text(ui->status_spinner, "Loading folder");
    gtk_box_pack_start(GTK_BOX(status), ui->status_spinner, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(status), ui->status_left, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(status), ui->status_right, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(status), ui->status_atfind, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(vbox), status, FALSE, FALSE, 0);

    atx_file_view_set_icon_size(ATX_FILE_VIEW(ui->view), ui->cfg.icon_size);
    atx_file_view_set_density(ATX_FILE_VIEW(ui->view), ui->cfg.density);
    atx_file_view_set_view_mode(ATX_FILE_VIEW(ui->view), ui->cfg.view);
    atx_file_view_set_sort(ATX_FILE_VIEW(ui->view), ui->cfg.sort_key,
                           ui->cfg.sort_descending);
    g_signal_connect(ui->window, "size-allocate",
                     G_CALLBACK(ui_window_size_allocate), ui);
    gtk_widget_show_all(ui->window);
    gtk_widget_set_visible(ui->loc_entry, FALSE);
    ui_update_blur_region(ui);
    ui_update_atfind_indicator(ui);
}


static void ui_runtime_stop(AtxUi *ui) {
    if (!ui) return;
    ui->destroying = true;
    ui->scan_gen++;
    ui->preview_gen++;
    ui->fullscreen_gen++;
    ui->paste_gen++;
    ui->paste_busy = false;
    ui_search_stop(ui, false);
    if (ui->status_idle) {
        g_source_remove(ui->status_idle);
        ui->status_idle = 0;
    }
    if (ui->term_hide_idle) {
        g_source_remove(ui->term_hide_idle);
        ui->term_hide_idle = 0;
    }
    ui_terminal_destroy(ui);
    if (ui->sb_idle) {
        g_source_remove(ui->sb_idle);
        ui->sb_idle = 0;
    }
    ui_preview_timer_stop(ui);
    ui_watch_stop(ui);
    if (ui->preview_fullscreen) {
        GtkWidget *fw = ui->preview_fullscreen;
        ui->preview_fullscreen = NULL;
        ui->preview_fs_area = NULL;
        gtk_widget_destroy(fw);
    }
    ui->preview_image = NULL;
    ui->preview_meta_grid = NULL;
    ui->preview_title = NULL;
    ui->preview_revealer = NULL;
    ui->preview_panel = NULL;
    ui->status_spinner = NULL;
    ui->status_left = NULL;
    ui->status_right = NULL;
    ui->status_atfind = NULL;
    ui->term_revealer = NULL;
    ui->term_holder = NULL;
    ui->term_widget = NULL;
    ui->term_path = NULL;
    ui->term_btn = NULL;
    ui->term_item = NULL;
    ui->settings_terminal_check = NULL;
    ui->settings_editor_combo = NULL;
    ui->settings_terminal_combo = NULL;
    ui->terminal = NULL;
    ui->view = NULL;
    ui->window = NULL;
    ui->search_entry = NULL;
    ui->content_overlay = NULL;
}

static gboolean ui_on_window_destroy(GtkWidget *widget, gpointer data) {
    (void)widget;
    AtxUi *ui = data;
    atx_ui_debug("window destroyed");
    ui_runtime_stop(ui);
    gtk_main_quit();
    return FALSE;
}

static void ui_cleanup(AtxUi *ui) {
    if (!ui) return;
    ui_runtime_stop(ui);
    ui_clear_clipboard(ui);
    g_clear_pointer(&ui->preview_pixbuf, g_object_unref);
    g_clear_pointer(&ui->preview_path, g_free);
    g_clear_pointer(&ui->preview_error, g_free);
    g_clear_object(&ui->preview_hand_cursor);
    g_clear_pointer(&ui->sb_pending_dest, g_free);
    g_clear_pointer(&ui->ctx_target, g_free);
    g_clear_pointer(&ui->pending_select_path, g_free);
    g_clear_pointer(&ui->search_query, g_free);
    g_clear_pointer(&ui->search_root, g_free);
    g_clear_object(&ui->search_cancel);
    atx_pin_free(&ui->pins);
    atx_fav_free(&ui->fav);
    atx_recent_free(&ui->recent);
    atx_sidebar_free(&ui->sb_layout);
    atx_desc_free(&ui->desc);
    if (ui->theme_icons) g_hash_table_destroy(ui->theme_icons);
    atx_places_free(&ui->places);
    atx_nav_free(&ui->nav);
    atx_dirs_free(&ui->dirs);
    g_free(ui);
}

int atx_ui_run(int argc, char **argv, const char *start_path) {
    atx_ui_debug("gtk_init argc=%d", argc);
    gtk_init(&argc, &argv);
    gtk_window_set_default_icon_name("atex");
    AtxUi *ui = g_new0(AtxUi, 1);
    AtxError err;
    atx_error_clear(&err);
    if (atx_dirs_init(&ui->dirs, &err) != 0) {
        atx_ui_debug("dirs init failed: %s",
                     err.message[0] ? err.message : "error");
        ui_show_message(NULL, GTK_MESSAGE_ERROR, "ATEX",
                        err.message[0] ? err.message : "Cannot resolve home directory");
        g_free(ui);
        return 1;
    }
    atx_ui_debug("dirs: home=%s config=%s data=%s cache=%s",
                 ui->dirs.home ? ui->dirs.home : "(null)",
                 ui->dirs.config_home ? ui->dirs.config_home : "(null)",
                 ui->dirs.data_home ? ui->dirs.data_home : "(null)",
                 ui->dirs.cache_home ? ui->dirs.cache_home : "(null)");
    atx_error_clear(&err);
    if (atx_config_load(&ui->cfg, &ui->dirs, &err) != 0) {
        atx_ui_debug("config load failed (%s); using defaults",
                     err.message[0] ? err.message : "missing");
        atx_config_init(&ui->cfg);
        atx_error_clear(&err);
    } else {
        atx_ui_debug("config loaded: theme=%s view=%d density=%d "
                     "sidebar=%d icon=%d hidden=%d watch=%d terminal=%d",
                     ui->cfg.theme[0] ? ui->cfg.theme : "system",
                     (int)ui->cfg.view, (int)ui->cfg.density,
                     ui->cfg.sidebar_width, ui->cfg.icon_size,
                     ui->cfg.show_hidden ? 1 : 0, ui->cfg.watch ? 1 : 0,
                     ui->cfg.terminal ? 1 : 0);
    }
    if (atx_portal_attach(&ui->dirs, &ui->cfg) == 0)
        atx_ui_debug("portal: attached");
    else
        atx_ui_debug("portal: not available");
    atx_desc_init(&ui->desc);
    if (atx_desc_load(&ui->desc, &ui->dirs, &err) != 0) {
        atx_desc_free(&ui->desc);
        atx_desc_init(&ui->desc);
        atx_error_clear(&err);
    }
    atx_pin_init(&ui->pins);
    if (atx_pin_load(&ui->pins, &ui->dirs, &err) != 0) {
        atx_pin_free(&ui->pins);
        atx_pin_init(&ui->pins);
        atx_error_clear(&err);
    }
    atx_fav_init(&ui->fav);
    if (atx_fav_load(&ui->fav, &ui->dirs, &err) != 0) {
        atx_fav_free(&ui->fav);
        atx_fav_init(&ui->fav);
        atx_error_clear(&err);
    }
    atx_recent_init(&ui->recent);
    if (atx_recent_load(&ui->recent, &ui->dirs, &err) != 0) {
        atx_recent_free(&ui->recent);
        atx_recent_init(&ui->recent);
        atx_error_clear(&err);
    }
    atx_sidebar_init(&ui->sb_layout);
    if (atx_sidebar_load(&ui->sb_layout, &ui->dirs, &err) != 0) {
        atx_sidebar_free(&ui->sb_layout);
        atx_sidebar_init(&ui->sb_layout);
        atx_error_clear(&err);
    }
    atx_nav_init(&ui->nav, ui->dirs.home);
    atx_error_clear(&err);
    if (atx_places_build(&ui->dirs, &ui->places, &err) != 0) {
        atx_places_free(&ui->places);
        memset(&ui->places, 0, sizeof ui->places);
        atx_error_clear(&err);
    }
    atx_ui_debug("building window");
    ui_build_window(ui);

    char *initial = NULL;
    if (start_path && start_path[0]) {
        initial = g_strdup(start_path);
    } else {
        size_t cap = 256;
        for (;;) {
            char *buf = g_malloc(cap);
            if (getcwd(buf, cap)) {
                initial = buf;
                break;
            }
            g_free(buf);
            if (errno != ERANGE || cap > (size_t)1 << 20) {
                initial = g_strdup(ui->dirs.home);
                break;
            }
            cap *= 2;
        }
    }
    if (initial && initial[0]) ui_navigate_at(ui, initial);
    else if (ui->dirs.home) ui_navigate_at(ui, ui->dirs.home);
    g_free(initial);
    if (!ui->nav.current) {
        /* Final fallback: root. */
        ui_navigate_at(ui, "/");
    }
    if (ui->cfg.terminal) {
        if (atx_terminal_available())
            ui_terminal_set_visible(ui, true, ui->nav.current, false);
        else {
            atx_ui_debug("terminal: config enabled but libvterm unavailable");
            ui->cfg.terminal = false;
            ui_terminal_sync_controls(ui);
        }
    }
    atx_ui_debug("entering main loop");
    gtk_widget_grab_focus(ui->view);
    gtk_main();
    atx_ui_debug("main loop exited");
    atx_portal_detach();
    /* Cleanup after main loop exits; window already destroyed. */
    ui_cleanup(ui);
    return 0;
}
