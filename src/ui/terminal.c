#define _GNU_SOURCE
#include "ui/terminal.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pty.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cairo.h>
#include <gdk/gdkkeysyms.h>
#include <pango/pangocairo.h>

#ifndef ATX_HAVE_VTERM
#define ATX_HAVE_VTERM 0
#endif

#if ATX_HAVE_VTERM
#include <vterm.h>

#define TERM_PAD 6
#define TERM_SCROLLBACK 256
#define TERM_FONT "Monospace 10"

typedef struct {
    VTermScreenCell *cells;
    int cols;
} TermLine;

struct AtxTerminal {
    VTerm *vt;
    VTermScreen *screen;
    GtkWidget *widget;
    PangoFontDescription *font;
    double cell_w, cell_h, baseline;
    int rows, cols;
    int pty_fd;
    GPid pid;
    GIOChannel *io;
    guint io_watch;
    guint out_watch;
    guint child_watch;
    GByteArray *outbuf;
    bool closing;
    bool exited;
    int exit_status;
    bool cursor_visible;
    bool altscreen;
    bool mouse_mode;
    bool focused;
    char *cwd;
    char *title;

    TermLine **hist;
    int hist_cap;
    int hist_count;
    int hist_start;
    int scroll_offset;
    VTermScreenCell *rowbuf;

    bool sel_active;
    bool sel_dragging;
    long sel_r1, sel_r2;
    int sel_c1, sel_c2;

    double bg_r, bg_g, bg_b;
    double fg_r, fg_g, fg_b;
    double cursor_r, cursor_g, cursor_b;

    AtxTerminalExitFn exit_cb;
    gpointer exit_ud;
};

static void term_redraw(AtxTerminal *t) {
    if (t && t->widget) gtk_widget_queue_draw(t->widget);
}

static void default_cell(VTermScreenCell *c) {
    memset(c, 0, sizeof *c);
    c->chars[0] = ' ';
    c->width = 1;
    c->fg.type = VTERM_COLOR_RGB | VTERM_COLOR_DEFAULT_FG;
    c->bg.type = VTERM_COLOR_RGB | VTERM_COLOR_DEFAULT_BG;
}

/* ---------- colors ---------- */

static bool parse_hex_rgb(const char *hex, double *r, double *g, double *b) {
    if (!hex || hex[0] != '#' || strlen(hex) != 7) return false;
    unsigned int v = 0;
    for (int i = 1; i < 7; i++) {
        char ch = hex[i];
        v <<= 4;
        if (ch >= '0' && ch <= '9') v |= (unsigned int)(ch - '0');
        else if (ch >= 'a' && ch <= 'f') v |= (unsigned int)(ch - 'a' + 10);
        else if (ch >= 'A' && ch <= 'F') v |= (unsigned int)(ch - 'A' + 10);
        else return false;
    }
    *r = ((v >> 16) & 0xff) / 255.0;
    *g = ((v >> 8) & 0xff) / 255.0;
    *b = (v & 0xff) / 255.0;
    return true;
}

static bool lookup_theme_color(AtxTerminal *t, const char *name, double *r,
                               double *g, double *b) {
    if (!t || !t->widget) return false;
    GtkStyleContext *sc = gtk_widget_get_style_context(t->widget);
    GdkRGBA c;
    if (!sc || !gtk_style_context_lookup_color(sc, name, &c)) return false;
    *r = c.red;
    *g = c.green;
    *b = c.blue;
    return true;
}

static VTermColor make_vterm_color(double r, double g, double b) {
    VTermColor c;
    vterm_color_rgb(&c, (uint8_t)CLAMP(r * 255.0 + 0.5, 0, 255),
                    (uint8_t)CLAMP(g * 255.0 + 0.5, 0, 255),
                    (uint8_t)CLAMP(b * 255.0 + 0.5, 0, 255));
    return c;
}

static void term_refresh_colors(AtxTerminal *t, const AtxConfig *cfg) {
    if (!t) return;
    double r = 0, g = 0, b = 0;
    bool ok = false;
    if (cfg && cfg->color_bg[0])
        ok = parse_hex_rgb(cfg->color_bg, &r, &g, &b);
    if (!ok && !lookup_theme_color(t, "atex_bg_color", &r, &g, &b)) {
        r = 0.10; g = 0.12; b = 0.16;
    }
    t->bg_r = r; t->bg_g = g; t->bg_b = b;

    r = 0; g = 0; b = 0; ok = false;
    if (cfg && cfg->color_text[0])
        ok = parse_hex_rgb(cfg->color_text, &r, &g, &b);
    if (!ok && !lookup_theme_color(t, "atex_text_color", &r, &g, &b)) {
        r = 0.92; g = 0.93; b = 0.95;
    }
    t->fg_r = r; t->fg_g = g; t->fg_b = b;

    r = 0; g = 0; b = 0; ok = false;
    if (cfg && cfg->color_accent[0])
        ok = parse_hex_rgb(cfg->color_accent, &r, &g, &b);
    if (!ok && !lookup_theme_color(t, "atex_accent_color", &r, &g, &b)) {
        r = 0.15; g = 0.39; b = 0.92;
    }
    t->cursor_r = r; t->cursor_g = g; t->cursor_b = b;

    if (t->screen) {
        VTermColor fg = make_vterm_color(t->fg_r, t->fg_g, t->fg_b);
        VTermColor bg = make_vterm_color(t->bg_r, t->bg_g, t->bg_b);
        vterm_screen_set_default_colors(t->screen, &fg, &bg);
    }
    if (t->vt) {
        static const char *const pal[16] = {
            "#1b1b1b", "#cc3333", "#2e8b57", "#b58900",
            "#3465a4", "#8e44ad", "#2a9d8f", "#c0c0c0",
            "#555555", "#ef5555", "#4caf50", "#d4a017",
            "#5b8def", "#b06ad6", "#45b8ac", "#ffffff"
        };
        VTermState *state = vterm_obtain_state(t->vt);
        for (int i = 0; i < 16; i++) {
            double pr = 0, pg = 0, pb = 0;
            if (!parse_hex_rgb(pal[i], &pr, &pg, &pb)) continue;
            VTermColor c = make_vterm_color(pr, pg, pb);
            vterm_state_set_palette_color(state, i, &c);
        }
    }
}

/* ---------- pty plumbing ---------- */

static void pty_schedule_write(AtxTerminal *t);

