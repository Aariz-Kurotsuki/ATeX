#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "query/query.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define ATX_SEARCH_DEFAULT_DEPTH 32
#define ATX_SEARCH_MAX_DEPTH 64
#define ATX_SEARCH_PATH_MAX 65536
#define ATX_SEARCH_READ_BUF 8192

/* ---------------- matching ---------------- */

static unsigned char lower_ascii(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return (unsigned char)(c - 'A' + 'a');
    return c;
}

static int eq_char(unsigned char a, unsigned char b, int icase) {
    if (icase) return lower_ascii(a) == lower_ascii(b);
    return a == b;
}

static int has_wildcard(const char *p) {
    for (; *p; p++) {
        if (*p == '*' || *p == '?' || *p == '[') return 1;
    }
    return 0;
}

static int pattern_has_upper(const char *p) {
    for (; *p; p++) {
        if (*p >= 'A' && *p <= 'Z') return 1;
    }
    return 0;
}

/* Glob with *, ? and [...] character classes. '*' never crosses anything
 * special here because matching runs on a single basename. */
static int glob_match(const char *p, const char *s, int icase) {
    size_t pi = 0, si = 0;
    size_t pl = strlen(p), sl = strlen(s);
    size_t star_p = (size_t)-1, star_s = 0;
    while (si < sl) {
        if (pi < pl && p[pi] == '*') {
            star_p = pi++;
            star_s = si;
            continue;
        }
        if (pi < pl && p[pi] == '?') {
            pi++;
            si++;
            continue;
        }
        if (pi < pl && p[pi] == '[') {
            size_t k = pi + 1;
            int neg = 0, matched = 0;
            if (k < pl && (p[k] == '!' || p[k] == '^')) {
                neg = 1;
                k++;
            }
            unsigned char sc = (unsigned char)s[si];
            int first = 1;
            while (k < pl && (p[k] != ']' || first)) {
                first = 0;
                unsigned char lo = (unsigned char)p[k];
                if (k + 2 < pl && p[k + 1] == '-' && p[k + 2] != ']') {
                    unsigned char hi = (unsigned char)p[k + 2];
                    if (lo <= hi) {
                        if (sc >= lo && sc <= hi) matched = 1;
                        if (icase) {
                            unsigned char lc = lower_ascii(sc);
                            if (lc >= lower_ascii(lo) && lc <= lower_ascii(hi))
                                matched = 1;
                        }
                    }
                    k += 3;
                } else {
                    if (eq_char(sc, lo, icase)) matched = 1;
                    k++;
                }
            }
            if (k >= pl) {
                if (eq_char(sc, (unsigned char)'[', icase)) {
                    pi++;
                    si++;
                    continue;
                }
            } else if (matched != neg) {
                pi = k + 1;
                si++;
                continue;
            }
        } else if (pi < pl &&
                   eq_char((unsigned char)p[pi], (unsigned char)s[si], icase)) {
            pi++;
            si++;
            continue;
        }
        if (star_p != (size_t)-1) {
            pi = star_p + 1;
            si = ++star_s;
            continue;
        }
        return 0;
    }
    while (pi < pl && p[pi] == '*') pi++;
    return pi == pl;
}

static int contains_bytes(const char *hay, const char *needle, int icase) {
    size_t hn = strlen(hay), nn = strlen(needle);
    if (nn == 0) return 1;
    if (nn > hn) return 0;
    for (size_t i = 0; i + nn <= hn; i++) {
        size_t j = 0;
        while (j < nn &&
               eq_char((unsigned char)hay[i + j], (unsigned char)needle[j],
                       icase))
            j++;
        if (j == nn) return 1;
    }
    return 0;
}

int atx_query_match_name(const char *name, const char *pattern,
                         bool force_ignore_case) {
    if (!name || !pattern) return 0;
    if (!pattern[0]) return 1;
    int icase = force_ignore_case ? 1 : !pattern_has_upper(pattern);
    if (has_wildcard(pattern)) return glob_match(pattern, name, icase);
    return contains_bytes(name, pattern, icase);
}

