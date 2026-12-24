#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#include "core/error.h"
#include "core/paths.h"
#include "watch/watch.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

static int failures = 0;
static int checks = 0;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define CHECK_STR(got, want) do { \
    checks++; \
    const char *g_ = (got); \
    const char *w_ = (want); \
    if (!g_ || strcmp(g_, w_) != 0) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: got \"%s\", want \"%s\"\n", \
                __FILE__, __LINE__, g_ ? g_ : "(null)", w_); \
    } \
} while (0)

static int rm_cb(const char *path, const struct stat *st, int flag,
                 struct FTW *ftw) {
    (void)st; (void)flag; (void)ftw;
    return remove(path);
}

static void rm_tree(const char *path) {
    if (path && path[0]) (void)nftw(path, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
}

static void write_file(const char *path, const char *data) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        if (data) (void)!write(fd, data, strlen(data));
        close(fd);
    }
}

static int wait_readable(int fd, int ms) {
    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    return poll(&pfd, 1, ms);
}

static int count_fds(void) {
    DIR *d = opendir("/proc/self/fd");
    if (!d) return -1;
    int n = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] != '.') n++;
    }
    closedir(d);
    return n;
}

static void test_options_and_names(void) {
    AtxWatchOptions o;
    atx_watch_options_init(&o);
    CHECK(!o.force_fallback);
    CHECK(o.coalesce_ms > 0);
    atx_watch_options_init(NULL);
    char buf[128];
    CHECK_STR(atx_watch_changes_name(0, buf, sizeof buf), "none");
    CHECK_STR(atx_watch_changes_name(ATX_WATCH_CREATE | ATX_WATCH_MOVE, buf,
                                     sizeof buf),
              "create,move");
    CHECK_STR(atx_watch_changes_name(ATX_WATCH_DELETE | ATX_WATCH_MODIFY |
                                         ATX_WATCH_ATTRIB,
                                     buf, sizeof buf),
              "delete,modify,attrib");
    char tiny[4];
    CHECK(atx_watch_changes_name(ATX_WATCH_CREATE, tiny, sizeof tiny) == tiny);
    CHECK(strlen(tiny) < sizeof tiny);
    CHECK_STR(atx_watch_changes_name(ATX_WATCH_CREATE, NULL, 0), "");
}

static void test_open_errors(const char *tmp) {
    AtxWatch w;
    AtxError err;
    AtxWatchOptions o;
    atx_watch_options_init(&o);

    atx_error_clear(&err);
    CHECK(atx_watch_open(NULL, tmp, &o, &err) != 0);
    CHECK(err.code == ATX_ERR_INVALID);
    atx_error_clear(&err);
    CHECK(atx_watch_open(&w, NULL, &o, &err) != 0);
    CHECK(err.code == ATX_ERR_INVALID);
    atx_error_clear(&err);
    CHECK(atx_watch_open(&w, "", &o, &err) != 0);
    CHECK(err.code == ATX_ERR_INVALID);

    char missing[600];
    snprintf(missing, sizeof missing, "%s/no-such-watch-dir", tmp);
    atx_error_clear(&err);
    CHECK(atx_watch_open(&w, missing, &o, &err) != 0);
    CHECK(err.code == ATX_ERR_NOT_FOUND);

    char file[600];
    snprintf(file, sizeof file, "%s/plain-file", tmp);
    write_file(file, "x");
    atx_error_clear(&err);
    CHECK(atx_watch_open(&w, file, &o, &err) != 0);
    CHECK(err.code == ATX_ERR_NOT_DIR);
}

static void test_forced_fallback(const char *tmp) {
    AtxWatch w;
    AtxError err;
    AtxWatchOptions o;
    atx_watch_options_init(&o);
    o.force_fallback = true;
    o.coalesce_ms = 25;
    atx_error_clear(&err);
    CHECK(atx_watch_open(&w, tmp, &o, &err) == 0);
    CHECK(!atx_watch_is_available(&w));
    CHECK(w.fallback);
    CHECK(atx_watch_fd(&w) < 0);
    CHECK(atx_watch_poll_timeout_ms(&w) == -1);
    CHECK(atx_watch_read(&w, &err) == 0);
    AtxWatchEvent ev;
    CHECK(!atx_watch_take_refresh(&w, &ev));
    CHECK_STR(atx_watch_fallback_reason(&w), "disabled");
    atx_watch_close(&w);
    atx_watch_close(&w); /* double close is safe */
    CHECK(atx_watch_fd(&w) < 0);
    CHECK(atx_watch_read(&w, NULL) == 0);
    CHECK(!atx_watch_take_refresh(&w, &ev));
}

