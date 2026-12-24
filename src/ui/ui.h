#ifndef ATX_UI_H
#define ATX_UI_H

#include "core/config.h"

/* Launch the ATEX GTK3 UI. start_path may be NULL (current directory).
 * Returns the process exit code (0 success, 1 failure). */
int atx_ui_run(int argc, char **argv, const char *start_path);

/* Install/refresh the ATEX CSS for the given config on the default screen.
 * Used by dialogs and the standalone portal process without a main window. */
void atx_ui_install_theme(const AtxConfig *cfg);

#endif