size_t atx_query_filter_listing(AtxDirListing *listing, const char *pattern,
                                bool force_ignore_case) {
    if (!listing) return 0;
    if (!pattern || !pattern[0]) return listing->count;
    size_t keep = 0;
    for (size_t i = 0; i < listing->count; i++) {
        AtxEntry *e = &listing->entries[i];
        if (atx_query_match_name(e->name, pattern, force_ignore_case)) {
            if (keep != i) listing->entries[keep] = *e;
            keep++;
        } else {
            free(e->name);
            e->name = NULL;
        }
    }
    listing->count = keep;
    return keep;
}

/* ---------------- atfind discovery ---------------- */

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

char *atx_atfind_index_path(const AtxDirs *dirs, AtxError *err) {
    const char *env = getenv("ATFIND_INDEX");
    if (!env || !env[0]) env = getenv("ATLAS_FIND_INDEX");
    if (env && env[0]) return dup_str(env, err);

    AtxDirs local;
    const AtxDirs *use = dirs;
    int own = 0;
    if (!use) {
        if (atx_dirs_init(&local, err) != 0) return NULL;
        use = &local;
        own = 1;
    }
    if (!use->cache_home || !use->cache_home[0]) {
        if (own) atx_dirs_free(&local);
        atx_error_set(err, ATX_ERR_INVALID, "cache directory unavailable");
        return NULL;
    }
    char *path = atx_path_join(use->cache_home, "atfind/index.bin", err);
    if (own) atx_dirs_free(&local);
    return path;
}

bool atx_atfind_index_present(const AtxDirs *dirs, char **path_out) {
    if (path_out) *path_out = NULL;
    AtxError ignored;
    atx_error_clear(&ignored);
    char *path = atx_atfind_index_path(dirs, &ignored);
    if (!path) return false;
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        free(path);
        return false;
    }
    if (path_out)
        *path_out = path;
    else
        free(path);
    return true;
}

/* ---------------- search state ---------------- */

typedef struct {
    DIR *dir;
    char *path;
    int depth;
} ScanFrame;

struct AtxSearch {
    AtxSearchOptions opts;
    char *pattern;
    char *root;
    AtxSearchSource source;
    size_t count;
    bool truncated;
    bool truncated_checked;
    bool finishing;
    bool canceled;
    int max_depth;

    /* Direct scan state. */
    ScanFrame *frames;
    size_t nframes;
    size_t cap_frames;
    bool scan_open;

    /* atfind bridge state. */
    pid_t pid;
    int fd;
    unsigned char rbuf[ATX_SEARCH_READ_BUF];
    size_t rpos;
    size_t rlen;
    char *token;
    size_t tlen;
    size_t tcap;
};

void atx_search_options_init(AtxSearchOptions *opts) {
    if (!opts) return;
    memset(opts, 0, sizeof *opts);
    opts->backend = ATX_SEARCH_AUTO;
    opts->hidden = false;
    opts->ignore_case = false;
    opts->max_depth = ATX_SEARCH_DEFAULT_DEPTH;
    opts->limit = 0;
    opts->root = ".";
    opts->pattern = "";
}

static char *getcwd_alloc(AtxError *err) {
    size_t cap = 256;
    for (;;) {
        char *buf = malloc(cap);
        if (!buf) {
            atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
            return NULL;
        }
        if (getcwd(buf, cap) != NULL) return buf;
        int e = errno;
        free(buf);
        if (e != ERANGE) {
            atx_error_set_errno(err, ATX_ERR_IO, e, "getcwd");
            return NULL;
        }
        if (cap > (size_t)1 << 20) {
            atx_error_set(err, ATX_ERR_TOO_LARGE, "current directory path too long");
            return NULL;
        }
        cap *= 2;
    }
}

