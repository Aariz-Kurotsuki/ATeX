#ifndef ATX_QUERY_QUERY_H
#define ATX_QUERY_QUERY_H

#include <stdbool.h>
#include <stddef.h>

#include "core/error.h"
#include "core/paths.h"
#include "fs/scan.h"

/* Current-directory filter (immediate, in-memory) using atfind-compatible
 * smart-case substring/glob matching on basenames. */
int atx_query_match_name(const char *name, const char *pattern,
                         bool force_ignore_case);
size_t atx_query_filter_listing(AtxDirListing *listing, const char *pattern,
                                bool force_ignore_case);

/* Resolve the atfind index path using the ATLAS rules:
 * $ATFIND_INDEX, $ATLAS_FIND_INDEX, then <cache>/atfind/index.bin where cache
 * follows $ATLAS_CACHE_DIR -> $XDG_CACHE_HOME -> ~/.cache. Returns a malloc'd
 * path (not checked for existence), or NULL with err set. */
char *atx_atfind_index_path(const AtxDirs *dirs, AtxError *err);

/* True when the resolved index exists as a regular file. If path_out is not
 * NULL it receives the malloc'd path when present, else NULL. Never fails the
 * caller: missing index, missing env, or permission errors mean "absent". */
bool atx_atfind_index_present(const AtxDirs *dirs, char **path_out);

typedef enum {
    ATX_SEARCH_AUTO = 0,  /* atfind index if available, else direct scan */
    ATX_SEARCH_ATFIND,    /* prefer atfind, still fall back to direct scan */
    ATX_SEARCH_SCAN       /* direct bounded scan only */
} AtxSearchMode;

typedef enum {
    ATX_SEARCH_SOURCE_SCAN = 0,
    ATX_SEARCH_SOURCE_ATFIND
} AtxSearchSource;

typedef struct {
    AtxSearchMode backend;
    bool hidden;
    bool ignore_case;   /* false keeps smart-case */
    int max_depth;      /* <= 0 uses the default bound (32); capped at 64 */
    size_t limit;       /* 0 = unlimited */
    const char *root;   /* NULL or "" means "." */
    const char *pattern;
    bool (*cancel)(void *ud); /* optional; checked between entries/reads */
    void *cancel_ud;
} AtxSearchOptions;

typedef struct AtxSearch AtxSearch;

void atx_search_options_init(AtxSearchOptions *opts);
int atx_search_open(AtxSearch **out, const AtxSearchOptions *opts,
                    AtxError *err);
/* Stream one result path (malloc'd, caller frees). Returns 1 on result,
 * 0 when finished/canceled, -1 on runtime error. Never loads the whole
 * result tree into memory. */
int atx_search_next(AtxSearch *s, char **path, AtxError *err);
void atx_search_close(AtxSearch *s);

AtxSearchSource atx_search_source(const AtxSearch *s);
bool atx_search_truncated(const AtxSearch *s);
bool atx_search_canceled(const AtxSearch *s);
size_t atx_search_count(const AtxSearch *s);
const char *atx_search_root(const AtxSearch *s);
const char *atx_search_pattern(const AtxSearch *s);

#endif
