#include "core/caps.h"
#include "core/config.h"
#include "core/error.h"
#include "core/json.h"
#include "core/paths.h"
#include "fs/entry.h"
#include "fs/scan.h"
#include "model/places.h"
#include "ops/ops.h"
#include "query/query.h"
#include "status/status.h"
#include "watch/watch.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <poll.h>
#include <signal.h>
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
        "  ls [-a] [-l] [--json] [--filter=PATTERN]\n"
        "     [--sort=name|size|type|modified] [--reverse]\n"
        "     [--no-dirs-first] [PATH]   list a directory\n"
        "  stat [--json] PATH            show metadata for one path\n"
        "  places [--json]               list places (home, XDG dirs, bookmarks, mounts)\n"
        "  mkdir [-p] PATH...            create directories\n"
        "  cp [-r] [--conflict=POLICY] [--durable] [--follow-symlinks] SRC... DST\n"
        "  mv [--conflict=POLICY] [--durable] [--follow-symlinks] SRC... DST\n"
        "  rm [-r] [--trash] PATH...     delete permanently, or move to trash\n"
        "  preflight [-r] [--follow-symlinks] SRC... DST\n"
        "                                report conflicts, bytes, free space\n"
        "  search [--atfind|--scan] [--json] [--hidden] [-i]\n"
        "         [--limit=N] [--maxdepth=N] QUERY [PATH]\n"
        "                                recursive filename search (atfind if available)\n"
        "  watch [--once] [--coalesce=MS] [--timeout=MS] [PATH]\n"
        "                                print coalesced directory refreshes\n"
        "  --status [--json]             show/publish ATLAS status (cwd, atfind presence)\n"
        "  --caps                        show detected kernel/filesystem capabilities\n"
        "  -h, --help                    show this help\n"
        "  -V, --version                 show version\n"
        "\n"
        "Conflict policies: fail (default), skip, replace, keep-both, merge.\n"
        "Exit codes: 0 success, 1 runtime error, 2 usage error.\n",
        ATX_VERSION);
}

static int report_error(const AtxError *err);

static volatile sig_atomic_t watch_stop = 0;

static void watch_signal_handler(int sig) {
    (void)sig;
    watch_stop = 1;
}

static int64_t cli_now_ms(void) {
#if defined(CLOCK_MONOTONIC)
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0)
        return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000);
#endif
    return (int64_t)time(NULL) * 1000;
}

static int parse_ms(const char *v, long min, long max, long *out) {
    if (!v || !v[0]) return -1;
    errno = 0;
    char *end = NULL;
    long x = strtol(v, &end, 10);
    if (errno != 0 || !end || *end != '\0' || x < min || x > max) return -1;
    *out = x;
    return 0;
}

