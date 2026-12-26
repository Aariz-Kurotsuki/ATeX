#ifndef ATX_UI_APPS_H
#define ATX_UI_APPS_H

#include <stdbool.h>
#include <stddef.h>

#include <gio/gio.h>

typedef enum {
    ATX_APP_EDITOR = 0,
    ATX_APP_TERMINAL
} AtxAppKind;

typedef struct {
    char *id;         /* executable basename, persisted in config */
    char *name;       /* human-readable label */
    char *exe;        /* canonical absolute executable path */
    char *desktop_id; /* GDesktopAppInfo id when discovered from a .desktop */
    bool terminal;    /* editor that must run inside a terminal */
} AtxAppEntry;

typedef struct {
    AtxAppEntry *items;
    size_t count;
} AtxAppList;

/* Discover installed editors or terminal emulators. Does not touch the
 * network or run any external process beyond PATH lookups. */
void atx_apps_discover(AtxAppKind kind, AtxAppList *out);
void atx_apps_clear(AtxAppList *list);
const AtxAppEntry *atx_apps_find(const AtxAppList *list, const char *id);
bool atx_apps_terminal_runs_commands(const char *term_id);

/* Launch helpers. All return true when the process was started. */
bool atx_apps_launch_editor(const AtxAppEntry *app, const char *path,
                            const char *term_id, const char *term_exe,
                            GError **err);
bool atx_apps_spawn_terminal(const char *term_exe, const char *term_id,
                             const char *dir, GError **err);
bool atx_apps_spawn_in_terminal(const char *term_exe, const char *term_id,
                                const char *dir, const char *cmd,
                                const char *const *args, GError **err);

#endif
