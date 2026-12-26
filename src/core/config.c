#include "core/config.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define ATX_CONFIG_LIMIT (1024 * 1024)

void atx_config_init(AtxConfig *cfg) {
    if (!cfg) return;
    memset(cfg, 0, sizeof *cfg);
    cfg->show_hidden = false;
    cfg->sort_key = ATX_SORT_NAME;
    cfg->sort_descending = false;
    cfg->view = ATX_VIEW_GRID;
    cfg->icon_size = 88;
    cfg->density = ATX_DENSITY_NORMAL;
    cfg->sidebar_width = 214;
    cfg->theme[0] = '\0';
    snprintf(cfg->theme, sizeof cfg->theme, "%s", "system");
    cfg->color_bg[0] = '\0';
    cfg->color_surface[0] = '\0';
    cfg->color_sidebar[0] = '\0';
    cfg->color_header[0] = '\0';
    cfg->color_text[0] = '\0';
    cfg->color_accent[0] = '\0';
    cfg->color_selection_text[0] = '\0';
    cfg->color_border[0] = '\0';
    cfg->color_hover[0] = '\0';
    cfg->color_selection[0] = '\0';
    cfg->color_text_dim[0] = '\0';
    cfg->color_menu[0] = '\0';
    cfg->color_tab[0] = '\0';
    cfg->color_status[0] = '\0';
    cfg->color_scrollbar[0] = '\0';
    cfg->color_field[0] = '\0';
    cfg->header_transparency = 0;
    cfg->header_blur = false;
    cfg->sidebar_transparency = 0;
    cfg->sidebar_blur = false;
    cfg->confirm_delete = true;
    cfg->follow_symlinks = false;
    cfg->durable_copies = false;
    cfg->watch = true;
    cfg->thumbnails = false;
    cfg->terminal = false;
    snprintf(cfg->editor, sizeof cfg->editor, "%s", "ask");
    snprintf(cfg->terminal_app, sizeof cfg->terminal_app, "%s", "atlas");
}

char *atx_config_path(const AtxDirs *dirs, AtxError *err) {
    if (!dirs || !dirs->config_home) {
        atx_error_set(err, ATX_ERR_INVALID, "config directory unavailable");
        return NULL;
    }
    char *dir = atx_path_join(dirs->config_home, "atex", err);
    if (!dir) return NULL;
    char *path = atx_path_join(dir, "atex.conf", err);
    free(dir);
    return path;
}

static int lower_eq(const char *a, const char *b) {
    if (!a || !b) return 0;
    for (; *a && *b; a++, b++) {
        char ca = *a, cb = *b;
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
        if (ca != cb) return 0;
    }
    return *a == '\0' && *b == '\0';
}

static void copy_text(char *dst, size_t n, const char *src) {
    if (!dst || n == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, n, "%s", src);
}

static void set_color(char dst[ATX_COLOR_LEN], const char *text) {
    char norm[ATX_COLOR_LEN];
    if (atx_color_parse_hex(text, norm))
        memcpy(dst, norm, ATX_COLOR_LEN);
    else
        dst[0] = '\0';
}

static void clear_theme_colors(AtxConfig *cfg) {
    cfg->color_bg[0] = '\0';
    cfg->color_surface[0] = '\0';
    cfg->color_sidebar[0] = '\0';
    cfg->color_header[0] = '\0';
    cfg->color_text[0] = '\0';
    cfg->color_accent[0] = '\0';
    cfg->color_selection_text[0] = '\0';
    cfg->color_border[0] = '\0';
    cfg->color_hover[0] = '\0';
    cfg->color_selection[0] = '\0';
    cfg->color_text_dim[0] = '\0';
    cfg->color_menu[0] = '\0';
    cfg->color_tab[0] = '\0';
    cfg->color_status[0] = '\0';
    cfg->color_scrollbar[0] = '\0';
    cfg->color_field[0] = '\0';
}

