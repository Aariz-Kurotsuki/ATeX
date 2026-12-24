#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#include "ops/archive.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <zlib.h>

#include "core/paths.h"
#include "ops/util.h"

#define ATX_TAR_BLOCK 512

static void set_errno_error(AtxError *err, int code, int e, const char *path) {
    atx_error_set_errno(err, (AtxErrorCode)code, e, path);
}

static int write_all(int fd, const void *buf, size_t len, AtxError *err) {
    if (atx_write_all_fd(fd, buf, len) != 0) {
        int e = errno ? errno : EIO;
        atx_error_set_errno(err, atx_map_errno(e), e, "write");
        return -1;
    }
    return 0;
}

/* Convert an archive entry name into a safe relative path. Returns 1 for a
 * usable path, 0 for an empty/dot path, -1 for an unsafe path. */
static int safe_relpath(const char *raw, char *out, size_t outsz) {
    if (!raw || !raw[0] || outsz == 0) return 0;
    if (raw[0] == '/' || raw[0] == '\\') return -1;
    size_t len = 0;
    const char *p = raw;
    out[0] = 0;
    while (*p) {
        while (*p == '/' || *p == '\\') p++;
        if (!*p) break;
        const char *start = p;
        while (*p && *p != '/' && *p != '\\') p++;
        size_t n = (size_t)(p - start);
        if (n == 1 && start[0] == '.') continue;
        if (n == 2 && start[0] == '.' && start[1] == '.') return -1;
        if (len + (len ? 1 : 0) + n + 1 > outsz) return -1;
        if (len) out[len++] = '/';
        memcpy(out + len, start, n);
        len += n;
        out[len] = 0;
    }
    return len ? 1 : 0;
}

/* Create every component of rel (a directory path inside base), refusing to
 * follow symlinks or replace non-directories. */
static int ensure_rel_dir(const char *base, const char *rel, AtxError *err) {
    if (!rel || !rel[0]) return 0;
    char *cur = strdup(base);
    if (!cur) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return -1;
    }
    const char *p = rel;
    int rc = 0;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        const char *s = p;
        while (*p && *p != '/') p++;
        size_t n = (size_t)(p - s);
        if (n == 0) continue;
        if (n > NAME_MAX) {
            atx_error_set(err, ATX_ERR_INVALID, "archive entry name too long");
            rc = -1;
            break;
        }
        if (n == 1 && s[0] == '.') continue;
        if (n == 2 && s[0] == '.' && s[1] == '.') {
            atx_error_set(err, ATX_ERR_INVALID, "unsafe archive path");
            rc = -1;
            break;
        }
        char *comp = strndup(s, n);
        if (!comp) {
            atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
            rc = -1;
            break;
        }
        AtxError local;
        atx_error_clear(&local);
        char *next = atx_path_join(cur, comp, &local);
        free(comp);
        if (!next) {
            atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
            rc = -1;
            break;
        }
        struct stat st;
        if (lstat(next, &st) == 0) {
            if (!S_ISDIR(st.st_mode)) {
                atx_error_set(err, ATX_ERR_EXISTS,
                              "%s exists and is not a directory", next);
                free(next);
                rc = -1;
                break;
            }
        } else if (errno == ENOENT) {
            if (mkdir(next, 0755) != 0 && errno != EEXIST) {
                int e = errno;
                set_errno_error(err, atx_map_errno(e), e, next);
                free(next);
                rc = -1;
                break;
            }
        } else {
            int e = errno;
            set_errno_error(err, atx_map_errno(e), e, next);
            free(next);
            rc = -1;
            break;
        }
        free(cur);
        cur = next;
    }
    free(cur);
    return rc;
}

static int ensure_parent_dirs(const char *base, const char *rel,
                              AtxError *err) {
    const char *slash = strrchr(rel, '/');
    if (!slash) return 0;
    size_t n = (size_t)(slash - rel);
    if (n == 0) return 0;
    char *parent = strndup(rel, n);
    if (!parent) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return -1;
    }
    int r = ensure_rel_dir(base, parent, err);
    free(parent);
    return r;
}

static int create_dir_entry(const char *base, const char *rel, mode_t mode,
                            AtxError *err) {
    if (ensure_rel_dir(base, rel, err) != 0) return -1;
    char *target = atx_path_join(base, rel, err);
    if (!target) return -1;
    if (chmod(target, mode & 0777) != 0) {
        int e = errno;
        set_errno_error(err, atx_map_errno(e), e, target);
        free(target);
        return -1;
    }
    free(target);
    return 0;
}

/* Prepare a destination file. On success *out_fd is open and *target_dup/
 * *tmp_dup are allocated. If *tmp_dup is non-NULL the write goes to a temp
 * file that must later be renamed over target. */
