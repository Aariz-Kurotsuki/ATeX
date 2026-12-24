#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "watch/watch.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#if defined(__linux__)
#include <sys/inotify.h>
#ifndef IN_NONBLOCK
#define IN_NONBLOCK 0x00000800
#endif
#ifndef IN_CLOEXEC
#define IN_CLOEXEC 0x00080000
#endif
#endif

#define ATX_WATCH_DEFAULT_COALESCE_MS 80
#define ATX_WATCH_MAX_LATENCY_MS 500
#define ATX_WATCH_READ_BUF 8192

void atx_watch_options_init(AtxWatchOptions *opts) {
    if (!opts) return;
    memset(opts, 0, sizeof *opts);
    opts->force_fallback = false;
    opts->coalesce_ms = ATX_WATCH_DEFAULT_COALESCE_MS;
}

static int64_t monotonic_ms(void) {
#if defined(CLOCK_MONOTONIC)
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        return (int64_t)ts.tv_sec * 1000 +
               (int64_t)(ts.tv_nsec / 1000000);
    }
#endif
    return (int64_t)time(NULL) * 1000;
}

static void reset_watch(AtxWatch *w) {
    memset(w, 0, sizeof *w);
    w->fd = -1;
    w->wd = -1;
    w->coalesce_ms = ATX_WATCH_DEFAULT_COALESCE_MS;
}

static void fallback_mode(AtxWatch *w, const char *reason) {
    w->available = false;
    w->fallback = true;
    w->pending = false;
    snprintf(w->fallback_reason, sizeof w->fallback_reason, "%s",
             reason ? reason : "unavailable");
}

int atx_watch_open(AtxWatch *w, const char *path,
                   const AtxWatchOptions *opts, AtxError *err) {
    if (err) atx_error_clear(err);
    if (!w || !path || !path[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid watch arguments");
        return -1;
    }
    reset_watch(w);
    if (opts) {
        if (opts->coalesce_ms > 0) {
            w->coalesce_ms = opts->coalesce_ms;
            if (w->coalesce_ms > 60000) w->coalesce_ms = 60000;
        }
    }

    struct stat st;
    if (stat(path, &st) != 0) {
        int e = errno;
        atx_error_set_errno(err, e == ENOENT ? ATX_ERR_NOT_FOUND
                              : (e == EACCES || e == EPERM ? ATX_ERR_PERM
                                                           : ATX_ERR_IO),
                            e, path);
        return -1;
    }
    if (!S_ISDIR(st.st_mode)) {
        atx_error_set(err, ATX_ERR_NOT_DIR, "%s: not a directory", path);
        return -1;
    }

    size_t plen = strlen(path) + 1;
    w->path = malloc(plen);
    if (!w->path) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return -1;
    }
    memcpy(w->path, path, plen);

    if (opts && opts->force_fallback) {
        fallback_mode(w, "disabled");
        return 0;
    }

#if defined(__linux__)
    int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (fd < 0) {
        int e = errno;
        char reason[128];
        snprintf(reason, sizeof reason, "inotify_init1: %s", strerror(e));
        fallback_mode(w, reason);
        return 0;
    }
    uint32_t mask = IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO |
                    IN_ATTRIB | IN_CLOSE_WRITE | IN_DELETE_SELF | IN_MOVE_SELF;
    int wd = inotify_add_watch(fd, path, mask);
    if (wd < 0 && errno == EINVAL) {
        /* Older kernels may reject a newer mask bit; retry a basic set. */
        uint32_t basic = IN_CREATE | IN_DELETE | IN_MOVED_FROM |
                         IN_MOVED_TO | IN_ATTRIB | IN_DELETE_SELF |
                         IN_MOVE_SELF;
        wd = inotify_add_watch(fd, path, basic);
    }
    if (wd < 0) {
        int e = errno;
        close(fd);
        if (e == ENOENT || e == ENOTDIR) {
            atx_error_set_errno(err, ATX_ERR_NOT_FOUND, e, path);
            free(w->path);
            reset_watch(w);
            return -1;
        }
        char reason[128];
        snprintf(reason, sizeof reason, "inotify_add_watch: %s", strerror(e));
        fallback_mode(w, reason);
        return 0;
    }
    w->fd = fd;
    w->wd = wd;
    w->available = true;
#else
    fallback_mode(w, "inotify unavailable on this platform");
#endif
    return 0;
}

void atx_watch_close(AtxWatch *w) {
    if (!w) return;
    if (w->fd >= 0) close(w->fd);
    free(w->path);
    reset_watch(w);
}

bool atx_watch_is_available(const AtxWatch *w) {
    return w && w->available && w->fd >= 0;
}

const char *atx_watch_fallback_reason(const AtxWatch *w) {
    if (!w) return "unavailable";
    return w->fallback_reason[0] ? w->fallback_reason : "unavailable";
}

int atx_watch_fd(const AtxWatch *w) {
    if (!w || !w->available) return -1;
    return w->fd;
}

static int64_t refresh_deadline_ms(const AtxWatch *w) {
    int64_t deadline = w->last_event_ms + w->coalesce_ms;
    int64_t max_deadline = w->first_event_ms + ATX_WATCH_MAX_LATENCY_MS;
    if (deadline > max_deadline) deadline = max_deadline;
    return deadline;
}

