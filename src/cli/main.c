#include "core/caps.h"
#include "core/config.h"
#include "core/error.h"
#include "core/json.h"
#include "core/paths.h"
#include "fs/entry.h"
#include "fs/scan.h"
#include "model/places.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef ATX_VERSION
#define ATX_VERSION "0.1.0"
#endif

static void print_usage(FILE *out) {
    fprintf(out,
        "atex %s — ATLAS Explorer\n"
        "Usage: atex COMMAND [OPTIONS] [PATH]\n"
        "\n"
        "  ls [-a] [-l] [--json] [--sort=name|size|type|modified] [--reverse]\n"
        "     [--no-dirs-first] [PATH]   list a directory\n"
        "  stat [--json] PATH            show metadata for one path\n"
        "  places [--json]               list places (home, XDG dirs, bookmarks, mounts)\n"
        "  --caps                        show detected kernel/filesystem capabilities\n"
        "  -h, --help                    show this help\n"
        "  -V, --version                 show version\n",
        ATX_VERSION);
}

static int cmd_caps(void) {
    AtxCaps caps;
    AtxError err;
    if (atx_caps_probe(&caps, &err) != 0) {
        fprintf(stderr, "atex: %s\n", err.message);
        return 1;
    }
    printf("system: %s %s %s\n", caps.sysname, caps.release, caps.machine);
    printf("caps: linux=%d inotify=%d statx=%d copy_file_range=%d ficlone=%d "
           "openat2=%d renameat2=%d syncfs=%d seek_hole=%d\n",
           caps.linux, caps.have_inotify, caps.have_statx,
           caps.have_copy_file_range, caps.have_ficlone, caps.have_openat2,
           caps.have_renameat2, caps.have_syncfs, caps.have_seek_hole);
    return 0;
}

static char mode_type_char(mode_t m) {
    if (S_ISREG(m)) return '-';
    if (S_ISDIR(m)) return 'd';
    if (S_ISLNK(m)) return 'l';
    if (S_ISFIFO(m)) return 'p';
    if (S_ISSOCK(m)) return 's';
    if (S_ISCHR(m)) return 'c';
    if (S_ISBLK(m)) return 'b';
    return '?';
}

static char *format_mode(mode_t m, AtxError *err) {
    char *s = malloc(11);
    if (!s) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return NULL;
    }
    s[0] = mode_type_char(m);
    s[1] = (m & S_IRUSR) ? 'r' : '-';
    s[2] = (m & S_IWUSR) ? 'w' : '-';
    s[3] = (m & S_IXUSR) ? 'x' : '-';
    s[4] = (m & S_IRGRP) ? 'r' : '-';
    s[5] = (m & S_IWGRP) ? 'w' : '-';
    s[6] = (m & S_IXGRP) ? 'x' : '-';
    s[7] = (m & S_IROTH) ? 'r' : '-';
    s[8] = (m & S_IWOTH) ? 'w' : '-';
    s[9] = (m & S_IXOTH) ? 'x' : '-';
    if (m & S_ISUID) s[3] = (m & S_IXUSR) ? 's' : 'S';
    if (m & S_ISGID) s[6] = (m & S_IXGRP) ? 's' : 'S';
#ifdef S_ISVTX
    if (m & S_ISVTX) s[9] = (m & S_IXOTH) ? 't' : 'T';
#endif
    s[10] = '\0';
    return s;
}

static void format_time(int64_t sec, char *buf, size_t n) {
    time_t t = (time_t)sec;
    struct tm tm;
    if (localtime_r(&t, &tm) &&
        strftime(buf, n, "%Y-%m-%d %H:%M", &tm) > 0)
        return;
    snprintf(buf, n, "%" PRId64, sec);
}

static void json_indent(int depth) {
    for (int i = 0; i < depth; i++) fputs("  ", stdout);
}

