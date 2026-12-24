#ifndef ATX_UI_TERMINAL_H
#define ATX_UI_TERMINAL_H

#include <gtk/gtk.h>

#include "core/config.h"

/* Lightweight embedded terminal for the explorer (libvterm + PTY + Cairo).
 * The widget is created lazily by the UI; no process or timer exists until
 * atx_terminal_new() runs. If the build has no libvterm, every constructor
 * returns NULL and atx_terminal_available() is false. */
typedef struct AtxTerminal AtxTerminal;
typedef void (*AtxTerminalExitFn)(AtxTerminal *term, int status,
                                  gpointer user_data);

bool atx_terminal_available(void);
AtxTerminal *atx_terminal_new(const AtxConfig *cfg, const char *cwd);
GtkWidget *atx_terminal_widget(AtxTerminal *term);
void atx_terminal_focus(AtxTerminal *term);
void atx_terminal_set_exit_callback(AtxTerminal *term, AtxTerminalExitFn cb,
                                    gpointer user_data);
void atx_terminal_restart(AtxTerminal *term, const char *cwd);
bool atx_terminal_running(const AtxTerminal *term);
const char *atx_terminal_cwd(const AtxTerminal *term);
void atx_terminal_apply_config(AtxTerminal *term, const AtxConfig *cfg);
void atx_terminal_free(AtxTerminal *term);

#endif
