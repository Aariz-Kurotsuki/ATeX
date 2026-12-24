#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "model/places.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PLACES_FILE_LIMIT (256 * 1024)

const char *atx_place_kind_name(AtxPlaceKind kind) {
    switch (kind) {
        case ATX_PLACE_HOME: return "home";
        case ATX_PLACE_XDG: return "xdg";
        case ATX_PLACE_ROOT: return "root";
        case ATX_PLACE_TRASH: return "trash";
        case ATX_PLACE_BOOKMARK: return "bookmark";
        case ATX_PLACE_MOUNT: return "mount";
    }
    return "unknown";
}

static char *dup_str(const char *s, AtxError *err) {
    size_t n = strlen(s) + 1;
    char *out = malloc(n);
    if (!out) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return NULL;
    }
    memcpy(out, s, n);
    return out;
}

static int has_path(const AtxPlaces *places, const char *path) {
    for (size_t i = 0; i < places->count; i++) {
        if (strcmp(places->items[i].path, path) == 0) return 1;
    }
    return 0;
}

static int add_place(AtxPlaces *places, const char *label, const char *path,
                     AtxPlaceKind kind, AtxError *err) {
    if (!label || !label[0] || !path || !path[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid place");
        return -1;
    }
    if (has_path(places, path)) return 0;
    AtxPlace *n = realloc(places->items,
                          (places->count + 1) * sizeof *places->items);
    if (!n) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return -1;
    }
    places->items = n;
    AtxPlace *p = &places->items[places->count];
    memset(p, 0, sizeof *p);
    p->mounted = true;
    p->label = dup_str(label, err);
    if (!p->label) return -1;
    p->path = dup_str(path, err);
    if (!p->path) {
        free(p->label);
        p->label = NULL;
        return -1;
    }
    p->kind = kind;
    places->count++;
    return 0;
}

/* Read a small regular file into a NUL-terminated heap buffer. Returns NULL
 * without setting err for missing/unreadable/oversized files (they are
 * optional); only allocation failure sets an error. */
static char *read_optional_file(const char *path, AtxError *err) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 ||
        (uintmax_t)st.st_size > PLACES_FILE_LIMIT) {
        close(fd);
        return NULL;
    }
    /* Procfs reports st_size == 0 for /proc/self/mounts, so grow as needed
     * up to the same hard limit instead of trusting st_size. */
    size_t cap = st.st_size > 0 ? (size_t)st.st_size + 1 : 4096;
    if (cap > PLACES_FILE_LIMIT + 1) cap = PLACES_FILE_LIMIT + 1;
    char *buf = malloc(cap);
    if (!buf) {
        close(fd);
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return NULL;
    }
    size_t got = 0;
    for (;;) {
        if (got + 1 >= cap) {
            if (cap >= PLACES_FILE_LIMIT + 1) break;
            size_t ncap = cap * 2;
            if (ncap > PLACES_FILE_LIMIT + 1) ncap = PLACES_FILE_LIMIT + 1;
            char *nb = realloc(buf, ncap);
            if (!nb) {
                free(buf);
                close(fd);
                atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
                return NULL;
            }
            buf = nb;
            cap = ncap;
        }
        ssize_t n = read(fd, buf + got, cap - 1 - got);
        if (n < 0) {
            if (errno == EINTR) continue;
            close(fd);
            free(buf);
            return NULL;
        }
        if (n == 0) break;
        got += (size_t)n;
    }
    close(fd);
    buf[got] = '\0';
    return buf;
}

static int path_is_dir(const char *path) {
    struct stat st;
    return path && path[0] && stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static char *trim(char *s) {
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' ||
                     s[n - 1] == '\r' || s[n - 1] == '\n'))
        s[--n] = '\0';
    return s;
}

static int hex_val(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Decode %XX in a URI path. */
static char *percent_decode(const char *s, AtxError *err) {
    size_t n = strlen(s);
    char *out = malloc(n + 1);
    if (!out) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return NULL;
    }
    size_t j = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '%' && i + 2 < n) {
            int a = hex_val((unsigned char)s[i + 1]);
            int b = hex_val((unsigned char)s[i + 2]);
            if (a >= 0 && b >= 0) {
                char c = (char)((a << 4) | b);
                if (c == '\0') {
                    /* Malicious/odd bookmark entry: skip it, not a fatal error. */
                    free(out);
                    return NULL;
                }
                out[j++] = c;
                i += 2;
                continue;
            }
        }
        out[j++] = s[i];
    }
    out[j] = '\0';
    if (j == 0 || out[0] != '/') {
        free(out);
        return NULL; /* non-file or relative bookmark: skipped */
    }
    return out;
}