static int open_dest_file(const char *base, const char *rel, bool overwrite,
                          mode_t mode, int *out_fd, char **target_dup,
                          char **tmp_dup, AtxError *err) {
    *out_fd = -1;
    *target_dup = NULL;
    *tmp_dup = NULL;
    char *target = atx_path_join(base, rel, err);
    if (!target) return -1;
    if (ensure_parent_dirs(base, rel, err) != 0) {
        free(target);
        return -1;
    }
    char *parent = atx_path_dirname_dup(target, err);
    if (!parent) {
        free(target);
        return -1;
    }
    struct stat st;
    if (lstat(target, &st) == 0) {
        if (S_ISDIR(st.st_mode)) {
            atx_error_set(err, ATX_ERR_IS_DIR, "%s is a directory", target);
            free(parent);
            free(target);
            return -1;
        }
        if (!overwrite) {
            atx_error_set(err, ATX_ERR_EXISTS, "%s already exists", target);
            free(parent);
            free(target);
            return -1;
        }
        char *tmpl = atx_path_join(parent, ".atex-extract.XXXXXX", err);
        free(parent);
        if (!tmpl) {
            free(target);
            return -1;
        }
        int fd = mkstemp(tmpl);
        if (fd < 0) {
            int e = errno;
            set_errno_error(err, atx_map_errno(e), e, tmpl);
            free(tmpl);
            free(target);
            return -1;
        }
        (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
        *out_fd = fd;
        *target_dup = target;
        *tmp_dup = tmpl;
        return 0;
    } else if (errno != ENOENT) {
        int e = errno;
        set_errno_error(err, atx_map_errno(e), e, target);
        free(parent);
        free(target);
        return -1;
    }
    free(parent);
    int fd = open(target, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) {
        int e = errno;
        set_errno_error(err, atx_map_errno(e), e, target);
        free(target);
        return -1;
    }
    *out_fd = fd;
    *target_dup = target;
    (void)mode;
    return 0;
}

static int finish_dest_file(int fd, char *target, char *tmp, mode_t mode,
                            AtxError *err) {
    if (fchmod(fd, mode & 0777) != 0) {
        int e = errno;
        close(fd);
        if (tmp) {
            unlink(tmp);
            free(tmp);
        } else {
            unlink(target);
        }
        set_errno_error(err, atx_map_errno(e), e, target);
        free(target);
        return -1;
    }
    if (close(fd) != 0) {
        int e = errno;
        if (tmp) {
            unlink(tmp);
            free(tmp);
        } else {
            unlink(target);
        }
        set_errno_error(err, atx_map_errno(e), e, target);
        free(target);
        return -1;
    }
    if (tmp) {
        if (rename(tmp, target) != 0) {
            int e = errno;
            unlink(tmp);
            set_errno_error(err, atx_map_errno(e), e, target);
            free(tmp);
            free(target);
            return -1;
        }
        free(tmp);
    }
    free(target);
    return 0;
}

static void abort_dest_file(int fd, char *target, char *tmp) {
    if (fd >= 0) close(fd);
    if (tmp) {
        unlink(tmp);
        free(tmp);
    }
    if (target) {
        if (!tmp) unlink(target);
        free(target);
    }
}

/* Check that a symlink target stays inside dest, without resolving other
 * symlinks on disk. Base is the relative directory containing the link. */
static int symlink_target_safe(const char *rel, const char *link, bool *ok) {
    *ok = false;
    if (!link || !link[0] || link[0] == '/') return 0;
    /* Build stack of components for dirname(rel). */
    char *dir = strdup(rel);
    if (!dir) return -1;
    char *slash = strrchr(dir, '/');
    int depth = 0;
    if (slash) {
        *slash = 0;
        for (char *p = dir; *p;) {
            while (*p == '/') p++;
            if (!*p) break;
            char *s = p;
            while (*p && *p != '/') p++;
            size_t n = (size_t)(p - s);
            if (n == 1 && s[0] == '.') continue;
            if (n == 2 && s[0] == '.' && s[1] == '.') {
                if (depth == 0) {
                    free(dir);
                    return 0;
                }
                depth--;
            } else {
                depth++;
            }
        }
    }
    free(dir);
    const char *p = link;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        const char *s = p;
        while (*p && *p != '/') p++;
        size_t n = (size_t)(p - s);
        if (n == 1 && s[0] == '.') continue;
        if (n == 2 && s[0] == '.' && s[1] == '.') {
            if (depth == 0) return 0;
            depth--;
        } else {
            depth++;
        }
    }
    *ok = true;
    return 0;
}

