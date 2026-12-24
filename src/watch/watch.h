#ifndef ATX_WATCH_WATCH_H
#define ATX_WATCH_WATCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/error.h"

/* Change categories reported for one coalesced refresh. */
typedef enum {
    ATX_WATCH_CREATE = 1u << 0,
    ATX_WATCH_DELETE = 1u << 1,
    ATX_WATCH_MODIFY = 1u << 2,
    ATX_WATCH_ATTRIB = 1u << 3,
    ATX_WATCH_MOVE = 1u << 4
} AtxWatchChange;

typedef struct {
    uint32_t changes; /* bitmask of AtxWatchChange */
    bool overflow;    /* kernel queue overflowed; some events were lost */
    bool stale;       /* watch was lost (dir removed/moved, ignored, error) */
} AtxWatchEvent;

typedef struct {
    bool force_fallback; /* skip inotify and stay in manual-refresh mode */
    int coalesce_ms;     /* idle debounce after last event; 0 = default 80 */
} AtxWatchOptions;

/* On-demand directory watch. It owns exactly one inotify fd and one watch
 * while open; no threads, daemons, timers, or polling run when idle. Callers
 * block in poll() using atx_watch_poll_timeout_ms() and only do work after
 * atx_watch_take_refresh() reports a coalesced burst. */
typedef struct {
    int fd;
    int wd;
    char *path;
    bool available;
    bool fallback;
    bool pending;
    bool overflow;
    bool stale;
    uint32_t pending_changes;
    int coalesce_ms;
    int64_t first_event_ms;
    int64_t last_event_ms;
    char fallback_reason[128];
} AtxWatch;

void atx_watch_options_init(AtxWatchOptions *opts);

/* Open a non-recursive watch on a directory. If inotify is unavailable or
 * refused (old kernel, watch limits), returns 0 with available=false and
 * fallback=true so callers keep working with manual/focus refreshes. Invalid
 * or missing paths still return -1 with err set. */
int atx_watch_open(AtxWatch *w, const char *path,
                   const AtxWatchOptions *opts, AtxError *err);
void atx_watch_close(AtxWatch *w);

bool atx_watch_is_available(const AtxWatch *w);
const char *atx_watch_fallback_reason(const AtxWatch *w);
int atx_watch_fd(const AtxWatch *w);

/* Poll timeout: -1 when there is nothing pending (block indefinitely, zero
 * CPU), otherwise milliseconds until the coalesced refresh is due (0 = now). */
int atx_watch_poll_timeout_ms(const AtxWatch *w);

/* Drain available inotify events without blocking. Returns the number of raw
 * events consumed, or -1 on an unexpected read error (the watch is marked
 * stale/pending so the caller can refresh and show the hint). */
int atx_watch_read(AtxWatch *w, AtxError *err);

/* Consume one coalesced refresh when its idle timer has elapsed. Returns false
 * with nothing pending or before the coalescing deadline. */
bool atx_watch_take_refresh(AtxWatch *w, AtxWatchEvent *ev);

/* Comma-separated change names (e.g. "create,modify") for display; always
 * returns buf. */
const char *atx_watch_changes_name(uint32_t changes, char *buf, size_t n);

#endif