static int cmd_ls(int argc, char **argv) {
    bool show_hidden = false, long_fmt = false, json = false;
    AtxListOptions opts;
    atx_list_options_init(&opts);
    const char *path = ".";
    bool have_path = false;
    bool end_opts = false;

    for (int i = 0; i < argc; i++) {
        const char *arg = argv[i];
        if (!end_opts && strcmp(arg, "--") == 0) {
            end_opts = true;
            continue;
        }
        if (!end_opts && arg[0] == '-' && arg[1] != '\0') {
            if (strcmp(arg, "-a") == 0 || strcmp(arg, "--hidden") == 0 ||
                strcmp(arg, "--all") == 0) {
                show_hidden = true;
            } else if (strcmp(arg, "-l") == 0) {
                long_fmt = true;
            } else if (strcmp(arg, "--json") == 0) {
                json = true;
            } else if (strcmp(arg, "--reverse") == 0) {
                opts.sort_descending = true;
            } else if (strcmp(arg, "--no-dirs-first") == 0) {
                opts.dirs_first = false;
            } else if (strncmp(arg, "--sort=", 7) == 0) {
                const char *v = arg + 7;
                if (strcmp(v, "name") == 0) opts.sort_key = ATX_SORT_NAME;
                else if (strcmp(v, "size") == 0) opts.sort_key = ATX_SORT_SIZE;
                else if (strcmp(v, "type") == 0) opts.sort_key = ATX_SORT_TYPE;
                else if (strcmp(v, "modified") == 0 || strcmp(v, "mtime") == 0)
                    opts.sort_key = ATX_SORT_MODIFIED;
                else {
                    fprintf(stderr, "atex: unknown sort key: %s\n", v);
                    return 2;
                }
            } else {
                /* Support combined short flags like -al. */
                bool ok = arg[1] != '-';
                for (const char *c = arg + 1; ok && *c; c++) {
                    if (*c == 'a') show_hidden = true;
                    else if (*c == 'l') long_fmt = true;
                    else ok = false;
                }
                if (!ok) {
                    fprintf(stderr, "atex: unknown option: %s\n", arg);
                    return 2;
                }
            }
            continue;
        }
        if (have_path) {
            fprintf(stderr, "atex: too many paths (expected one)\n");
            return 2;
        }
        path = arg;
        have_path = true;
    }
    opts.show_hidden = show_hidden;

    AtxDirListing listing;
    AtxError err;
    atx_error_clear(&err);
    if (atx_dir_scan(path, &opts, &listing, &err) != 0) {
        fprintf(stderr, "atex: %s\n", err.message);
        return 1;
    }
    if (long_fmt) atx_dir_listing_load_stats(&listing);

    if (json) {
        fputs("[\n", stdout);
        for (size_t i = 0; i < listing.count; i++) {
            AtxEntry *e = &listing.entries[i];
            char *jname = atx_json_quote(e->name, &err);
            char *jkind = atx_json_quote(atx_entry_kind_name(e->kind), &err);
            if (!jname || !jkind) {
                fprintf(stderr, "atex: %s\n", err.message);
                free(jname); free(jkind);
                atx_dir_listing_free(&listing);
                return 1;
            }
            json_indent(1);
            printf("{\"name\": %s, \"kind\": %s, \"hidden\": %s",
                   jname, jkind, e->hidden ? "true" : "false");
            free(jname);
            free(jkind);
            if (long_fmt && e->stat_ok) {
                char *jmode = format_mode(e->mode, &err);
                if (jmode) {
                    char *qmode = atx_json_quote(jmode, &err);
                    free(jmode);
                    if (qmode) {
                        printf(", \"mode\": %s", qmode);
                        free(qmode);
                    }
                }
                printf(", \"size\": %" PRIu64 ", \"mtime\": %" PRId64
                       ", \"mtime_nsec\": %ld, \"uid\": %" PRIu32
                       ", \"gid\": %" PRIu32 ", \"nlink\": %" PRIu32,
                       e->size, e->mtime_sec, e->mtime_nsec,
                       e->uid, e->gid, e->nlink);
                if (e->kind == ATX_KIND_SYMLINK) {
                    AtxError lerr;
                    atx_error_clear(&lerr);
                    char *target = atx_entry_readlink(&listing, e, &lerr);
                    if (target) {
                        char *jtarget = atx_json_quote(target, &err);
                        free(target);
                        if (jtarget) {
                            printf(", \"target\": %s", jtarget);
                            free(jtarget);
                        }
                    }
                }
            }
            printf("%s\n", i + 1 < listing.count ? "}," : "}");
        }
        fputs("]\n", stdout);
        atx_dir_listing_free(&listing);
        return 0;
    }

    for (size_t i = 0; i < listing.count; i++) {
        AtxEntry *e = &listing.entries[i];
        if (long_fmt) {
            if (e->stat_ok) {
                AtxError merr;
                atx_error_clear(&merr);
                char *mode = format_mode(e->mode, &merr);
                char when[32];
                format_time(e->mtime_sec, when, sizeof when);
                printf("%s %" PRIu32 " %" PRIu32 " %" PRIu32 " %10" PRIu64
                       " %s %s",
                       mode ? mode : "??????????",
                       e->nlink, e->uid, e->gid, e->size, when, e->name);
                free(mode);
            } else {
                printf("?????????? ? ? ? ? ? %s", e->name);
            }
            if (e->kind == ATX_KIND_SYMLINK) {
                AtxError lerr;
                atx_error_clear(&lerr);
                char *target = atx_entry_readlink(&listing, e, &lerr);
                if (target) {
                    printf(" -> %s", target);
                    free(target);
                }
            }
            putchar('\n');
        } else {
            printf("%s\n", e->name);
        }
    }
    atx_dir_listing_free(&listing);
    return 0;
}

