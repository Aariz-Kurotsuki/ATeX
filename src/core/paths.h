#ifndef ATX_CORE_PATHS_H
#define ATX_CORE_PATHS_H

#include <stddef.h>

#include "core/error.h"

typedef struct {
    char *home;
    char *config_home;
    char *cache_home;
    char *data_home;
    char *state_home;
} AtxDirs;

/* Resolve XDG/ATLAS base directories. Caller must call atx_dirs_free(). */
int atx_dirs_init(AtxDirs *dirs, AtxError *err);
void atx_dirs_free(AtxDirs *dirs);

/* Lexical path helpers; never resolve symlinks or touch the filesystem. */
int atx_path_is_absolute(const char *path);
char *atx_path_join(const char *a, const char *b, AtxError *err);
char *atx_path_normalize(const char *path, AtxError *err);
char *atx_path_expand_home(const char *path, const char *home, AtxError *err);
char *atx_path_display(const char *path, const char *home, AtxError *err);
char *atx_path_basename_dup(const char *path, AtxError *err);
char *atx_path_dirname_dup(const char *path, AtxError *err);

/* Filesystem helpers used by config/status/cache writers. */
int atx_mkdir_p(const char *path, AtxError *err);
int atx_write_file_atomic(const char *path, const void *data, size_t len,
                          AtxError *err);

#endif