static void apply_preset_colors(AtxConfig *cfg, const AtxThemePreset *p) {
    set_color(cfg->color_bg, p->bg);
    set_color(cfg->color_surface, p->surface);
    set_color(cfg->color_sidebar, p->sidebar);
    set_color(cfg->color_header, p->header);
    set_color(cfg->color_text, p->text);
    set_color(cfg->color_accent, p->accent);
    set_color(cfg->color_selection_text, p->selection_text);
    set_color(cfg->color_border, p->border);
    set_color(cfg->color_hover, p->hover);
    set_color(cfg->color_selection, p->selection);
    set_color(cfg->color_text_dim, p->text_dim);
    set_color(cfg->color_menu, p->menu);
    set_color(cfg->color_tab, p->tab);
    set_color(cfg->color_status, p->status);
    set_color(cfg->color_scrollbar, p->scrollbar);
    set_color(cfg->color_field, p->field);
}

static void normalize_theme(AtxConfig *cfg) {
    if (!cfg->theme[0] || lower_eq(cfg->theme, "system")) {
        copy_text(cfg->theme, sizeof cfg->theme, "system");
        clear_theme_colors(cfg);
        return;
    }
    const AtxThemePreset *preset = atx_theme_find(cfg->theme);
    if (preset) {
        copy_text(cfg->theme, sizeof cfg->theme, preset->id);
        apply_preset_colors(cfg, preset);
        return;
    }
    if (!lower_eq(cfg->theme, "custom")) {
        copy_text(cfg->theme, sizeof cfg->theme, "system");
        clear_theme_colors(cfg);
        return;
    }
    copy_text(cfg->theme, sizeof cfg->theme, "custom");
    const AtxThemePreset *fallback = atx_theme_find("light");
    if (fallback) {
        if (!cfg->color_bg[0]) set_color(cfg->color_bg, fallback->bg);
        if (!cfg->color_surface[0])
            set_color(cfg->color_surface, fallback->surface);
        if (!cfg->color_sidebar[0])
            set_color(cfg->color_sidebar, fallback->sidebar);
        if (!cfg->color_header[0])
            set_color(cfg->color_header, fallback->header);
        if (!cfg->color_text[0]) set_color(cfg->color_text, fallback->text);
        if (!cfg->color_accent[0])
            set_color(cfg->color_accent, fallback->accent);
        if (!cfg->color_selection_text[0])
            set_color(cfg->color_selection_text, fallback->selection_text);
        if (!cfg->color_border[0])
            set_color(cfg->color_border, fallback->border);
        if (!cfg->color_hover[0])
            set_color(cfg->color_hover, fallback->hover);
        if (!cfg->color_selection[0])
            set_color(cfg->color_selection, fallback->selection);
        if (!cfg->color_text_dim[0])
            set_color(cfg->color_text_dim, fallback->text_dim);
        if (!cfg->color_menu[0])
            set_color(cfg->color_menu, fallback->menu);
        if (!cfg->color_tab[0])
            set_color(cfg->color_tab, fallback->tab);
        if (!cfg->color_status[0])
            set_color(cfg->color_status, fallback->status);
        if (!cfg->color_scrollbar[0])
            set_color(cfg->color_scrollbar, fallback->scrollbar);
        if (!cfg->color_field[0])
            set_color(cfg->color_field, fallback->field);
    }
}

static int parse_bool(const char *s, bool *out) {
    if (lower_eq(s, "true") || lower_eq(s, "1") ||
        lower_eq(s, "yes") || lower_eq(s, "on")) {
        *out = true;
        return 1;
    }
    if (lower_eq(s, "false") || lower_eq(s, "0") ||
        lower_eq(s, "no") || lower_eq(s, "off")) {
        *out = false;
        return 1;
    }
    return 0;
}

static char *trim(char *s) {
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' ||
                     s[n - 1] == '\r' || s[n - 1] == '\n')) {
        s[--n] = '\0';
    }
    return s;
}