static int cmd_stat(int argc, char **argv) {
    bool json = false;
    bool end_opts = false;
    const char *path = NULL;
    for (int i = 0; i < argc; i++) {
        const char *arg = argv[i];
        if (!end_opts && strcmp(arg, "--") == 0) {
            end_opts = true;
        } else if (!end_opts && strcmp(arg, "--json") == 0) {
            json = true;
        } else if (!end_opts && arg[0] == '-' && arg[1] != '\0') {
            fprintf(stderr, "atex: unknown option: %s\n", arg);
            return 2;
        } else if (path) {
            fprintf(stderr, "atex: too many paths (expected one)\n");
            return 2;
        } else {
            path = arg;
        }
    }
    if (!path) {
        fprintf(stderr, "atex: stat requires a path\n");
        return 2;
    }
    AtxEntry e;
    AtxError err;
    atx_error_clear(&err);
    if (atx_stat_path(path, &e, &err) != 0) {
        fprintf(stderr, "atex: %s\n", err.message);
        return 1;
    }
    char when[32];
    format_time(e.mtime_sec, when, sizeof when);

    if (json) {
        char *jmode = format_mode(e.mode, &err);
        char *qpath = atx_json_quote(path, &err);
        char *jname = atx_json_quote(e.name, &err);
        char *jkind = atx_json_quote(atx_entry_kind_name(e.kind), &err);
        char *qmode = jmode ? atx_json_quote(jmode, &err) : NULL;
        free(jmode);
        if (!qpath || !jname || !jkind || !qmode) {
            fprintf(stderr, "atex: %s\n", err.message);
            free(qpath); free(jname); free(jkind); free(qmode);
            atx_entry_clear(&e);
            return 1;
        }
        printf("{\"path\": %s, \"name\": %s, \"kind\": %s, \"hidden\": %s, "
               "\"size\": %" PRIu64 ", \"mtime\": %" PRId64 ", "
               "\"mtime_nsec\": %ld, \"mode\": %s, \"uid\": %" PRIu32 ", "
               "\"gid\": %" PRIu32 ", \"nlink\": %" PRIu32 ", "
               "\"ino\": \"%" PRIu64 "\", \"dev\": \"%" PRIu64 "\"",
               qpath, jname, jkind, e.hidden ? "true" : "false",
               e.size, e.mtime_sec, e.mtime_nsec, qmode,
               e.uid, e.gid, e.nlink, e.ino, e.dev);
        free(qpath); free(jname); free(jkind); free(qmode);
        if (e.kind == ATX_KIND_SYMLINK) {
            AtxError lerr;
            atx_error_clear(&lerr);
            char *target = NULL;
            /* Standalone entry: readlink directly from the given path. */
            char buf[4096];
            ssize_t n = readlink(path, buf, sizeof buf - 1);
            if (n >= 0) {
                buf[n] = '\0';
                target = buf;
            }
            if (target) {
                char *jt = atx_json_quote(target, &err);
                if (jt) {
                    printf(", \"target\": %s", jt);
                    free(jt);
                }
            }
        }
        puts("}");
    } else {
        char *mode = format_mode(e.mode, &err);
        printf("Path: %s\n", path);
        printf("Name: %s\n", e.name);
        printf("Type: %s\n", atx_entry_kind_name(e.kind));
        printf("Size: %" PRIu64 "\n", e.size);
        printf("Modified: %s\n", when);
        printf("Mode: %s (%04o)\n", mode ? mode : "?", (unsigned)(e.mode & 07777));
        printf("Owner: uid=%" PRIu32 " gid=%" PRIu32 "\n", e.uid, e.gid);
        printf("Links: %" PRIu32 "\n", e.nlink);
        free(mode);
        if (e.kind == ATX_KIND_SYMLINK) {
            char buf[4096];
            ssize_t n = readlink(path, buf, sizeof buf - 1);
            if (n >= 0) {
                buf[n] = '\0';
                printf("Target: %s\n", buf);
            }
        }
    }
    atx_entry_clear(&e);
    return 0;
}