/* Decode octal escapes in /proc/mounts fields (\040 for space, etc.). */
static char *decode_mount_field(const char *s, size_t len, AtxError *err) {
    char *out = malloc(len + 1);
    if (!out) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return NULL;
    }
    size_t j = 0;
    for (size_t i = 0; i < len; i++) {
        if (s[i] == '\\' && i + 3 < len &&
            s[i + 1] >= '0' && s[i + 1] <= '7' &&
            s[i + 2] >= '0' && s[i + 2] <= '7' &&
            s[i + 3] >= '0' && s[i + 3] <= '7') {
            int v = ((s[i + 1] - '0') << 6) | ((s[i + 2] - '0') << 3) |
                    (s[i + 3] - '0');
            if (v > 0 && v < 256) {
                out[j++] = (char)v;
                i += 3;
                continue;
            }
        }
        out[j++] = s[i];
    }
    out[j] = '\0';
    return out;
}

static const char *xdg_key_label(const char *key) {
    if (strcmp(key, "XDG_DESKTOP_DIR") == 0) return "Desktop";
    if (strcmp(key, "XDG_DOCUMENTS_DIR") == 0) return "Documents";
    if (strcmp(key, "XDG_DOWNLOAD_DIR") == 0) return "Downloads";
    if (strcmp(key, "XDG_MUSIC_DIR") == 0) return "Music";
    if (strcmp(key, "XDG_PICTURES_DIR") == 0) return "Pictures";
    if (strcmp(key, "XDG_VIDEOS_DIR") == 0) return "Videos";
    if (strcmp(key, "XDG_PUBLICSHARE_DIR") == 0) return "Public";
    if (strcmp(key, "XDG_TEMPLATES_DIR") == 0) return "Templates";
    return NULL;
}

/* Expand the value form used by user-dirs.dirs: "$HOME/..." or an absolute
 * path. Values with other variables or relative paths are rejected. */
static char *expand_xdg_value(const char *value, const char *home, AtxError *err) {
    size_t vn = strlen(value);
    if (vn == 0) return NULL;
    if (value[0] == '"' && vn >= 2 && value[vn - 1] == '"') {
        value++;
        vn -= 2;
    }
    char inner[1024];
    if (vn >= sizeof inner) return NULL;
    memcpy(inner, value, vn);
    inner[vn] = '\0';
    if (strncmp(inner, "$HOME", 5) == 0) {
        const char *rest = inner + 5;
        if (*rest == '\0') return dup_str(home, err);
        if (*rest != '/') return NULL;
        return atx_path_join(home, rest + 1, err);
    }
    if (inner[0] == '/') return dup_str(inner, err);
    return NULL;
}

