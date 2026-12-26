#define _DEFAULT_SOURCE
#include "ui/apps.h"

#include <gio/gdesktopappinfo.h>
#include <glib.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

static bool token_in_list(const char *semicolon_list, const char *token) {
    if (!semicolon_list || !*semicolon_list) return false;
    char **parts = g_strsplit(semicolon_list, ";", -1);
    bool found = false;
    for (size_t i = 0; parts && parts[i] && !found; i++)
        if (strcmp(parts[i], token) == 0) found = true;
    g_strfreev(parts);
    return found;
}

static char *canonical_exe(const char *path) {
    char *real = realpath(path, NULL);
    if (real) {
        char *out = g_strdup(real);
        free(real);
        return out;
    }
    return g_strdup(path);
}

static void entry_clear(AtxAppEntry *e) {
    if (!e) return;
    g_free(e->id);
    g_free(e->name);
    g_free(e->exe);
    g_free(e->desktop_id);
    memset(e, 0, sizeof *e);
}

void atx_apps_clear(AtxAppList *list) {
    if (!list) return;
    for (size_t i = 0; i < list->count; i++) entry_clear(&list->items[i]);
    g_free(list->items);
    list->items = NULL;
    list->count = 0;
}

const AtxAppEntry *atx_apps_find(const AtxAppList *list, const char *id) {
    if (!list || !id || !*id) return NULL;
    for (size_t i = 0; i < list->count; i++)
        if (strcmp(list->items[i].id, id) == 0) return &list->items[i];
    return NULL;
}

bool atx_apps_terminal_runs_commands(const char *term_id) {
    /* COSMIC Terminal has no flag to launch a program with arguments. */
    return term_id && *term_id && strcmp(term_id, "cosmic-term") != 0;
}

static void list_add_unique(AtxAppList *list, const char *id, const char *name,
                            const char *exe, const char *desktop_id,
                            bool terminal) {
    if (!list || !id || !*id || !exe || !*exe) return;
    char *canon = canonical_exe(exe);
    if (!canon) return;
    for (size_t i = 0; i < list->count; i++) {
        if (strcmp(list->items[i].exe, canon) == 0 ||
            strcmp(list->items[i].id, id) == 0) {
            g_free(canon);
            return;
        }
    }
    AtxAppEntry *items = g_renew(AtxAppEntry, list->items, list->count + 1);
    if (!items) {
        g_free(canon);
        return;
    }
    list->items = items;
    AtxAppEntry *e = &list->items[list->count++];
    memset(e, 0, sizeof *e);
    e->id = g_strdup(id);
    e->name = g_strdup((name && *name) ? name : id);
    e->exe = canon;
    e->desktop_id = (desktop_id && *desktop_id) ? g_strdup(desktop_id) : NULL;
    e->terminal = terminal;
}

static const char *fallback_name(const char *id) {
    if (strcmp(id, "atlas-edit") == 0) return "Lyra";
    if (strcmp(id, "atlas-terminal") == 0) return "ATLAS-Terminal";
    if (strcmp(id, "cosmic-edit") == 0) return "COSMIC Text Editor";
    if (strcmp(id, "cosmic-term") == 0) return "COSMIC Terminal";
    if (strcmp(id, "nvim") == 0) return "Neovim";
    if (strcmp(id, "vim") == 0) return "Vim";
    if (strcmp(id, "vi") == 0) return "Vi";
    if (strcmp(id, "nano") == 0) return "nano";
    if (strcmp(id, "micro") == 0) return "Micro";
    if (strcmp(id, "emacs") == 0) return "Emacs";
    if (strcmp(id, "hx") == 0 || strcmp(id, "helix") == 0) return "Helix";
    if (strcmp(id, "kak") == 0) return "Kakoune";
    if (strcmp(id, "mcedit") == 0) return "Midnight Commander editor";
    if (strcmp(id, "joe") == 0) return "JOE";
    if (strcmp(id, "kitty") == 0) return "kitty";
    if (strcmp(id, "foot") == 0) return "Foot";
    if (strcmp(id, "footclient") == 0) return "Foot Client";
    if (strcmp(id, "xterm") == 0) return "XTerm";
    if (strcmp(id, "uxterm") == 0) return "UXTerm";
    if (strcmp(id, "xfce4-terminal") == 0) return "Xfce Terminal";
    if (strcmp(id, "gnome-terminal") == 0) return "GNOME Terminal";
    if (strcmp(id, "konsole") == 0) return "Konsole";
    if (strcmp(id, "alacritty") == 0) return "Alacritty";
    if (strcmp(id, "wezterm") == 0) return "WezTerm";
    if (strcmp(id, "tilix") == 0) return "Tilix";
    if (strcmp(id, "terminator") == 0) return "Terminator";
    if (strcmp(id, "st") == 0) return "st";
    if (strcmp(id, "urxvt") == 0) return "urxvt";
    return id;
}

