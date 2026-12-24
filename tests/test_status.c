#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#include "core/error.h"
#include "core/paths.h"
#include "status/status.h"

#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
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

static void touch_path(const char *path) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) close(fd);
}

static char *read_all(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz < 0) { fclose(f); return NULL; }
    rewind(f);
    char *buf = malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t n = fread(buf, 1, (size_t)sz, f);
    buf[n] = '\0';
    fclose(f);
    return buf;
}

static int count_tmp_files(const char *dir) {
    char cmd[1200];
    snprintf(cmd, sizeof cmd, "ls -a '%s' 2>/dev/null | grep -c '^\\.atex\\.tmp\\.'", dir);
    FILE *p = popen(cmd, "r");
    if (!p) return -1;
    int n = 0;
    if (fscanf(p, "%d", &n) != 1) n = -1;
    pclose(p);
    return n;
}

static void test_status_flow(const char *tmp) {
    char home[600], cache[600], index[700];
    snprintf(home, sizeof home, "%s/shome", tmp);
    snprintf(cache, sizeof cache, "%s/scache", tmp);
    snprintf(index, sizeof index, "%s/atfind-index.bin", tmp);
    CHECK(atx_mkdir_p(home, NULL) == 0);
    CHECK(atx_mkdir_p(cache, NULL) == 0);

    setenv("HOME", home, 1);
    setenv("XDG_CACHE_HOME", cache, 1);
    unsetenv("ATLAS_CACHE_DIR");
    unsetenv("ATFIND_INDEX");
    unsetenv("ATLAS_FIND_INDEX");

    AtxDirs dirs;
    AtxError err;
    atx_error_clear(&err);
    CHECK(atx_dirs_init(&dirs, &err) == 0);

    char *spath = atx_status_path(&dirs, &err);
    char want_path[800];
    snprintf(want_path, sizeof want_path, "%s/atex/status.json", cache);
    CHECK_STR(spath, want_path);
    free(spath);
    CHECK(atx_status_path(NULL, &err) == NULL);
    CHECK(err.code == ATX_ERR_INVALID);

    AtxStatus st;
    atx_status_init(&st);
    CHECK(atx_status_collect(&st, &dirs, "/work/dir", &err) == 0);
    CHECK_STR(st.cwd, "/work/dir");
    CHECK(st.pid == (long)getpid());
    CHECK(st.updated > 0);
    CHECK(!st.atfind_present);
    CHECK(st.atfind_index == NULL);

    char *json = atx_status_to_json(&st, &err);
    CHECK(json != NULL);
    if (json) {
        CHECK(strstr(json, "\"node\": \"atex\"") != NULL);
        CHECK(strstr(json, "\"contract\": 1") != NULL);
        CHECK(strstr(json, "\"present\": true") != NULL);
        CHECK(strstr(json, "\"cwd\": \"/work/dir\"") != NULL);
        CHECK(strstr(json, "\"atfind_present\": false") != NULL);
        CHECK(strstr(json, "\"atfind_index\"") == NULL);
        char *again = atx_status_to_json(&st, &err);
        CHECK_STR(again, json);
        free(again);
        free(json);
    }
    char *human = atx_status_to_human(&st, &err);
    CHECK(human != NULL);
    if (human) {
        CHECK(strstr(human, "node: atex\n") != NULL);
        CHECK(strstr(human, "cwd: /work/dir\n") != NULL);
        CHECK(strstr(human, "atfind: absent\n") != NULL);
        free(human);
    }

    /* Publish atomically into <cache>/atex/status.json. */
    atx_error_clear(&err);
    CHECK(atx_status_publish(&st, &dirs, &err) == 0);
    char *disk = read_all(want_path);
    char *expect = atx_status_to_json(&st, &err);
    CHECK(disk != NULL && expect != NULL);
    if (disk && expect) CHECK_STR(disk, expect);
    free(disk);
    free(expect);
    char cache_atex[700];
    snprintf(cache_atex, sizeof cache_atex, "%s/atex", cache);
    CHECK(count_tmp_files(cache_atex) == 0);

    /* atfind presence is consumed when its index exists; absent otherwise. */
    touch_path(index);
    setenv("ATFIND_INDEX", index, 1);
    AtxStatus st2;
    atx_status_init(&st2);
    CHECK(atx_status_collect(&st2, &dirs, NULL, &err) == 0);
    CHECK(st2.atfind_present);
    CHECK_STR(st2.atfind_index, index);
    CHECK(st2.cwd && st2.cwd[0] == '/');
    char *json2 = atx_status_to_json(&st2, &err);
    CHECK(json2 != NULL);
    if (json2) {
        CHECK(strstr(json2, "\"atfind_present\": true") != NULL);
        CHECK(strstr(json2, index) != NULL);
        free(json2);
    }
    char *human2 = atx_status_to_human(&st2, &err);
    CHECK(human2 != NULL);
    if (human2) {
        CHECK(strstr(human2, "atfind: present") != NULL);
        free(human2);
    }
    CHECK(atx_status_publish(&st2, &dirs, &err) == 0);
    unsetenv("ATFIND_INDEX");
    /* Re-collecting into the same struct frees prior strings safely. */
    CHECK(atx_status_collect(&st2, &dirs, "/replaced/dir", &err) == 0);
    CHECK_STR(st2.cwd, "/replaced/dir");
    CHECK(!st2.atfind_present);
    CHECK(st2.atfind_index == NULL);
    atx_status_clear(&st2);

    /* Escaping in cwd and error paths in serialization. */
    AtxStatus st3;
    atx_status_init(&st3);
    st3.cwd = strdup("/tmp/a\"b\\c\nline");
    st3.pid = 7;
    st3.updated = 11;
    char *json3 = atx_status_to_json(&st3, &err);
    CHECK(json3 != NULL);
    if (json3) {
        CHECK(strstr(json3, "/tmp/a\\\"b\\\\c\\nline") != NULL);
        free(json3);
    }
    atx_status_clear(&st3);

    /* Missing/corrupt cache directory never crashes; publish reports error. */
    AtxDirs bad;
    memset(&bad, 0, sizeof bad);
    atx_error_clear(&err);
    CHECK(atx_status_publish(&st, &bad, &err) != 0);
    CHECK(err.code == ATX_ERR_INVALID);
    char blocker[700];
    snprintf(blocker, sizeof blocker, "%s/blocker", tmp);
    touch_path(blocker);
    bad.cache_home = blocker;
    atx_error_clear(&err);
    CHECK(atx_status_publish(&st, &bad, &err) != 0);
    CHECK(err.code == ATX_ERR_NOT_DIR || err.code == ATX_ERR_IO ||
          err.code == ATX_ERR_PERM);
    CHECK(atx_status_collect(NULL, &dirs, NULL, &err) != 0);
    atx_error_clear(&err);
    CHECK(atx_status_to_json(NULL, &err) == NULL);
    atx_error_clear(&err);
    CHECK(atx_status_to_human(NULL, &err) == NULL);
    atx_status_clear(NULL);
    atx_status_init(NULL);

    /* ATLAS_CACHE_DIR beats XDG_CACHE_HOME for the status path. */
    char acache[600], apath[800];
    snprintf(acache, sizeof acache, "%s/atlas-cache", tmp);
    CHECK(atx_mkdir_p(acache, NULL) == 0);
    setenv("ATLAS_CACHE_DIR", acache, 1);
    AtxDirs dirs2;
    atx_error_clear(&err);
    CHECK(atx_dirs_init(&dirs2, &err) == 0);
    spath = atx_status_path(&dirs2, &err);
    snprintf(apath, sizeof apath, "%s/atex/status.json", acache);
    CHECK_STR(spath, apath);
    free(spath);
    atx_dirs_free(&dirs2);
    unsetenv("ATLAS_CACHE_DIR");

    atx_status_clear(&st);
    atx_dirs_free(&dirs);
}

int main(int argc, char **argv) {
    const char *base = argc > 1 ? argv[1] : NULL;
    char tmpl[] = "/tmp/atex-status-test-XXXXXX";
    char *tmp;
    int own = 0;
    if (base) {
        tmp = strdup(base);
        if (!tmp) return 1;
        AtxError err;
        atx_error_clear(&err);
        if (atx_mkdir_p(tmp, &err) != 0) return 1;
    } else {
        tmp = mkdtemp(tmpl);
        if (!tmp) { perror("mkdtemp"); return 1; }
        own = 1;
    }
    test_status_flow(tmp);
    if (own) rm_tree(tmp);
    else free(tmp);

    printf("atex status tests: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