static void test_real_watch(const char *tmp) {
    char dir[600];
    snprintf(dir, sizeof dir, "%s/watch", tmp);
    AtxError err;
    atx_error_clear(&err);
    CHECK(mkdir(dir, 0755) == 0);

    int before = count_fds();
    AtxWatchOptions o;
    atx_watch_options_init(&o);
    o.coalesce_ms = 80;
    AtxWatch w;
    CHECK(atx_watch_open(&w, dir, &o, &err) == 0);
#if defined(__linux__)
    CHECK(atx_watch_is_available(&w));
#endif
    if (!atx_watch_is_available(&w)) {
        CHECK(w.fallback);
        CHECK(atx_watch_fallback_reason(&w)[0] != '\0');
        atx_watch_close(&w);
        return;
    }
    CHECK(!w.fallback);
    CHECK(atx_watch_fd(&w) >= 0);
    CHECK(w.wd >= 0);
    CHECK(atx_watch_poll_timeout_ms(&w) == -1);
    AtxWatchEvent ev;
    CHECK(!atx_watch_take_refresh(&w, &ev));
    if (before >= 0) {
        int during = count_fds();
        CHECK(during == before + 1);
    }

    char f1[700], f2[700];
    snprintf(f1, sizeof f1, "%s/a", dir);
    snprintf(f2, sizeof f2, "%s/b", dir);
    write_file(f1, "hello");
    CHECK(chmod(f1, 0600) == 0);
    CHECK(rename(f1, f2) == 0);
    CHECK(unlink(f2) == 0);

    CHECK(wait_readable(atx_watch_fd(&w), 1000) > 0);
    CHECK(atx_watch_read(&w, &err) > 0);
    CHECK(w.pending);
    int tmo = atx_watch_poll_timeout_ms(&w);
    CHECK(tmo >= 0 && tmo <= o.coalesce_ms);
    if (tmo > 0) CHECK(!atx_watch_take_refresh(&w, &ev));
    usleep((useconds_t)(o.coalesce_ms + 60) * 1000);
    CHECK(atx_watch_take_refresh(&w, &ev));
    CHECK((ev.changes & ATX_WATCH_CREATE) != 0);
    CHECK((ev.changes & ATX_WATCH_DELETE) != 0);
    CHECK((ev.changes & ATX_WATCH_MOVE) != 0);
    CHECK((ev.changes & ATX_WATCH_ATTRIB) != 0);
    CHECK(!ev.overflow);
    CHECK(!ev.stale);
    CHECK(atx_watch_poll_timeout_ms(&w) == -1);
    CHECK(!atx_watch_take_refresh(&w, &ev));
    atx_watch_close(&w);
    if (before >= 0) CHECK(count_fds() == before);

    /* Bursts are debounced: a new event extends the idle timer. */
    AtxWatchOptions slow;
    atx_watch_options_init(&slow);
    slow.coalesce_ms = 200;
    AtxWatch w2;
    CHECK(atx_watch_open(&w2, dir, &slow, &err) == 0);
    if (atx_watch_is_available(&w2)) {
        char c1[700], c2[700];
        snprintf(c1, sizeof c1, "%s/c1", dir);
        snprintf(c2, sizeof c2, "%s/c2", dir);
        write_file(c1, "1");
        CHECK(wait_readable(atx_watch_fd(&w2), 1000) > 0);
        CHECK(atx_watch_read(&w2, &err) > 0);
        usleep(80000);
        write_file(c2, "2");
        CHECK(wait_readable(atx_watch_fd(&w2), 1000) > 0);
        CHECK(atx_watch_read(&w2, &err) > 0);
        usleep(80000);
        CHECK(atx_watch_poll_timeout_ms(&w2) > 0);
        CHECK(!atx_watch_take_refresh(&w2, &ev));
        usleep(160000);
        CHECK(atx_watch_take_refresh(&w2, &ev));
        CHECK((ev.changes & (ATX_WATCH_CREATE | ATX_WATCH_MODIFY)) != 0);
    }
    atx_watch_close(&w2);

    /* Removing the watched directory marks the watch stale, sticky. */
    char sub[700];
    snprintf(sub, sizeof sub, "%s/sub", dir);
    CHECK(mkdir(sub, 0755) == 0);
    AtxWatchOptions fast;
    atx_watch_options_init(&fast);
    fast.coalesce_ms = 40;
    AtxWatch ws;
    CHECK(atx_watch_open(&ws, sub, &fast, &err) == 0);
    if (atx_watch_is_available(&ws)) {
        CHECK(rmdir(sub) == 0);
        CHECK(wait_readable(atx_watch_fd(&ws), 1000) > 0);
        (void)atx_watch_read(&ws, &err);
        CHECK(ws.stale);
        usleep(90000);
        CHECK(atx_watch_take_refresh(&ws, &ev));
        CHECK(ev.stale);
        CHECK(atx_watch_poll_timeout_ms(&ws) == -1);
        CHECK(!atx_watch_take_refresh(&ws, &ev));
    }
    atx_watch_close(&ws);
}

int main(int argc, char **argv) {
    const char *base = argc > 1 ? argv[1] : NULL;
    char tmpl[] = "/tmp/atex-watch-test-XXXXXX";
    char *tmp;
    if (base) {
        tmp = strdup(base);
        if (!tmp) return 1;
        AtxError err;
        atx_error_clear(&err);
        if (atx_mkdir_p(tmp, &err) != 0) return 1;
    } else {
        tmp = mkdtemp(tmpl);
        if (!tmp) { perror("mkdtemp"); return 1; }
    }
    test_options_and_names();
    test_open_errors(tmp);
    test_forced_fallback(tmp);
    test_real_watch(tmp);

    if (!base) rm_tree(tmp);
    else free(tmp);

    printf("atex watch tests: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