static void discover_desktop(AtxAppKind kind, AtxAppList *out) {
    GList *all = g_app_info_get_all();
    for (GList *l = all; l; l = l->next) {
        GAppInfo *info = G_APP_INFO(l->data);
        if (!info) continue;
        if (!G_IS_DESKTOP_APP_INFO(info) || !g_app_info_should_show(info)) {
            g_object_unref(info);
            continue;
        }
        GDesktopAppInfo *dinfo = G_DESKTOP_APP_INFO(info);
        const char *cats = g_desktop_app_info_get_categories(dinfo);
        bool match = kind == ATX_APP_TERMINAL
                         ? token_in_list(cats, "TerminalEmulator")
                         : token_in_list(cats, "TextEditor");
        if (!match) {
            g_object_unref(info);
            continue;
        }
        const char *exe = g_app_info_get_executable(info);
        char *found = (exe && *exe) ? g_find_program_in_path(exe) : NULL;
        if (!found) {
            g_object_unref(info);
            continue;
        }
        bool terminal_app =
            g_desktop_app_info_get_boolean(dinfo, "Terminal") != FALSE;
        char *id = g_path_get_basename(exe);
        const char *name = g_app_info_get_display_name(info);
        if (!name || !*name) name = g_app_info_get_name(info);
        const char *did = g_app_info_get_id(info);
        list_add_unique(out, id, name, found, did,
                        kind == ATX_APP_EDITOR && terminal_app);
        g_free(id);
        g_free(found);
        g_object_unref(info);
    }
    g_list_free(all);
}

static const char *const editor_fallbacks[] = {
    "atlas-edit", "nano", "vim", "vi", "nvim", "micro", "emacs",
    "hx", "helix", "kak", "mcedit", "joe", NULL
};

static const char *const terminal_fallbacks[] = {
    "atlas-terminal", "x-terminal-emulator", "gnome-terminal", "konsole",
    "xfce4-terminal", "alacritty", "kitty", "foot", "xterm", "uxterm",
    "wezterm", "tilix", "terminator", "cosmic-term", "st", "urxvt", NULL
};

static void discover_path_fallbacks(AtxAppKind kind, AtxAppList *out) {
    const char *const *names =
        kind == ATX_APP_TERMINAL ? terminal_fallbacks : editor_fallbacks;
    for (size_t i = 0; names[i]; i++) {
        char *found = g_find_program_in_path(names[i]);
        if (!found) continue;
        bool term = kind == ATX_APP_EDITOR && strcmp(names[i], "atlas-edit") != 0;
        list_add_unique(out, names[i], fallback_name(names[i]), found, NULL,
                        term);
        g_free(found);
    }
    if (kind == ATX_APP_EDITOR) return;
    const char *env = g_getenv("TERMINAL");
    if (env && *env) {
        int argc = 0;
        char **parsed = NULL;
        if (g_shell_parse_argv(env, &argc, &parsed, NULL) && argc > 0 &&
            parsed && parsed[0] && *parsed[0]) {
            char *found = g_find_program_in_path(parsed[0]);
            if (found) {
                char *id = g_path_get_basename(parsed[0]);
                list_add_unique(out, id, fallback_name(id), found, NULL, false);
                g_free(id);
                g_free(found);
            }
        }
        g_strfreev(parsed);
    }
}

static int cmp_app(const void *pa, const void *pb) {
    const AtxAppEntry *a = pa;
    const AtxAppEntry *b = pb;
    int c = g_ascii_strcasecmp(a->name, b->name);
    if (c == 0) c = strcmp(a->id, b->id);
    return c;
}

static void move_first(AtxAppList *out, const char *first_id) {
    if (out->count <= 1) return;
    qsort(out->items, out->count, sizeof(AtxAppEntry), cmp_app);
    for (size_t i = 0; i < out->count; i++) {
        if (strcmp(out->items[i].id, first_id) == 0) {
            if (i > 0) {
                AtxAppEntry tmp = out->items[i];
                memmove(&out->items[1], &out->items[0],
                        i * sizeof(AtxAppEntry));
                out->items[0] = tmp;
            }
            break;
        }
    }
}

void atx_apps_discover(AtxAppKind kind, AtxAppList *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    discover_desktop(kind, out);
    discover_path_fallbacks(kind, out);
    move_first(out, kind == ATX_APP_TERMINAL ? "atlas-terminal" : "atlas-edit");
}

static char **argv_from_ptr_array(GPtrArray *v) {
    g_ptr_array_add(v, NULL);
    return (char **)g_ptr_array_free(v, FALSE);
}

