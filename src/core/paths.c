#include "core/paths.h"

#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

static char *dup_str(const char *s, AtxError *err) {
    if (!s) {
        atx_error_set(err, ATX_ERR_INVALID, "null string");
        return NULL;
    }
    size_t n = strlen(s) + 1;
    char *out = malloc(n);
    if (!out) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return NULL;
    }
    memcpy(out, s, n);
    return out;
}

int atx_path_is_absolute(const char *path) {
    return path && path[0] == '/';
}

/* Returns 0 when the variable is unset/relative (out=NULL), 1 when a valid
 * absolute value was copied to out, -1 on allocation failure. */
static int env_abs(const char *name, char **out, AtxError *err) {
    *out = NULL;
    const char *v = getenv(name);
    if (!v || !v[0] || v[0] != '/') return 0;
    *out = dup_str(v, err);
    return *out ? 1 : -1;
}

static char *home_dir(AtxError *err) {
    const char *env = getenv("HOME");
    if (env && env[0] == '/')
        return dup_str(env, err);
    struct passwd *pw = getpwuid(getuid());
    if (pw && pw->pw_dir && pw->pw_dir[0])
        return dup_str(pw->pw_dir, err);
    atx_error_set(err, ATX_ERR_INVALID, "cannot determine home directory");
    return NULL;
}

int atx_dirs_init(AtxDirs *dirs, AtxError *err) {
    if (!dirs) {
        atx_error_set(err, ATX_ERR_INVALID, "null dirs");
        return -1;
    }
    memset(dirs, 0, sizeof *dirs);
    if (err) atx_error_clear(err);

    dirs->home = home_dir(err);
    if (!dirs->home) goto fail;

    int r = env_abs("XDG_CONFIG_HOME", &dirs->config_home, err);
    if (r < 0) goto fail;
    if (r == 0) {
        dirs->config_home = atx_path_join(dirs->home, ".config", err);
        if (!dirs->config_home) goto fail;
    }

    r = env_abs("XDG_DATA_HOME", &dirs->data_home, err);
    if (r < 0) goto fail;
    if (r == 0) {
        dirs->data_home = atx_path_join(dirs->home, ".local/share", err);
        if (!dirs->data_home) goto fail;
    }

    r = env_abs("XDG_STATE_HOME", &dirs->state_home, err);
    if (r < 0) goto fail;
    if (r == 0) {
        dirs->state_home = atx_path_join(dirs->home, ".local/state", err);
        if (!dirs->state_home) goto fail;
    }

    /* Family contract: $ATLAS_CACHE_DIR beats XDG_CACHE_HOME. */
    r = env_abs("ATLAS_CACHE_DIR", &dirs->cache_home, err);
    if (r < 0) goto fail;
    if (r == 0) {
        r = env_abs("XDG_CACHE_HOME", &dirs->cache_home, err);
        if (r < 0) goto fail;
    }
    if (r == 0) {
        dirs->cache_home = atx_path_join(dirs->home, ".cache", err);
        if (!dirs->cache_home) goto fail;
    }
    return 0;

fail:
    atx_dirs_free(dirs);
    return -1;
}

void atx_dirs_free(AtxDirs *dirs) {
    if (!dirs) return;
    free(dirs->home);
    free(dirs->config_home);
    free(dirs->cache_home);
    free(dirs->data_home);
    free(dirs->state_home);
    memset(dirs, 0, sizeof *dirs);
}

char *atx_path_join(const char *a, const char *b, AtxError *err) {
    if (!a || !b) {
        atx_error_set(err, ATX_ERR_INVALID, "null path in join");
        return NULL;
    }
    if (b[0] == '/') return dup_str(b, err);
    if (!a[0]) return dup_str(b, err);
    if (!b[0]) return dup_str(a, err);
    size_t al = strlen(a), bl = strlen(b);
    int need_slash = a[al - 1] != '/';
    if (al > ((size_t)-1) - bl - (size_t)need_slash - 1) {
        atx_error_set(err, ATX_ERR_TOO_LARGE, "path too long");
        return NULL;
    }
    size_t n = al + (size_t)need_slash + bl + 1;
    char *out = malloc(n);
    if (!out) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return NULL;
    }
    memcpy(out, a, al);
    size_t p = al;
    if (need_slash) out[p++] = '/';
    memcpy(out + p, b, bl + 1);
    return out;
}

static int is_component(const char *s, size_t n, const char *lit) {
    size_t l = strlen(lit);
    return n == l && memcmp(s, lit, l) == 0;
}

