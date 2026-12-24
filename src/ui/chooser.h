#ifndef ATX_UI_CHOOSER_H
#define ATX_UI_CHOOSER_H

#include <gtk/gtk.h>

#include "core/config.h"
#include "core/paths.h"

typedef enum {
    ATX_CHOOSER_FILE = 0,
    ATX_CHOOSER_FOLDER,
    ATX_CHOOSER_SAVE
} AtxChooserMode;

typedef struct {
    GtkWindow *parent;
    const AtxDirs *dirs;
    const AtxConfig *cfg;
    const char *title;
    const char *initial_path;
    AtxChooserMode mode;
    const char *accept_label;
    /* SAVE mode: suggested file name. */
    const char *suggested_name;
    /* FILE mode: allow selecting more than one file. */
    bool multiple;
} AtxChooserOptions;

/* Show the ATEX file/folder chooser as a modal dialog. Returns a newly
 * allocated NULL-terminated array of selected paths, or NULL when cancelled.
 * Free the result with g_strfreev(). The dialog scans folders on a worker
 * thread while the nested main loop keeps the application responsive. */
char **atx_chooser_run_paths(const AtxChooserOptions *opts);

/* Convenience wrapper returning a single path (newly allocated, free with
 * g_free()), or NULL when cancelled. */
char *atx_chooser_run(GtkWindow *parent, const AtxDirs *dirs,
                      const AtxConfig *cfg, const char *title,
                      const char *initial_path, AtxChooserMode mode,
                      const char *accept_label);

/* Cancel whichever chooser dialog is currently open (used by the portal
 * backend's Request.Close handler). */
void atx_chooser_cancel_active(void);

/* Whether a chooser dialog is currently open. */
bool atx_chooser_active(void);

#endif
