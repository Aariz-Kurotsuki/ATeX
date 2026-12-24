#ifndef ATX_UI_DEBUG_H
#define ATX_UI_DEBUG_H

#include <stdbool.h>

#include <glib.h>

/* Terminal diagnostics for the UI process, enabled with --debug. */
void atx_ui_debug_init(bool enabled);
bool atx_ui_debug_enabled(void);
void atx_ui_debug(const char *fmt, ...) G_GNUC_PRINTF(1, 2);

#endif
