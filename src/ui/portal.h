#ifndef ATX_UI_PORTAL_H
#define ATX_UI_PORTAL_H

#include "core/config.h"
#include "core/paths.h"

/* Register atex-ui as the XDG desktop portal FileChooser backend on the
 * current session bus. Safe to call when no session bus or another backend
 * owns the name. Returns 0 on success, -1 if registration failed. */
int atx_portal_attach(const AtxDirs *dirs, const AtxConfig *cfg);

/* Unregister the portal backend (called before shutdown). */
void atx_portal_detach(void);

/* Run atex-ui as a standalone portal backend (D-Bus activated via
 * `atex-ui --portal`). Returns the process exit code. */
int atx_portal_run(void);

#endif