static char *resolve_root(const char *root_in, AtxError *err) {
    const char *root = (root_in && root_in[0]) ? root_in : ".";
    char *norm = atx_path_normalize(root, err);
    if (!norm) return NULL;
    if (atx_path_is_absolute(norm)) return norm;
    char *cwd = getcwd_alloc(err);
    if (!cwd) {
        free(norm);
        return NULL;
    }
    char *abs = atx_path_join(cwd, norm, err);
    free(cwd);
    free(norm);
    if (!abs) return NULL;
    char *out = atx_path_normalize(abs, err);
    free(abs);
    return out;
}

static int check_root_dir(const char *root, AtxError *err) {
    struct stat st;
    if (stat(root, &st) != 0) {
        int e = errno;
        AtxErrorCode code = ATX_ERR_IO;
        if (e == ENOENT) code = ATX_ERR_NOT_FOUND;
        else if (e == EACCES || e == EPERM) code = ATX_ERR_PERM;
        else if (e == ENOTDIR) code = ATX_ERR_NOT_DIR;
        atx_error_set_errno(err, code, e, root);
        return -1;
    }
    if (!S_ISDIR(st.st_mode)) {
        atx_error_set(err, ATX_ERR_NOT_DIR, "%s: not a directory", root);
        return -1;
    }
    return 0;
}

/* ---------------- direct scan backend ---------------- */

static int scan_push(AtxSearch *s, const char *path, int depth) {
    DIR *dir = opendir(path);
    if (!dir) return -1;
    if (s->nframes == s->cap_frames) {
        size_t ncap = s->cap_frames ? s->cap_frames * 2 : 8;
        if (ncap > (size_t)s->max_depth + 2) ncap = (size_t)s->max_depth + 2;
        if (s->nframes >= ncap) {
            closedir(dir);
            errno = ENOMEM;
            return -1;
        }
        ScanFrame *nf = realloc(s->frames, ncap * sizeof *nf);
        if (!nf) {
            closedir(dir);
            errno = ENOMEM;
            return -1;
        }
        s->frames = nf;
        s->cap_frames = ncap;
    }
    char *copy = dup_str(path, NULL);
    if (!copy) {
        closedir(dir);
        errno = ENOMEM;
        return -1;
    }
    s->frames[s->nframes].dir = dir;
    s->frames[s->nframes].path = copy;
    s->frames[s->nframes].depth = depth;
    s->nframes++;
    return 0;
}

static int scan_open(AtxSearch *s, AtxError *err) {
    if (scan_push(s, s->root, 0) != 0) {
        int e = errno;
        AtxErrorCode code = ATX_ERR_IO;
        if (e == ENOENT) code = ATX_ERR_NOT_FOUND;
        else if (e == EACCES || e == EPERM) code = ATX_ERR_PERM;
        else if (e == ENOTDIR) code = ATX_ERR_NOT_DIR;
        if (e == 0) code = ATX_ERR_NOMEM;
        atx_error_set_errno(err, code, e ? e : ENOMEM, s->root);
        return -1;
    }
    s->scan_open = true;
    s->source = ATX_SEARCH_SOURCE_SCAN;
    return 0;
}

static bool is_dir_entry(const char *path, const struct dirent *de) {
#ifdef DT_DIR
    if (de->d_type == DT_DIR) return true;
    if (de->d_type != DT_UNKNOWN && de->d_type != 0) return false;
#else
    (void)de;
#endif
    struct stat st;
    if (lstat(path, &st) != 0) return false;
    return S_ISDIR(st.st_mode);
}