static int create_symlink_entry(const char *base, const char *rel,
                                const char *link, bool overwrite,
                                AtxError *err) {
    bool ok = false;
    if (symlink_target_safe(rel, link, &ok) != 0) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return -1;
    }
    if (!ok) {
        atx_error_set(err, ATX_ERR_UNSUPPORTED,
                      "archive symlink points outside destination");
        return -1;
    }
    char *target = atx_path_join(base, rel, err);
    if (!target) return -1;
    struct stat st;
    if (lstat(target, &st) == 0) {
        if (S_ISDIR(st.st_mode)) {
            atx_error_set(err, ATX_ERR_IS_DIR, "%s is a directory", target);
            free(target);
            return -1;
        }
        if (!overwrite) {
            atx_error_set(err, ATX_ERR_EXISTS, "%s already exists", target);
            free(target);
            return -1;
        }
        if (unlink(target) != 0) {
            int e = errno;
            set_errno_error(err, atx_map_errno(e), e, target);
            free(target);
            return -1;
        }
    } else if (errno != ENOENT) {
        int e = errno;
        set_errno_error(err, atx_map_errno(e), e, target);
        free(target);
        return -1;
    }
    if (symlink(link, target) != 0) {
        int e = errno;
        set_errno_error(err, atx_map_errno(e), e, target);
        free(target);
        return -1;
    }
    free(target);
    return 0;
}

/* ---------------- ZIP ---------------- */

static uint16_t rd16(const unsigned char *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static int read_exact(FILE *f, void *buf, size_t n) {
    return fread(buf, 1, n, f) == n ? 0 : -1;
}

static int zip_copy_stored(FILE *f, uint64_t csize, int fd, uint64_t usize,
                           uint32_t expected_crc, uint64_t *out_size,
                           AtxError *err) {
    unsigned char buf[65536];
    uint64_t left = csize;
    if (csize != usize) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid stored zip entry");
        return -1;
    }
    uLong crc = crc32(0L, Z_NULL, 0);
    while (left > 0) {
        size_t take = left > sizeof buf ? sizeof buf : (size_t)left;
        if (read_exact(f, buf, take) != 0) {
            atx_error_set(err, ATX_ERR_IO, "truncated zip archive");
            return -1;
        }
        crc = crc32(crc, buf, (uInt)take);
        if (write_all(fd, buf, take, err) != 0) return -1;
        left -= take;
    }
    if ((uint32_t)crc != expected_crc) {
        atx_error_set(err, ATX_ERR_INVALID, "zip checksum mismatch");
        return -1;
    }
    *out_size = usize;
    return 0;
}

static int zip_inflate(FILE *f, uint64_t csize, int fd, uint64_t usize,
                       uint32_t expected_crc, AtxError *err) {
    z_stream zs;
    memset(&zs, 0, sizeof zs);
    if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
        atx_error_set(err, ATX_ERR_NOMEM, "cannot start decompressor");
        return -1;
    }
    unsigned char inbuf[65536];
    unsigned char outbuf[65536];
    uint64_t left = csize;
    uint64_t total_out = 0;
    uLong crc = crc32(0L, Z_NULL, 0);
    int rc = -1;
    for (;;) {
        if (zs.avail_in == 0 && left > 0) {
            size_t take = left > sizeof inbuf ? sizeof inbuf : (size_t)left;
            if (read_exact(f, inbuf, take) != 0) {
                atx_error_set(err, ATX_ERR_IO, "truncated zip archive");
                goto done;
            }
            left -= take;
            zs.next_in = inbuf;
            zs.avail_in = (uInt)take;
        }
        zs.next_out = outbuf;
        zs.avail_out = sizeof outbuf;
        int zr = inflate(&zs, Z_NO_FLUSH);
        size_t got = sizeof outbuf - zs.avail_out;
        if (got > 0) {
            if (total_out + got > usize) {
                atx_error_set(err, ATX_ERR_INVALID,
                              "zip entry is larger than declared");
                goto done;
            }
            crc = crc32(crc, outbuf, (uInt)got);
            if (write_all(fd, outbuf, got, err) != 0) goto done;
            total_out += got;
        }
        if (zr == Z_STREAM_END) break;
        if (zr != Z_OK && zr != Z_BUF_ERROR) {
            atx_error_set(err, ATX_ERR_INVALID,
                          "corrupt compressed zip entry");
            goto done;
        }
        if (left == 0 && zs.avail_in == 0 && got == 0) {
            atx_error_set(err, ATX_ERR_IO, "truncated zip entry");
            goto done;
        }
    }
    if (left != 0 || zs.avail_in != 0) {
        /* Trailing bytes are tolerated only if the sizes still match; the
         * central directory is authoritative so reject malformed streams. */
        atx_error_set(err, ATX_ERR_INVALID, "invalid zip compressed size");
        goto done;
    }
    if (total_out != usize) {
        atx_error_set(err, ATX_ERR_INVALID, "zip size mismatch");
        goto done;
    }
    if ((uint32_t)crc != expected_crc) {
        atx_error_set(err, ATX_ERR_INVALID, "zip checksum mismatch");
        goto done;
    }
    rc = 0;
done:
    inflateEnd(&zs);
    return rc;
}

