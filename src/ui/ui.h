#ifndef ATX_UI_H
#define ATX_UI_H

/* Launch the ATEX GTK3 UI. start_path may be NULL (current directory).
 * Returns the process exit code (0 success, 1 failure). */
int atx_ui_run(int argc, char **argv, const char *start_path);

#endif
