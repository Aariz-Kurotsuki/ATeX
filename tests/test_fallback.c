#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
/* Built with ATX_FORCE_COPY_FALLBACK / ATX_FORCE_RENAME_FALLBACK so the plain
 * POSIX paths are exercised: buffered pread/pwrite copy (no FICLONE,
 * copy_file_range or SEEK_HOLE), and lstat+rename for noreplace installs. */
#include "core/error.h"
#include "core/paths.h"
#include "ops/ops.h"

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

static int exists(const char *path) {
    struct stat st;
    return lstat(path, &st) == 0;
}

static void put_file(const char *path, const char *data) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        if (data) (void)!write(fd, data, strlen(data));
        close(fd);
    }
}

static char *get_file(const char *path) {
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

typedef struct { int hits; int limit; } Cancel;

static int cancel_cb(void *ud) {
    Cancel *c = ud;
    c->hits++;
    return c->hits > c->limit;
}

static void test_buffered_copy(const char *root) {
    char src[700], dst[700], p[900];
    snprintf(src, sizeof src, "%s/data.bin", root);
    snprintf(dst, sizeof dst, "%s/data-copy.bin", root);
    size_t len = 1024 * 1024;
    unsigned char *buf = malloc(len);
    CHECK(buf != NULL);
    if (!buf) return;
    for (size_t i = 0; i < len; i++) buf[i] = (unsigned char)(i * 31u + 7u);
    FILE *f = fopen(src, "wb");
    CHECK(f != NULL);
    if (f) {
        CHECK(fwrite(buf, 1, len, f) == len);
        fclose(f);
    }
    AtxCopyOptions o;
    atx_copy_options_init(&o);
    AtxError err;
    atx_error_clear(&err);
    CHECK(atx_op_copy(src, dst, &o, NULL, &err) == 0);
    FILE *g = fopen(dst, "rb");
    CHECK(g != NULL);
    if (g) {
        unsigned char *rb = malloc(len);
        CHECK(rb != NULL);
        if (rb) {
            CHECK(fread(rb, 1, len, g) == len);
            CHECK(memcmp(rb, buf, len) == 0);
            free(rb);
        }
        fclose(g);
    }
    free(buf);

    /* Sparse file: fallback copy preserves logical size and data bytes. */
    snprintf(src, sizeof src, "%s/sparse.bin", root);
    snprintf(dst, sizeof dst, "%s/sparse-copy.bin", root);
    int fd = open(src, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    CHECK(fd >= 0);
    if (fd >= 0) {
        CHECK(ftruncate(fd, 2 * 1024 * 1024) == 0);
        CHECK(pwrite(fd, "TAIL", 4, 2 * 1024 * 1024 - 4) == 4);
        close(fd);
    }
    atx_error_clear(&err);
    CHECK(atx_op_copy(src, dst, &o, NULL, &err) == 0);
    struct stat st;
    CHECK(stat(dst, &st) == 0);
    CHECK(st.st_size == 2 * 1024 * 1024);
    FILE *sf = fopen(dst, "rb");
    if (sf) {
        CHECK(fseek(sf, -4, SEEK_END) == 0);
        char tail[5] = {0};
        CHECK(fread(tail, 1, 4, sf) == 4);
        CHECK_STR(tail, "TAIL");
        fclose(sf);
    }

    /* Conflict: keep-both under fallback rename install. */
    snprintf(src, sizeof src, "%s/a.txt", root);
    snprintf(dst, sizeof dst, "%s/b.txt", root);
    put_file(src, "new\n");
    put_file(dst, "old\n");
    o.conflict = ATX_CONFLICT_KEEP_BOTH;
    atx_error_clear(&err);
    CHECK(atx_op_copy(src, dst, &o, NULL, &err) == 0);
    snprintf(p, sizeof p, "%s/b.txt", root);
    char *s = get_file(p);
    CHECK_STR(s, "old\n");
    free(s);
    snprintf(p, sizeof p, "%s/b.txt (1)", root);
    s = get_file(p);
    CHECK_STR(s, "new\n");
    free(s);

    /* Cancel mid-copy leaves no destination or temp behind. */
    snprintf(src, sizeof src, "%s/cancel.bin", root);
    snprintf(dst, sizeof dst, "%s/cancel-copy.bin", root);
    fd = open(src, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        char chunk[65536];
        memset(chunk, 'c', sizeof chunk);
        for (int i = 0; i < 20; i++) (void)!write(fd, chunk, sizeof chunk);
        close(fd);
    }
    Cancel cs = {0, 2};
    AtxJob job = { .userdata = &cs, .is_canceled = cancel_cb, .progress = NULL };
    o.conflict = ATX_CONFLICT_FAIL;
    atx_error_clear(&err);
    CHECK(atx_op_copy(src, dst, &o, &job, &err) != 0);
    CHECK(err.code == ATX_ERR_CANCELED);
    CHECK(!exists(dst));
}

static void test_tree_and_rename(const char *root) {
    char tree[700], copy[700], p[900], moved[700], moved2[700];
    AtxError err;
    atx_error_clear(&err);
    snprintf(tree, sizeof tree, "%s/tree", root);
    CHECK(atx_op_mkdir(tree, true, &err) == 0);
    snprintf(p, sizeof p, "%s/sub", tree);
    CHECK(atx_op_mkdir(p, true, &err) == 0);
    snprintf(p, sizeof p, "%s/sub/one.txt", tree);
    put_file(p, "one\n");
    snprintf(p, sizeof p, "%s/two.txt", tree);
    put_file(p, "two\n");
    snprintf(copy, sizeof copy, "%s/tree-copy", root);
    AtxCopyOptions co;
    atx_copy_options_init(&co);
    co.recursive = true;
    atx_error_clear(&err);
    CHECK(atx_op_copy(tree, copy, &co, NULL, &err) == 0);
    snprintf(p, sizeof p, "%s/tree-copy/sub/one.txt", root);
    char *s = get_file(p);
    CHECK_STR(s, "one\n");
    free(s);

    /* Rename/move under the lstat+rename fallback: existing destination is
     * rejected for fail policy, a fresh name moves atomically. */
    snprintf(moved, sizeof moved, "%s/tree-copy", root);
    atx_error_clear(&err);
    CHECK(atx_op_rename(tree, moved, ATX_CONFLICT_FAIL, &err) != 0);
    CHECK(err.code == ATX_ERR_EXISTS);
    snprintf(moved2, sizeof moved2, "%s/moved2", root);
    atx_error_clear(&err);
    CHECK(atx_op_rename(tree, moved2, ATX_CONFLICT_FAIL, &err) == 0);
    CHECK(exists(moved2) && !exists(tree));
    snprintf(p, sizeof p, "%s/moved2/two.txt", root);
    s = get_file(p);
    CHECK_STR(s, "two\n");
    free(s);

    /* Trash uses rename_noreplace too. */
    AtxDirs dirs;
    memset(&dirs, 0, sizeof dirs);
    char home[600], data[600];
    snprintf(home, sizeof home, "%s/home", root);
    snprintf(data, sizeof data, "%s/data", root);
    CHECK(atx_mkdir_p(home, NULL) == 0);
    CHECK(atx_mkdir_p(data, NULL) == 0);
    dirs.home = home;
    dirs.data_home = data;
    snprintf(p, sizeof p, "%s/trashme.txt", root);
    put_file(p, "trash\n");
    atx_error_clear(&err);
    CHECK(atx_op_trash(p, NULL, &dirs, &err) == 0);
    CHECK(!exists(p));
    snprintf(p, sizeof p, "%s/Trash/files/trashme.txt", data);
    CHECK(exists(p));
}

int main(void) {
    char tmpl[] = "/tmp/atex-fallback-test-XXXXXX";
    char *root = mkdtemp(tmpl);
    if (!root) { perror("mkdtemp"); return 1; }
    test_buffered_copy(root);
    test_tree_and_rename(root);
    rm_tree(root);
    printf("atex fallback-path tests: %d checks, %d failures\n", checks,
           failures);
    return failures == 0 ? 0 : 1;
}