static bool valid_app_id(const char *s) {
    if (!s || !*s) return false;
    size_t n = strlen(s);
    if (n >= ATX_APP_ID_LEN) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '+' || c == '-' ||
              c == '_' || c == '.' || c == '@'))
            return false;
    }
    return true;
}

static void apply_pair(AtxConfig *cfg, char *key, char *value) {
    if (lower_eq(key, "show_hidden")) {
        (void)parse_bool(value, &cfg->show_hidden);
    } else if (lower_eq(key, "sort")) {
        if (lower_eq(value, "name")) cfg->sort_key = ATX_SORT_NAME;
        else if (lower_eq(value, "size")) cfg->sort_key = ATX_SORT_SIZE;
        else if (lower_eq(value, "type")) cfg->sort_key = ATX_SORT_TYPE;
        else if (lower_eq(value, "modified") || lower_eq(value, "mtime"))
            cfg->sort_key = ATX_SORT_MODIFIED;
    } else if (lower_eq(key, "sort_descending") || lower_eq(key, "sort_desc")) {
        (void)parse_bool(value, &cfg->sort_descending);
    } else if (lower_eq(key, "view")) {
        if (lower_eq(value, "details")) cfg->view = ATX_VIEW_DETAILS;
        else if (lower_eq(value, "list") || lower_eq(value, "compact"))
            cfg->view = ATX_VIEW_LIST;
        else if (lower_eq(value, "grid") || lower_eq(value, "icons"))
            cfg->view = ATX_VIEW_GRID;
    } else if (lower_eq(key, "icon_size")) {
        char *end = NULL;
        long n = strtol(value, &end, 10);
        if (end && end != value && *end == '\0') {
            if (n < 48) n = 48;
            if (n > 128) n = 128;
            cfg->icon_size = (int)n;
        } else if (lower_eq(value, "small")) {
            cfg->icon_size = 64;
        } else if (lower_eq(value, "medium")) {
            cfg->icon_size = 88;
        } else if (lower_eq(value, "large")) {
            cfg->icon_size = 112;
        }
    } else if (lower_eq(key, "header_transparency")) {
        char *end = NULL;
        long n = strtol(value, &end, 10);
        if (end && end != value && *end == '\0') {
            if (n < 0) n = 0;
            if (n > 80) n = 80;
            cfg->header_transparency = (int)n;
        } else if (end && end != value && end[0] == '%' && end[1] == '\0') {
            if (n < 0) n = 0;
            if (n > 80) n = 80;
            cfg->header_transparency = (int)n;
        }
    } else if (lower_eq(key, "header_blur")) {
        (void)parse_bool(value, &cfg->header_blur);
    } else if (lower_eq(key, "sidebar_transparency")) {
        char *end = NULL;
        long n = strtol(value, &end, 10);
        if (end && end != value &&
            (*end == '\0' || (end[0] == '%' && end[1] == '\0'))) {
            if (n < 0) n = 0;
            if (n > 80) n = 80;
            cfg->sidebar_transparency = (int)n;
        }
    } else if (lower_eq(key, "sidebar_blur")) {
        (void)parse_bool(value, &cfg->sidebar_blur);
    } else if (lower_eq(key, "confirm_delete")) {
        (void)parse_bool(value, &cfg->confirm_delete);
    } else if (lower_eq(key, "follow_symlinks")) {
        (void)parse_bool(value, &cfg->follow_symlinks);
    } else if (lower_eq(key, "durable_copies")) {
        (void)parse_bool(value, &cfg->durable_copies);
    } else if (lower_eq(key, "watch")) {
        (void)parse_bool(value, &cfg->watch);
    } else if (lower_eq(key, "thumbnails")) {
        (void)parse_bool(value, &cfg->thumbnails);
    } else if (lower_eq(key, "terminal") ||
               lower_eq(key, "show_terminal")) {
        (void)parse_bool(value, &cfg->terminal);
    } else if (lower_eq(key, "editor") ||
               lower_eq(key, "text_editor")) {
        if (lower_eq(value, "ask"))
            copy_text(cfg->editor, sizeof cfg->editor, "ask");
        else if (lower_eq(value, "lyra"))
            copy_text(cfg->editor, sizeof cfg->editor, "atlas-edit");
        else if (lower_eq(value, "system") || lower_eq(value, "default"))
            copy_text(cfg->editor, sizeof cfg->editor, "ask");
        else if (valid_app_id(value))
            copy_text(cfg->editor, sizeof cfg->editor, value);
    } else if (lower_eq(key, "lyra_suggest") ||
               lower_eq(key, "suggest_lyra")) {
        /* Legacy boolean prompt; system-default choices now map to ask. */
        bool suggest = true;
        if (parse_bool(value, &suggest))
            copy_text(cfg->editor, sizeof cfg->editor, "ask");
        (void)suggest;
    } else if (lower_eq(key, "terminal_app") ||
               lower_eq(key, "open_terminal")) {
        if (lower_eq(value, "atlas"))
            copy_text(cfg->terminal_app, sizeof cfg->terminal_app, "atlas");
        else if (lower_eq(value, "system") || lower_eq(value, "default"))
            copy_text(cfg->terminal_app, sizeof cfg->terminal_app, "embedded");
        else if (valid_app_id(value))
            copy_text(cfg->terminal_app, sizeof cfg->terminal_app, value);
    } else if (lower_eq(key, "density")) {
        if (lower_eq(value, "compact") || lower_eq(value, "dense"))
            cfg->density = ATX_DENSITY_COMPACT;
        else if (lower_eq(value, "normal") || lower_eq(value, "regular"))
            cfg->density = ATX_DENSITY_NORMAL;
        else if (lower_eq(value, "comfortable") || lower_eq(value, "spacious"))
            cfg->density = ATX_DENSITY_COMFORTABLE;
    } else if (lower_eq(key, "sidebar_width")) {
        char *end = NULL;
        long n = strtol(value, &end, 10);
        if (end && end != value && *end == '\0') {
            if (n < 160) n = 160;
            if (n > 400) n = 400;
            cfg->sidebar_width = (int)n;
        }
    } else if (lower_eq(key, "theme")) {
        if (lower_eq(value, "system")) {
            copy_text(cfg->theme, sizeof cfg->theme, "system");
            clear_theme_colors(cfg);
        } else if (lower_eq(value, "custom")) {
            copy_text(cfg->theme, sizeof cfg->theme, "custom");
        } else {
            const AtxThemePreset *preset = atx_theme_find(value);
            if (preset) {
                copy_text(cfg->theme, sizeof cfg->theme, preset->id);
                apply_preset_colors(cfg, preset);
            }
        }
    } else if (lower_eq(key, "color_bg")) {
        set_color(cfg->color_bg, value);
    } else if (lower_eq(key, "color_surface")) {
        set_color(cfg->color_surface, value);
    } else if (lower_eq(key, "color_sidebar")) {
        set_color(cfg->color_sidebar, value);
    } else if (lower_eq(key, "color_header")) {
        set_color(cfg->color_header, value);
    } else if (lower_eq(key, "color_text")) {
        set_color(cfg->color_text, value);
    } else if (lower_eq(key, "color_accent")) {
        set_color(cfg->color_accent, value);
    } else if (lower_eq(key, "color_selection_text")) {
        set_color(cfg->color_selection_text, value);
    } else if (lower_eq(key, "color_border")) {
        set_color(cfg->color_border, value);
    } else if (lower_eq(key, "color_hover")) {
        set_color(cfg->color_hover, value);
    } else if (lower_eq(key, "color_selection")) {
        set_color(cfg->color_selection, value);
    } else if (lower_eq(key, "color_text_dim")) {
        set_color(cfg->color_text_dim, value);
    } else if (lower_eq(key, "color_menu")) {
        set_color(cfg->color_menu, value);
    } else if (lower_eq(key, "color_tab")) {
        set_color(cfg->color_tab, value);
    } else if (lower_eq(key, "color_status")) {
        set_color(cfg->color_status, value);
    } else if (lower_eq(key, "color_scrollbar")) {
        set_color(cfg->color_scrollbar, value);
    } else if (lower_eq(key, "color_field")) {
        set_color(cfg->color_field, value);
    }
    /* Unknown keys are ignored by design. */
}

