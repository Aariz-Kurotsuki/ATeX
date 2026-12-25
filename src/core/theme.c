#include "core/theme.h"

#include <string.h>

static const AtxThemePreset presets[] = {
    /* ATLAS monochrome family. Main canvases stay pure black or white; the
     * accent variants tint only selection, hover and focus/highlight details
     * (never the canvas or primary text). Canvas, border and text slots are
     * identical within each family. */
    {"black", "Black",
     "#050505", "#0d0d0d", "#0a0a0a", "#141414", "#f5f5f5",
     "#ffffff", "#050505", "#2a2a2a",
     "#1c1c1c", "#ffffff", "#8c8c8c", "#141414", "#0d0d0d", "#141414", "#6a6a6a", "#141414"},
    {"black-blue", "Black · Blue",
     "#050505", "#0d0d0d", "#0a0a0a", "#141414", "#f5f5f5",
     "#60a5fa", "#050505", "#2a2a2a",
     "#1c2430", "#60a5fa", "#8c8c8c", "#141414", "#0d0d0d", "#141414", "#6a6a6a", "#141414"},
    {"black-gold", "Black · Gold",
     "#050505", "#0d0d0d", "#0a0a0a", "#141414", "#f5f5f5",
     "#fbbf24", "#050505", "#2a2a2a",
     "#262014", "#fbbf24", "#8c8c8c", "#141414", "#0d0d0d", "#141414", "#6a6a6a", "#141414"},
    {"black-rose", "Black · Rose",
     "#050505", "#0d0d0d", "#0a0a0a", "#141414", "#f5f5f5",
     "#f472b6", "#050505", "#2a2a2a",
     "#281c24", "#f472b6", "#8c8c8c", "#141414", "#0d0d0d", "#141414", "#6a6a6a", "#141414"},
    {"white", "White",
     "#f0f0f0", "#ffffff", "#f7f7f7", "#ffffff", "#101010",
     "#101010", "#ffffff", "#d4d4d4",
     "#e8e8e8", "#101010", "#6a6a6a", "#ffffff", "#ffffff", "#f0f0f0", "#9a9a9a", "#ffffff"},
    {"white-blue", "White · Blue",
     "#f0f0f0", "#ffffff", "#f7f7f7", "#ffffff", "#101010",
     "#2563eb", "#ffffff", "#d4d4d4",
     "#e3ecfb", "#2563eb", "#6a6a6a", "#ffffff", "#ffffff", "#f0f0f0", "#9a9a9a", "#ffffff"},
    {"white-gold", "White · Gold",
     "#f0f0f0", "#ffffff", "#f7f7f7", "#ffffff", "#101010",
     "#b45309", "#ffffff", "#d4d4d4",
     "#f5eee1", "#b45309", "#6a6a6a", "#ffffff", "#ffffff", "#f0f0f0", "#9a9a9a", "#ffffff"},
    {"white-rose", "White · Rose",
     "#f0f0f0", "#ffffff", "#f7f7f7", "#ffffff", "#101010",
     "#db2777", "#ffffff", "#d4d4d4",
     "#f9e5ee", "#db2777", "#6a6a6a", "#ffffff", "#ffffff", "#f0f0f0", "#9a9a9a", "#ffffff"},
    {"light", "Light",
     "#eef1f5", "#ffffff", "#e2e7ee", "#e6eaf0", "#1b2230",
     "#2563eb", "#ffffff", "#c4ccd8",
     "#dbe5f5", "#2563eb", "#5c6677", "#ffffff", "#ffffff", "#e6eaf0", "#9aa6b8", "#ffffff"},
    {"dark", "Dark",
     "#20242c", "#2a2f39", "#191c22", "#232831", "#e8ebf2",
     "#4c8dff", "#ffffff", "#3c4350",
     "#343b47", "#4c8dff", "#a9b1c3", "#2a2f39", "#2a2f39", "#232831", "#7b8496", "#2a2f39"},
    {"midnight", "Midnight",
     "#0f172a", "#172136", "#0c1324", "#121c30", "#dbe6ff",
     "#38bdf8", "#04121e", "#263551",
     "#22304d", "#38bdf8", "#93a6c9", "#172136", "#172136", "#121c30", "#64769a", "#172136"},
    {"nord", "Nord",
     "#2e3440", "#3b4252", "#272c36", "#2b303b", "#eceff4",
     "#88c0d0", "#1e2430", "#4c566a",
     "#434c5e", "#88c0d0", "#a7b1c4", "#3b4252", "#3b4252", "#2b303b", "#7f8a9e", "#3b4252"},
    {"forest", "Forest",
     "#1d2a22", "#24362b", "#16221b", "#1a2820", "#e6f2e9",
     "#4ade80", "#0a1f12", "#355443",
     "#2d4738", "#4ade80", "#9fb8a8", "#24362b", "#24362b", "#1a2820", "#6b8475", "#24362b"},
    {"rose", "Rose",
     "#f7edf1", "#fff8fa", "#efe1e7", "#f2e5ea", "#3a2430",
     "#d9467a", "#ffffff", "#d9bfc9",
     "#f6dfe7", "#d9467a", "#7a5c68", "#fff8fa", "#fff8fa", "#f2e5ea", "#b69aa8", "#fff8fa"},
};

size_t atx_theme_count(void) {
    return sizeof presets / sizeof presets[0];
}

const AtxThemePreset *atx_theme_at(size_t index) {
    if (index >= atx_theme_count()) return NULL;
    return &presets[index];
}

static int ascii_lower_eq(const char *a, const char *b) {
    if (!a || !b) return 0;
    for (; *a && *b; a++, b++) {
        char ca = *a, cb = *b;
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
        if (ca != cb) return 0;
    }
    return *a == '\0' && *b == '\0';
}

const AtxThemePreset *atx_theme_find(const char *id) {
    if (!id) return NULL;
    for (size_t i = 0; i < atx_theme_count(); i++) {
        if (ascii_lower_eq(id, presets[i].id)) return &presets[i];
    }
    return NULL;
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool atx_color_parse_hex(const char *text, char out[ATX_COLOR_LEN]) {
    if (!text || !out) return false;
    if (text[0] == '#') text++;
    if (strlen(text) != 6) return false;
    for (int i = 0; i < 6; i++) {
        if (hex_digit(text[i]) < 0) return false;
    }
    static const char digits[] = "0123456789abcdef";
    out[0] = '#';
    for (int i = 0; i < 6; i++) {
        int v = hex_digit(text[i]);
        out[i + 1] = digits[v];
    }
    out[7] = '\0';
    return true;
}
