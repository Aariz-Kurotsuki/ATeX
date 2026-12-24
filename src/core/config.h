#ifndef ATX_CORE_CONFIG_H
#define ATX_CORE_CONFIG_H

#include <stdbool.h>

#include "core/error.h"
#include "core/paths.h"

typedef enum {
    ATX_SORT_NAME = 0,
    ATX_SORT_SIZE,
    ATX_SORT_TYPE,
    ATX_SORT_MODIFIED
} AtxSortKey;

typedef enum {
    ATX_VIEW_DETAILS = 0,
    ATX_VIEW_LIST,
    ATX_VIEW_GRID
} AtxViewMode;

typedef struct {
    bool show_hidden;
    AtxSortKey sort_key;
    bool sort_descending;
    AtxViewMode view;
    bool confirm_delete;
    bool follow_symlinks;
    bool durable_copies;
    bool watch;
    bool thumbnails;
} AtxConfig;

void atx_config_init(AtxConfig *cfg);
char *atx_config_path(const AtxDirs *dirs, AtxError *err);
int atx_config_load(AtxConfig *cfg, const AtxDirs *dirs, AtxError *err);

#endif