static int extract_zip(FILE *f, uint64_t fsize, const char *base,
                       bool overwrite, AtxError *err) {
    if (fsize < 22) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid zip archive");
        return -1;
    }
    size_t tail = fsize < 65557 ? (size_t)fsize : 65557;
    unsigned char *buf = malloc(tail);
    if (!buf) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return -1;
    }
    if (fseeko(f, (off_t)(fsize - tail), SEEK_SET) != 0 ||
        read_exact(f, buf, tail) != 0) {
        atx_error_set(err, ATX_ERR_IO, "cannot read zip archive");
        free(buf);
        return -1;
    }
    size_t eocd = SIZE_MAX;
    for (size_t i = tail - 22 + 1; i-- > 0;) {
        if (rd32(buf + i) == 0x06054b50u) {
            eocd = i;
            break;
        }
    }
    if (eocd == SIZE_MAX) {
        atx_error_set(err, ATX_ERR_INVALID, "zip end record not found");
        free(buf);
        return -1;
    }
    unsigned char *e = buf + eocd;
    uint16_t disk = rd16(e + 4);
    uint16_t cd_disk = rd16(e + 6);
    uint16_t entries_disk = rd16(e + 8);
    uint16_t entries = rd16(e + 10);
    uint32_t cd_size = rd32(e + 12);
    uint32_t cd_off = rd32(e + 16);
    free(buf);
    if (disk != 0 || cd_disk != 0 || entries_disk != entries) {
        atx_error_set(err, ATX_ERR_UNSUPPORTED,
                      "multi-volume zip archives are not supported");
        return -1;
    }
    if (entries == 0xffffu || cd_size == 0xffffffffu ||
        cd_off == 0xffffffffu) {
        atx_error_set(err, ATX_ERR_UNSUPPORTED,
                      "ZIP64 archives are not supported");
        return -1;
    }
    if ((uint64_t)cd_off + cd_size > fsize) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid zip central directory");
        return -1;
    }
    if (fseeko(f, (off_t)cd_off, SEEK_SET) != 0) {
        atx_error_set(err, ATX_ERR_IO, "cannot seek in zip archive");
        return -1;
    }
    for (uint32_t n = 0; n < entries; n++) {
        unsigned char h[46];
        if (read_exact(f, h, sizeof h) != 0 || rd32(h) != 0x02014b50u) {
            atx_error_set(err, ATX_ERR_INVALID, "corrupt zip directory");
            return -1;
        }
        uint16_t flags = rd16(h + 8);
        uint16_t method = rd16(h + 10);
        uint32_t crc = rd32(h + 16);
        uint32_t csize = rd32(h + 20);
        uint32_t usize = rd32(h + 24);
        uint16_t fnlen = rd16(h + 28);
        uint16_t extralen = rd16(h + 30);
        uint16_t commentlen = rd16(h + 32);
        uint32_t extattr = rd32(h + 38);
        uint32_t local_off = rd32(h + 42);
        if (fnlen == 0 || fnlen > 4096) {
            atx_error_set(err, ATX_ERR_INVALID, "invalid zip entry name");
            return -1;
        }
        char *name = malloc((size_t)fnlen + 1);
        if (!name) {
            atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
            return -1;
        }
        if (read_exact(f, name, fnlen) != 0) {
            free(name);
            atx_error_set(err, ATX_ERR_IO, "truncated zip archive");
            return -1;
        }
        name[fnlen] = 0;
        if (ftello(f) < 0 ||
            fseeko(f, (off_t)extralen + commentlen, SEEK_CUR) != 0) {
            free(name);
            atx_error_set(err, ATX_ERR_IO, "truncated zip archive");
            return -1;
        }
        off_t next_cd = ftello(f);
        if (next_cd < 0) {
            free(name);
            atx_error_set(err, ATX_ERR_IO, "truncated zip archive");
            return -1;
        }
        if (flags & 1u) {
            free(name);
            atx_error_set(err, ATX_ERR_UNSUPPORTED,
                          "encrypted zip archives are not supported");
            return -1;
        }
        if (method != 0 && method != 8) {
            free(name);
            atx_error_set(err, ATX_ERR_UNSUPPORTED,
                          "unsupported zip compression method");
            return -1;
        }
        if (csize == 0xffffffffu || usize == 0xffffffffu) {
            free(name);
            atx_error_set(err, ATX_ERR_UNSUPPORTED,
                          "ZIP64 archives are not supported");
            return -1;
        }
        char rel[PATH_MAX];
        int sr = safe_relpath(name, rel, sizeof rel);
        bool is_dir = fnlen > 0 &&
                      (name[fnlen - 1] == '/' || name[fnlen - 1] == '\\');
        free(name);
        if (sr < 0) {
            atx_error_set(err, ATX_ERR_INVALID,
                          "archive contains an unsafe path");
            return -1;
        }
        mode_t fmode = (extattr >> 16) & 0xffffu;
        if (sr == 0) {
            if (next_cd < 0 || fseeko(f, next_cd, SEEK_SET) != 0) {
                atx_error_set(err, ATX_ERR_IO, "cannot seek in zip archive");
                return -1;
            }
            continue;
        }
        if (is_dir) {
            mode_t dm = (fmode & 0777) ? (fmode & 0777) : 0755;
            if (create_dir_entry(base, rel, dm | 0111, err) != 0) return -1;
            if (fseeko(f, next_cd, SEEK_SET) != 0) {
                atx_error_set(err, ATX_ERR_IO, "cannot seek in zip archive");
                return -1;
            }
            continue;
        }
        if ((fmode & S_IFMT) == S_IFLNK) {
            atx_error_set(err, ATX_ERR_UNSUPPORTED,
                          "symlinks in zip archives are not supported");
            return -1;
        }
        mode_t m = (fmode & 0777) ? (fmode & 0777) : 0644;
        if ((uint64_t)local_off + 30 > fsize ||
            fseeko(f, (off_t)local_off, SEEK_SET) != 0) {
            atx_error_set(err, ATX_ERR_INVALID, "invalid zip entry offset");
            return -1;
        }
        unsigned char lh[30];
        if (read_exact(f, lh, sizeof lh) != 0 || rd32(lh) != 0x04034b50u) {
            atx_error_set(err, ATX_ERR_INVALID, "corrupt zip file header");
            return -1;
        }
        uint16_t lfn = rd16(lh + 26);
        uint16_t lext = rd16(lh + 28);
        uint64_t data_off = (uint64_t)local_off + 30 + lfn + lext;
        if (data_off + csize > fsize ||
            fseeko(f, (off_t)data_off, SEEK_SET) != 0) {
            atx_error_set(err, ATX_ERR_INVALID, "truncated zip entry");
            return -1;
        }
        int fd = -1;
        char *target = NULL;
        char *tmp = NULL;
        if (open_dest_file(base, rel, overwrite, m, &fd, &target, &tmp,
                           err) != 0) {
            return -1;
        }
        int r;
        if (method == 0) {
            uint64_t outsz = 0;
            r = zip_copy_stored(f, csize, fd, usize, crc, &outsz, err);
        } else {
            r = zip_inflate(f, csize, fd, usize, crc, err);
        }
        if (r != 0) {
            abort_dest_file(fd, target, tmp);
            return -1;
        }
        if (finish_dest_file(fd, target, tmp, m, err) != 0) return -1;
        if (fseeko(f, next_cd, SEEK_SET) != 0) {
            atx_error_set(err, ATX_ERR_IO, "cannot seek in zip archive");
            return -1;
        }
    }
    return 0;
}