static int load_xdg_user_dirs(AtxPlaces *places, const AtxDirs *dirs,
                              AtxError *err) {
    char *cfgdir = atx_path_join(dirs->config_home, "user-dirs.dirs", err);
    if (!cfgdir) return -1;
    char *buf = read_optional_file(cfgdir, err);
    free(cfgdir);
    if (!buf) return (err && err->code == ATX_ERR_NOMEM) ? -1 : 0;

    char *line = buf;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        char *s = trim(line);
        if (*s && *s != '#' && strncmp(s, "XDG_", 4) == 0) {
            char *eq = strchr(s, '=');
            if (eq) {
                *eq = '\0';
                char *key = trim(s);
                const char *label = xdg_key_label(key);
                if (label) {
                    char *path = expand_xdg_value(trim(eq + 1), dirs->home, err);
                    if (!path && err && err->code == ATX_ERR_NOMEM) {
                        free(buf);
                        return -1;
                    }
                    if (path) {
                        if (path_is_dir(path)) {
                            if (add_place(places, label, path, ATX_PLACE_XDG,
                                          err) != 0) {
                                free(path);
                                free(buf);
                                return -1;
                            }
                        }
                        free(path);
                    }
                }
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    free(buf);
    return 0;
}

static int load_bookmarks(AtxPlaces *places, const AtxDirs *dirs,
                          AtxError *err) {
    char *dir = atx_path_join(dirs->config_home, "gtk-3.0", err);
    if (!dir) return -1;
    char *file = atx_path_join(dir, "bookmarks", err);
    free(dir);
    if (!file) return -1;
    char *buf = read_optional_file(file, err);
    free(file);
    if (!buf) return (err && err->code == ATX_ERR_NOMEM) ? -1 : 0;

    char *line = buf;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        char *s = trim(line);
        if (*s) {
            char *space = strchr(s, ' ');
            char *label = NULL;
            if (space) {
                *space = '\0';
                label = trim(space + 1);
            }
            if (strncmp(s, "file://", 7) == 0) {
                char *path = percent_decode(s + 7, err);
                if (!path && err && err->code == ATX_ERR_NOMEM) {
                    free(buf);
                    return -1;
                }
                if (path) {
                    char *fallback_label = NULL;
                    if (!label || !label[0]) {
                        fallback_label = atx_path_basename_dup(path, err);
                        if (!fallback_label) {
                            free(path);
                            free(buf);
                            return -1;
                        }
                        label = fallback_label;
                    }
                    int rc = add_place(places, label, path, ATX_PLACE_BOOKMARK,
                                       err);
                    free(fallback_label);
                    free(path);
                    if (rc != 0) {
                        free(buf);
                        return -1;
                    }
                }
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    free(buf);
    return 0;
}

static int local_fs_type(const char *type) {
    static const char *const types[] = {
        "ext2", "ext3", "ext4", "btrfs", "xfs", "vfat", "msdos", "exfat",
        "ntfs", "ntfs3", "f2fs", "jfs", "reiserfs", "fuseblk", "iso9660",
        "udf", "hfs", "hfsplus", "nilfs2", "bcachefs", NULL
    };
    for (int i = 0; types[i]; i++) {
        if (strcmp(type, types[i]) == 0) return 1;
    }
    return 0;
}

#if defined(__linux__)
static bool path_has_prefix_dir(const char *path, const char *prefix) {
    size_t n = strlen(prefix);
    return strncmp(path, prefix, n) == 0 &&
           (path[n] == '\0' || path[n] == '/');
}

/* Removable block device or user-media mount point. Pure sysfs/file check
 * with no subprocesses or polling; missing files simply mean "not removable". */
static bool mount_is_external(const char *source, const char *mp) {
    if (path_has_prefix_dir(mp, "/media") ||
        path_has_prefix_dir(mp, "/run/media") ||
        path_has_prefix_dir(mp, "/mnt"))
        return true;
    if (!source || strncmp(source, "/dev/", 5) != 0) return false;
    const char *base = strrchr(source, '/');
    base = base ? base + 1 : source;
    if (!base[0] || strchr(base, '/')) return false;
    char syspath[256];
    snprintf(syspath, sizeof syspath, "/sys/class/block/%s/removable", base);
    int fd = open(syspath, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    char ch = 0;
    ssize_t n = read(fd, &ch, 1);
    close(fd);
    return n == 1 && ch == '1';
}
#endif

#if defined(__linux__)
static bool device_list_has(char **list, size_t count, const char *dev) {
    if (!dev) return false;
    for (size_t i = 0; i < count; i++) {
        if (strcmp(list[i], dev) == 0) return true;
    }
    return false;
}

static int device_list_add(char ***list, size_t *count, const char *dev,
                           AtxError *err) {
    if (!dev || device_list_has(*list, *count, dev)) return 0;
    char **n = realloc(*list, (*count + 1) * sizeof **list);
    if (!n) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return -1;
    }
    *list = n;
    (*list)[*count] = dup_str(dev, err);
    if (!(*list)[*count]) return -1;
    (*count)++;
    return 0;
}

static void read_small_attr(const char *path, char *buf, size_t cap) {
    buf[0] = '\0';
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    ssize_t n = read(fd, buf, cap - 1);
    close(fd);
    if (n <= 0) {
        buf[0] = '\0';
        return;
    }
    buf[n] = '\0';
    char *nl = strpbrk(buf, "\r\n");
    if (nl) *nl = '\0';
}

/* Extract E:ID_FS_USAGE, E:ID_FS_TYPE and E:ID_FS_LABEL from a udev db file. */
static bool udev_fs_info(const char *devname, char *fstype, size_t fstype_cap,
                         char *label, size_t label_cap) {
    char raw[32];
    read_small_attr(devname, raw, sizeof raw);
    if (!raw[0]) return false;
    char path[128];
    if (snprintf(path, sizeof path, "/run/udev/data/b%s", raw) >=
        (int)sizeof path)
        return false;
    char *buf = read_optional_file(path, NULL);
    if (!buf) return false;
    fstype[0] = '\0';
    label[0] = '\0';
    const char *usage = NULL;
    char *line = buf;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        if (strncmp(line, "E:ID_FS_USAGE=", 14) == 0)
            usage = line + 14;
        else if (strncmp(line, "E:ID_FS_TYPE=", 13) == 0)
            snprintf(fstype, fstype_cap, "%s", line + 13);
        else if (strncmp(line, "E:ID_FS_LABEL=", 14) == 0)
            snprintf(label, label_cap, "%s", line + 14);
        line = nl ? nl + 1 : NULL;
    }
    bool ok = usage && strcmp(usage, "filesystem") == 0 && fstype[0] &&
              local_fs_type(fstype);
    free(buf);
    return ok;
}

/* List partition block devices that are formatted with a local filesystem
 * but not mounted yet. They are shown in the sidebar and can be mounted by
 * clicking them. Pure sysfs/udev reads, no subprocesses or polling. */
static int load_unmounted_partitions(AtxPlaces *places, char **mounted,
                                     size_t nmounted, AtxError *err) {
    const char *user = getenv("USER");
    if (!user || !user[0]) user = "user";
    DIR *d = opendir("/sys/class/block");
    if (!d) return 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        const char *name = de->d_name;
        if (name[0] == '.') continue;
        char partpath[256];
        if (snprintf(partpath, sizeof partpath,
                     "/sys/class/block/%s/partition", name) >=
            (int)sizeof partpath)
            continue;
        if (access(partpath, F_OK) != 0) continue; /* whole disk, not a partition */
        char dev[300];
        if (snprintf(dev, sizeof dev, "/dev/%s", name) >= (int)sizeof dev)
            continue;
        if (device_list_has(mounted, nmounted, dev)) continue;
        char devattr[300], fstype[64], label[128];
        if (snprintf(devattr, sizeof devattr, "/sys/class/block/%s/dev", name) >=
            (int)sizeof devattr)
            continue;
        if (!udev_fs_info(devattr, fstype, sizeof fstype, label,
                          sizeof label))
            continue;
        char mp[512];
        if (snprintf(mp, sizeof mp, "/run/media/%s/%s", user, name) >=
            (int)sizeof mp)
            continue;
        if (has_path(places, mp)) continue;
        char display[512];
        int dn = label[0]
                     ? snprintf(display, sizeof display, "%s (%s)", label, fstype)
                     : snprintf(display, sizeof display, "%s (%s)", name, fstype);
        if (dn < 0 || dn >= (int)sizeof display) {
            display[sizeof display - 1] = 0;
        }
        size_t before = places->count;
        int rc = add_place(places, display, mp, ATX_PLACE_MOUNT, err);
        if (rc != 0) {
            closedir(d);
            return -1;
        }
        if (places->count > before) {
            AtxPlace *pl = &places->items[places->count - 1];
            pl->external = true;
            pl->mounted = false;
            pl->device = dup_str(dev, err);
            pl->fstype = dup_str(fstype, err);
            if (!pl->device || !pl->fstype) {
                closedir(d);
                return -1;
            }
        }
    }
    closedir(d);
    return 0;
}
#endif

static int load_mounts(AtxPlaces *places, AtxError *err) {
#if defined(__linux__)
    char *buf = read_optional_file("/proc/self/mounts", err);
    if (!buf) {
        if (err && err->code == ATX_ERR_NOMEM) return -1;
        buf = read_optional_file("/etc/mtab", err);
        if (!buf) return (err && err->code == ATX_ERR_NOMEM) ? -1 : 0;
    }
    char *root_src = NULL;
    char **mounted = NULL;
    size_t nmounted = 0;
    char *line = buf;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        /* device mountpoint fstype options ... */
        char *p = line;
        char *fields[4] = {0};
        int nf = 0;
        while (nf < 4 && *p) {
            while (*p == ' ' || *p == '\t') p++;
            if (!*p) break;
            fields[nf++] = p;
            while (*p && *p != ' ' && *p != '\t') p++;
            if (*p) *p++ = '\0';
        }
        if (nf >= 3 && local_fs_type(fields[2])) {
            if (device_list_add(&mounted, &nmounted, fields[0], err) != 0) {
                free(root_src);
                free(buf);
                for (size_t i = 0; i < nmounted; i++) free(mounted[i]);
                free(mounted);
                return -1;
            }
            size_t mplen = strlen(fields[1]);
            char *mp = decode_mount_field(fields[1], mplen, err);
            if (!mp) {
                free(root_src);
                free(buf);
                for (size_t i = 0; i < nmounted; i++) free(mounted[i]);
                free(mounted);
                return -1;
            }
            if (mp[0] == '/' && strcmp(mp, "/") == 0) {
                /* Remember the root device so its btrfs subvolumes/bind
                 * mounts (e.g. /home, /var/log) are not listed as disks. */
                if (!root_src) root_src = dup_str(fields[0], err);
                free(mp);
            } else if (mp[0] == '/' && root_src &&
                       strcmp(fields[0], root_src) == 0) {
                free(mp);
            } else if (mp[0] == '/') {
                char *label = atx_path_basename_dup(mp, err);
                if (!label) {
                    free(mp);
                    free(root_src);
                    free(buf);
                    for (size_t i = 0; i < nmounted; i++) free(mounted[i]);
                    free(mounted);
                    return -1;
                }
                bool ext = mount_is_external(fields[0], mp);
                size_t before = places->count;
                int rc = add_place(places, label, mp, ATX_PLACE_MOUNT, err);
                if (rc == 0 && places->count > before) {
                    AtxPlace *pl = &places->items[places->count - 1];
                    pl->external = ext;
                    pl->mounted = true;
                    pl->device = dup_str(fields[0], err);
                    pl->fstype = dup_str(fields[2], err);
                    if (!pl->device || !pl->fstype) rc = -1;
                }
                free(label);
                free(mp);
                if (rc != 0) {
                    free(root_src);
                    free(buf);
                    for (size_t i = 0; i < nmounted; i++) free(mounted[i]);
                    free(mounted);
                    return -1;
                }
            } else {
                free(mp);
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    free(root_src);
    free(buf);
    int rc = load_unmounted_partitions(places, mounted, nmounted, err);
    for (size_t i = 0; i < nmounted; i++) free(mounted[i]);
    free(mounted);
    return rc;
#else
    (void)places;
    (void)err;
#endif
    return 0;
}

int atx_places_build(const AtxDirs *dirs, AtxPlaces *out, AtxError *err) {
    if (!dirs || !out) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid arguments");
        return -1;
    }
    memset(out, 0, sizeof *out);
    if (err) atx_error_clear(err);

    if (add_place(out, "Home", dirs->home, ATX_PLACE_HOME, err) != 0)
        goto fail;

    if (load_xdg_user_dirs(out, dirs, err) != 0) goto fail;

    if (add_place(out, "Filesystem", "/", ATX_PLACE_ROOT, err) != 0)
        goto fail;

    char *trash = atx_path_join(dirs->data_home, "Trash", err);
    if (!trash) goto fail;
    int rc = add_place(out, "Trash", trash, ATX_PLACE_TRASH, err);
    free(trash);
    if (rc != 0) goto fail;

    if (load_bookmarks(out, dirs, err) != 0) goto fail;
    if (load_mounts(out, err) != 0) goto fail;
    return 0;

fail:
    atx_places_free(out);
    return -1;
}

void atx_places_free(AtxPlaces *places) {
    if (!places) return;
    for (size_t i = 0; i < places->count; i++) {
        free(places->items[i].label);
        free(places->items[i].path);
        free(places->items[i].device);
        free(places->items[i].fstype);
    }
    free(places->items);
    memset(places, 0, sizeof *places);
}