static int scan_fetch(AtxSearch *s, char **out, AtxError *err) {
    *out = NULL;
    while (s->nframes > 0) {
        if (s->opts.cancel && s->opts.cancel(s->opts.cancel_ud)) {
            s->canceled = true;
            return 0;
        }
        ScanFrame *fr = &s->frames[s->nframes - 1];
        struct dirent *de;
        do {
            errno = 0;
            de = readdir(fr->dir);
        } while (!de && errno == EINTR);
        if (!de) {
            int e = errno;
            bool root = s->nframes == 1;
            closedir(fr->dir);
            if (root) {
                if (e != 0)
                    atx_error_set_errno(err, ATX_ERR_IO, e, fr->path);
                free(fr->path);
                s->nframes--;
                return e != 0 ? -1 : 0;
            }
            /* An unreadable/vanished subtree is skipped; search keeps going
             * rather than silently aborting all other results. */
            free(fr->path);
            s->nframes--;
            continue;
        }
        const char *name = de->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
        if (!s->opts.hidden && name[0] == '.') continue;
        char *child = atx_path_join(fr->path, name, err);
        if (!child) return -1;
        bool isdir = is_dir_entry(child, de);
        int child_depth = fr->depth + 1;
        bool matched =
            atx_query_match_name(name, s->pattern, s->opts.ignore_case);
        if (isdir && child_depth < s->max_depth) {
            if (scan_push(s, child, child_depth) != 0 && errno == ENOMEM) {
                atx_error_set(err, ATX_ERR_NOMEM,
                              "out of memory while scanning %s", fr->path);
                free(child);
                return -1;
            }
        }
        if (matched) {
            *out = child;
            return 1;
        }
        free(child);
    }
    return 0;
}

/* ---------------- atfind bridge backend ---------------- */

static void sleep_ms(unsigned ms) {
    if (ms > 0) (void)usleep((useconds_t)ms * 1000u);
}

/* Reap a child without ever blocking indefinitely. Returns 1 when reaped and
 * stores the wait status, 0 if it could not be reaped. */
static int reap_child(pid_t pid, bool terminate, int *status) {
    if (pid <= 0) return 0;
    int st = 0;
    if (!terminate) {
        for (int i = 0; i < 200; i++) {
            pid_t r = waitpid(pid, &st, WNOHANG);
            if (r == pid) {
                if (status) *status = st;
                return 1;
            }
            if (r < 0 && errno == ECHILD) return 0;
            sleep_ms(5);
        }
    }
    (void)kill(pid, SIGTERM);
    for (int i = 0; i < 100; i++) {
        pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == pid) {
            if (status) *status = st;
            return 1;
        }
        if (r < 0 && errno == ECHILD) return 0;
        sleep_ms(5);
    }
    (void)kill(pid, SIGKILL);
    for (int i = 0; i < 100; i++) {
        pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == pid) {
            if (status) *status = st;
            return 1;
        }
        if (r < 0 && errno == ECHILD) return 0;
        sleep_ms(5);
    }
    return 0;
}

static void bridge_close(AtxSearch *s, bool terminate) {
    if (s->fd >= 0) {
        close(s->fd);
        s->fd = -1;
    }
    if (s->pid > 0) {
        (void)reap_child(s->pid, terminate, NULL);
        s->pid = -1;
    }
}