static gboolean term_out_cb(GIOChannel *ch, GIOCondition cond, gpointer data) {
    (void)ch;
    AtxTerminal *t = data;
    if (t->closing || t->pty_fd < 0) {
        t->out_watch = 0;
        return G_SOURCE_REMOVE;
    }
    if (cond & (G_IO_ERR | G_IO_HUP)) {
        g_byte_array_set_size(t->outbuf, 0);
        t->out_watch = 0;
        return G_SOURCE_REMOVE;
    }
    while (t->outbuf->len > 0) {
        ssize_t n = write(t->pty_fd, t->outbuf->data, t->outbuf->len);
        if (n > 0) {
            g_byte_array_remove_range(t->outbuf, 0, (guint)n);
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            break;
        } else {
            g_byte_array_set_size(t->outbuf, 0);
            break;
        }
    }
    if (t->outbuf->len == 0) {
        t->out_watch = 0;
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static void pty_schedule_write(AtxTerminal *t) {
    if (t->closing || t->pty_fd < 0 || t->outbuf->len == 0) return;
    if (!t->io || t->out_watch) return;
    t->out_watch =
        g_io_add_watch(t->io, G_IO_OUT | G_IO_ERR | G_IO_HUP, term_out_cb, t);
}

static void term_output_cb(const char *s, size_t len, void *user) {
    AtxTerminal *t = user;
    if (!t || t->closing || t->pty_fd < 0 || len == 0) return;
    if (t->outbuf->len == 0) {
        ssize_t n = write(t->pty_fd, s, len);
        if (n < 0) {
            if (errno == EINTR) n = 0;
            else if (errno == EAGAIN || errno == EWOULDBLOCK) n = 0;
            else return;
        }
        if ((size_t)n < len) {
            g_byte_array_append(t->outbuf, (const guint8 *)s + n,
                                (guint)(len - (size_t)n));
            pty_schedule_write(t);
        }
    } else {
        g_byte_array_append(t->outbuf, (const guint8 *)s, (guint)len);
        pty_schedule_write(t);
    }
}

/* ---------- scrollback ---------- */

static void history_clear(AtxTerminal *t) {
    if (!t || !t->hist) return;
    for (int i = 0; i < t->hist_cap; i++) {
        if (t->hist[i]) {
            g_free(t->hist[i]->cells);
            g_free(t->hist[i]);
            t->hist[i] = NULL;
        }
    }
    t->hist_count = 0;
    t->hist_start = 0;
    t->scroll_offset = 0;
}

static TermLine *history_at(AtxTerminal *t, long index) {
    if (!t || !t->hist || index < 0 || index >= t->hist_count) return NULL;
    return t->hist[(t->hist_start + (int)index) % t->hist_cap];
}

static void history_push(AtxTerminal *t, int cols,
                         const VTermScreenCell *cells) {
    if (!t || !t->hist || t->hist_cap <= 0 || !cells || cols <= 0) return;
    TermLine *line = g_new0(TermLine, 1);
    line->cols = cols;
    line->cells = g_new(VTermScreenCell, cols);
    for (int i = 0; i < cols; i++) line->cells[i] = cells[i];
    if (t->hist_count < t->hist_cap) {
        t->hist[(t->hist_start + t->hist_count) % t->hist_cap] = line;
        t->hist_count++;
    } else {
        TermLine *old = t->hist[t->hist_start];
        if (old) {
            g_free(old->cells);
            g_free(old);
        }
        t->hist[t->hist_start] = line;
        t->hist_start = (t->hist_start + 1) % t->hist_cap;
        if (t->scroll_offset > 0) {
            t->scroll_offset++;
            if (t->scroll_offset > t->hist_count)
                t->scroll_offset = t->hist_count;
        }
    }
}

/* ---------- libvterm callbacks ---------- */

static int term_damage_cb(VTermRect rect, void *user) {
    (void)rect;
    AtxTerminal *t = user;
    if (t) term_redraw(t);
    return 1;
}

static int term_moverect_cb(VTermRect dest, VTermRect src, void *user) {
    (void)dest;
    (void)src;
    AtxTerminal *t = user;
    if (t) term_redraw(t);
    return 1;
}

static int term_movecursor_cb(VTermPos pos, VTermPos oldpos, int visible,
                              void *user) {
    (void)pos;
    (void)oldpos;
    AtxTerminal *t = user;
    if (!t) return 1;
    if (visible >= 0) t->cursor_visible = visible != 0;
    term_redraw(t);
    return 1;
}

static int term_settermprop_cb(VTermProp prop, VTermValue *val, void *user) {
    AtxTerminal *t = user;
    if (!t || !val) return 1;
    switch (prop) {
        case VTERM_PROP_CURSORVISIBLE:
            t->cursor_visible = val->boolean != 0;
            term_redraw(t);
            break;
        case VTERM_PROP_ALTSCREEN:
            t->altscreen = val->boolean != 0;
            term_redraw(t);
            break;
        case VTERM_PROP_MOUSE:
            t->mouse_mode = val->number != VTERM_PROP_MOUSE_NONE;
            break;
        case VTERM_PROP_TITLE: {
            char *title = g_strndup(val->string.str ? val->string.str : "",
                                    val->string.len);
            g_free(t->title);
            t->title = title;
            break;
        }
        default:
            break;
    }
    return 1;
}

static int term_sb_pushline_cb(int cols, const VTermScreenCell *cells,
                               void *user) {
    AtxTerminal *t = user;
    if (!t || t->altscreen) return 1;
    history_push(t, cols, cells);
    return 1;
}

static int term_sb_popline_cb(int cols, VTermScreenCell *cells, void *user) {
    (void)cols;
    (void)cells;
    (void)user;
    return 0;
}

static int term_sb_clear_cb(void *user) {
    AtxTerminal *t = user;
    if (!t) return 1;
    history_clear(t);
    term_redraw(t);
    return 1;
}

static VTermScreenCallbacks term_screen_cbs = {
    .damage = term_damage_cb,
    .moverect = term_moverect_cb,
    .movecursor = term_movecursor_cb,
    .settermprop = term_settermprop_cb,
    .sb_pushline = term_sb_pushline_cb,
    .sb_popline = term_sb_popline_cb,
    .sb_clear = term_sb_clear_cb,
};

/* ---------- feed / child lifecycle ---------- */

static gboolean term_io_in_cb(GIOChannel *ch, GIOCondition cond,
                              gpointer data) {
    (void)ch;
    AtxTerminal *t = data;
    if (t->closing || t->pty_fd < 0) {
        t->io_watch = 0;
        return G_SOURCE_REMOVE;
    }
    bool eof = false;
    if (cond & (G_IO_IN | G_IO_HUP | G_IO_ERR)) {
        char buf[8192];
        int rounds = 0;
        while (rounds++ < 16) {
            ssize_t n = read(t->pty_fd, buf, sizeof buf);
            if (n > 0) {
                vterm_input_write(t->vt, buf, (size_t)n);
            } else if (n == 0) {
                eof = true;
                break;
            } else if (errno == EINTR) {
                continue;
            } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            } else {
                eof = true;
                break;
            }
        }
        vterm_screen_flush_damage(t->screen);
        term_redraw(t);
    }
    if (eof) {
        t->io_watch = 0;
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static void term_child_cb(GPid pid, gint status, gpointer data) {
    AtxTerminal *t = data;
    if (!t) return;
    g_spawn_close_pid(pid);
    if ((GPid)pid != t->pid) return;
    t->child_watch = 0;
    t->pid = 0;
    t->exited = true;
    t->exit_status = status;
    if (t->io_watch) {
        g_source_remove(t->io_watch);
        t->io_watch = 0;
    }
    if (t->out_watch) {
        g_source_remove(t->out_watch);
        t->out_watch = 0;
    }
    if (t->pty_fd >= 0) {
        char buf[4096];
        for (int i = 0; i < 16; i++) {
            ssize_t n = read(t->pty_fd, buf, sizeof buf);
            if (n <= 0) break;
            vterm_input_write(t->vt, buf, (size_t)n);
        }
        vterm_screen_flush_damage(t->screen);
    }
    if (t->io) {
        g_io_channel_unref(t->io);
        t->io = NULL;
    }
    if (t->pty_fd >= 0) {
        close(t->pty_fd);
        t->pty_fd = -1;
    }
    term_redraw(t);
    if (t->exit_cb) t->exit_cb(t, status, t->exit_ud);
}

static void term_reap_cb(GPid pid, gint status, gpointer data) {
    (void)status;
    (void)data;
    g_spawn_close_pid(pid);
}

static void term_stop_child(AtxTerminal *t) {
    if (!t) return;
    if (t->io_watch) {
        g_source_remove(t->io_watch);
        t->io_watch = 0;
    }
    if (t->out_watch) {
        g_source_remove(t->out_watch);
        t->out_watch = 0;
    }
    if (t->io) {
        g_io_channel_unref(t->io);
        t->io = NULL;
    }
    if (t->outbuf) g_byte_array_set_size(t->outbuf, 0);
    if (t->pty_fd >= 0) {
        close(t->pty_fd);
        t->pty_fd = -1;
    }
    if (t->pid > 0) {
        pid_t pid = (pid_t)t->pid;
        if (t->child_watch) {
            g_source_remove(t->child_watch);
            t->child_watch = 0;
        }
        kill(-pid, SIGHUP);
        kill(pid, SIGHUP);
        /* Reap asynchronously so closing the panel never blocks the UI. */
        g_child_watch_add((GPid)pid, term_reap_cb, NULL);
        t->pid = 0;
    }
}

static bool term_spawn(AtxTerminal *t, const char *cwd) {
    if (!t) return false;
    term_stop_child(t);
    t->exited = false;
    t->exit_status = 0;
    t->altscreen = false;
    t->mouse_mode = false;
    t->cursor_visible = true;
    t->scroll_offset = 0;
    t->sel_active = false;
    g_free(t->cwd);
    t->cwd = g_strdup(cwd && cwd[0] ? cwd : g_get_home_dir());

    struct winsize ws;
    memset(&ws, 0, sizeof ws);
    ws.ws_row = (unsigned short)(t->rows > 0 ? t->rows : 24);
    ws.ws_col = (unsigned short)(t->cols > 0 ? t->cols : 80);

    /* Prepare child data before forkpty(); avoid GLib allocation in child. */
    char path_buf[4096];
    const char *home = getenv("HOME");
    const char *old_path = getenv("PATH");
    if (home && home[0]) {
        snprintf(path_buf, sizeof path_buf, "%s/.local/bin%s%s", home,
                 old_path && old_path[0] ? ":" : "",
                 old_path && old_path[0] ? old_path : "");
    } else if (old_path) {
        snprintf(path_buf, sizeof path_buf, "%s", old_path);
    } else {
        path_buf[0] = '\0';
    }
    const char *shell = getenv("SHELL");
    if (!shell || !shell[0]) shell = "/bin/sh";
    const char *base = strrchr(shell, '/');
    base = base ? base + 1 : shell;
    char arg0[256];
    snprintf(arg0, sizeof arg0, "-%s", base);
    long maxfd = sysconf(_SC_OPEN_MAX);
    if (maxfd < 0 || maxfd > 1024) maxfd = 1024;

    int master = -1;
    pid_t pid = forkpty(&master, NULL, NULL, &ws);
    if (pid < 0) {
        t->exited = true;
        return false;
    }
    if (pid == 0) {
        if (t->cwd && t->cwd[0] && chdir(t->cwd) != 0) {
            if (home && home[0]) (void)chdir(home);
        }
        setenv("TERM", "xterm-256color", 1);
        setenv("COLORTERM", "truecolor", 1);
        setenv("TERM_PROGRAM", "atex", 1);
        if (path_buf[0]) setenv("PATH", path_buf, 1);
        unsetenv("LINES");
        unsetenv("COLUMNS");
        for (int fd = 3; fd < (int)maxfd; fd++) close(fd);

        char *args[] = {arg0, NULL};
        execv(shell, args);
        execl("/bin/sh", "sh", (char *)NULL);
        _exit(127);
    }
    t->pty_fd = master;
    int flags = fcntl(master, F_GETFL, 0);
    if (flags >= 0) (void)fcntl(master, F_SETFL, flags | O_NONBLOCK);
    (void)fcntl(master, F_SETFD, FD_CLOEXEC);
    t->pid = pid;
    t->io = g_io_channel_unix_new(master);
    t->io_watch = g_io_add_watch(
        t->io, G_IO_IN | G_IO_HUP | G_IO_ERR, term_io_in_cb, t);
    t->child_watch = g_child_watch_add((GPid)pid, term_child_cb, t);

    vterm_screen_reset(t->screen, 1);
    history_clear(t);
    term_redraw(t);
    return true;
}

/* ---------- metrics / resize ---------- */

static void term_update_metrics(AtxTerminal *t) {
    if (!t || !t->widget) return;
    PangoLayout *layout =
        pango_layout_new(gtk_widget_get_pango_context(t->widget));
    if (!layout) return;
    if (t->font) pango_layout_set_font_description(layout, t->font);
    pango_layout_set_text(layout, "MMMMMMMMMM", -1);
    int w = 0, h = 0;
    pango_layout_get_pixel_size(layout, &w, &h);
    double cw = w / 10.0;
    if (cw < 1.0) cw = 8.0;
    double ch = h > 0 ? h : 16.0;
    pango_layout_set_text(layout, "M", -1);
    double baseline = pango_layout_get_baseline(layout) / (double)PANGO_SCALE;
    g_object_unref(layout);
    t->cell_w = cw;
    t->cell_h = ch;
    t->baseline = baseline;
}

static void term_resize_grid(AtxTerminal *t) {
    if (!t || !t->widget || !t->vt) return;
    int w = gtk_widget_get_allocated_width(t->widget);
    int h = gtk_widget_get_allocated_height(t->widget);
    if (w <= 0 || h <= 0 || t->cell_w <= 0 || t->cell_h <= 0) return;
    int cols = (int)floor((w - 2 * TERM_PAD) / t->cell_w);
    int rows = (int)floor((h - 2 * TERM_PAD) / t->cell_h);
    if (cols < 2) cols = 2;
    if (rows < 1) rows = 1;
    if (cols > 1000) cols = 1000;
    if (rows > 500) rows = 500;
    if (cols == t->cols && rows == t->rows) return;
    t->cols = cols;
    t->rows = rows;
    g_free(t->rowbuf);
    t->rowbuf = g_new0(VTermScreenCell, (gsize)cols);
    if (t->scroll_offset > t->hist_count) t->scroll_offset = t->hist_count;
    vterm_set_size(t->vt, rows, cols);
    vterm_screen_flush_damage(t->screen);
    if (t->pty_fd >= 0) {
        struct winsize ws;
        memset(&ws, 0, sizeof ws);
        ws.ws_row = (unsigned short)rows;
        ws.ws_col = (unsigned short)cols;
        ws.ws_xpixel = (unsigned short)(cols * t->cell_w);
        ws.ws_ypixel = (unsigned short)(rows * t->cell_h);
        ioctl(t->pty_fd, TIOCSWINSZ, &ws);
        if (t->pid > 0) kill(t->pid, SIGWINCH);
    }
    term_redraw(t);
}

static void term_on_allocate(GtkWidget *widget, GdkRectangle *alloc,
                             gpointer data) {
    (void)widget;
    (void)alloc;
    AtxTerminal *t = data;
    if (!t) return;
    term_update_metrics(t);
    term_resize_grid(t);
}

/* ---------- row access / drawing ---------- */

static void term_get_row(AtxTerminal *t, long combined_row,
                         VTermScreenCell *out) {
    for (int c = 0; c < t->cols; c++) default_cell(&out[c]);
    if (!t || combined_row < 0) return;
    if (combined_row < t->hist_count) {
        TermLine *line = history_at(t, combined_row);
        if (line) {
            int n = line->cols < t->cols ? line->cols : t->cols;
            for (int c = 0; c < n; c++) {
                out[c] = line->cells[c];
                if (out[c].chars[0] == 0) {
                    char keep_w = out[c].width;
                    VTermColor fg = out[c].fg, bg = out[c].bg;
                    VTermScreenCellAttrs at = out[c].attrs;
                    default_cell(&out[c]);
                    out[c].width = keep_w ? keep_w : 1;
                    out[c].fg = fg;
                    out[c].bg = bg;
                    out[c].attrs = at;
                }
            }
        }
        return;
    }
    int row = (int)(combined_row - t->hist_count);
    if (row < 0 || row >= t->rows) return;
    for (int c = 0; c < t->cols; c++) {
        VTermPos pos = {.row = row, .col = c};
        VTermScreenCell cell;
        memset(&cell, 0, sizeof cell);
        if (!vterm_screen_get_cell(t->screen, pos, &cell) ||
            cell.chars[0] == 0) {
            default_cell(&out[c]);
        } else {
            out[c] = cell;
        }
    }
}

static void term_cell_rgb(AtxTerminal *t, const VTermColor *col, bool is_fg,
                          double *r, double *g, double *b) {
    if (is_fg && VTERM_COLOR_IS_DEFAULT_FG(col)) {
        *r = t->fg_r; *g = t->fg_g; *b = t->fg_b;
        return;
    }
    if (!is_fg && VTERM_COLOR_IS_DEFAULT_BG(col)) {
        *r = t->bg_r; *g = t->bg_g; *b = t->bg_b;
        return;
    }
    VTermColor tmp = *col;
    if (!VTERM_COLOR_IS_RGB(&tmp)) {
        vterm_screen_convert_color_to_rgb(t->screen, &tmp);
    }
    if (VTERM_COLOR_IS_RGB(&tmp)) {
        *r = tmp.rgb.red / 255.0;
        *g = tmp.rgb.green / 255.0;
        *b = tmp.rgb.blue / 255.0;
    } else {
        if (is_fg) { *r = t->fg_r; *g = t->fg_g; *b = t->fg_b; }
        else { *r = t->bg_r; *g = t->bg_g; *b = t->bg_b; }
    }
}

static void term_flush_run(AtxTerminal *t, cairo_t *cr, PangoLayout *layout,
                           GString *text, double x0, double y,
                           double fr, double fg, double fb,
                           double br, double bg, double bb,
                           bool bold, bool italic, bool underline,
                           bool strike) {
    if (!text || text->len == 0) return;
    (void)br; (void)bg; (void)bb;
    (void)x0;
    (void)y;
    PangoFontDescription *fd = pango_font_description_copy(t->font);
    if (fd) {
        if (bold) pango_font_description_set_weight(fd, PANGO_WEIGHT_BOLD);
        if (italic) pango_font_description_set_style(fd, PANGO_STYLE_ITALIC);
        pango_layout_set_font_description(layout, fd);
        pango_font_description_free(fd);
    }
    pango_layout_set_text(layout, text->str, (int)text->len);
    PangoAttrList *attrs = NULL;
    if (underline || strike) {
        attrs = pango_attr_list_new();
        if (underline)
            pango_attr_list_insert(
                attrs, pango_attr_underline_new(PANGO_UNDERLINE_SINGLE));
        if (strike)
            pango_attr_list_insert(attrs,
                                   pango_attr_strikethrough_new(TRUE));
        pango_layout_set_attributes(layout, attrs);
    } else {
        pango_layout_set_attributes(layout, NULL);
    }
    cairo_set_source_rgb(cr, fr, fg, fb);
    cairo_move_to(cr, x0, y);
    pango_cairo_show_layout(cr, layout);
    if (attrs) pango_attr_list_unref(attrs);
    g_string_truncate(text, 0);
}

static void term_draw_row(AtxTerminal *t, cairo_t *cr, PangoLayout *layout,
                          long combined_row, int screen_row, double y) {
    VTermScreenCell *cells = t->rowbuf;
    term_get_row(t, combined_row, cells);
    double x = TERM_PAD;
    GString *run = g_string_new(NULL);
    double run_x = x;
    double rfr = 0, rfg = 0, rfb = 0, rbr = 0, rbg = 0, rbb = 0;
    bool rbold = false, ritalic = false, runder = false, rstrike = false;
    bool have_run = false;
    for (int c = 0; c < t->cols; c++) {
        VTermScreenCell *cell = &cells[c];
        if (cell->width == 0) continue;
        int span = cell->width > 1 ? cell->width : 1;
        if (c + span > t->cols) span = t->cols - c;
        double fr = 0, fg = 0, fb = 0, br = 0, bg = 0, bb = 0;
        term_cell_rgb(t, &cell->fg, true, &fr, &fg, &fb);
        term_cell_rgb(t, &cell->bg, false, &br, &bg, &bb);
        if (cell->attrs.reverse) {
            double tr = fr, tg = fg, tb = fb;
            fr = br; fg = bg; fb = bb;
            br = tr; bg = tg; bb = tb;
        }
        if (cell->attrs.conceal) { fr = br; fg = bg; fb = bb; }
        bool bold = cell->attrs.bold != 0;
        bool italic = cell->attrs.italic != 0;
        bool underline = cell->attrs.underline != 0;
        bool strike = cell->attrs.strike != 0;
        if (have_run &&
            (fr != rfr || fg != rfg || fb != rfb || br != rbr ||
             bg != rbg || bb != rbb || bold != rbold || italic != ritalic ||
             underline != runder || strike != rstrike)) {
            term_flush_run(t, cr, layout, run, run_x, y, rfr, rfg, rfb, rbr,
                           rbg, rbb, rbold, ritalic, runder, rstrike);
            run_x = x;
            have_run = false;
        }
        if (br != t->bg_r || bg != t->bg_g || bb != t->bg_b) {
            cairo_set_source_rgb(cr, br, bg, bb);
            cairo_rectangle(cr, x, y, span * t->cell_w, t->cell_h);
            cairo_fill(cr);
        }
        if (cell->chars[0] != 0) {
            char utf[16];
            int n = g_unichar_to_utf8((gunichar)cell->chars[0], utf);
            for (int k = 1; k < VTERM_MAX_CHARS_PER_CELL; k++) {
                if (cell->chars[k] == 0) break;
                n += g_unichar_to_utf8((gunichar)cell->chars[k], utf + n);
                if (n >= (int)sizeof utf - 4) break;
            }
            g_string_append_len(run, utf, n);
            for (int k = 1; k < span; k++) g_string_append_c(run, ' ');
        } else {
            for (int k = 0; k < span; k++) g_string_append_c(run, ' ');
        }
        if (!have_run) {
            run_x = x;
            rfr = fr; rfg = fg; rfb = fb;
            rbr = br; rbg = bg; rbb = bb;
            rbold = bold; ritalic = italic;
            runder = underline; rstrike = strike;
            have_run = true;
        }
        x += span * t->cell_w;
    }
    if (run->len > 0) {
        term_flush_run(t, cr, layout, run, run_x, y, rfr, rfg, rfb, rbr, rbg,
                       rbb, rbold, ritalic, runder, rstrike);
    }
    g_string_free(run, TRUE);
    (void)screen_row;
}

static void term_draw_cursor(AtxTerminal *t, cairo_t *cr) {
    if (!t->cursor_visible || t->exited) return;
    VTermState *state = vterm_obtain_state(t->vt);
    VTermPos pos;
    vterm_state_get_cursorpos(state, &pos);
    long combined = (long)t->hist_count - t->scroll_offset + pos.row;
    int screen_row = (int)(combined - (long)t->hist_count + t->scroll_offset);
    (void)screen_row;
    if (pos.row < 0 || pos.row >= t->rows || pos.col < 0 ||
        pos.col >= t->cols)
        return;
    long top = (long)t->hist_count - t->scroll_offset;
    int yrow = (int)(combined - top);
    if (yrow < 0 || yrow >= t->rows) return;
    double x = TERM_PAD + pos.col * t->cell_w;
    double y = TERM_PAD + yrow * t->cell_h;
    cairo_save(cr);
    if (t->focused) {
        cairo_set_operator(cr, CAIRO_OPERATOR_DIFFERENCE);
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_rectangle(cr, floor(x), floor(y), ceil(t->cell_w),
                        ceil(t->cell_h));
        cairo_fill(cr);
    } else {
        cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
        cairo_set_source_rgb(cr, t->cursor_r, t->cursor_g, t->cursor_b);
        cairo_set_line_width(cr, 1.0);
        cairo_rectangle(cr, x + 0.5, y + 0.5, t->cell_w - 1.0,
                        t->cell_h - 1.0);
        cairo_stroke(cr);
    }
    cairo_restore(cr);
}

static void term_selection_bounds(AtxTerminal *t, long *r1, int *c1, long *r2,
                                  int *c2);

static gboolean term_on_draw(GtkWidget *widget, cairo_t *cr, gpointer data) {
    AtxTerminal *t = data;
    if (!t) return FALSE;
    int w = gtk_widget_get_allocated_width(widget);
    int h = gtk_widget_get_allocated_height(widget);
    cairo_set_source_rgb(cr, t->bg_r, t->bg_g, t->bg_b);
    cairo_paint(cr);
    if (!t->font || !t->vt || !t->screen || t->rows <= 0 || t->cols <= 0 ||
        !t->rowbuf)
        return TRUE;
    if (w > 0 && h > 0) {
        term_resize_grid(t);
    }
    long top = (long)t->hist_count - t->scroll_offset;
    if (t->sel_active && t->cols > 0) {
        long r1, r2;
        int c1, c2;
        term_selection_bounds(t, &r1, &c1, &r2, &c2);
        cairo_save(cr);
        cairo_set_source_rgba(cr, t->cursor_r, t->cursor_g, t->cursor_b,
                              0.30);
        for (long row = r1; row <= r2; row++) {
            int yrow = (int)(row - top);
            if (yrow < 0 || yrow >= t->rows) continue;
            int cs = row == r1 ? c1 : 0;
            int ce = row == r2 ? c2 : t->cols - 1;
            if (ce < cs) continue;
            if (ce >= t->cols) ce = t->cols - 1;
            cairo_rectangle(cr, TERM_PAD + cs * t->cell_w,
                            TERM_PAD + yrow * t->cell_h,
                            (ce - cs + 1) * t->cell_w, t->cell_h);
        }
        cairo_fill(cr);
        cairo_restore(cr);
    }
    PangoLayout *layout = pango_cairo_create_layout(cr);
    if (!layout) return TRUE;
    pango_layout_set_font_description(layout, t->font);
    for (int r = 0; r < t->rows; r++) {
        double y = TERM_PAD + r * t->cell_h;
        term_draw_row(t, cr, layout, top + r, r, y);
    }
    g_object_unref(layout);
    term_draw_cursor(t, cr);
    if (t->exited) {
        const char *msg = "Terminal exited \xe2\x80\x94 press Enter to restart";
        PangoLayout *ml = pango_cairo_create_layout(cr);
        if (ml) {
            PangoFontDescription *fd =
                pango_font_description_from_string(TERM_FONT);
            if (fd) {
                pango_layout_set_font_description(ml, fd);
                pango_font_description_free(fd);
            }
            pango_layout_set_text(ml, msg, -1);
            int tw = 0, th = 0;
            pango_layout_get_pixel_size(ml, &tw, &th);
            double mx = (w - tw) / 2.0;
            double my = (h - th) / 2.0;
            if (mx < TERM_PAD) mx = TERM_PAD;
            if (my < TERM_PAD) my = TERM_PAD;
            cairo_set_source_rgb(cr, t->bg_r, t->bg_g, t->bg_b);
            cairo_rectangle(cr, mx - 8, my - 4, tw + 16, th + 8);
            cairo_fill(cr);
            cairo_set_source_rgb(cr, t->fg_r, t->fg_g, t->fg_b);
            cairo_move_to(cr, mx, my);
            pango_cairo_show_layout(cr, ml);
            g_object_unref(ml);
        }
    }
    return TRUE;
}

/* ---------- selection ---------- */

static void term_selection_bounds(AtxTerminal *t, long *r1, int *c1, long *r2,
                                  int *c2) {
    long ar = t->sel_r1, br = t->sel_r2;
    int ac = (int)t->sel_c1, bc = (int)t->sel_c2;
    if (ar > br || (ar == br && ac > bc)) {
        long tr = ar; ar = br; br = tr;
        int tc = ac; ac = bc; bc = tc;
    }
    *r1 = ar;
    *c1 = ac;
    *r2 = br;
    *c2 = bc;
}

static char *term_selection_text(AtxTerminal *t) {
    if (!t || !t->sel_active || !t->rowbuf) return NULL;
    long r1, r2;
    int c1, c2;
    term_selection_bounds(t, &r1, &c1, &r2, &c2);
    GString *out = g_string_new(NULL);
    for (long row = r1; row <= r2; row++) {
        term_get_row(t, row, t->rowbuf);
        GString *line = g_string_new(NULL);
        int cs = (row == r1) ? c1 : 0;
        int ce = (row == r2) ? c2 : t->cols - 1;
        for (int c = cs; c <= ce && c < t->cols; c++) {
            const VTermScreenCell *cell = &t->rowbuf[c];
            if (cell->width == 0) continue;
            if (cell->chars[0] != 0) {
                char utf[16];
                int n = g_unichar_to_utf8((gunichar)cell->chars[0], utf);
                g_string_append_len(line, utf, n);
            } else {
                g_string_append_c(line, ' ');
            }
            if (cell->width > 1) c += cell->width - 1;
        }
        while (line->len > 0 && line->str[line->len - 1] == ' ')
            g_string_truncate(line, line->len - 1);
        g_string_append_len(out, line->str, (gssize)line->len);
        if (row < r2) g_string_append_c(out, '\n');
        g_string_free(line, TRUE);
    }
    return g_string_free(out, FALSE);
}

static void term_copy_selection(AtxTerminal *t) {
    char *text = term_selection_text(t);
    if (text && text[0]) {
        GtkClipboard *cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
        if (cb) gtk_clipboard_set_text(cb, text, -1);
    }
    g_free(text);
}

static void term_paste_text(AtxTerminal *t, const char *text) {
    if (!t || t->closing || t->exited || !t->vt || !text || !text[0]) return;
    if (t->scroll_offset > 0) {
        t->scroll_offset = 0;
        term_redraw(t);
    }
    vterm_keyboard_start_paste(t->vt);
    for (const char *p = text; *p;) {
        gunichar ch = g_utf8_get_char_validated(p, -1);
        if (ch == (gunichar)-1 || ch == (gunichar)-2) {
            p++;
            continue;
        }
        if (ch == '\r') ch = '\n';
        vterm_keyboard_unichar(t->vt, (uint32_t)ch, VTERM_MOD_NONE);
        p = g_utf8_next_char(p);
    }
    vterm_keyboard_end_paste(t->vt);
    vterm_screen_flush_damage(t->screen);
    term_redraw(t);
}

static void term_paste_clipboard_cb(GtkClipboard *clipboard, const char *text,
                                    gpointer data) {
    (void)clipboard;
    GtkWidget *widget = data;
    if (widget) {
        AtxTerminal *t = g_object_get_data(G_OBJECT(widget), "atx-term");
        if (t) term_paste_text(t, text);
        g_object_unref(widget);
    }
}

static void term_paste(AtxTerminal *t) {
    if (!t || t->closing || t->exited || !t->widget) return;
    GtkClipboard *cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    if (!cb) return;
    /* Async so the key handler never blocks on the selection owner. */
    gtk_clipboard_request_text(cb, term_paste_clipboard_cb,
                               g_object_ref(t->widget));
}

static void term_cell_from_event(AtxTerminal *t, double x, double y, long *row,
                                 int *col) {
    int c = (int)floor((x - TERM_PAD) / t->cell_w);
    int r = (int)floor((y - TERM_PAD) / t->cell_h);
    if (c < 0) c = 0;
    if (c >= t->cols) c = t->cols - 1;
    if (r < 0) r = 0;
    if (r >= t->rows) r = t->rows - 1;
    long top = (long)t->hist_count - t->scroll_offset;
    long combined = top + r;
    if (combined < 0) combined = 0;
    long maxr = (long)t->hist_count + t->rows - 1;
    if (combined > maxr) combined = maxr;
    *row = combined;
    *col = c;
}

/* ---------- input handlers ---------- */

static bool term_scroll_to(AtxTerminal *t, int offset) {
    if (!t) return false;
    if (offset < 0) offset = 0;
    if (offset > t->hist_count) offset = t->hist_count;
    if (offset == t->scroll_offset) return false;
    t->scroll_offset = offset;
    term_redraw(t);
    return true;
}

static gboolean term_on_key_press(GtkWidget *widget, GdkEventKey *ev,
                                  gpointer data) {
    (void)widget;
    AtxTerminal *t = data;
    if (!t) return FALSE;
    guint state =
        ev->state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK | GDK_MOD1_MASK);
    guint keyval = ev->keyval;
    bool ctrl = (state & GDK_CONTROL_MASK) != 0;
    bool shift = (state & GDK_SHIFT_MASK) != 0;
    bool alt = (state & GDK_MOD1_MASK) != 0;

    if (ctrl && shift && (keyval == GDK_KEY_c || keyval == GDK_KEY_C)) {
        term_copy_selection(t);
        return TRUE;
    }
    if (ctrl && shift && (keyval == GDK_KEY_v || keyval == GDK_KEY_V)) {
        term_paste(t);
        return TRUE;
    }
    if (t->exited || t->closing || !t->vt) {
        if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter ||
            keyval == GDK_KEY_space)
            atx_terminal_restart(t, t->cwd);
        return TRUE;
    }

    if (!ctrl && !alt && shift) {
        if (keyval == GDK_KEY_Page_Up) {
            term_scroll_to(t, t->scroll_offset + (t->rows > 1 ? t->rows - 1 : 1));
            return TRUE;
        }
        if (keyval == GDK_KEY_Page_Down) {
            term_scroll_to(t, t->scroll_offset - (t->rows > 1 ? t->rows - 1 : 1));
            return TRUE;
        }
        if (keyval == GDK_KEY_Home) {
            term_scroll_to(t, t->hist_count);
            return TRUE;
        }
        if (keyval == GDK_KEY_End) {
            term_scroll_to(t, 0);
            return TRUE;
        }
    }
    if (t->scroll_offset > 0) term_scroll_to(t, 0);

    VTermModifier mod = VTERM_MOD_NONE;
    if (shift) mod |= VTERM_MOD_SHIFT;
    if (ctrl) mod |= VTERM_MOD_CTRL;
    if (alt) mod |= VTERM_MOD_ALT;

    VTermKey vk = VTERM_KEY_NONE;
    switch (keyval) {
        case GDK_KEY_Return:
        case GDK_KEY_KP_Enter: vk = VTERM_KEY_ENTER; break;
        case GDK_KEY_Tab:
        case GDK_KEY_KP_Tab:
        case GDK_KEY_ISO_Left_Tab: vk = VTERM_KEY_TAB; break;
        case GDK_KEY_BackSpace: vk = VTERM_KEY_BACKSPACE; break;
        case GDK_KEY_Escape: vk = VTERM_KEY_ESCAPE; break;
        case GDK_KEY_Up:
        case GDK_KEY_KP_Up: vk = VTERM_KEY_UP; break;
        case GDK_KEY_Down:
        case GDK_KEY_KP_Down: vk = VTERM_KEY_DOWN; break;
        case GDK_KEY_Left:
        case GDK_KEY_KP_Left: vk = VTERM_KEY_LEFT; break;
        case GDK_KEY_Right:
        case GDK_KEY_KP_Right: vk = VTERM_KEY_RIGHT; break;
        case GDK_KEY_Insert:
        case GDK_KEY_KP_Insert: vk = VTERM_KEY_INS; break;
        case GDK_KEY_Delete:
        case GDK_KEY_KP_Delete: vk = VTERM_KEY_DEL; break;
        case GDK_KEY_Home:
        case GDK_KEY_KP_Home: vk = VTERM_KEY_HOME; break;
        case GDK_KEY_End:
        case GDK_KEY_KP_End: vk = VTERM_KEY_END; break;
        case GDK_KEY_Page_Up:
        case GDK_KEY_KP_Page_Up: vk = VTERM_KEY_PAGEUP; break;
        case GDK_KEY_Page_Down:
        case GDK_KEY_KP_Page_Down: vk = VTERM_KEY_PAGEDOWN; break;
        default:
            if (keyval >= GDK_KEY_F1 && keyval <= GDK_KEY_F35)
                vk = VTERM_KEY_FUNCTION((int)(keyval - GDK_KEY_F1 + 1));
            break;
    }
    if (vk != VTERM_KEY_NONE) {
        if (keyval == GDK_KEY_ISO_Left_Tab) mod |= VTERM_MOD_SHIFT;
        if (keyval == GDK_KEY_Tab && (mod & VTERM_MOD_SHIFT))
            mod &= ~VTERM_MOD_SHIFT;
        vterm_keyboard_key(t->vt, vk, mod);
        vterm_screen_flush_damage(t->screen);
        term_redraw(t);
        return TRUE;
    }

    guint32 uc = 0;
    if (!ctrl && !alt && ev->string && ev->string[0]) {
        gunichar ch = g_utf8_get_char_validated(ev->string, -1);
        if (ch != (gunichar)-1 && ch != (gunichar)-2) uc = (guint32)ch;
    }
    if (uc == 0) {
        guint kv = keyval;
        if (ctrl) kv = gdk_keyval_to_lower(kv);
        gunichar ch = gdk_keyval_to_unicode(kv);
        if (ch) uc = (guint32)ch;
    }
    if (uc != 0) {
        VTermModifier umod = mod & (VTERM_MOD_CTRL | VTERM_MOD_ALT);
        vterm_keyboard_unichar(t->vt, uc, umod);
        vterm_screen_flush_damage(t->screen);
        term_redraw(t);
    }
    return TRUE;
}

static void term_menu_activate(GtkMenuItem *item, gpointer data);

static gboolean term_on_button_press(GtkWidget *widget, GdkEventButton *ev,
                                     gpointer data) {
    AtxTerminal *t = data;
    (void)widget;
    if (!t) return FALSE;
    if (ev->type == GDK_2BUTTON_PRESS) {
        /* Select the word under the pointer. */
        term_cell_from_event(t, ev->x, ev->y, &t->sel_r1, &t->sel_c1);
        long row = t->sel_r1;
        int col = t->sel_c1;
        if (t->rowbuf) {
            term_get_row(t, row, t->rowbuf);
            int a = col, b = col;
            while (a > 0 && t->rowbuf[a - 1].chars[0] != 0 &&
                   !g_unichar_isspace((gunichar)t->rowbuf[a - 1].chars[0]))
                a--;
            while (b < t->cols - 1 && t->rowbuf[b + 1].chars[0] != 0 &&
                   !g_unichar_isspace((gunichar)t->rowbuf[b + 1].chars[0]))
                b++;
            t->sel_c1 = a;
            t->sel_c2 = b;
            t->sel_r2 = row;
            t->sel_active = true;
            term_redraw(t);
        }
        return TRUE;
    }
    if (ev->button == 1) {
        gtk_widget_grab_focus(t->widget);
        if (!(ev->state & GDK_SHIFT_MASK)) {
            t->sel_active = false;
            t->sel_dragging = true;
            term_cell_from_event(t, ev->x, ev->y, &t->sel_r1, &t->sel_c1);
            t->sel_r2 = t->sel_r1;
            t->sel_c2 = t->sel_c1;
            term_redraw(t);
        }
        return TRUE;
    }
    if (ev->button == 3) {
        GtkWidget *menu = gtk_menu_new();
        GtkWidget *copy = gtk_menu_item_new_with_label("Copy");
        GtkWidget *paste = gtk_menu_item_new_with_label("Paste");
        GtkWidget *clear = gtk_menu_item_new_with_label("Clear Scrollback");
        GtkWidget *restart = gtk_menu_item_new_with_label("Restart Shell");
        g_object_set_data(G_OBJECT(copy), "atx-term-action",
                          GINT_TO_POINTER(1));
        g_object_set_data(G_OBJECT(paste), "atx-term-action",
                          GINT_TO_POINTER(2));
        g_object_set_data(G_OBJECT(clear), "atx-term-action",
                          GINT_TO_POINTER(3));
        g_object_set_data(G_OBJECT(restart), "atx-term-action",
                          GINT_TO_POINTER(4));
        g_signal_connect(copy, "activate", G_CALLBACK(term_menu_activate), t);
        g_signal_connect(paste, "activate", G_CALLBACK(term_menu_activate), t);
        g_signal_connect(clear, "activate", G_CALLBACK(term_menu_activate), t);
        g_signal_connect(restart, "activate", G_CALLBACK(term_menu_activate),
                         t);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), copy);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), paste);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), clear);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), restart);
        gtk_widget_show_all(menu);
        gtk_menu_attach_to_widget(GTK_MENU(menu), t->widget, NULL);
        gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)ev);
        return TRUE;
    }
    return FALSE;
}

