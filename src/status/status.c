#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "status/status.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "core/json.h"
#include "query/query.h"

#ifndef ATX_VERSION
#define ATX_VERSION "0.1.0"
#endif

static char *dup_str(const char *s, AtxError *err) {
    if (!s) s = "";
    size_t n = strlen(s) + 1;
    char *out = malloc(n);
    if (!out) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return NULL;
    }
    memcpy(out, s, n);
    return out;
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
            atx_error_set(err, ATX_ERR_TOO_LARGE,
                          "current directory path too long");
            return NULL;
        }
        cap *= 2;
    }
}

void atx_status_init(AtxStatus *st) {
    if (!st) return;
    memset(st, 0, sizeof *st);
}

void atx_status_clear(AtxStatus *st) {
    if (!st) return;
    free(st->cwd);
    free(st->atfind_index);
    memset(st, 0, sizeof *st);
}

int atx_status_collect(AtxStatus *st, const AtxDirs *dirs,
                       const char *cwd, AtxError *err) {
    if (!st) {
        atx_error_set(err, ATX_ERR_INVALID, "null status");
        return -1;
    }
    if (err) atx_error_clear(err);
    atx_status_clear(st);
    st->pid = (long)getpid();
    st->updated = (int64_t)time(NULL);
    if (cwd && cwd[0]) {
        st->cwd = dup_str(cwd, err);
    } else {
        st->cwd = getcwd_alloc(err);
        if (!st->cwd) {
            /* Status publishing is best-effort; keep a usable placeholder. */
            if (err) atx_error_clear(err);
            st->cwd = dup_str(".", err);
        }
    }
    if (!st->cwd) {
        atx_status_clear(st);
        return -1;
    }
    char *idx = NULL;
    st->atfind_present = atx_atfind_index_present(dirs, &idx);
    st->atfind_index = idx;
    return 0;
}

char *atx_status_path(const AtxDirs *dirs, AtxError *err) {
    if (!dirs || !dirs->cache_home || !dirs->cache_home[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "cache directory unavailable");
        return NULL;
    }
    char *dir = atx_path_join(dirs->cache_home, "atex", err);
    if (!dir) return NULL;
    char *path = atx_path_join(dir, "status.json", err);
    free(dir);
    return path;
}

char *atx_status_to_json(const AtxStatus *st, AtxError *err) {
    if (!st) {
        atx_error_set(err, ATX_ERR_INVALID, "null status");
        return NULL;
    }
    char *jcwd = atx_json_quote(st->cwd ? st->cwd : "", err);
    char *jversion = atx_json_quote(ATX_VERSION, err);
    char *jindex = NULL;
    if (st->atfind_index)
        jindex = atx_json_quote(st->atfind_index, err);
    if (!jcwd || !jversion || (st->atfind_index && !jindex)) {
        free(jcwd);
        free(jversion);
        free(jindex);
        return NULL;
    }
    char *out = NULL;
    size_t len = 0;
    FILE *mem = open_memstream(&out, &len);
    if (!mem) {
        free(jcwd);
        free(jversion);
        free(jindex);
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return NULL;
    }
    fprintf(mem,
            "{\"node\": \"atex\", \"contract\": 1, \"version\": %s, "
            "\"present\": true, \"pid\": %ld, \"updated\": %" PRId64
            ", \"cwd\": %s, \"atfind_present\": %s",
            jversion, st->pid, st->updated, jcwd,
            st->atfind_present ? "true" : "false");
    if (st->atfind_present && jindex)
        fprintf(mem, ", \"atfind_index\": %s", jindex);
    fputs("}\n", mem);
    if (fclose(mem) != 0) {
        free(out);
        free(jcwd);
        free(jversion);
        free(jindex);
        atx_error_set(err, ATX_ERR_IO, "cannot serialize status");
        return NULL;
    }
    free(jcwd);
    free(jversion);
    free(jindex);
    return out;
}

char *atx_status_to_human(const AtxStatus *st, AtxError *err) {
    if (!st) {
        atx_error_set(err, ATX_ERR_INVALID, "null status");
        return NULL;
    }
    char *out = NULL;
    size_t len = 0;
    FILE *mem = open_memstream(&out, &len);
    if (!mem) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return NULL;
    }
    fprintf(mem,
            "node: atex\n"
            "contract: 1\n"
            "version: %s\n"
            "present: true\n"
            "pid: %ld\n"
            "updated: %" PRId64 "\n"
            "cwd: %s\n",
            ATX_VERSION, st->pid, st->updated,
            st->cwd ? st->cwd : "");
    if (st->atfind_present)
        fprintf(mem, "atfind: present (%s)\n",
                st->atfind_index ? st->atfind_index : "index");
    else
        fprintf(mem, "atfind: absent\n");
    if (fclose(mem) != 0) {
        free(out);
        atx_error_set(err, ATX_ERR_IO, "cannot serialize status");
        return NULL;
    }
    return out;
}

int atx_status_publish(const AtxStatus *st, const AtxDirs *dirs,
                       AtxError *err) {
    if (err) atx_error_clear(err);
    char *path = atx_status_path(dirs, err);
    if (!path) return -1;
    char *dir = atx_path_dirname_dup(path, err);
    if (!dir) {
        free(path);
        return -1;
    }
    if (atx_mkdir_p(dir, err) != 0) {
        free(dir);
        free(path);
        return -1;
    }
    free(dir);
    char *json = atx_status_to_json(st, err);
    if (!json) {
        free(path);
        return -1;
    }
    int rc = atx_write_file_atomic(path, json, strlen(json), err);
    free(json);
    free(path);
    return rc;
}
