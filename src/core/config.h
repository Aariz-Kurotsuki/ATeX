#ifndef ATX_CORE_CONFIG_H
#define ATX_CORE_CONFIG_H

#include <stdbool.h>

#include "core/error.h"
#include "core/paths.h"
#include "core/theme.h"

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

typedef enum {
    ATX_DENSITY_COMPACT = 0,
    ATX_DENSITY_NORMAL,
    ATX_DENSITY_COMFORTABLE
} AtxDensity;

#define ATX_APP_ID_LEN 64

typedef struct {
    bool show_hidden;
    AtxSortKey sort_key;
    bool sort_descending;
    AtxViewMode view;
    int icon_size; /* grid icon size in pixels (48..128, default 88) */
    AtxDensity density; /* row/cell spacing and toolbar padding */
    int sidebar_width; /* pixels (160..400, default 214) */
    /* "system", a palette id from core/theme.h, or "custom". */
    char theme[16];
    /* Effective colors for preset/custom themes; empty when theme=system. */
    char color_bg[ATX_COLOR_LEN];
    char color_surface[ATX_COLOR_LEN];
    char color_sidebar[ATX_COLOR_LEN];
    char color_header[ATX_COLOR_LEN];
    char color_text[ATX_COLOR_LEN];
    char color_accent[ATX_COLOR_LEN];
    char color_selection_text[ATX_COLOR_LEN];
    char color_border[ATX_COLOR_LEN];
    char color_hover[ATX_COLOR_LEN];
    char color_selection[ATX_COLOR_LEN];
    char color_text_dim[ATX_COLOR_LEN];
    char color_menu[ATX_COLOR_LEN];
    char color_tab[ATX_COLOR_LEN];
    char color_status[ATX_COLOR_LEN];
    char color_scrollbar[ATX_COLOR_LEN];
    char color_field[ATX_COLOR_LEN];
    int header_transparency; /* percent 0..80, default 0 (opaque) */
    bool header_blur; /* ask compositor to blur behind the header bars */
    int sidebar_transparency; /* percent 0..80, default 0 (opaque) */
    bool sidebar_blur; /* ask compositor to blur behind the sidebar */
    bool confirm_delete;
    bool follow_symlinks;
    bool durable_copies;
    bool watch;
    bool thumbnails;
    bool terminal; /* embedded terminal panel visible */
    /* "ask", or an installed editor app id such as "atlas-edit". */
    char editor[ATX_APP_ID_LEN];
    /* "atlas" (auto: ATLAS-Terminal first), "embedded", or a terminal id. */
    char terminal_app[ATX_APP_ID_LEN];
} AtxConfig;

void atx_config_init(AtxConfig *cfg);
char *atx_config_path(const AtxDirs *dirs, AtxError *err);
int atx_config_load(AtxConfig *cfg, const AtxDirs *dirs, AtxError *err);
int atx_config_save(const AtxConfig *cfg, const AtxDirs *dirs, AtxError *err);

#endif
