#ifndef ATX_STATUS_STATUS_H
#define ATX_STATUS_STATUS_H

#include <stdbool.h>
#include <stdint.h>

#include "core/error.h"
#include "core/paths.h"

/* Contract v1 status state published at <cache>/atex/status.json. */
typedef struct {
    char *cwd;
    char *atfind_index;
    long pid;
    int64_t updated;
    bool atfind_present;
} AtxStatus;

void atx_status_init(AtxStatus *st);
void atx_status_clear(AtxStatus *st);

/* Gather minimal ATEX state. Consumes optional atfind index presence; never
 * requires atfind. cwd NULL/empty means the process current directory.
 * st must be initialized with atx_status_init() (or zeroed); prior owned
 * strings are cleared before collecting, so re-collecting is safe. */
int atx_status_collect(AtxStatus *st, const AtxDirs *dirs,
                       const char *cwd, AtxError *err);

/* Exact serialization used for both status.json and `atex --json`. Caller
 * frees the returned string. */
char *atx_status_to_json(const AtxStatus *st, AtxError *err);
char *atx_status_to_human(const AtxStatus *st, AtxError *err);

/* Resolve <cache>/atex/status.json using the already-resolved AtxDirs. */
char *atx_status_path(const AtxDirs *dirs, AtxError *err);

/* Write status.json atomically (mkdir -p + temp + rename). Caller may ignore
 * failure: status publishing must never fail the app. */
int atx_status_publish(const AtxStatus *st, const AtxDirs *dirs,
                       AtxError *err);

#endif
