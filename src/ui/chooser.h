#ifndef ATX_UI_CHOOSER_H
#define ATX_UI_CHOOSER_H

#include <gtk/gtk.h>

#include "core/config.h"
#include "core/paths.h"

typedef enum {
    ATX_CHOOSER_FILE = 0,
    ATX_CHOOSER_FOLDER
} AtxChooserMode;

/* Show the ATEX file/folder chooser as a modal dialog and return the chosen
 * path (newly allocated, free with g_free()), or NULL when cancelled. The
 * dialog is non-blockingly scanned on a worker thread; the nested main loop
 * keeps the application responsive. */
char *atx_chooser_run(GtkWindow *parent, const AtxDirs *dirs,
                      const AtxConfig *cfg, const char *title,
                      const char *initial_path, AtxChooserMode mode,
                      const char *accept_label);

#endif