int atx_watch_poll_timeout_ms(const AtxWatch *w) {
    if (!w || !w->available || w->fd < 0 || !w->pending) return -1;
    int64_t now = monotonic_ms();
    int64_t deadline = refresh_deadline_ms(w);
    if (now >= deadline) return 0;
    int64_t rem = deadline - now;
    if (rem > w->coalesce_ms) rem = w->coalesce_ms;
    if (rem > 60000) rem = 60000;
    return (int)rem;
}

static void mark_event(AtxWatch *w, uint32_t changes, bool stale,
                       bool overflow) {
    int64_t now = monotonic_ms();
    if (stale) w->stale = true;
    if (overflow) w->overflow = true;
    if (!w->pending) {
        w->pending = true;
        w->first_event_ms = now;
    }
    w->last_event_ms = now;
    w->pending_changes |= changes;
}

int atx_watch_read(AtxWatch *w, AtxError *err) {
    if (err) atx_error_clear(err);
    if (!w || !w->available || w->fd < 0) return 0;
    union {
        struct inotify_event ev;
        char buf[ATX_WATCH_READ_BUF];
    } u;
    int total = 0;
    int batches = 0;
    for (;;) {
        if (++batches > 64) break;
        ssize_t n = read(w->fd, u.buf, sizeof u.buf);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            int e = errno;
            mark_event(w, 0, true, false);
            atx_error_set_errno(err, ATX_ERR_IO, e,
                                w->path ? w->path : "watch");
            return -1;
        }
        if (n == 0) break;
        size_t off = 0;
        bool saw = false;
        uint32_t changes = 0;
        bool stale = false;
        bool overflow = false;
        while (off < (size_t)n) {
            if ((size_t)n - off < sizeof(struct inotify_event)) {
                stale = true;
                break;
            }
            struct inotify_event hdr;
            memcpy(&hdr, u.buf + off, sizeof hdr);
            size_t evlen = sizeof hdr + (size_t)hdr.len;
            if (evlen < sizeof hdr || evlen > (size_t)n - off) {
                stale = true;
                break;
            }
            off += evlen;
            total++;
            if (hdr.mask & IN_Q_OVERFLOW) {
                overflow = true;
                saw = true;
            }
            if (hdr.mask & IN_IGNORED) {
                w->wd = -1;
                stale = true;
                saw = true;
            }
            if (hdr.mask & IN_CREATE) {
                changes |= ATX_WATCH_CREATE;
                saw = true;
            }
            if (hdr.mask & IN_DELETE) {
                changes |= ATX_WATCH_DELETE;
                saw = true;
            }
            if (hdr.mask & (IN_MODIFY | IN_CLOSE_WRITE)) {
                changes |= ATX_WATCH_MODIFY;
                saw = true;
            }
            if (hdr.mask & IN_ATTRIB) {
                changes |= ATX_WATCH_ATTRIB;
                saw = true;
            }
            if (hdr.mask & (IN_MOVED_FROM | IN_MOVED_TO)) {
                changes |= ATX_WATCH_MOVE;
                saw = true;
            }
            if (hdr.mask & IN_DELETE_SELF) {
                changes |= ATX_WATCH_DELETE;
                stale = true;
                saw = true;
            }
            if (hdr.mask & IN_MOVE_SELF) {
                changes |= ATX_WATCH_MOVE;
                stale = true;
                saw = true;
            }
        }
        if (saw) mark_event(w, changes, stale, overflow);
    }
    return total;
}

bool atx_watch_take_refresh(AtxWatch *w, AtxWatchEvent *ev) {
    if (!w || !w->pending) return false;
    if (monotonic_ms() < refresh_deadline_ms(w)) return false;
    if (ev) {
        ev->changes = w->pending_changes;
        ev->overflow = w->overflow;
        ev->stale = w->stale;
    }
    w->pending = false;
    w->pending_changes = 0;
    w->overflow = false;
    return true;
}

static void append_change(char *buf, size_t n, size_t *pos, const char *name) {
    if (*pos >= n || n - *pos < 2) return;
    int w = snprintf(buf + *pos, n - *pos, "%s%s", *pos ? "," : "", name);
    if (w < 0) return;
    size_t add = (size_t)w;
    if (add >= n - *pos)
        *pos = n - 1;
    else
        *pos += add;
}

const char *atx_watch_changes_name(uint32_t changes, char *buf, size_t n) {
    if (!buf || n == 0) return "";
    buf[0] = '\0';
    size_t pos = 0;
    if (changes & ATX_WATCH_CREATE) append_change(buf, n, &pos, "create");
    if (changes & ATX_WATCH_DELETE) append_change(buf, n, &pos, "delete");
    if (changes & ATX_WATCH_MODIFY) append_change(buf, n, &pos, "modify");
    if (changes & ATX_WATCH_ATTRIB) append_change(buf, n, &pos, "attrib");
    if (changes & ATX_WATCH_MOVE) append_change(buf, n, &pos, "move");
    if (buf[0] == '\0') snprintf(buf, n, "none");
    return buf;
}