static int bridge_spawn(AtxSearch *s, char *index_path) {
    int outpipe[2] = {-1, -1};
    int errpipe[2] = {-1, -1};
    if (pipe(outpipe) != 0) return -1;
    if (pipe(errpipe) != 0) {
        close(outpipe[0]);
        close(outpipe[1]);
        return -1;
    }
    (void)fcntl(errpipe[1], F_SETFD, FD_CLOEXEC);

    char a_atfind[] = "atfind";
    char a_index[] = "--index";
    char a_in[] = "--in";
    char a_maxdepth[] = "--maxdepth";
    char a_limit[] = "--limit";
    char a_zero[] = "0";
    char a_null[] = "-0";
    char a_icase[] = "-i";
    char a_dashdash[] = "--";
    char depthbuf[32];
    snprintf(depthbuf, sizeof depthbuf, "%d", s->max_depth);

    char *argv[16];
    int ai = 0;
    argv[ai++] = a_atfind;
    argv[ai++] = a_index;
    argv[ai++] = index_path;
    argv[ai++] = a_in;
    argv[ai++] = s->root;
    argv[ai++] = a_maxdepth;
    argv[ai++] = depthbuf;
    argv[ai++] = a_limit;
    argv[ai++] = a_zero;
    argv[ai++] = a_null;
    if (s->opts.ignore_case) argv[ai++] = a_icase;
    argv[ai++] = a_dashdash;
    argv[ai++] = s->pattern;
    argv[ai] = NULL;

    pid_t pid = fork();
    if (pid < 0) {
        close(outpipe[0]); close(outpipe[1]);
        close(errpipe[0]); close(errpipe[1]);
        return -1;
    }
    if (pid == 0) {
        close(outpipe[0]);
        close(errpipe[0]);
        if (dup2(outpipe[1], STDOUT_FILENO) < 0) _exit(127);
        if (outpipe[1] != STDOUT_FILENO) close(outpipe[1]);
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            (void)dup2(devnull, STDIN_FILENO);
            (void)dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO) close(devnull);
        }
        execvp("atfind", argv);
        int e = errno;
        ssize_t wr = write(errpipe[1], &e, sizeof e);
        (void)wr;
        _exit(127);
    }

    close(outpipe[1]);
    close(errpipe[1]);
    int ex_errno = 0;
    ssize_t n;
    do {
        n = read(errpipe[0], &ex_errno, sizeof ex_errno);
    } while (n < 0 && errno == EINTR);
    close(errpipe[0]);
    if (n > 0) {
        close(outpipe[0]);
        (void)reap_child(pid, true, NULL);
        return -1;
    }
    (void)fcntl(outpipe[0], F_SETFD, FD_CLOEXEC);
    s->fd = outpipe[0];
    s->pid = pid;
    s->rpos = 0;
    s->rlen = 0;
    s->tlen = 0;
    s->source = ATX_SEARCH_SOURCE_ATFIND;
    return 0;
}

static int token_append(AtxSearch *s, const char *data, size_t len) {
    if (len > ATX_SEARCH_PATH_MAX ||
        s->tlen > ATX_SEARCH_PATH_MAX - len)
        return -1;
    size_t need = s->tlen + len + 1;
    if (need > s->tcap) {
        size_t ncap = s->tcap ? s->tcap : 256;
        while (ncap < need) ncap *= 2;
        if (ncap > ATX_SEARCH_PATH_MAX + 1) ncap = ATX_SEARCH_PATH_MAX + 1;
        char *nt = realloc(s->token, ncap);
        if (!nt) return -2;
        s->token = nt;
        s->tcap = ncap;
    }
    memcpy(s->token + s->tlen, data, len);
    s->tlen += len;
    s->token[s->tlen] = '\0';
    return 0;
}

/* Returns 1 for one item, 0 clean EOF, 2 child failure, -1 local error. */
static int bridge_fetch_raw(AtxSearch *s, char **out, AtxError *err) {
    *out = NULL;
    for (;;) {
        if (s->opts.cancel && s->opts.cancel(s->opts.cancel_ud)) {
            s->canceled = true;
            return 0;
        }
        if (s->rpos < s->rlen) {
            const unsigned char *start = s->rbuf + s->rpos;
            size_t avail = s->rlen - s->rpos;
            const unsigned char *nul = memchr(start, '\0', avail);
            size_t chunk = nul ? (size_t)(nul - start) : avail;
            if (chunk == 0) {
                s->rpos += 1;
                continue;
            }
            int ar = token_append(s, (const char *)start, chunk);
            if (ar == -2) {
                atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
                return -1;
            }
            if (ar == -1) {
                atx_error_set(err, ATX_ERR_TOO_LARGE,
                              "atfind result path too long");
                return -1;
            }
            if (nul) {
                s->rpos += chunk + 1;
                if (s->tlen == 0) {
                    /* Defensive: ignore empty NUL-separated records. */
                    free(s->token);
                    s->token = NULL;
                    s->tcap = 0;
                    continue;
                }
                {
                    char *item = s->token;
                    s->token = NULL;
                    s->tlen = 0;
                    s->tcap = 0;
                    *out = item;
                }
                return 1;
            }
            s->rpos = s->rlen;
        }
        struct pollfd pfd;
        pfd.fd = s->fd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        int pr = poll(&pfd, 1, 200);
        if (pr < 0) {
            if (errno == EINTR) continue;
            atx_error_set_errno(err, ATX_ERR_IO, errno, "atfind pipe");
            return -1;
        }
        if (pr == 0) continue;
        ssize_t n = read(s->fd, s->rbuf, sizeof s->rbuf);
        if (n < 0) {
            if (errno == EINTR) continue;
            atx_error_set_errno(err, ATX_ERR_IO, errno, "atfind pipe");
            return -1;
        }
        if (n == 0) {
            int st = 0;
            close(s->fd);
            s->fd = -1;
            int reaped = reap_child(s->pid, false, &st);
            s->pid = -1;
            if (s->tlen > 0) {
                /* Terminate the final token defensively even without NUL. */
                char *item = s->token;
                s->token = NULL;
                s->tlen = 0;
                s->tcap = 0;
                *out = item;
                return 1;
            }
            if (reaped && WIFEXITED(st) && WEXITSTATUS(st) == 0) return 0;
            return 2;
        }
        s->rpos = 0;
        s->rlen = (size_t)n;
    }
}

