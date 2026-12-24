#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "ui/debug.h"
#include "ui/portal.h"
#include "ui/ui.h"

#ifndef ATX_VERSION
#define ATX_VERSION "0.1.0"
#endif

int main(int argc, char **argv) {
    const char *path = NULL;
    bool portal_mode = false;
    bool debug = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("Usage: atex-ui [--debug] [--portal] [PATH]\n"
                   "ATEX file manager (GTK3 + Cairo)\n"
                   "  --debug   log startup/navigation/runtime diagnostics to "
                   "stderr\n"
                   "  --portal  serve the XDG portal file chooser backend\n");
            return 0;
        }
        if (strcmp(argv[i], "--version") == 0) {
            printf("atex-ui %s\n", ATX_VERSION);
            return 0;
        }
        if (strcmp(argv[i], "--debug") == 0) {
            debug = true;
            continue;
        }
        if (strcmp(argv[i], "--portal") == 0) {
            portal_mode = true;
            continue;
        }
        if (!path && argv[i][0] != '-') {
            path = argv[i];
        } else {
            fprintf(stderr, "atex-ui: unexpected argument: %s\n", argv[i]);
            return 2;
        }
    }
    atx_ui_debug_init(debug);
    atx_ui_debug("start version=%s mode=%s path=%s", ATX_VERSION,
                 portal_mode ? "portal" : "ui", path ? path : "(cwd)");
    int rc = portal_mode ? atx_portal_run() : atx_ui_run(argc, argv, path);
    atx_ui_debug("exit code=%d", rc);
    return rc;
}