static void parse_buffer(AtxConfig *cfg, char *buf) {
    char *line = buf;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        char *s = trim(line);
        if (*s && *s != '#' && *s != ';') {
            char *eq = strchr(s, '=');
            if (eq) {
                *eq = '\0';
                char *key = trim(s);
                char *value = trim(eq + 1);
                size_t vn = strlen(value);
                if (vn >= 2 &&
                    ((value[0] == '"' && value[vn - 1] == '"') ||
                     (value[0] == '\'' && value[vn - 1] == '\''))) {
                    value[vn - 1] = '\0';
                    value++;
                }
                apply_pair(cfg, key, value);
            }
        }
        line = nl ? nl + 1 : NULL;
    }
}

int atx_config_load(AtxConfig *cfg, const AtxDirs *dirs, AtxError *err) {
    if (!cfg || !dirs) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    atx_config_init(cfg);
    if (err) atx_error_clear(err);

    char *path = atx_config_path(dirs, err);
    if (!path) return -1;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        if (errno == ENOENT) {
            free(path);
            return 0;
        }
        int e = errno;
        atx_error_set_errno(err, (e == EACCES || e == EPERM) ? ATX_ERR_PERM : ATX_ERR_IO,
                            e, path);
        free(path);
        return -1;
    }
    struct stat st;
    if (fstat(fd, &st) != 0) {
        int e = errno;
        atx_error_set_errno(err, ATX_ERR_IO, e, path);
        close(fd);
        free(path);
        return -1;
    }
    if (!S_ISREG(st.st_mode)) {
        atx_error_set(err, ATX_ERR_INVALID, "%s: not a regular file", path);
        close(fd);
        free(path);
        return -1;
    }
    if (st.st_size < 0 || (uintmax_t)st.st_size > ATX_CONFIG_LIMIT) {
        atx_error_set(err, ATX_ERR_TOO_LARGE, "%s: config too large", path);
        close(fd);
        free(path);
        return -1;
    }
    size_t cap = (size_t)st.st_size + 1;
    char *buf = malloc(cap);
    if (!buf) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        close(fd);
        free(path);
        return -1;
    }
    size_t got = 0;
    while (got < (size_t)st.st_size) {
        ssize_t n = read(fd, buf + got, (size_t)st.st_size - got);
        if (n < 0) {
            if (errno == EINTR) continue;
            int e = errno;
            atx_error_set_errno(err, ATX_ERR_IO, e, path);
            free(buf);
            close(fd);
            free(path);
            return -1;
        }
        if (n == 0) break;
        got += (size_t)n;
    }
    close(fd);
    buf[got] = '\0';
    parse_buffer(cfg, buf);
    normalize_theme(cfg);
    free(buf);
    free(path);
    return 0;
}