/* ---------------- TAR / TAR.GZ ---------------- */

typedef struct {
    FILE *f;
    bool gz;
    z_stream zs;
    unsigned char inbuf[65536];
    bool input_eof;
    bool stream_end;
    bool error;
} TarReader;

static int tar_reader_init(TarReader *tr, FILE *f, bool gz) {
    memset(tr, 0, sizeof *tr);
    tr->f = f;
    tr->gz = gz;
    if (gz && inflateInit2(&tr->zs, 16 + MAX_WBITS) != Z_OK) return -1;
    return 0;
}

static void tar_reader_free(TarReader *tr) {
    if (tr->gz) inflateEnd(&tr->zs);
}

/* Returns bytes read (0 at clean EOF), or -1 on error. */
static ssize_t tr_read(TarReader *tr, void *buf, size_t n) {
    if (n == 0) return 0;
    if (!tr->gz) {
        size_t got = fread(buf, 1, n, tr->f);
        if (got < n && ferror(tr->f)) return -1;
        return (ssize_t)got;
    }
    if (tr->stream_end) return 0;
    if (tr->error) return -1;
    unsigned char *out = buf;
    size_t total = 0;
    while (total < n) {
        if (tr->zs.avail_in == 0 && !tr->input_eof) {
            size_t got = fread(tr->inbuf, 1, sizeof tr->inbuf, tr->f);
            if (got == 0) {
                if (ferror(tr->f)) {
                    tr->error = true;
                    return -1;
                }
                tr->input_eof = true;
            } else {
                tr->zs.next_in = tr->inbuf;
                tr->zs.avail_in = (uInt)got;
            }
        }
        tr->zs.next_out = out + total;
        tr->zs.avail_out = (uInt)(n - total);
        int zr = inflate(&tr->zs, Z_NO_FLUSH);
        size_t produced = (n - total) - tr->zs.avail_out;
        total += produced;
        if (zr == Z_STREAM_END) {
            tr->stream_end = true;
            break;
        }
        if (zr != Z_OK && zr != Z_BUF_ERROR) {
            tr->error = true;
            return -1;
        }
        if (produced == 0 && tr->zs.avail_in == 0 &&
            (tr->input_eof || zr == Z_BUF_ERROR)) {
            if (tr->input_eof) {
                tr->error = true;
                return -1;
            }
        }
    }
    return (ssize_t)total;
}

static int tr_skip(TarReader *tr, uint64_t n) {
    unsigned char buf[65536];
    while (n > 0) {
        size_t take = n > sizeof buf ? sizeof buf : (size_t)n;
        ssize_t got = tr_read(tr, buf, take);
        if (got != (ssize_t)take) return -1;
        n -= take;
    }
    return 0;
}