/* Terminal-specific syntax for running a command instead of the shell. */
static void append_terminal_command(GPtrArray *v, const char *term_id,
                                    const char *dir, const char *cmd,
                                    const char *const *args) {
    if (strcmp(term_id, "atlas-terminal") == 0) {
        if (dir && *dir) {
            g_ptr_array_add(v, g_strdup("-d"));
            g_ptr_array_add(v, g_strdup(dir));
        }
        g_ptr_array_add(v, g_strdup("-e"));
    } else if (strcmp(term_id, "xterm") == 0 ||
               strcmp(term_id, "uxterm") == 0 ||
               strcmp(term_id, "alacritty") == 0 ||
               strcmp(term_id, "konsole") == 0 ||
               strcmp(term_id, "st") == 0 || strcmp(term_id, "urxvt") == 0) {
        g_ptr_array_add(v, g_strdup("-e"));
    } else if (strcmp(term_id, "kitty") == 0 ||
               strcmp(term_id, "foot") == 0 ||
               strcmp(term_id, "footclient") == 0) {
        /* Program arguments follow the terminal binary directly. */
    } else if (strcmp(term_id, "xfce4-terminal") == 0 ||
               strcmp(term_id, "terminator") == 0) {
        g_ptr_array_add(v, g_strdup("-x"));
    } else if (strcmp(term_id, "gnome-terminal") == 0) {
        g_ptr_array_add(v, g_strdup("--"));
    } else if (strcmp(term_id, "wezterm") == 0) {
        g_ptr_array_add(v, g_strdup("start"));
        if (dir && *dir) {
            g_ptr_array_add(v, g_strdup("--cwd"));
            g_ptr_array_add(v, g_strdup(dir));
        }
        g_ptr_array_add(v, g_strdup("--"));
    } else {
        g_ptr_array_add(v, g_strdup("-e"));
    }
    g_ptr_array_add(v, g_strdup(cmd));
    for (size_t i = 0; args && args[i]; i++)
        g_ptr_array_add(v, g_strdup(args[i]));
}

bool atx_apps_spawn_terminal(const char *term_exe, const char *term_id,
                             const char *dir, GError **err) {
    if (!term_exe || !*term_exe) return false;
    GPtrArray *v = g_ptr_array_new();
    g_ptr_array_add(v, g_strdup(term_exe));
    if (term_id && strcmp(term_id, "atlas-terminal") == 0 && dir && *dir) {
        g_ptr_array_add(v, g_strdup("-d"));
        g_ptr_array_add(v, g_strdup(dir));
    }
    char **argv = argv_from_ptr_array(v);
    bool ok = g_spawn_async(dir, argv, NULL, G_SPAWN_DEFAULT, NULL, NULL,
                            NULL, err) != FALSE;
    g_strfreev(argv);
    return ok;
}

bool atx_apps_spawn_in_terminal(const char *term_exe, const char *term_id,
                                const char *dir, const char *cmd,
                                const char *const *args, GError **err) {
    if (!term_exe || !*term_exe || !cmd || !*cmd) return false;
    /* COSMIC Terminal has no command flag yet. */
    if (term_id && strcmp(term_id, "cosmic-term") == 0) {
        g_set_error(err, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                    "COSMIC Terminal cannot run a command directly");
        return false;
    }
    GPtrArray *v = g_ptr_array_new();
    g_ptr_array_add(v, g_strdup(term_exe));
    append_terminal_command(v, term_id && *term_id ? term_id : "", dir, cmd,
                            args);
    char **argv = argv_from_ptr_array(v);
    bool ok = g_spawn_async(dir, argv, NULL, G_SPAWN_DEFAULT, NULL, NULL,
                            NULL, err) != FALSE;
    g_strfreev(argv);
    return ok;
}

bool atx_apps_launch_editor(const AtxAppEntry *app, const char *path,
                            const char *term_id, const char *term_exe,
                            GError **err) {
    if (!app || !path) return false;
    if (app->terminal) {
        const char *cmd_args[2] = {path, NULL};
        char *tdir = g_path_get_dirname(path);
        bool ok = atx_apps_spawn_in_terminal(term_exe, term_id, tdir, app->exe,
                                             cmd_args, err);
        g_free(tdir);
        return ok;
    }
    if (strcmp(app->id, "atlas-edit") == 0) {
        char *dir = g_path_get_dirname(path);
        char *arg_path = g_strdup(path);
        char dash[] = "--";
        gchar *argv[4] = {app->exe, dash, arg_path, NULL};
        bool ok = g_spawn_async(dir, argv, NULL, G_SPAWN_DEFAULT, NULL, NULL,
                                NULL, err) != FALSE;
        g_free(arg_path);
        g_free(dir);
        return ok;
    }
    if (app->desktop_id) {
        GDesktopAppInfo *info = g_desktop_app_info_new(app->desktop_id);
        if (info) {
            GFile *file = g_file_new_for_path(path);
            GList *files = g_list_append(NULL, file);
            gboolean ok = g_app_info_launch(G_APP_INFO(info), files, NULL, err);
            g_list_free(files);
            g_object_unref(file);
            g_object_unref(info);
            if (ok) return true;
            if (err && *err) {
                /* Fall back to spawning the executable directly. */
                g_clear_error(err);
            }
        }
    }
    char *dir = g_path_get_dirname(path);
    char *arg_path = g_strdup(path);
    gchar *argv[3] = {app->exe, arg_path, NULL};
    bool ok = g_spawn_async(dir, argv, NULL, G_SPAWN_DEFAULT, NULL, NULL,
                            NULL, err) != FALSE;
    g_free(arg_path);
    g_free(dir);
    return ok;
}
