#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "ui/portal.h"
#include "ui/ui.h"

#ifndef ATX_VERSION
#define ATX_VERSION "0.1.0"
#endif

int main(int argc, char **argv) {
    const char *path = NULL;
    bool portal_mode = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("Usage: atex-ui [--portal] [PATH]\n"
                   "ATEX file manager (GTK3 + Cairo)\n"
                   "  --portal  serve the XDG portal file chooser backend\n");
            return 0;
        }
        if (strcmp(argv[i], "--version") == 0) {
            printf("atex-ui %s\n", ATX_VERSION);
            return 0;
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
    if (portal_mode) return atx_portal_run();
    return atx_ui_run(argc, argv, path);
}
