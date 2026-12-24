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
    cfg->view = ATX_VIEW_DETAILS;
    cfg->confirm_delete = true;
    cfg->follow_symlinks = false;
    cfg->durable_copies = false;
    cfg->watch = true;
    cfg->thumbnails = false;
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
    free(buf);
    free(path);
    return 0;
}