char *atx_path_normalize(const char *path, AtxError *err) {
    if (!path || !path[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "empty path");
        return NULL;
    }
    size_t len = strlen(path);
    if (len > ((size_t)-1) - 2) {
        atx_error_set(err, ATX_ERR_TOO_LARGE, "path too long");
        return NULL;
    }
    char *out = malloc(len + 2);
    if (!out) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return NULL;
    }
    int absolute = path[0] == '/';
    size_t outlen = 0;
    if (absolute) {
        out[outlen++] = '/';
        out[outlen] = '\0';
    }

    const char *p = path;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        const char *start = p;
        while (*p && *p != '/') p++;
        size_t clen = (size_t)(p - start);

        if (is_component(start, clen, ".")) {
            continue;
        }
        if (is_component(start, clen, "..")) {
            if (absolute) {
                if (outlen > 1) {
                    while (outlen > 1 && out[outlen - 1] != '/') outlen--;
                    if (outlen > 1) outlen--;
                    if (outlen == 0) {
                        out[outlen++] = '/';
                    }
                    out[outlen] = '\0';
                }
            } else {
                size_t last_start = 0;
                for (size_t i = 0; i < outlen; i++) {
                    if (out[i] == '/') last_start = i + 1;
                }
                size_t last_len = outlen - last_start;
                int last_is_dotdot = last_len == 2 &&
                    memcmp(out + last_start, "..", 2) == 0;
                if (outlen > 0 && !last_is_dotdot) {
                    outlen = last_start > 0 ? last_start - 1 : 0;
                    out[outlen] = '\0';
                } else {
                    if (outlen > 0) out[outlen++] = '/';
                    out[outlen++] = '.';
                    out[outlen++] = '.';
                    out[outlen] = '\0';
                }
            }
            continue;
        }
        if (outlen > 0 && !(absolute && outlen == 1)) out[outlen++] = '/';
        memcpy(out + outlen, start, clen);
        outlen += clen;
        out[outlen] = '\0';
    }
    if (outlen == 0) {
        out[0] = '.';
        out[1] = '\0';
    }
    return out;
}

char *atx_path_expand_home(const char *path, const char *home, AtxError *err) {
    if (!path) {
        atx_error_set(err, ATX_ERR_INVALID, "null path");
        return NULL;
    }
    if (path[0] != '~' || (path[1] != '\0' && path[1] != '/'))
        return dup_str(path, err);
    if (!home || !home[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "home directory unavailable");
        return NULL;
    }
    if (path[1] == '\0') return dup_str(home, err);
    return atx_path_join(home, path + 2, err);
}

char *atx_path_display(const char *path, const char *home, AtxError *err) {
    if (!path) {
        atx_error_set(err, ATX_ERR_INVALID, "null path");
        return NULL;
    }
    if (home && home[0] && path[0] == '/') {
        size_t hl = strlen(home);
        while (hl > 1 && home[hl - 1] == '/') hl--;
        if (strncmp(path, home, hl) == 0) {
            if (path[hl] == '\0') return dup_str("~", err);
            if (path[hl] == '/') {
                size_t rest = strlen(path + hl);
                char *out = malloc(rest + 2);
                if (!out) {
                    atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
                    return NULL;
                }
                out[0] = '~';
                memcpy(out + 1, path + hl, rest + 1);
                return out;
            }
        }
    }
    return dup_str(path, err);
}

char *atx_path_basename_dup(const char *path, AtxError *err) {
    if (!path || !path[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "empty path");
        return NULL;
    }
    size_t len = strlen(path);
    while (len > 1 && path[len - 1] == '/') len--;
    if (len == 1 && path[0] == '/') return dup_str("/", err);
    size_t i = len;
    while (i > 0 && path[i - 1] != '/') i--;
    size_t n = len - i;
    char *out = malloc(n + 1);
    if (!out) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return NULL;
    }
    memcpy(out, path + i, n);
    out[n] = '\0';
    return out;
}

char *atx_path_dirname_dup(const char *path, AtxError *err) {
    if (!path || !path[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "empty path");
        return NULL;
    }
    size_t len = strlen(path);
    while (len > 1 && path[len - 1] == '/') len--;
    size_t i = len;
    while (i > 0 && path[i - 1] != '/') i--;
    if (i == 0) return dup_str(".", err);
    while (i > 1 && path[i - 1] == '/') i--;
    size_t n = i;
    char *out = malloc(n + 1);
    if (!out) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return NULL;
    }
    memcpy(out, path, n);
    out[n] = '\0';
    return out;
}