static int tar_parse_num(const unsigned char *p, size_t len, uint64_t *out) {
    if (len == 0) return -1;
    if (p[0] & 0x80) {
        uint64_t v = (uint64_t)(p[0] & 0x7f);
        for (size_t i = 1; i < len; i++) {
            if (v > (UINT64_MAX >> 8)) return -1;
            v = (v << 8) | p[i];
        }
        *out = v;
        return 0;
    }
    uint64_t v = 0;
    bool any = false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = p[i];
        if (c == ' ' || c == '\0') {
            if (any) break;
            continue;
        }
        if (c < '0' || c > '7') return -1;
        any = true;
        if (v > (UINT64_MAX >> 3)) return -1;
        v = (v << 3) | (uint64_t)(c - '0');
    }
    if (!any) return -1;
    *out = v;
    return 0;
}

static bool tar_checksum_ok(const unsigned char *h) {
    uint64_t stored = 0;
    if (tar_parse_num(h + 148, 8, &stored) != 0) return false;
    unsigned long usum = 0;
    long ssum = 0;
    for (size_t i = 0; i < ATX_TAR_BLOCK; i++) {
        unsigned char c = (i >= 148 && i < 156) ? (unsigned char)' ' : h[i];
        usum += c;
        ssum += (signed char)c;
    }
    return (uint64_t)usum == stored ||
           (ssum >= 0 && (uint64_t)(unsigned long)ssum == stored);
}

static char *tar_field_dup(const unsigned char *p, size_t len) {
    size_t n = 0;
    while (n < len && p[n]) n++;
    char *s = malloc(n + 1);
    if (!s) return NULL;
    memcpy(s, p, n);
    s[n] = 0;
    return s;
}

static uint64_t tar_pad(uint64_t size) {
    return (ATX_TAR_BLOCK - (size % ATX_TAR_BLOCK)) % ATX_TAR_BLOCK;
}

static int tar_read_data(TarReader *tr, uint64_t size, char **out,
                         size_t cap) {
    if (size > cap) return -1;
    char *buf = malloc((size_t)size + 1);
    if (!buf) return -1;
    if (size > 0) {
        ssize_t got = tr_read(tr, buf, (size_t)size);
        if (got != (ssize_t)size) {
            free(buf);
            return -1;
        }
    }
    buf[size] = 0;
    if (tr_skip(tr, tar_pad(size)) != 0) {
        free(buf);
        return -1;
    }
    *out = buf;
    return 0;
}

static void pax_apply(const char *buf, size_t len, char **path,
                      char **linkpath, uint64_t *size, bool *have_size) {
    size_t pos = 0;
    while (pos < len) {
        size_t start = pos;
        size_t reclen = 0;
        while (pos < len && buf[pos] >= '0' && buf[pos] <= '9') {
            if (reclen > (SIZE_MAX - 9) / 10) return;
            reclen = reclen * 10 + (size_t)(buf[pos] - '0');
            pos++;
        }
        if (reclen == 0 || pos >= len || buf[pos] != ' ') return;
        if (start + reclen > len || reclen < 3) return;
        size_t rec_end = start + reclen;
        pos++; /* skip space */
        const char *eq = memchr(buf + pos, '=', rec_end - pos);
        if (!eq) {
            pos = rec_end;
            continue;
        }
        size_t klen = (size_t)(eq - (buf + pos));
        const char *val = eq + 1;
        size_t vlen = rec_end - (size_t)(val - buf);
        if (vlen > 0 && val[vlen - 1] == '\n') vlen--;
        if (klen == 4 && memcmp(buf + pos, "path", 4) == 0) {
            char *s = strndup(val, vlen);
            if (s) {
                free(*path);
                *path = s;
            }
        } else if (klen == 8 && memcmp(buf + pos, "linkpath", 8) == 0) {
            char *s = strndup(val, vlen);
            if (s) {
                free(*linkpath);
                *linkpath = s;
            }
        } else if (klen == 4 && memcmp(buf + pos, "size", 4) == 0) {
            char *s = strndup(val, vlen);
            if (s) {
                char *end = NULL;
                errno = 0;
                unsigned long long v = strtoull(s, &end, 10);
                if (errno == 0 && end && *end == 0 && s[0]) {
                    *size = (uint64_t)v;
                    *have_size = true;
                }
                free(s);
            }
        }
        pos = rec_end;
    }
}