int atx_config_save(const AtxConfig *cfg, const AtxDirs *dirs, AtxError *err) {
    if (!cfg || !dirs) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    if (err) atx_error_clear(err);
    char *path = atx_config_path(dirs, err);
    if (!path) return -1;
    char *dir = atx_path_dirname_dup(path, err);
    if (!dir) {
        free(path);
        return -1;
    }
    if (atx_mkdir_p(dir, err) != 0) {
        free(dir);
        free(path);
        return -1;
    }
    free(dir);

    const char *view = cfg->view == ATX_VIEW_DETAILS
                           ? "details"
                           : (cfg->view == ATX_VIEW_LIST ? "list" : "grid");
    const char *sort = cfg->sort_key == ATX_SORT_SIZE
                           ? "size"
                           : (cfg->sort_key == ATX_SORT_TYPE
                                  ? "type"
                                  : (cfg->sort_key == ATX_SORT_MODIFIED
                                         ? "modified"
                                         : "name"));
    AtxConfig saved = *cfg;
    normalize_theme(&saved);
    int icon_size = saved.icon_size;
    if (icon_size < 48) icon_size = 48;
    if (icon_size > 128) icon_size = 128;
    int sidebar_width = saved.sidebar_width;
    if (sidebar_width < 160) sidebar_width = 160;
    if (sidebar_width > 400) sidebar_width = 400;
    int header_transparency = saved.header_transparency;
    if (header_transparency < 0) header_transparency = 0;
    if (header_transparency > 80) header_transparency = 80;
    int sidebar_transparency = saved.sidebar_transparency;
    if (sidebar_transparency < 0) sidebar_transparency = 0;
    if (sidebar_transparency > 80) sidebar_transparency = 80;
    const char *density = saved.density == ATX_DENSITY_COMPACT
                              ? "compact"
                              : (saved.density == ATX_DENSITY_COMFORTABLE
                                     ? "comfortable"
                                     : "normal");
    const char *editor = saved.editor[0] ? saved.editor : "ask";
    const char *terminal_app =
        saved.terminal_app[0] ? saved.terminal_app : "atlas";
    char buf[4096];
    int n = snprintf(buf, sizeof buf,
                     "# atex configuration\n"
                     "show_hidden=%s\n"
                     "sort=%s\n"
                     "sort_descending=%s\n"
                     "view=%s\n"
                     "icon_size=%d\n"
                     "density=%s\n"
                     "sidebar_width=%d\n"
                     "theme=%s\n"
                     "color_bg=%s\n"
                     "color_surface=%s\n"
                     "color_sidebar=%s\n"
                     "color_header=%s\n"
                     "color_text=%s\n"
                     "color_accent=%s\n"
                     "color_selection_text=%s\n"
                     "color_border=%s\n"
                     "color_hover=%s\n"
                     "color_selection=%s\n"
                     "color_text_dim=%s\n"
                     "color_menu=%s\n"
                     "color_tab=%s\n"
                     "color_status=%s\n"
                     "color_scrollbar=%s\n"
                     "color_field=%s\n"
                     "header_transparency=%d\n"
                     "header_blur=%s\n"
                     "sidebar_transparency=%d\n"
                     "sidebar_blur=%s\n"
                     "confirm_delete=%s\n"
                     "follow_symlinks=%s\n"
                     "durable_copies=%s\n"
                     "watch=%s\n"
                     "thumbnails=%s\n"
                     "terminal=%s\n"
                     "editor=%s\n"
                     "terminal_app=%s\n",
                     saved.show_hidden ? "true" : "false", sort,
                     saved.sort_descending ? "true" : "false", view, icon_size,
                     density, sidebar_width, saved.theme, saved.color_bg,
                     saved.color_surface, saved.color_sidebar,
                     saved.color_header, saved.color_text, saved.color_accent,
                     saved.color_selection_text, saved.color_border,
                     saved.color_hover, saved.color_selection,
                     saved.color_text_dim, saved.color_menu, saved.color_tab,
                     saved.color_status, saved.color_scrollbar,
                     saved.color_field,
                     header_transparency,
                     saved.header_blur ? "true" : "false",
                     sidebar_transparency,
                     saved.sidebar_blur ? "true" : "false",
                     saved.confirm_delete ? "true" : "false",
                     saved.follow_symlinks ? "true" : "false",
                     saved.durable_copies ? "true" : "false",
                     saved.watch ? "true" : "false",
                     saved.thumbnails ? "true" : "false",
                     saved.terminal ? "true" : "false",
                     editor, terminal_app);
    if (n < 0 || n >= (int)sizeof buf) {
        free(path);
        atx_error_set(err, ATX_ERR_TOO_LARGE, "config too large");
        return -1;
    }
    int rc = atx_write_file_atomic(path, buf, (size_t)n, err);
    free(path);
    return rc;
}
