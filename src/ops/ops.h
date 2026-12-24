#ifndef ATX_OPS_OPS_H
#define ATX_OPS_OPS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/error.h"
#include "core/paths.h"

typedef enum {
    ATX_CONFLICT_FAIL = 0,
    ATX_CONFLICT_SKIP,
    ATX_CONFLICT_REPLACE,
    ATX_CONFLICT_KEEP_BOTH,
    ATX_CONFLICT_MERGE
} AtxConflictPolicy;

typedef struct {
    const char *name;
    uint64_t done;
    uint64_t total;
    bool total_known;
} AtxProgress;

typedef struct {
    void *userdata;
    /* Return non-zero to cancel the running operation. */
    int (*is_canceled)(void *userdata);
    void (*progress)(void *userdata, const AtxProgress *progress);
} AtxJob;

typedef struct {
    bool recursive;
    bool preserve;
    bool durable;
    bool follow_symlinks;
    AtxConflictPolicy conflict;
} AtxCopyOptions;

typedef struct {
    bool recursive;
    bool durable;
    bool follow_symlinks;
    AtxConflictPolicy conflict;
} AtxMoveOptions;

typedef struct {
    bool recursive;
    bool permanent; /* false => move to trash */
} AtxDeleteOptions;

typedef struct {
    uint64_t entries;
    uint64_t files;
    uint64_t dirs;
    uint64_t bytes;
    uint64_t conflicts;
    uint64_t missing;
    uint64_t unreadable;
    uint64_t unsupported;
    uint64_t free_bytes;
    uint64_t needed_bytes;
    bool free_known;
    bool enough_space;
} AtxPreflight;

typedef struct {
    const char *const *srcs;
    size_t nsrcs;
    const char *dst;
    bool move;
    bool recursive;
    bool follow_symlinks;
    AtxConflictPolicy conflict;
} AtxPreflightRequest;

const char *atx_conflict_name(AtxConflictPolicy policy);
int atx_conflict_parse(const char *s, AtxConflictPolicy *out);

void atx_copy_options_init(AtxCopyOptions *opts);
void atx_move_options_init(AtxMoveOptions *opts);
void atx_delete_options_init(AtxDeleteOptions *opts);

int atx_op_mkdir(const char *path, bool parents, AtxError *err);

/* Create a new empty regular file, failing if anything already exists. */
int atx_op_create_file(const char *path, AtxError *err);

/* Rename src to dst using conflict policy. Same filesystem only; fails with
 * EXDEV-style error when crossing devices (use atx_op_move for that). */
int atx_op_rename(const char *src, const char *dst, AtxConflictPolicy conflict,
                  AtxError *err);

/* Copy src to dst. If dst is an existing directory, src is copied inside it.
 * Atomic temp+rename per entry; never follows symlinks unless requested;
 * recursive directories require opts->recursive. */
int atx_op_copy(const char *src, const char *dst, const AtxCopyOptions *opts,
                const AtxJob *job, AtxError *err);

/* Move src to dst. Same-filesystem uses atomic rename; cross-device copies
 * durably, verifies, then deletes the source (never deletes before copy). */
int atx_op_move(const char *src, const char *dst, const AtxMoveOptions *opts,
                const AtxJob *job, AtxError *err);

/* Delete path. Default is trash (freedesktop spec); permanent requires
 * opts->permanent and opts->recursive for directories. */
int atx_op_delete(const char *path, const AtxDeleteOptions *opts,
                  const AtxJob *job, const AtxDirs *dirs, AtxError *err);

/* Move one path to the freedesktop trash (home or mount-local fallback). */
int atx_op_trash(const char *path, const AtxJob *job, const AtxDirs *dirs,
                 AtxError *err);

/* Inspect copy/move work without changing anything. */
int atx_op_preflight(const AtxPreflightRequest *req, AtxPreflight *out,
                     AtxError *err);

#endif