static bool path_has_hidden_component(const char *root, const char *path) {
    const char *rel = path;
    size_t rl = strlen(root);
    if (rl == 1 && root[0] == '/') {
        if (path[0] == '/') rel = path + 1;
    } else if (strncmp(path, root, rl) == 0 && path[rl] == '/') {
        rel = path + rl + 1;
    }
    while (*rel) {
        const char *end = strchr(rel, '/');
        size_t len = end ? (size_t)(end - rel) : strlen(rel);
        if (len > 0 && rel[0] == '.') {
            if (!(len == 1 && rel[0] == '.') &&
                !(len == 2 && rel[0] == '.' && rel[1] == '.'))
                return true;
        }
        if (!end) break;
        rel = end + 1;
    }
    return false;
}

static int scan_ensure_open(AtxSearch *s, AtxError *err) {
    if (s->scan_open) return 0;
    return scan_open(s, err);
}

static int bridge_fetch(AtxSearch *s, char **out, AtxError *err) {
    for (;;) {
        int r = bridge_fetch_raw(s, out, err);
        if (r == 1) {
            if (s->opts.hidden ||
                !path_has_hidden_component(s->root, *out))
                return 1;
            free(*out);
            *out = NULL;
            continue;
        }
        if (r == 0) return 0;
        /* Failure: if nothing was produced yet, degrade to the direct scan
         * so a broken/missing atfind never breaks search. */
        bool can_fallback = s->count == 0 &&
                            s->opts.backend != ATX_SEARCH_SCAN;
        bridge_close(s, true);
        if (can_fallback) {
            if (scan_ensure_open(s, err) != 0) return -1;
            return scan_fetch(s, out, err);
        }
        if (r == 2) {
            atx_error_set(err, ATX_ERR_IO, "atfind search failed");
            return -1;
        }
        if (!err || err->code == ATX_OK)
            atx_error_set(err, ATX_ERR_IO, "atfind search failed");
        return -1;
    }
}

static int fetch_next(AtxSearch *s, char **out, AtxError *err) {
    *out = NULL;
    if (s->canceled) return 0;
    if (s->source == ATX_SEARCH_SOURCE_ATFIND) {
        if (s->fd < 0) return 0;
        return bridge_fetch(s, out, err);
    }
    if (!s->scan_open) {
        if (scan_ensure_open(s, err) != 0) return -1;
    }
    return scan_fetch(s, out, err);
}