static void term_menu_activate(GtkMenuItem *item, gpointer data) {
    AtxTerminal *t = data;
    int action = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(item),
                                                   "atx-term-action"));
    switch (action) {
        case 1: term_copy_selection(t); break;
        case 2: term_paste(t); break;
        case 3:
            history_clear(t);
            term_redraw(t);
            break;
        case 4: atx_terminal_restart(t, t->cwd); break;
        default: break;
    }
}

static gboolean term_on_button_release(GtkWidget *widget, GdkEventButton *ev,
                                       gpointer data) {
    (void)widget;
    AtxTerminal *t = data;
    if (!t || ev->button != 1) return FALSE;
    if (t->sel_dragging) {
        t->sel_dragging = false;
        long row;
        int col;
        term_cell_from_event(t, ev->x, ev->y, &row, &col);
        t->sel_r2 = row;
        t->sel_c2 = col;
        t->sel_active =
            !(t->sel_r1 == t->sel_r2 && t->sel_c1 == t->sel_c2);
        term_redraw(t);
    }
    return TRUE;
}

static gboolean term_on_motion(GtkWidget *widget, GdkEventMotion *ev,
                               gpointer data) {
    (void)widget;
    AtxTerminal *t = data;
    if (!t || !t->sel_dragging) return FALSE;
    if (!(ev->state & GDK_BUTTON1_MASK)) return FALSE;
    term_cell_from_event(t, ev->x, ev->y, &t->sel_r2, &t->sel_c2);
    t->sel_active = true;
    term_redraw(t);
    return TRUE;
}

