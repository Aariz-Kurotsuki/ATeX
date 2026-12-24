#ifndef ATX_CORE_THEME_H
#define ATX_CORE_THEME_H

#include <stdbool.h>
#include <stddef.h>

/* "#rrggbb" plus NUL. */
#define ATX_COLOR_LEN 8

typedef struct {
    const char *id;
    const char *label;
    const char *bg;             /* window background */
    const char *surface;        /* content / file-view background */
    const char *sidebar;        /* sidebar background */
    const char *header;         /* header, navigation and command bars */
    const char *text;           /* primary foreground */
    const char *accent;         /* selection, focus and highlights */
    const char *selection_text; /* foreground on accent */
    const char *border;         /* separators and outlines */
    const char *hover;          /* hover / highlight background */
    const char *selection;      /* selected item background */
    const char *text_dim;       /* secondary / dimmed foreground */
    const char *menu;           /* menus, popovers and tooltips */
    const char *tab;            /* active tab / title tab background */
    const char *status;         /* status bar background */
    const char *scrollbar;      /* scrollbar thumb */
    const char *field;          /* entries, search and button surfaces */
} AtxThemePreset;

/* Built-in palettes (not including "system", which follows the GTK theme). */
size_t atx_theme_count(void);
const AtxThemePreset *atx_theme_at(size_t index);
const AtxThemePreset *atx_theme_find(const char *id);

/* Accepts "#rrggbb" or "rrggbb" (case-insensitive) and writes a normalized
 * lowercase "#rrggbb" into out. Returns false for anything else. */
bool atx_color_parse_hex(const char *text, char out[ATX_COLOR_LEN]);

#endif