int atx_search_open(AtxSearch **out, const AtxSearchOptions *opts,
                    AtxError *err) {
    if (err) atx_error_clear(err);
    if (!out) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid search output");
        return -1;
    }
    *out = NULL;
    AtxSearchOptions defaults;
    if (!opts) {
        atx_search_options_init(&defaults);
        opts = &defaults;
    }
    if (!opts->pattern || !opts->pattern[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "empty search pattern");
        return -1;
    }
    if (strlen(opts->pattern) > 4096) {
        atx_error_set(err, ATX_ERR_TOO_LARGE, "search pattern too long");
        return -1;
    }
    AtxSearch *s = calloc(1, sizeof *s);
    if (!s) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return -1;
    }
    s->opts = *opts;
    s->opts.root = NULL;
    s->opts.pattern = NULL;
    s->opts.cancel = opts->cancel;
    s->opts.cancel_ud = opts->cancel_ud;
    s->fd = -1;
    s->pid = -1;
    s->max_depth = opts->max_depth <= 0 ? ATX_SEARCH_DEFAULT_DEPTH
                                        : opts->max_depth;
    if (s->max_depth > ATX_SEARCH_MAX_DEPTH)
        s->max_depth = ATX_SEARCH_MAX_DEPTH;
    s->pattern = dup_str(opts->pattern, err);
    if (!s->pattern) {
        free(s);
        return -1;
    }
    s->root = resolve_root(opts->root, err);
    if (!s->root) {
        free(s->pattern);
        free(s);
        return -1;
    }
    if (check_root_dir(s->root, err) != 0) {
        free(s->root);
        free(s->pattern);
        free(s);
        return -1;
    }
    if (s->opts.cancel && s->opts.cancel(s->opts.cancel_ud)) {
        s->canceled = true;
        s->source = ATX_SEARCH_SOURCE_SCAN;
        *out = s;
        return 0;
    }

    if (s->opts.backend != ATX_SEARCH_SCAN) {
        char *index_path = NULL;
        if (atx_atfind_index_present(NULL, &index_path)) {
            if (bridge_spawn(s, index_path) != 0) {
                /* Missing binary or spawn failure: fall back to scan. */
                s->source = ATX_SEARCH_SOURCE_SCAN;
            }
            free(index_path);
        }
    }
    if (s->fd < 0) {
        if (scan_open(s, err) != 0) {
            atx_search_close(s);
            return -1;
        }
    }
    *out = s;
    return 0;
}

int atx_search_next(AtxSearch *s, char **path, AtxError *err) {
    if (err) atx_error_clear(err);
    if (path) *path = NULL;
    if (!s || !path) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid search arguments");
        return -1;
    }
    if (s->canceled) return 0;
    if (s->truncated_checked) return 0;
    if (s->opts.limit > 0 && s->count >= s->opts.limit) {
        char *extra = NULL;
        int r = fetch_next(s, &extra, err);
        if (r == 1) {
            free(extra);
            s->truncated = true;
            s->truncated_checked = true;
            return 0;
        }
        if (r < 0) return -1;
        s->truncated_checked = true;
        s->finishing = true;
        return 0;
    }
    int r = fetch_next(s, path, err);
    if (r == 1) {
        if (s->canceled) {
            free(*path);
            *path = NULL;
            return 0;
        }
        s->count++;
        return 1;
    }
    if (r == 0) {
        s->finishing = true;
        return 0;
    }
    return -1;
}

void atx_search_close(AtxSearch *s) {
    if (!s) return;
    bridge_close(s, true);
    for (size_t i = 0; i < s->nframes; i++) {
        if (s->frames[i].dir) closedir(s->frames[i].dir);
        free(s->frames[i].path);
    }
    free(s->frames);
    free(s->token);
    free(s->pattern);
    free(s->root);
    free(s);
}

AtxSearchSource atx_search_source(const AtxSearch *s) {
    return s ? s->source : ATX_SEARCH_SOURCE_SCAN;
}

bool atx_search_truncated(const AtxSearch *s) {
    return s ? s->truncated : false;
}

bool atx_search_canceled(const AtxSearch *s) {
    return s ? s->canceled : false;
}

size_t atx_search_count(const AtxSearch *s) {
    return s ? s->count : 0;
}

const char *atx_search_root(const AtxSearch *s) {
    return s && s->root ? s->root : "";
}

const char *atx_search_pattern(const AtxSearch *s) {
    return s && s->pattern ? s->pattern : "";
}