static int cmd_places(int argc, char **argv) {
    bool json = false;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0) {
            json = true;
        } else {
            fprintf(stderr, "atex: unknown option: %s\n", argv[i]);
            return 2;
        }
    }
    AtxDirs dirs;
    AtxError err;
    atx_error_clear(&err);
    if (atx_dirs_init(&dirs, &err) != 0) {
        fprintf(stderr, "atex: %s\n", err.message);
        return 1;
    }
    AtxPlaces places;
    if (atx_places_build(&dirs, &places, &err) != 0) {
        fprintf(stderr, "atex: %s\n", err.message);
        atx_dirs_free(&dirs);
        return 1;
    }
    if (json) {
        fputs("[\n", stdout);
        for (size_t i = 0; i < places.count; i++) {
            AtxPlace *p = &places.items[i];
            char *jl = atx_json_quote(p->label, &err);
            char *jp = atx_json_quote(p->path, &err);
            char *jk = atx_json_quote(atx_place_kind_name(p->kind), &err);
            if (!jl || !jp || !jk) {
                fprintf(stderr, "atex: %s\n", err.message);
                free(jl); free(jp); free(jk);
                atx_places_free(&places);
                atx_dirs_free(&dirs);
                return 1;
            }
            printf("  {\"label\": %s, \"path\": %s, \"kind\": %s}%s\n",
                   jl, jp, jk, i + 1 < places.count ? "," : "");
            free(jl); free(jp); free(jk);
        }
        fputs("]\n", stdout);
    } else {
        for (size_t i = 0; i < places.count; i++) {
            printf("%s\t%s\n", places.items[i].label, places.items[i].path);
        }
    }
    atx_places_free(&places);
    atx_dirs_free(&dirs);
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 1) {
        print_usage(stdout);
        return 0;
    }
    const char *cmd = argv[1];
    if (strcmp(cmd, "-h") == 0 || strcmp(cmd, "--help") == 0) {
        print_usage(stdout);
        return 0;
    }
    if (strcmp(cmd, "-V") == 0 || strcmp(cmd, "--version") == 0) {
        printf("atex %s\n", ATX_VERSION);
        return 0;
    }
    if (strcmp(cmd, "--caps") == 0) return cmd_caps();
    if (strcmp(cmd, "ls") == 0) return cmd_ls(argc - 2, argv + 2);
    if (strcmp(cmd, "stat") == 0) return cmd_stat(argc - 2, argv + 2);
    if (strcmp(cmd, "places") == 0) return cmd_places(argc - 2, argv + 2);
    fprintf(stderr, "atex: unknown command: %s\n", cmd);
    fprintf(stderr, "Try 'atex --help'.\n");
    return 2;
}