static gboolean term_on_scroll(GtkWidget *widget, GdkEventScroll *ev,
                               gpointer data) {
    (void)widget;
    AtxTerminal *t = data;
    if (!t) return FALSE;
    if (t->mouse_mode && !(ev->state & GDK_SHIFT_MASK) && t->vt) {
        int row = (int)((ev->y - TERM_PAD) / t->cell_h);
        int col = (int)((ev->x - TERM_PAD) / t->cell_w);
        if (row < 0) row = 0;
        if (row >= t->rows) row = t->rows - 1;
        if (col < 0) col = 0;
        if (col >= t->cols) col = t->cols - 1;
        VTermModifier mod = VTERM_MOD_NONE;
        if (ev->state & GDK_SHIFT_MASK) mod |= VTERM_MOD_SHIFT;
        if (ev->state & GDK_CONTROL_MASK) mod |= VTERM_MOD_CTRL;
        if (ev->state & GDK_MOD1_MASK) mod |= VTERM_MOD_ALT;
        vterm_mouse_move(t->vt, row, col, mod);
        if (ev->direction == GDK_SCROLL_UP)
            vterm_mouse_button(t->vt, 4, true, mod);
        else if (ev->direction == GDK_SCROLL_DOWN)
            vterm_mouse_button(t->vt, 5, true, mod);
        vterm_screen_flush_damage(t->screen);
        return TRUE;
    }
    int step = 3;
    if (ev->direction == GDK_SCROLL_UP)
        term_scroll_to(t, t->scroll_offset + step);
    else if (ev->direction == GDK_SCROLL_DOWN)
        term_scroll_to(t, t->scroll_offset - step);
    return TRUE;
}