static int cmd_watch(int argc, char **argv) {
    bool once = false, end_opts = false, have_path = false, have_timeout = false;
    const char *path = ".";
    long coalesce = 0, timeout_ms = 0;
    for (int i = 0; i < argc; i++) {
        const char *arg = argv[i];
        if (!end_opts && strcmp(arg, "--") == 0) {
            end_opts = true;
        } else if (!end_opts && strcmp(arg, "--once") == 0) {
            once = true;
        } else if (!end_opts && strncmp(arg, "--coalesce=", 11) == 0) {
            if (parse_ms(arg + 11, 1, 60000, &coalesce) != 0) {
                fprintf(stderr, "atex: invalid coalesce interval: %s\n",
                        arg + 11);
                return 2;
            }
        } else if (!end_opts && strncmp(arg, "--timeout=", 10) == 0) {
            if (parse_ms(arg + 10, 0, 86400000, &timeout_ms) != 0) {
                fprintf(stderr, "atex: invalid timeout: %s\n", arg + 10);
                return 2;
            }
            have_timeout = true;
        } else if (!end_opts && arg[0] == '-' && arg[1] != '\0') {
            fprintf(stderr, "atex: unknown option: %s\n", arg);
            return 2;
        } else if (!have_path) {
            path = arg;
            have_path = true;
        } else {
            fprintf(stderr, "atex: watch accepts one path\n");
            return 2;
        }
    }

    AtxWatchOptions wopts;
    atx_watch_options_init(&wopts);
    if (coalesce > 0) wopts.coalesce_ms = (int)coalesce;
    AtxWatch w;
    AtxError err;
    atx_error_clear(&err);
    if (atx_watch_open(&w, path, &wopts, &err) != 0) {
        report_error(&err);
        return 1;
    }
    if (!atx_watch_is_available(&w)) {
        fprintf(stderr, "atex: watch unavailable: %s; refresh manually\n",
                atx_watch_fallback_reason(&w));
        atx_watch_close(&w);
        return 0;
    }

    struct sigaction sa, old_int, old_term;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = watch_signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    bool have_int = sigaction(SIGINT, &sa, &old_int) == 0;
    bool have_term = sigaction(SIGTERM, &sa, &old_term) == 0;

    watch_stop = 0;
    int64_t start_ms = cli_now_ms();
    int status = 0;
    for (;;) {
        if (watch_stop) break;
        int tmo = atx_watch_poll_timeout_ms(&w);
        if (have_timeout) {
            int64_t elapsed = cli_now_ms() - start_ms;
            int64_t rem = (int64_t)timeout_ms - elapsed;
            if (rem <= 0) break;
            if (rem > 2147483647LL) rem = 2147483647LL;
            if (tmo < 0 || rem < (int64_t)tmo) tmo = (int)rem;
        }
        struct pollfd pfd;
        pfd.fd = atx_watch_fd(&w);
        pfd.events = POLLIN;
        pfd.revents = 0;
        int pr = poll(&pfd, 1, tmo);
        if (pr < 0) {
            if (errno == EINTR) continue;
            fprintf(stderr, "atex: watch poll: %s\n", strerror(errno));
            status = 1;
            break;
        }
        if (pr == 0) {
            AtxWatchEvent ev;
            if (atx_watch_take_refresh(&w, &ev)) {
                char changes[128];
                atx_watch_changes_name(ev.changes, changes, sizeof changes);
                printf("refresh %s changes=%s overflow=%d stale=%d\n",
                       w.path, changes, ev.overflow ? 1 : 0,
                       ev.stale ? 1 : 0);
                fflush(stdout);
                if (once || ev.stale) break;
            }
            continue;
        }
        if (pfd.revents & POLLNVAL) {
            fprintf(stderr, "atex: watch descriptor became invalid\n");
            status = 1;
            break;
        }
        if (pfd.revents & (POLLIN | POLLHUP | POLLERR)) {
            AtxError rerr;
            atx_error_clear(&rerr);
            if (atx_watch_read(&w, &rerr) < 0) {
                report_error(&rerr);
                status = 1;
                break;
            }
        }
    }
    if (have_int) sigaction(SIGINT, &old_int, NULL);
    if (have_term) sigaction(SIGTERM, &old_term, NULL);
    atx_watch_close(&w);
    return status;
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

static void format_mode_buf(mode_t m, char s[11]) {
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
}

static char *format_mode(mode_t m, AtxError *err) {
    char buf[11];
    format_mode_buf(m, buf);
    char *s = malloc(11);
    if (!s) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return NULL;
    }
    memcpy(s, buf, 11);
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
    const char *filter = NULL;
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
            } else if (strncmp(arg, "--filter=", 9) == 0) {
                filter = arg + 9;
                if (!filter[0]) {
                    fprintf(stderr, "atex: filter pattern must not be empty\n");
                    return 2;
                }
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
    if (filter) (void)atx_query_filter_listing(&listing, filter, false);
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

    int64_t cached_sec = 0;
    char cached_when[32];
    bool have_cached_when = false;
    cached_when[0] = '\0';
    for (size_t i = 0; i < listing.count; i++) {
        AtxEntry *e = &listing.entries[i];
        if (long_fmt) {
            if (e->stat_ok) {
                char mode[11];
                format_mode_buf(e->mode, mode);
                if (!have_cached_when || e->mtime_sec != cached_sec) {
                    format_time(e->mtime_sec, cached_when,
                                sizeof cached_when);
                    cached_sec = e->mtime_sec;
                    have_cached_when = true;
                }
                printf("%s %" PRIu32 " %" PRIu32 " %" PRIu32 " %10" PRIu64
                       " %s %s",
                       mode, e->nlink, e->uid, e->gid, e->size, cached_when,
                       e->name);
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

static char *readlink_alloc_path(const char *path) {
    size_t cap = 256;
    for (;;) {
        char *buf = malloc(cap);
        if (!buf) return NULL;
        ssize_t n = readlink(path, buf, cap);
        if (n < 0) {
            free(buf);
            return NULL;
        }
        if ((size_t)n < cap) {
            buf[n] = '\0';
            return buf;
        }
        free(buf);
        if (cap > (size_t)1 << 20) return NULL;
        cap *= 2;
    }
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
            char *target = readlink_alloc_path(path);
            if (target) {
                char *jt = atx_json_quote(target, &err);
                if (jt) {
                    printf(", \"target\": %s", jt);
                    free(jt);
                }
                free(target);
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
            char *target = readlink_alloc_path(path);
            if (target) {
                printf("Target: %s\n", target);
                free(target);
            }
        }
    }
    atx_entry_clear(&e);
    return 0;
}

static int cmd_places(int argc, char **argv) {
    bool json = false, end_opts = false;
    for (int i = 0; i < argc; i++) {
        if (!end_opts && strcmp(argv[i], "--") == 0) {
            end_opts = true;
        } else if (!end_opts && strcmp(argv[i], "--json") == 0) {
            json = true;
        } else if (!end_opts && argv[i][0] == '-' && argv[i][1] != '\0') {
            fprintf(stderr, "atex: unknown option: %s\n", argv[i]);
            return 2;
        } else {
            fprintf(stderr, "atex: places takes no operands\n");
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

static int report_error(const AtxError *err) {
    fprintf(stderr, "atex: %s\n", err->message[0] ? err->message : "error");
    return 1;
}

static int cmd_mkdir(int argc, char **argv) {
    bool parents = false, end_opts = false;
    const char **paths = calloc((size_t)argc + 1, sizeof *paths);
    if (!paths) {
        fprintf(stderr, "atex: out of memory\n");
        return 1;
    }
    int npaths = 0;
    for (int i = 0; i < argc; i++) {
        const char *arg = argv[i];
        if (!end_opts && strcmp(arg, "--") == 0) {
            end_opts = true;
        } else if (!end_opts && (strcmp(arg, "-p") == 0 ||
                                 strcmp(arg, "--parents") == 0)) {
            parents = true;
        } else if (!end_opts && arg[0] == '-' && arg[1] != '\0') {
            fprintf(stderr, "atex: unknown option: %s\n", arg);
            free(paths);
            return 2;
        } else {
            paths[npaths++] = arg;
        }
    }
    if (npaths == 0) {
        fprintf(stderr, "atex: mkdir requires at least one path\n");
        free(paths);
        return 2;
    }
    int status = 0;
    for (int i = 0; i < npaths; i++) {
        AtxError err;
        atx_error_clear(&err);
        if (atx_op_mkdir(paths[i], parents, &err) != 0) {
            report_error(&err);
            status = 1;
        }
    }
    free(paths);
    return status;
}

typedef struct {
    bool recursive;
    bool durable;
    bool follow_symlinks;
    bool json;
    AtxConflictPolicy conflict;
} OpArgs;

static int parse_op_args(int argc, char **argv, OpArgs *o,
                         const char ***operands, int *noperands) {
    o->conflict = ATX_CONFLICT_FAIL;
    *operands = calloc((size_t)argc + 1, sizeof **operands);
    if (!*operands) {
        fprintf(stderr, "atex: out of memory\n");
        return -2;
    }
    int n = 0;
    bool end_opts = false;
    for (int i = 0; i < argc; i++) {
        const char *arg = argv[i];
        if (!end_opts && strcmp(arg, "--") == 0) {
            end_opts = true;
        } else if (!end_opts && (strcmp(arg, "-r") == 0 ||
                                 strcmp(arg, "-R") == 0 ||
                                 strcmp(arg, "--recursive") == 0)) {
            o->recursive = true;
        } else if (!end_opts && (strcmp(arg, "--durable") == 0)) {
            o->durable = true;
        } else if (!end_opts && (strcmp(arg, "--follow-symlinks") == 0 ||
                                 strcmp(arg, "-L") == 0)) {
            o->follow_symlinks = true;
        } else if (!end_opts && strncmp(arg, "--conflict=", 11) == 0) {
            if (atx_conflict_parse(arg + 11, &o->conflict) != 0) {
                fprintf(stderr, "atex: unknown conflict policy: %s\n",
                        arg + 11);
                free(*operands);
                *operands = NULL;
                return -1;
            }
        } else if (!end_opts && arg[0] == '-' && arg[1] != '\0') {
            fprintf(stderr, "atex: unknown option: %s\n", arg);
            free(*operands);
            *operands = NULL;
            return -1;
        } else {
            (*operands)[n++] = arg;
        }
    }
    *noperands = n;
    return 0;
}

static int cmd_cp(int argc, char **argv) {
    OpArgs o;
    memset(&o, 0, sizeof o);
    const char **args = NULL;
    int nargs = 0;
    int op_rc = parse_op_args(argc, argv, &o, &args, &nargs);
    if (op_rc != 0) return op_rc == -2 ? 1 : 2;
    if (nargs < 2) {
        fprintf(stderr, "atex: cp requires SOURCE... DESTINATION\n");
        free(args);
        return 2;
    }
    const char *dst = args[nargs - 1];
    AtxError err;
    atx_error_clear(&err);
    if (nargs > 2) {
        struct stat st;
        if (lstat(dst, &st) != 0 || !S_ISDIR(st.st_mode)) {
            fprintf(stderr, "atex: %s: target must be an existing directory\n",
                    dst);
            free(args);
            return 1;
        }
    }
    AtxCopyOptions opts;
    atx_copy_options_init(&opts);
    opts.recursive = o.recursive;
    opts.durable = o.durable;
    opts.follow_symlinks = o.follow_symlinks;
    opts.conflict = o.conflict;
    int status = 0;
    for (int i = 0; i < nargs - 1; i++) {
        atx_error_clear(&err);
        if (atx_op_copy(args[i], dst, &opts, NULL, &err) != 0) {
            report_error(&err);
            status = 1;
        }
    }
    free(args);
    return status;
}

static int cmd_mv(int argc, char **argv) {
    OpArgs o;
    memset(&o, 0, sizeof o);
    const char **args = NULL;
    int nargs = 0;
    int op_rc = parse_op_args(argc, argv, &o, &args, &nargs);
    if (op_rc != 0) return op_rc == -2 ? 1 : 2;
    if (nargs < 2) {
        fprintf(stderr, "atex: mv requires SOURCE... DESTINATION\n");
        free(args);
        return 2;
    }
    const char *dst = args[nargs - 1];
    if (nargs > 2) {
        struct stat st;
        if (lstat(dst, &st) != 0 || !S_ISDIR(st.st_mode)) {
            fprintf(stderr, "atex: %s: target must be an existing directory\n",
                    dst);
            free(args);
            return 1;
        }
    }
    AtxMoveOptions opts;
    atx_move_options_init(&opts);
    opts.durable = o.durable;
    opts.follow_symlinks = o.follow_symlinks;
    opts.conflict = o.conflict;
    opts.recursive = true;
    int status = 0;
    for (int i = 0; i < nargs - 1; i++) {
        AtxError err;
        atx_error_clear(&err);
        if (atx_op_move(args[i], dst, &opts, NULL, &err) != 0) {
            report_error(&err);
            status = 1;
        }
    }
    free(args);
    return status;
}

static int cmd_rm(int argc, char **argv) {
    bool recursive = false, trash = false, end_opts = false;
    const char **paths = calloc((size_t)argc + 1, sizeof *paths);
    if (!paths) {
        fprintf(stderr, "atex: out of memory\n");
        return 1;
    }
    int npaths = 0;
    for (int i = 0; i < argc; i++) {
        const char *arg = argv[i];
        if (!end_opts && strcmp(arg, "--") == 0) {
            end_opts = true;
        } else if (!end_opts && (strcmp(arg, "-r") == 0 ||
                                 strcmp(arg, "-R") == 0 ||
                                 strcmp(arg, "--recursive") == 0)) {
            recursive = true;
        } else if (!end_opts && strcmp(arg, "--trash") == 0) {
            trash = true;
        } else if (!end_opts && arg[0] == '-' && arg[1] != '\0') {
            fprintf(stderr, "atex: unknown option: %s\n", arg);
            free(paths);
            return 2;
        } else {
            paths[npaths++] = arg;
        }
    }
    if (npaths == 0) {
        fprintf(stderr, "atex: rm requires at least one path\n");
        free(paths);
        return 2;
    }
    AtxDeleteOptions opts;
    atx_delete_options_init(&opts);
    opts.recursive = recursive;
    opts.permanent = !trash;
    int status = 0;
    for (int i = 0; i < npaths; i++) {
        AtxError err;
        atx_error_clear(&err);
        if (atx_op_delete(paths[i], &opts, NULL, NULL, &err) != 0) {
            report_error(&err);
            status = 1;
        }
    }
    free(paths);
    return status;
}

static int cmd_preflight(int argc, char **argv) {
    OpArgs o;
    memset(&o, 0, sizeof o);
    const char **args = NULL;
    int nargs = 0;
    int op_rc = parse_op_args(argc, argv, &o, &args, &nargs);
    if (op_rc != 0) return op_rc == -2 ? 1 : 2;
    if (nargs < 2) {
        fprintf(stderr, "atex: preflight requires SOURCE... DESTINATION\n");
        free(args);
        return 2;
    }
    AtxPreflightRequest req;
    req.srcs = args;
    req.nsrcs = (size_t)(nargs - 1);
    req.dst = args[nargs - 1];
    req.move = false;
    req.recursive = o.recursive;
    req.follow_symlinks = o.follow_symlinks;
    req.conflict = o.conflict;
    AtxPreflight pf;
    AtxError err;
    atx_error_clear(&err);
    if (atx_op_preflight(&req, &pf, &err) != 0) {
        report_error(&err);
        free(args);
        return 1;
    }
    printf("entries=%" PRIu64 " files=%" PRIu64 " dirs=%" PRIu64
           " bytes=%" PRIu64 " conflicts=%" PRIu64 " missing=%" PRIu64
           " unreadable=%" PRIu64 " unsupported=%" PRIu64 "\n",
           pf.entries, pf.files, pf.dirs, pf.bytes, pf.conflicts, pf.missing,
           pf.unreadable, pf.unsupported);
    if (pf.free_known) {
        printf("free_bytes=%" PRIu64 " needed_bytes=%" PRIu64 " enough_space=%d\n",
               pf.free_bytes, pf.needed_bytes, pf.enough_space ? 1 : 0);
    } else {
        printf("free_bytes=unknown needed_bytes=%" PRIu64 "\n",
               pf.needed_bytes);
    }
    free(args);
    return (pf.missing || pf.unreadable || pf.unsupported) ? 1 : 0;
}

static bool search_cancelled(void *ud) {
    (void)ud;
    return watch_stop != 0;
}

static int parse_size_arg(const char *v, unsigned long long min,
                          unsigned long long max, unsigned long long *out) {
    if (!v || !v[0] || v[0] == '-') return -1;
    errno = 0;
    char *end = NULL;
    unsigned long long x = strtoull(v, &end, 10);
    if (errno != 0 || !end || *end != '\0' || x < min || x > max) return -1;
    *out = x;
    return 0;
}

static int cmd_search(int argc, char **argv) {
    AtxSearchOptions o;
    atx_search_options_init(&o);
    bool json = false, end_opts = false;
    bool have_query = false, have_path = false;
    const char *query = NULL, *path = ".";
    unsigned long long limit = 1000, maxdepth = 0;
    for (int i = 0; i < argc; i++) {
        const char *arg = argv[i];
        if (!end_opts && strcmp(arg, "--") == 0) {
            end_opts = true;
            continue;
        }
        if (!end_opts && arg[0] == '-' && arg[1] != '\0') {
            if (strcmp(arg, "--atfind") == 0) {
                o.backend = ATX_SEARCH_ATFIND;
            } else if (strcmp(arg, "--scan") == 0) {
                o.backend = ATX_SEARCH_SCAN;
            } else if (strcmp(arg, "--json") == 0) {
                json = true;
            } else if (strcmp(arg, "--hidden") == 0) {
                o.hidden = true;
            } else if (strcmp(arg, "-i") == 0 ||
                       strcmp(arg, "--ignore-case") == 0) {
                o.ignore_case = true;
            } else if (strncmp(arg, "--limit=", 8) == 0) {
                if (parse_size_arg(arg + 8, 0, 10000000, &limit) != 0) {
                    fprintf(stderr, "atex: invalid limit: %s\n", arg + 8);
                    return 2;
                }
            } else if (strncmp(arg, "--maxdepth=", 11) == 0) {
                if (parse_size_arg(arg + 11, 1, 64, &maxdepth) != 0) {
                    fprintf(stderr, "atex: invalid maxdepth: %s\n", arg + 11);
                    return 2;
                }
            } else {
                fprintf(stderr, "atex: unknown option: %s\n", arg);
                return 2;
            }
            continue;
        }
        if (!have_query) {
            query = arg;
            have_query = true;
        } else if (!have_path) {
            path = arg;
            have_path = true;
        } else {
            fprintf(stderr, "atex: too many arguments (expected QUERY [PATH])\n");
            return 2;
        }
    }
    if (!have_query || !query[0]) {
        fprintf(stderr, "atex: search requires a non-empty QUERY\n");
        return 2;
    }
    o.pattern = query;
    o.root = path;
    o.limit = (size_t)limit;
    if (maxdepth > 0) o.max_depth = (int)maxdepth;
    o.cancel = search_cancelled;
    o.cancel_ud = NULL;

    struct sigaction sa, old_int, old_term;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = watch_signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    bool have_int = sigaction(SIGINT, &sa, &old_int) == 0;
    bool have_term = sigaction(SIGTERM, &sa, &old_term) == 0;
    watch_stop = 0;

    AtxSearch *search = NULL;
    AtxError err;
    atx_error_clear(&err);
    if (atx_search_open(&search, &o, &err) != 0) {
        if (have_int) sigaction(SIGINT, &old_int, NULL);
        if (have_term) sigaction(SIGTERM, &old_term, NULL);
        report_error(&err);
        return 1;
    }

    char *jquery = NULL, *jroot = NULL;
    if (json) {
        jquery = atx_json_quote(atx_search_pattern(search), &err);
        jroot = atx_json_quote(atx_search_root(search), &err);
        if (!jquery || !jroot) {
            free(jquery);
            free(jroot);
            atx_search_close(search);
            if (have_int) sigaction(SIGINT, &old_int, NULL);
            if (have_term) sigaction(SIGTERM, &old_term, NULL);
            report_error(&err);
            return 1;
        }
        printf("{\"query\": %s, \"root\": %s, \"results\": [", jquery, jroot);
    }
    bool first = true;
    int status = 0;
    char error_msg[512];
    error_msg[0] = '\0';
    for (;;) {
        char *result = NULL;
        atx_error_clear(&err);
        int r = atx_search_next(search, &result, &err);
        if (r < 0) {
            if (err.message[0])
                snprintf(error_msg, sizeof error_msg, "%s", err.message);
            else
                snprintf(error_msg, sizeof error_msg, "%s",
                         atx_error_code_name(err.code));
            status = 1;
            break;
        }
        if (r == 0) break;
        if (json) {
            char *jres = atx_json_quote(result, &err);
            if (!jres) {
                snprintf(error_msg, sizeof error_msg, "%s",
                         err.message[0] ? err.message : "out of memory");
                status = 1;
                free(result);
                break;
            }
            printf("%s\n  %s", first ? "" : ",", jres);
            free(jres);
        } else {
            printf("%s\n", result);
        }
        fflush(stdout);
        first = false;
        free(result);
    }
    if (json) {
        char *jerr = NULL;
        if (status && error_msg[0]) jerr = atx_json_quote(error_msg, &err);
        printf("%s], \"source\": \"%s\", \"count\": %zu, \"truncated\": %s, "
               "\"canceled\": %s",
               first ? "" : "\n",
               atx_search_source(search) == ATX_SEARCH_SOURCE_ATFIND
                   ? "atfind" : "scan",
               atx_search_count(search),
               atx_search_truncated(search) ? "true" : "false",
               atx_search_canceled(search) ? "true" : "false");
        if (jerr) {
            printf(", \"error\": %s", jerr);
            free(jerr);
        }
        fputs("}\n", stdout);
        free(jquery);
        free(jroot);
    }
    if (status && error_msg[0])
        fprintf(stderr, "atex: %s\n", error_msg);
    atx_search_close(search);
    if (have_int) sigaction(SIGINT, &old_int, NULL);
    if (have_term) sigaction(SIGTERM, &old_term, NULL);
    return status;
}

static int cmd_status(int argc, char **argv, bool force_json) {
    bool json = force_json;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0) {
            json = true;
        } else {
            fprintf(stderr, "atex: unknown option for --status: %s\n",
                    argv[i]);
            return 2;
        }
    }
    AtxDirs dirs;
    AtxError err;
    atx_error_clear(&err);
    if (atx_dirs_init(&dirs, &err) != 0) {
        report_error(&err);
        return 1;
    }
    AtxStatus st;
    atx_status_init(&st);
    if (atx_status_collect(&st, &dirs, NULL, &err) != 0) {
        report_error(&err);
        atx_dirs_free(&dirs);
        return 1;
    }
    AtxError perr;
    atx_error_clear(&perr);
    if (atx_status_publish(&st, &dirs, &perr) != 0) {
        fprintf(stderr, "atex: warning: cannot publish status: %s\n",
                perr.message[0] ? perr.message : "write failed");
    }
    char *out = json ? atx_status_to_json(&st, &err)
                     : atx_status_to_human(&st, &err);
    if (!out) {
        report_error(&err);
        atx_status_clear(&st);
        atx_dirs_free(&dirs);
        return 1;
    }
    fputs(out, stdout);
    free(out);
    atx_status_clear(&st);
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
    if (strcmp(cmd, "--status") == 0)
        return cmd_status(argc - 2, argv + 2, false);
    if (strcmp(cmd, "--json") == 0)
        return cmd_status(argc - 2, argv + 2, true);
    if (strcmp(cmd, "ls") == 0) return cmd_ls(argc - 2, argv + 2);
    if (strcmp(cmd, "stat") == 0) return cmd_stat(argc - 2, argv + 2);
    if (strcmp(cmd, "places") == 0) return cmd_places(argc - 2, argv + 2);
    if (strcmp(cmd, "mkdir") == 0) return cmd_mkdir(argc - 2, argv + 2);
    if (strcmp(cmd, "cp") == 0) return cmd_cp(argc - 2, argv + 2);
    if (strcmp(cmd, "mv") == 0) return cmd_mv(argc - 2, argv + 2);
    if (strcmp(cmd, "rm") == 0) return cmd_rm(argc - 2, argv + 2);
    if (strcmp(cmd, "preflight") == 0) return cmd_preflight(argc - 2, argv + 2);
    if (strcmp(cmd, "watch") == 0) return cmd_watch(argc - 2, argv + 2);
    if (strcmp(cmd, "search") == 0) return cmd_search(argc - 2, argv + 2);
    fprintf(stderr, "atex: unknown command: %s\n", cmd);
    fprintf(stderr, "Try 'atex --help'.\n");
    return 2;
}
