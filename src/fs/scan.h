#ifndef ATX_FS_SCAN_H
#define ATX_FS_SCAN_H

#include <stdbool.h>
#include <stddef.h>

#include "core/config.h"
#include "core/error.h"
#include "fs/entry.h"

typedef struct {
    AtxEntry *entries;
    size_t count;
    char *path;
    bool complete;
    size_t stat_failures;
} AtxDirListing;

typedef struct {
    bool show_hidden;
    bool dirs_first;
    AtxSortKey sort_key;
    bool sort_descending;
} AtxListOptions;

void atx_list_options_init(AtxListOptions *opts);

/* Scan a directory (names + kind from d_type only, no stats). The result is
 * sorted according to opts. Caller frees with atx_dir_listing_free(). */
int atx_dir_scan(const char *path, const AtxListOptions *opts,
                 AtxDirListing *out, AtxError *err);
void atx_dir_listing_free(AtxDirListing *listing);
int atx_dir_listing_sort(AtxDirListing *listing, const AtxListOptions *opts,
                         AtxError *err);

/* Lazy metadata. Return 0 when metadata is available, -1 when the entry could
 * not be stat'ed (vanished, permission denied) - never fatal to the listing. */
int atx_entry_ensure_stat(const AtxDirListing *listing, AtxEntry *entry);
int atx_entry_ensure_kind(const AtxDirListing *listing, AtxEntry *entry);
int atx_dir_listing_load_stats(AtxDirListing *listing);
char *atx_entry_readlink(const AtxDirListing *listing, const AtxEntry *entry,
                         AtxError *err);

/* lstat a single path into a standalone entry (name set to basename).
 * Parse errors still fill an entry on success; returns 0 on success. */
int atx_stat_path(const char *path, AtxEntry *out, AtxError *err);
void atx_entry_clear(AtxEntry *entry);

#endif