static gboolean term_on_focus_in(GtkWidget *widget, GdkEventFocus *ev,
                                 gpointer data) {
    (void)widget;
    (void)ev;
    AtxTerminal *t = data;
    if (t) {
        t->focused = true;
        term_redraw(t);
    }
    return FALSE;
}

static gboolean term_on_focus_out(GtkWidget *widget, GdkEventFocus *ev,
                                  gpointer data) {
    (void)widget;
    (void)ev;
    AtxTerminal *t = data;
    if (t) {
        t->focused = false;
        term_redraw(t);
    }
    return FALSE;
}

/* ---------- public API ---------- */

static void term_on_widget_destroy(GtkWidget *widget, gpointer data) {
    AtxTerminal *t = data;
    (void)widget;
    if (!t) return;
    t->widget = NULL;
    atx_terminal_free(t);
}

bool atx_terminal_available(void) { return true; }

AtxTerminal *atx_terminal_new(const AtxConfig *cfg, const char *cwd) {
    AtxTerminal *t = g_new0(AtxTerminal, 1);
    t->pty_fd = -1;
    t->rows = 24;
    t->cols = 80;
    t->cursor_visible = true;
    t->outbuf = g_byte_array_new();
    t->hist_cap = TERM_SCROLLBACK;
    t->hist = g_new0(TermLine *, (gsize)t->hist_cap);
    t->font = pango_font_description_from_string(TERM_FONT);
    t->rowbuf = g_new0(VTermScreenCell, (gsize)t->cols);
    t->widget = gtk_drawing_area_new();
    gtk_widget_set_can_focus(t->widget, TRUE);
    gtk_widget_set_hexpand(t->widget, TRUE);
    gtk_widget_set_vexpand(t->widget, TRUE);
    gtk_widget_set_size_request(t->widget, 200, 120);
    gtk_style_context_add_class(gtk_widget_get_style_context(t->widget),
                                "atex-terminal-view");

    t->vt = vterm_new(t->rows, t->cols);
    if (!t->vt) {
        g_free(t->rowbuf);
        g_free(t->hist);
        g_free(t->outbuf);
        if (t->font) pango_font_description_free(t->font);
        if (t->widget) gtk_widget_destroy(t->widget);
        g_free(t);
        return NULL;
    }
    vterm_set_utf8(t->vt, 1);
    t->screen = vterm_obtain_screen(t->vt);
    vterm_screen_enable_altscreen(t->screen, 1);
    vterm_screen_enable_reflow(t->screen, 1);
    vterm_screen_set_callbacks(t->screen, &term_screen_cbs, t);
    vterm_screen_set_damage_merge(t->screen, VTERM_DAMAGE_SCROLL);
    vterm_output_set_callback(t->vt, term_output_cb, t);
    vterm_screen_reset(t->screen, 1);

    term_refresh_colors(t, cfg);
    term_update_metrics(t);

    g_object_set_data(G_OBJECT(t->widget), "atx-term", t);
    g_signal_connect(t->widget, "destroy", G_CALLBACK(term_on_widget_destroy),
                     t);
    g_signal_connect(t->widget, "draw", G_CALLBACK(term_on_draw), t);
    g_signal_connect(t->widget, "key-press-event",
                     G_CALLBACK(term_on_key_press), t);
    g_signal_connect(t->widget, "button-press-event",
                     G_CALLBACK(term_on_button_press), t);
    g_signal_connect(t->widget, "button-release-event",
                     G_CALLBACK(term_on_button_release), t);
    g_signal_connect(t->widget, "motion-notify-event", G_CALLBACK(term_on_motion),
                     t);
    g_signal_connect(t->widget, "scroll-event", G_CALLBACK(term_on_scroll), t);
    g_signal_connect(t->widget, "focus-in-event", G_CALLBACK(term_on_focus_in),
                     t);
    g_signal_connect(t->widget, "focus-out-event",
                     G_CALLBACK(term_on_focus_out), t);
    g_signal_connect(t->widget, "size-allocate", G_CALLBACK(term_on_allocate),
                     t);
    gtk_widget_add_events(t->widget,
                          GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                              GDK_POINTER_MOTION_MASK | GDK_SCROLL_MASK |
                              GDK_SMOOTH_SCROLL_MASK | GDK_FOCUS_CHANGE_MASK);

    if (!term_spawn(t, cwd)) {
        t->exited = true;
        term_redraw(t);
    }
    return t;
}