static int ensure_dir(const char *path, AtxError *err) {
    struct stat st;
    if (stat(path, &st) == 0) {
        if (!S_ISDIR(st.st_mode)) {
            atx_error_set(err, ATX_ERR_NOT_DIR, "%s: not a directory", path);
            return -1;
        }
        return 0;
    }
    if (errno != ENOENT) {
        int e = errno;
        atx_error_set_errno(err, (e == EACCES || e == EPERM) ? ATX_ERR_PERM : ATX_ERR_IO,
                            e, path);
        return -1;
    }
    if (mkdir(path, 0755) == 0) return 0;
    if (errno == EEXIST && stat(path, &st) == 0 && S_ISDIR(st.st_mode)) return 0;
    int e = errno;
    atx_error_set_errno(err, (e == EACCES || e == EPERM) ? ATX_ERR_PERM : ATX_ERR_IO,
                        e, path);
    return -1;
}

int atx_mkdir_p(const char *path, AtxError *err) {
    if (!path || !path[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "empty directory path");
        return -1;
    }
    char *buf = dup_str(path, err);
    if (!buf) return -1;
    size_t len = strlen(buf);
    while (len > 1 && buf[len - 1] == '/') buf[--len] = '\0';
    if (strcmp(buf, "/") == 0) {
        int rc = ensure_dir(buf, err);
        free(buf);
        return rc;
    }
    for (char *p = buf + 1; ; p++) {
        if (*p == '/' || *p == '\0') {
            char save = *p;
            *p = '\0';
            if (buf[0] != '\0' && ensure_dir(buf, err) != 0) {
                free(buf);
                return -1;
            }
            *p = save;
            if (save == '\0') break;
        }
    }
    free(buf);
    return 0;
}

static int write_all(int fd, const unsigned char *p, size_t len) {
    while (len > 0) {
        ssize_t n = write(fd, p, len);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) {
            errno = EIO;
            return -1;
        }
        p += (size_t)n;
        len -= (size_t)n;
    }
    return 0;
}

int atx_write_file_atomic(const char *path, const void *data, size_t len,
                          AtxError *err) {
    if (!path || !path[0] || path[strlen(path) - 1] == '/') {
        atx_error_set(err, ATX_ERR_INVALID, "invalid file path");
        return -1;
    }
    if (len > 0 && !data) {
        atx_error_set(err, ATX_ERR_INVALID, "null data");
        return -1;
    }
    char *dir = atx_path_dirname_dup(path, err);
    if (!dir) return -1;
    char *tmpl = atx_path_join(dir, ".atex.tmp.XXXXXX", err);
    if (!tmpl) {
        free(dir);
        return -1;
    }
    int fd = mkstemp(tmpl);
    if (fd < 0) {
        int e = errno;
        atx_error_set_errno(err, (e == EACCES || e == EPERM) ? ATX_ERR_PERM : ATX_ERR_IO,
                            e, dir);
        free(tmpl);
        free(dir);
        return -1;
    }
    int failed = 0;
    int saved = 0;
    if (fchmod(fd, 0644) != 0) {
        failed = 1;
        saved = errno;
    }
    if (!failed && write_all(fd, (const unsigned char *)data, len) != 0) {
        failed = 1;
        saved = errno;
    }
    if (!failed && fsync(fd) != 0) {
        int fe = errno;
        if (fe != EINVAL && fe != ENOSYS && fe != EOPNOTSUPP && fe != EROFS) {
            failed = 1;
            saved = fe;
        }
    }
    if (close(fd) != 0 && !failed) {
        failed = 1;
        saved = errno;
    }
    if (!failed && rename(tmpl, path) != 0) {
        failed = 1;
        saved = errno;
    }
    if (failed) {
        unlink(tmpl);
        atx_error_set_errno(err, (saved == EACCES || saved == EPERM) ? ATX_ERR_PERM : ATX_ERR_IO,
                            saved, path);
        free(tmpl);
        free(dir);
        return -1;
    }
    /* Best-effort directory sync; not supported everywhere. */
    int dfd = open(dir, O_RDONLY | O_CLOEXEC);
    if (dfd >= 0) {
#ifdef O_DIRECTORY
        int dfd2 = open(dir, O_RDONLY | O_CLOEXEC | O_DIRECTORY);
        if (dfd2 >= 0) {
            close(dfd);
            dfd = dfd2;
        }
#endif
        (void)fsync(dfd);
        close(dfd);
    }
    free(tmpl);
    free(dir);
    return 0;
}
