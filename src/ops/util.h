#ifndef ATX_OPS_UTIL_H
#define ATX_OPS_UTIL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "core/error.h"
#include "ops/ops.h"

AtxErrorCode atx_map_errno(int e);
int atx_job_canceled(const AtxJob *job, AtxError *err);
void atx_job_progress(const AtxJob *job, const char *name, uint64_t done,
                      uint64_t total, bool total_known);
int atx_write_all_fd(int fd, const void *data, size_t len);
bool atx_local_time_r(const time_t *t, struct tm *out);
char *atx_strdup(const char *s, AtxError *err);
int atx_rename_noreplace(const char *from, const char *to);
int atx_fsync_parent_dir(const char *path);

#endif