GtkWidget *atx_terminal_widget(AtxTerminal *term) {
    return term ? term->widget : NULL;
}

void atx_terminal_focus(AtxTerminal *term) {
    if (term && term->widget) gtk_widget_grab_focus(term->widget);
}

void atx_terminal_set_exit_callback(AtxTerminal *term, AtxTerminalExitFn cb,
                                    gpointer user_data) {
    if (!term) return;
    term->exit_cb = cb;
    term->exit_ud = user_data;
}

void atx_terminal_restart(AtxTerminal *term, const char *cwd) {
    if (!term || term->closing) return;
    (void)term_spawn(term, cwd ? cwd : term->cwd);
    term_redraw(term);
}

bool atx_terminal_running(const AtxTerminal *term) {
    return term && !term->closing && !term->exited && term->pid > 0 &&
           term->pty_fd >= 0;
}

const char *atx_terminal_cwd(const AtxTerminal *term) {
    return term && term->cwd ? term->cwd : "";
}

void atx_terminal_apply_config(AtxTerminal *term, const AtxConfig *cfg) {
    if (!term) return;
    term_refresh_colors(term, cfg);
    term_redraw(term);
}

void atx_terminal_free(AtxTerminal *term) {
    if (!term) return;
    term->closing = true;
    if (term->widget) {
        GtkWidget *w = term->widget;
        term->widget = NULL;
        g_object_set_data(G_OBJECT(w), "atx-term", NULL);
        g_signal_handlers_disconnect_by_func(
            w, G_CALLBACK(term_on_widget_destroy), term);
    }
    term_stop_child(term);
    if (term->hist) {
        history_clear(term);
        g_free(term->hist);
        term->hist = NULL;
    }
    g_free(term->rowbuf);
    g_free(term->outbuf);
    g_free(term->font);
    g_free(term->cwd);
    g_free(term->title);
    if (term->screen) {
        /* vterm_free owns the screen. */
        term->screen = NULL;
    }
    if (term->vt) {
        vterm_free(term->vt);
        term->vt = NULL;
    }
    g_free(term);
}

#else /* !ATX_HAVE_VTERM */

struct AtxTerminal {
    int unused;
};

bool atx_terminal_available(void) { return false; }
AtxTerminal *atx_terminal_new(const AtxConfig *cfg, const char *cwd) {
    (void)cfg;
    (void)cwd;
    return NULL;
}
GtkWidget *atx_terminal_widget(AtxTerminal *term) {
    (void)term;
    return NULL;
}
void atx_terminal_focus(AtxTerminal *term) { (void)term; }
void atx_terminal_set_exit_callback(AtxTerminal *term, AtxTerminalExitFn cb,
                                    gpointer user_data) {
    (void)term;
    (void)cb;
    (void)user_data;
}
void atx_terminal_restart(AtxTerminal *term, const char *cwd) {
    (void)term;
    (void)cwd;
}
bool atx_terminal_running(const AtxTerminal *term) {
    (void)term;
    return false;
}
const char *atx_terminal_cwd(const AtxTerminal *term) {
    (void)term;
    return "";
}
void atx_terminal_apply_config(AtxTerminal *term, const AtxConfig *cfg) {
    (void)term;
    (void)cfg;
}
void atx_terminal_free(AtxTerminal *term) { (void)term; }

#endif /* ATX_HAVE_VTERM */