static int extract_tar(TarReader *tr, const char *base, bool overwrite,
                       AtxError *err) {
    char *gnu_longname = NULL;
    char *pax_path = NULL;
    char *pax_link = NULL;
    uint64_t pax_size = 0;
    bool have_pax_size = false;
    int rc = -1;
    for (;;) {
        unsigned char h[ATX_TAR_BLOCK];
        ssize_t got = tr_read(tr, h, sizeof h);
        if (got < 0) {
            atx_error_set(err, ATX_ERR_INVALID, "corrupt compressed archive");
            goto done;
        }
        if (got == 0) break;
        if (got != ATX_TAR_BLOCK) {
            atx_error_set(err, ATX_ERR_IO, "truncated tar archive");
            goto done;
        }
        bool zero = true;
        for (size_t i = 0; i < sizeof h; i++) {
            if (h[i] != 0) {
                zero = false;
                break;
            }
        }
        if (zero) break;
        if (!tar_checksum_ok(h)) {
            atx_error_set(err, ATX_ERR_INVALID, "invalid tar header");
            goto done;
        }
        uint64_t size = 0;
        if (tar_parse_num(h + 124, 12, &size) != 0) {
            atx_error_set(err, ATX_ERR_INVALID, "invalid tar entry size");
            goto done;
        }
        char type = (char)h[156];
        if (type == 'L') {
            char *longname = NULL;
            if (tar_read_data(tr, size, &longname, 65536) != 0) {
                atx_error_set(err, ATX_ERR_INVALID,
                              "invalid tar long name entry");
                goto done;
            }
            free(gnu_longname);
            gnu_longname = longname;
            continue;
        }
        if (type == 'K') {
            if (tr_skip(tr, size + tar_pad(size)) != 0) {
                atx_error_set(err, ATX_ERR_IO, "truncated tar archive");
                goto done;
            }
            continue;
        }
        if (type == 'x' || type == 'g') {
            char *pax = NULL;
            if (tar_read_data(tr, size, &pax, 1024 * 1024) != 0) {
                atx_error_set(err, ATX_ERR_INVALID,
                              "invalid pax header in archive");
                goto done;
            }
            if (type == 'x') {
                pax_apply(pax, (size_t)size, &pax_path, &pax_link, &pax_size,
                          &have_pax_size);
            }
            free(pax);
            continue;
        }
        char *name = NULL;
        if (pax_path) {
            name = strdup(pax_path);
        } else if (gnu_longname) {
            name = strdup(gnu_longname);
        } else {
            char *nm = tar_field_dup(h, 100);
            if (!nm) {
                atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
                goto done;
            }
            if (h[257] == 'u' && h[258] == 's' && h[259] == 't' &&
                h[260] == 'a' && h[261] == 'r' && h[345]) {
                char *prefix = tar_field_dup(h + 345, 155);
                if (!prefix) {
                    free(nm);
                    atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
                    goto done;
                }
                size_t blen = strlen(prefix) + strlen(nm) + 2;
                name = malloc(blen);
                if (name)
                    snprintf(name, blen, "%s/%s", prefix, nm);
                free(prefix);
                free(nm);
                if (!name) {
                    atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
                    goto done;
                }
            } else {
                name = nm;
            }
        }
        free(gnu_longname);
        gnu_longname = NULL;
        free(pax_path);
        pax_path = NULL;
        char *link = NULL;
        if (pax_link) {
            link = strdup(pax_link);
        } else {
            link = tar_field_dup(h + 157, 100);
        }
        free(pax_link);
        pax_link = NULL;
        if (!name) {
            free(link);
            atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
            goto done;
        }
        if (have_pax_size) size = pax_size;
        have_pax_size = false;
        pax_size = 0;
        char rel[PATH_MAX];
        int sr = safe_relpath(name, rel, sizeof rel);
        free(name);
        if (sr < 0) {
            free(link);
            atx_error_set(err, ATX_ERR_INVALID,
                          "archive contains an unsafe path");
            goto done;
        }
        if (sr == 0) {
            free(link);
            if (tr_skip(tr, size + tar_pad(size)) != 0) {
                atx_error_set(err, ATX_ERR_IO, "truncated tar archive");
                goto done;
            }
            continue;
        }
        uint64_t mode_val = 0;
        bool mode_ok = tar_parse_num(h + 100, 8, &mode_val) == 0;
        if (type == '0' || type == '\0' || type == '7') {
            mode_t m = (mode_ok && (mode_val & 0777)) ? (mode_t)(mode_val & 0777)
                                                      : 0644;
            int fd = -1;
            char *target = NULL;
            char *tmp = NULL;
            if (open_dest_file(base, rel, overwrite, m, &fd, &target, &tmp,
                               err) != 0) {
                free(link);
                goto done;
            }
            unsigned char buf[65536];
            uint64_t left = size;
            while (left > 0) {
                size_t take = left > sizeof buf ? sizeof buf : (size_t)left;
                ssize_t r = tr_read(tr, buf, take);
                if (r != (ssize_t)take) {
                    abort_dest_file(fd, target, tmp);
                    free(link);
                    atx_error_set(err, ATX_ERR_IO,
                                  "truncated tar archive");
                    goto done;
                }
                if (write_all(fd, buf, take, err) != 0) {
                    abort_dest_file(fd, target, tmp);
                    free(link);
                    goto done;
                }
                left -= take;
            }
            if (tr_skip(tr, tar_pad(size)) != 0) {
                abort_dest_file(fd, target, tmp);
                free(link);
                atx_error_set(err, ATX_ERR_IO, "truncated tar archive");
                goto done;
            }
            if (finish_dest_file(fd, target, tmp, m, err) != 0) {
                free(link);
                goto done;
            }
            free(link);
        } else if (type == '5') {
            mode_t dm = (mode_ok && (mode_val & 0777))
                            ? (mode_t)(mode_val & 0777)
                            : 0755;
            int r = create_dir_entry(base, rel, dm | 0111, err);
            free(link);
            if (r != 0) goto done;
            if (tr_skip(tr, size + tar_pad(size)) != 0) {
                atx_error_set(err, ATX_ERR_IO, "truncated tar archive");
                goto done;
            }
        } else if (type == '2') {
            int r = create_symlink_entry(base, rel, link ? link : "",
                                         overwrite, err);
            free(link);
            if (r != 0) goto done;
            if (tr_skip(tr, size + tar_pad(size)) != 0) {
                atx_error_set(err, ATX_ERR_IO, "truncated tar archive");
                goto done;
            }
        } else {
            free(link);
            if (tr_skip(tr, size + tar_pad(size)) != 0) {
                atx_error_set(err, ATX_ERR_IO, "truncated tar archive");
                goto done;
            }
        }
    }
    rc = 0;
done:
    free(gnu_longname);
    free(pax_path);
    free(pax_link);
    return rc;
}

/* ---------------- public API ---------------- */

static int archive_format(FILE *f, uint64_t fsize) {
    if (fsize < 4) return 0;
    unsigned char sig[512];
    size_t n = fread(sig, 1, sizeof sig, f);
    if (n < 4) return 0;
    if (sig[0] == 'P' && sig[1] == 'K' &&
        ((sig[2] == 3 && sig[3] == 4) || (sig[2] == 5 && sig[3] == 6) ||
         (sig[2] == 7 && sig[3] == 8)))
        return 1; /* zip */
    if (sig[0] == 0x1f && sig[1] == 0x8b) return 2; /* tar.gz */
    if (n == sizeof sig && tar_checksum_ok(sig)) return 3; /* plain tar */
    return 0;
}

bool atx_archive_is_supported(const char *path) {
    if (!path || !path[0]) return false;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    if (fseeko(f, 0, SEEK_END) != 0) {
        fclose(f);
        return false;
    }
    off_t sz = ftello(f);
    if (sz < 4 || fseeko(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return false;
    }
    int fmt = archive_format(f, (uint64_t)sz);
    fclose(f);
    return fmt != 0;
}

int atx_op_extract(const char *archive, const char *dest, bool overwrite,
                   AtxError *err) {
    if (!archive || !archive[0] || !dest || !dest[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid extract arguments");
        return -1;
    }
    AtxError nerr;
    atx_error_clear(&nerr);
    char *base = atx_path_normalize(dest, &nerr);
    if (!base) {
        *err = nerr;
        return -1;
    }
    if (base[0] != '/') {
        free(base);
        atx_error_set(err, ATX_ERR_INVALID,
                      "extract destination must be absolute");
        return -1;
    }
    struct stat dst;
    if (stat(base, &dst) != 0) {
        if (errno != ENOENT) {
            int e = errno;
            set_errno_error(err, atx_map_errno(e), e, base);
            free(base);
            return -1;
        }
        if (atx_mkdir_p(base, err) != 0) {
            free(base);
            return -1;
        }
    } else if (!S_ISDIR(dst.st_mode)) {
        free(base);
        atx_error_set(err, ATX_ERR_NOT_DIR, "%s is not a directory", dest);
        return -1;
    }
    FILE *f = fopen(archive, "rb");
    if (!f) {
        int e = errno;
        set_errno_error(err, atx_map_errno(e), e, archive);
        free(base);
        return -1;
    }
    if (fseeko(f, 0, SEEK_END) != 0) {
        int e = errno;
        set_errno_error(err, atx_map_errno(e), e, archive);
        fclose(f);
        free(base);
        return -1;
    }
    off_t sz = ftello(f);
    if (sz < 0 || fseeko(f, 0, SEEK_SET) != 0) {
        int e = errno;
        set_errno_error(err, atx_map_errno(e), e, archive);
        fclose(f);
        free(base);
        return -1;
    }
    int fmt = archive_format(f, (uint64_t)sz);
    int rc = -1;
    if (fmt == 0) {
        atx_error_set(err, ATX_ERR_UNSUPPORTED,
                      "unsupported archive format (ZIP, TAR and TAR.GZ are supported)");
        goto done;
    }
    if (fseeko(f, 0, SEEK_SET) != 0) {
        int e = errno;
        set_errno_error(err, atx_map_errno(e), e, archive);
        goto done;
    }
    if (fmt == 1) {
        rc = extract_zip(f, (uint64_t)sz, base, overwrite, err);
    } else {
        TarReader tr;
        if (tar_reader_init(&tr, f, fmt == 2) != 0) {
            atx_error_set(err, ATX_ERR_NOMEM, "cannot start decompressor");
            goto done;
        }
        rc = extract_tar(&tr, base, overwrite, err);
        tar_reader_free(&tr);
    }
done:
    fclose(f);
    free(base);
    return rc;
}
