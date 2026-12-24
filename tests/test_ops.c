#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#include "core/error.h"
#include "core/paths.h"
#include "ops/archive.h"
#include "ops/ops.h"

#include <zlib.h>
#include <stdint.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

static int failures = 0;
static int checks = 0;

typedef struct {
    int hits;
    int limit;
} CancelState;

static int cancel_cb(void *ud) {
    CancelState *c = ud;
    c->hits++;
    return c->hits > c->limit;
}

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

static int rm_cb(const char *path, const struct stat *st, int flag, struct FTW *ftw) {
    (void)st; (void)flag; (void)ftw;
    if (remove(path) != 0 && errno == EACCES) {
        chmod(path, 0700);
        (void)remove(path);
    }
    return 0;
}

static void rm_tree(const char *path) {
    if (path && path[0]) {
        chmod(path, 0700);
        (void)nftw(path, rm_cb, 32, FTW_DEPTH | FTW_PHYS);
    }
}

static int exists(const char *path) {
    struct stat st;
    return lstat(path, &st) == 0;
}

static int is_dir(const char *path) {
    struct stat st;
    return lstat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static int is_link(const char *path) {
    struct stat st;
    return lstat(path, &st) == 0 && S_ISLNK(st.st_mode);
}

static void put_file(const char *path, const char *content) {
    AtxError err;
    atx_error_clear(&err);
    char *dir = atx_path_dirname_dup(path, &err);
    if (dir) {
        (void)atx_mkdir_p(dir, &err);
        free(dir);
    }
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        if (content) (void)!write(fd, content, strlen(content));
        close(fd);
    }
}

static char *get_file(const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size < 0 || st.st_size > 1000000) {
        close(fd);
        return NULL;
    }
    size_t n = (size_t)st.st_size;
    char *buf = malloc(n + 1);
    if (!buf) { close(fd); return NULL; }
    size_t got = 0;
    while (got < n) {
        ssize_t r = read(fd, buf + got, n - got);
        if (r <= 0) break;
        got += (size_t)r;
    }
    close(fd);
    buf[got] = '\0';
    return buf;
}

static int list_count(const char *dir, const char *prefix) {
    /* Count entries starting with prefix using opendir. */
    DIR *d = opendir(dir);
    if (!d) return -1;
    int n = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (strncmp(de->d_name, prefix, strlen(prefix)) == 0) n++;
    }
    closedir(d);
    return n;
}

static void test_options(void) {
    AtxCopyOptions c;
    atx_copy_options_init(&c);
    CHECK(c.recursive == false && c.preserve == true && c.durable == false);
    CHECK(c.follow_symlinks == false && c.conflict == ATX_CONFLICT_FAIL);
    AtxMoveOptions m;
    atx_move_options_init(&m);
    CHECK(m.recursive == false && m.durable == false);
    AtxDeleteOptions d;
    atx_delete_options_init(&d);
    CHECK(d.recursive == false && d.permanent == false);
    atx_copy_options_init(NULL);
    atx_move_options_init(NULL);
    atx_delete_options_init(NULL);

    AtxConflictPolicy p = ATX_CONFLICT_FAIL;
    CHECK(atx_conflict_parse("skip", &p) == 0 && p == ATX_CONFLICT_SKIP);
    CHECK(atx_conflict_parse("replace", &p) == 0 && p == ATX_CONFLICT_REPLACE);
    CHECK(atx_conflict_parse("keep-both", &p) == 0 && p == ATX_CONFLICT_KEEP_BOTH);
    CHECK(atx_conflict_parse("keepboth", &p) == 0 && p == ATX_CONFLICT_KEEP_BOTH);
    CHECK(atx_conflict_parse("merge", &p) == 0 && p == ATX_CONFLICT_MERGE);
    CHECK(atx_conflict_parse("bogus", &p) != 0);
    CHECK(atx_conflict_parse(NULL, &p) != 0);
    CHECK(atx_conflict_parse("skip", NULL) != 0);
    CHECK_STR(atx_conflict_name(ATX_CONFLICT_FAIL), "fail");
    CHECK_STR(atx_conflict_name(ATX_CONFLICT_KEEP_BOTH), "keep-both");
}

static void test_mkdir(const char *root) {
    char p[800];
    AtxError err;
    atx_error_clear(&err);
    snprintf(p, sizeof p, "%s/mk/a/b", root);
    CHECK(atx_op_mkdir(p, false, &err) != 0);
    CHECK(!exists(p));
    atx_error_clear(&err);
    CHECK(atx_op_mkdir(p, true, &err) == 0);
    CHECK(is_dir(p));
    /* Existing directory without parents fails cleanly. */
    atx_error_clear(&err);
    CHECK(atx_op_mkdir(p, false, &err) != 0);
    CHECK(err.code == ATX_ERR_EXISTS);
    CHECK(atx_op_mkdir(p, true, &err) == 0);
    CHECK(atx_op_mkdir("", false, &err) != 0 && err.code == ATX_ERR_INVALID);
    CHECK(atx_op_mkdir(NULL, false, &err) != 0 && err.code == ATX_ERR_INVALID);
    /* File exists at path. */
    char f[512];
    snprintf(f, sizeof f, "%s/mk/file", root);
    put_file(f, "x");
    CHECK(atx_op_mkdir(f, true, &err) != 0);
}

static void test_copy_file(const char *root) {
    char src[512], dst[512], p[800], tmpl[512];
    AtxError err;
    atx_error_clear(&err);
    snprintf(src, sizeof src, "%s/cp-src.txt", root);
    put_file(src, "hello atex\n");
    snprintf(tmpl, sizeof tmpl, "%s/cp-dir", root);
    CHECK(atx_op_mkdir(tmpl, true, &err) == 0);
    snprintf(dst, sizeof dst, "%s/cp-dir/out.txt", root);

    AtxCopyOptions opts;
    atx_copy_options_init(&opts);
    CHECK(atx_op_copy(src, dst, &opts, NULL, &err) == 0);
    char *s = get_file(dst);
    CHECK_STR(s, "hello atex\n");
    free(s);
    /* Conflict fail. */
    atx_error_clear(&err);
    CHECK(atx_op_copy(src, dst, &opts, NULL, &err) != 0);
    CHECK(err.code == ATX_ERR_EXISTS);
    /* Skip. */
    opts.conflict = ATX_CONFLICT_SKIP;
    atx_error_clear(&err);
    CHECK(atx_op_copy(src, dst, &opts, NULL, &err) == 0);
    /* Replace. */
    put_file(src, "replaced\n");
    opts.conflict = ATX_CONFLICT_REPLACE;
    CHECK(atx_op_copy(src, dst, &opts, NULL, &err) == 0);
    s = get_file(dst);
    CHECK_STR(s, "replaced\n");
    free(s);
    /* Keep both. */
    put_file(src, "second\n");
    opts.conflict = ATX_CONFLICT_KEEP_BOTH;
    CHECK(atx_op_copy(src, dst, &opts, NULL, &err) == 0);
    snprintf(p, sizeof p, "%s (1)", dst);
    s = get_file(p);
    CHECK_STR(s, "second\n");
    free(s);
    CHECK_STR(({ static char b[64]; char *t = get_file(dst); snprintf(b, sizeof b, "%s", t ? t : ""); free(t); b; }), "replaced\n");

    /* Copy into existing directory uses basename. */
    snprintf(p, sizeof p, "%s/cp-dir/cp-src.txt", root);
    CHECK(atx_op_copy(src, tmpl, &opts, NULL, &err) == 0);
    CHECK(exists(p));

    /* Preserve mode and mtime. */
    CHECK(chmod(src, 0600) == 0);
    struct timespec ts[2] = { { 1000000000, 0 }, { 1234567890, 0 } };
    CHECK(utimensat(AT_FDCWD, src, ts, 0) == 0);
    snprintf(dst, sizeof dst, "%s/perm.txt", root);
    opts.conflict = ATX_CONFLICT_REPLACE;
    opts.preserve = true;
    CHECK(atx_op_copy(src, dst, &opts, NULL, &err) == 0);
    struct stat st;
    CHECK(lstat(dst, &st) == 0);
    CHECK((st.st_mode & 0777) == 0600);
    CHECK(st.st_mtime == 1234567890);

    /* Same file / same path. */
    atx_error_clear(&err);
    CHECK(atx_op_copy(src, src, &opts, NULL, &err) != 0);
    CHECK(err.code == ATX_ERR_INVALID);
    /* Missing source. */
    atx_error_clear(&err);
    CHECK(atx_op_copy("/no/such/atex-src", dst, &opts, NULL, &err) != 0);
    CHECK(err.code == ATX_ERR_NOT_FOUND);
    /* Destination parent missing. */
    snprintf(dst, sizeof dst, "%s/no-such-dir/x", root);
    atx_error_clear(&err);
    CHECK(atx_op_copy(src, dst, &opts, NULL, &err) != 0);
    CHECK(err.code == ATX_ERR_NOT_FOUND);

    /* Sparse file copy: size preserved and content zeros. */
    char sparse[512];
    snprintf(sparse, sizeof sparse, "%s/sparse.bin", root);
    int fd = open(sparse, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    CHECK(fd >= 0);
    if (fd >= 0) {
        (void)!write(fd, "A", 1);
        CHECK(ftruncate(fd, 4 * 1024 * 1024) == 0);
        close(fd);
    }
    snprintf(dst, sizeof dst, "%s/sparse-copy.bin", root);
    opts.conflict = ATX_CONFLICT_REPLACE;
    CHECK(atx_op_copy(sparse, dst, &opts, NULL, &err) == 0);
    CHECK(lstat(dst, &st) == 0 && st.st_size == 4 * 1024 * 1024);
    {
        int f = open(dst, O_RDONLY);
        char b = 0;
        CHECK(f >= 0 && pread(f, &b, 1, 0) == 1 && b == 'A');
        CHECK(f >= 0 && pread(f, &b, 1, 3 * 1024 * 1024) == 1 && b == 0);
        if (f >= 0) close(f);
    }
}

static void test_copy_tree(const char *root) {
    char base[256], src[512], dst[512], p[800];
    AtxError err;
    atx_error_clear(&err);
    snprintf(base, sizeof base, "%s/tree", root);
    snprintf(src, sizeof src, "%s/src", base);
    snprintf(dst, sizeof dst, "%s/dst", base);
    snprintf(p, sizeof p, "%s/src/sub/deep.txt", base);
    put_file(p, "deep\n");
    snprintf(p, sizeof p, "%s/src/a.txt", base);
    put_file(p, "a\n");
    snprintf(p, sizeof p, "%s/src/link", base);
    CHECK(symlink("a.txt", p) == 0);
    snprintf(p, sizeof p, "%s/src/abs-link", base);
    CHECK(symlink("/no/such/target", p) == 0);
    /* FIFO unsupported type. */
    snprintf(p, sizeof p, "%s/src/pipe", base);
    CHECK(mkfifo(p, 0600) == 0);

    AtxCopyOptions opts;
    atx_copy_options_init(&opts);
    /* Directories need recursive. */
    atx_error_clear(&err);
    CHECK(atx_op_copy(src, dst, &opts, NULL, &err) != 0);
    CHECK(err.code == ATX_ERR_IS_DIR);
    CHECK(!exists(dst));

    /* Unsupported FIFO fails and leaves no partial destination or temp. */
    opts.recursive = true;
    atx_error_clear(&err);
    CHECK(atx_op_copy(src, dst, &opts, NULL, &err) != 0);
    CHECK(err.code == ATX_ERR_UNSUPPORTED);
    CHECK(!exists(dst));
    CHECK(list_count(base, ".atex.tmp.") == 0);

    /* Remove FIFO; copy succeeds. */
    snprintf(p, sizeof p, "%s/src/pipe", base);
    CHECK(unlink(p) == 0);
    atx_error_clear(&err);
    CHECK(atx_op_copy(src, dst, &opts, NULL, &err) == 0);
    snprintf(p, sizeof p, "%s/dst/sub/deep.txt", base);
    char *s = get_file(p);
    CHECK_STR(s, "deep\n");
    free(s);
    snprintf(p, sizeof p, "%s/dst/link", base);
    CHECK(is_link(p));
    char linkbuf[64];
    ssize_t ln = readlink(p, linkbuf, sizeof linkbuf - 1);
    CHECK(ln > 0);
    if (ln > 0) { linkbuf[ln] = '\0'; CHECK_STR(linkbuf, "a.txt"); }
    snprintf(p, sizeof p, "%s/dst/abs-link", base);
    CHECK(is_link(p));

    /* Copy directory into itself refused. */
    snprintf(p, sizeof p, "%s/src/inside", base);
    atx_error_clear(&err);
    CHECK(atx_op_copy(src, p, &opts, NULL, &err) != 0);
    CHECK(err.code == ATX_ERR_INVALID);
    CHECK(!exists(p));
    snprintf(p, sizeof p, "%s/src", base);
    atx_error_clear(&err);
    CHECK(atx_op_copy(src, p, &opts, NULL, &err) != 0);
    CHECK(err.code == ATX_ERR_INVALID);

    /* Merge into existing dir copies only missing entries. */
    char src2[512], dst2[512], file2[512];
    snprintf(src2, sizeof src2, "%s/src2", base);
    snprintf(dst2, sizeof dst2, "%s/dst2", base);
    snprintf(file2, sizeof file2, "%s/src2/sub/new.txt", base);
    put_file(file2, "new\n");
    snprintf(p, sizeof p, "%s/src2/dup.txt", base);
    put_file(p, "from-src2\n");
    /* Target directory to merge into is dst2/src2 (copy-into-dir semantics). */
    snprintf(p, sizeof p, "%s/dst2/src2/dup.txt", base);
    put_file(p, "from-dst2\n");
    opts.conflict = ATX_CONFLICT_MERGE;
    atx_error_clear(&err);
    CHECK(atx_op_copy(src2, dst2, &opts, NULL, &err) == 0);
    snprintf(p, sizeof p, "%s/dst2/src2/sub/new.txt", base);
    s = get_file(p);
    CHECK_STR(s, "new\n");
    free(s);
    /* Merge keeps existing file and stores the incoming one alongside. */
    snprintf(p, sizeof p, "%s/dst2/src2/dup.txt", base);
    s = get_file(p);
    CHECK_STR(s, "from-dst2\n");
    free(s);
    snprintf(p, sizeof p, "%s/dst2/src2/dup.txt (1)", base);
    s = get_file(p);
    CHECK_STR(s, "from-src2\n");
    free(s);

    /* Cancellation: no destination and no temp leftovers. */
    char csrc[512], cdst[512];
    snprintf(csrc, sizeof csrc, "%s/cancel-src.bin", base);
    put_file(csrc, "0123456789");
    snprintf(cdst, sizeof cdst, "%s/cancel-dst.bin", base);
    opts.conflict = ATX_CONFLICT_FAIL;
    CancelState cs = { 0, 0 };
    AtxJob job = { .userdata = &cs, .is_canceled = cancel_cb, .progress = NULL };
    atx_error_clear(&err);
    CHECK(atx_op_copy(csrc, cdst, &opts, &job, &err) != 0);
    CHECK(err.code == ATX_ERR_CANCELED);
    CHECK(!exists(cdst));
    CHECK(list_count(base, ".atex.tmp.") == 0);
    /* Immediate cancellation. */
    cs.hits = 100;
    atx_error_clear(&err);
    CHECK(atx_op_copy(csrc, cdst, &opts, &job, &err) != 0);
    CHECK(err.code == ATX_ERR_CANCELED);

    /* Symlink loop with follow_symlinks is detected, not infinite. */
    char loopdir[512], loopa[512], loopb[512], loopdst[512];
    snprintf(loopdir, sizeof loopdir, "%s/loop", base);
    CHECK(atx_op_mkdir(loopdir, true, &err) == 0);
    snprintf(loopa, sizeof loopa, "%s/loop/self", base);
    snprintf(loopb, sizeof loopb, "%s/loop/other", base);
    CHECK(symlink(".", loopa) == 0);
    CHECK(symlink("self", loopb) == 0);
    put_file(p, "");
    snprintf(p, sizeof p, "%s/loop/file", base);
    put_file(p, "x");
    snprintf(loopdst, sizeof loopdst, "%s/loop-copy", base);
    opts.follow_symlinks = true;
    opts.recursive = true;
    opts.conflict = ATX_CONFLICT_REPLACE;
    atx_error_clear(&err);
    int rc = atx_op_copy(loopdir, loopdst, &opts, NULL, &err);
    CHECK(rc != 0);
    CHECK(err.code == ATX_ERR_INVALID);
    CHECK(list_count(base, ".atex.tmp.") == 0);
    /* Follow symlink to a directory works when no loop. */
    snprintf(p, sizeof p, "%s/tree/real", base);
    put_file(p, "realdata");
    /* p is a file; make real dir instead */
    rm_tree(p);
    CHECK(atx_op_mkdir(p, true, &err) == 0);
    char rf[512], rl[512], rdst[512];
    snprintf(rf, sizeof rf, "%s/tree/real/f.txt", base);
    put_file(rf, "f\n");
    snprintf(rl, sizeof rl, "%s/tree/linkdir", base);
    CHECK(symlink("real", rl) == 0);
    snprintf(rdst, sizeof rdst, "%s/tree/linkdir-copy", base);
    opts.follow_symlinks = true;
    opts.recursive = true;
    opts.conflict = ATX_CONFLICT_FAIL;
    atx_error_clear(&err);
    CHECK(atx_op_copy(rl, rdst, &opts, NULL, &err) == 0);
    snprintf(p, sizeof p, "%s/tree/linkdir-copy/f.txt", base);
    s = get_file(p);
    CHECK_STR(s, "f\n");
    free(s);
    /* Without follow, the symlink itself is copied. */
    snprintf(rdst, sizeof rdst, "%s/tree/linkdir-copy2", base);
    opts.follow_symlinks = false;
    CHECK(atx_op_copy(rl, rdst, &opts, NULL, &err) == 0);
    CHECK(is_link(rdst));

    /* Fresh-tree fast path preserves dir/file modes and timestamps. */
    char msrc[800], mdst[800], msub[800], mfile[800];
    snprintf(msrc, sizeof msrc, "%s/meta-src", base);
    snprintf(msub, sizeof msub, "%s/meta-src/sub", base);
    snprintf(mfile, sizeof mfile, "%s/meta-src/sub/f.txt", base);
    put_file(mfile, "meta\n");
    CHECK(chmod(msub, 0750) == 0);
    CHECK(chmod(mfile, 0640) == 0);
    struct timespec mts[2];
    mts[0].tv_sec = 1000000000;
    mts[0].tv_nsec = 0;
    mts[1].tv_sec = 1000000123;
    mts[1].tv_nsec = 0;
    CHECK(utimensat(AT_FDCWD, mfile, mts, 0) == 0);
    snprintf(mdst, sizeof mdst, "%s/meta-dst", base);
    opts.durable = true;
    atx_error_clear(&err);
    CHECK(atx_op_copy(msrc, mdst, &opts, NULL, &err) == 0);
    snprintf(p, sizeof p, "%s/meta-dst/sub/f.txt", base);
    s = get_file(p);
    CHECK_STR(s, "meta\n");
    free(s);
    struct stat st;
    snprintf(p, sizeof p, "%s/meta-dst/sub", base);
    CHECK(stat(p, &st) == 0 && ((st.st_mode & 07777) == 0750));
    snprintf(p, sizeof p, "%s/meta-dst/sub/f.txt", base);
    CHECK(stat(p, &st) == 0 && ((st.st_mode & 07777) == 0640));
    CHECK(st.st_mtim.tv_sec == 1000000123);
    opts.durable = false;

    /* Cancellation mid-tree leaves no destination or temp leftovers. */
    char *bigtree = NULL;
    (void)bigtree;
    char ctree[800], ctree_dst[800];
    snprintf(ctree, sizeof ctree, "%s/cancel-tree", base);
    CHECK(atx_op_mkdir(ctree, true, &err) == 0);
    for (int i = 0; i < 8; i++) {
        snprintf(p, sizeof p, "%s/cancel-tree/f%d.txt", base, i);
        put_file(p, "cancel me\n");
    }
    snprintf(ctree_dst, sizeof ctree_dst, "%s/cancel-tree-dst", base);
    CancelState cts = { 0, 2 };
    AtxJob cjob = { .userdata = &cts, .is_canceled = cancel_cb,
                    .progress = NULL };
    atx_error_clear(&err);
    CHECK(atx_op_copy(ctree, ctree_dst, &opts, &cjob, &err) != 0);
    CHECK(err.code == ATX_ERR_CANCELED);
    CHECK(!exists(ctree_dst));
    CHECK(list_count(base, ".atex.tmp.") == 0);
}

static void test_rename_move(const char *root) {
    char a[512], b[512], p[800];
    AtxError err;
    atx_error_clear(&err);
    snprintf(a, sizeof a, "%s/mv-a.txt", root);
    snprintf(b, sizeof b, "%s/mv-b.txt", root);
    put_file(a, "move me\n");
    AtxMoveOptions mopts;
    atx_move_options_init(&mopts);
    CHECK(atx_op_move(a, b, &mopts, NULL, &err) == 0);
    CHECK(!exists(a));
    char *s = get_file(b);
    CHECK_STR(s, "move me\n");
    free(s);
    /* Missing source. */
    atx_error_clear(&err);
    CHECK(atx_op_move(a, b, &mopts, NULL, &err) != 0);
    CHECK(err.code == ATX_ERR_NOT_FOUND);
    /* Conflict fail / skip / replace / keep-both. */
    put_file(a, "second\n");
    atx_error_clear(&err);
    CHECK(atx_op_move(a, b, &mopts, NULL, &err) != 0);
    CHECK(err.code == ATX_ERR_EXISTS);
    CHECK(exists(a) && exists(b));
    mopts.conflict = ATX_CONFLICT_SKIP;
    CHECK(atx_op_move(a, b, &mopts, NULL, &err) == 0);
    CHECK(exists(a) && exists(b));
    mopts.conflict = ATX_CONFLICT_KEEP_BOTH;
    CHECK(atx_op_move(a, b, &mopts, NULL, &err) == 0);
    snprintf(p, sizeof p, "%s (1)", b);
    CHECK(!exists(a));
    s = get_file(p);
    CHECK_STR(s, "second\n");
    free(s);
    put_file(a, "third\n");
    mopts.conflict = ATX_CONFLICT_REPLACE;
    CHECK(atx_op_move(a, b, &mopts, NULL, &err) == 0);
    s = get_file(b);
    CHECK_STR(s, "third\n");
    free(s);

    /* Rename API. */
    snprintf(a, sizeof a, "%s/rn-a", root);
    snprintf(b, sizeof b, "%s/rn-b", root);
    put_file(a, "rn\n");
    atx_error_clear(&err);
    CHECK(atx_op_rename(a, b, ATX_CONFLICT_FAIL, &err) == 0);
    CHECK(!exists(a) && exists(b));
    put_file(a, "rn2\n");
    atx_error_clear(&err);
    CHECK(atx_op_rename(a, b, ATX_CONFLICT_FAIL, &err) != 0);
    CHECK(err.code == ATX_ERR_EXISTS);
    CHECK(atx_op_rename(a, b, ATX_CONFLICT_REPLACE, &err) == 0);
    s = get_file(b);
    CHECK_STR(s, "rn2\n");
    free(s);
    atx_error_clear(&err);
    CHECK(atx_op_rename("/", "/tmp/x", ATX_CONFLICT_FAIL, &err) != 0);
    CHECK(err.code == ATX_ERR_INVALID);

    /* Same-fs directory move into existing dir. */
    char d1[512], d2[512], f[512];
    snprintf(d1, sizeof d1, "%s/mvdir", root);
    snprintf(d2, sizeof d2, "%s/mvdir-parent", root);
    snprintf(f, sizeof f, "%s/mvdir/x.txt", root);
    put_file(f, "x\n");
    CHECK(atx_op_mkdir(d2, true, &err) == 0);
    mopts.conflict = ATX_CONFLICT_FAIL;
    CHECK(atx_op_move(d1, d2, &mopts, NULL, &err) == 0);
    snprintf(p, sizeof p, "%s/mvdir-parent/mvdir/x.txt", root);
    s = get_file(p);
    CHECK_STR(s, "x\n");
    free(s);
    CHECK(!exists(d1));
    /* Moving a directory into itself refused. */
    snprintf(p, sizeof p, "%s/mvdir-parent/mvdir/inside", root);
    atx_error_clear(&err);
    CHECK(atx_op_move(d2, p, &mopts, NULL, &err) != 0);
    CHECK(err.code == ATX_ERR_INVALID);

    /* Cross-device move if /dev/shm is a different device. */
    struct stat st_tmp, st_shm;
    if (stat(root, &st_tmp) == 0 && stat("/dev/shm", &st_shm) == 0 &&
        st_tmp.st_dev != st_shm.st_dev &&
        access("/dev/shm", W_OK | X_OK) == 0) {
        char shmroot[256];
        snprintf(shmroot, sizeof shmroot, "/dev/shm/atex-test-%lu",
                 (unsigned long)getpid());
        rm_tree(shmroot);
        CHECK(atx_op_mkdir(shmroot, true, &err) == 0);
        char xsrc[512], xdst[512], xf[400], xout[512];
        snprintf(xsrc, sizeof xsrc, "%s/xsrc", root);
        snprintf(xf, sizeof xf, "%s/xsrc/sub/data.txt", root);
        put_file(xf, "cross-device-data\n");
        snprintf(xdst, sizeof xdst, "%s/xdst", shmroot);
        mopts.conflict = ATX_CONFLICT_FAIL;
        mopts.durable = true;
        atx_error_clear(&err);
        int rc = atx_op_move(xsrc, xdst, &mopts, NULL, &err);
        CHECK(rc == 0);
        if (rc != 0) fprintf(stderr, "cross-device move error: %s\n", err.message);
        CHECK(!exists(xsrc));
        snprintf(xout, sizeof xout, "%s/xdst/sub/data.txt", shmroot);
        s = get_file(xout);
        CHECK_STR(s, "cross-device-data\n");
        free(s);
        /* Cross-device cancel leaves source intact and no partial destination. */
        snprintf(xsrc, sizeof xsrc, "%s/xsrc2", root);
        snprintf(xf, sizeof xf, "%s/xsrc2/f.txt", root);
        put_file(xf, "keepme\n");
        snprintf(xdst, sizeof xdst, "%s/xdst2", shmroot);
        CancelState cs2 = { 0, -1 };
        AtxJob job2 = { .userdata = &cs2, .is_canceled = cancel_cb, .progress = NULL };
        atx_error_clear(&err);
        CHECK(atx_op_move(xsrc, xdst, &mopts, &job2, &err) != 0);
        CHECK(err.code == ATX_ERR_CANCELED);
        CHECK(exists(xsrc) && !exists(xdst));
        rm_tree(shmroot);
    }
}

static void test_trash_permanent(const char *root) {
    char data[256], src[512], p[512], info[1224];
    AtxError err;
    atx_error_clear(&err);
    snprintf(data, sizeof data, "%s/trash-data", root);
    CHECK(atx_mkdir_p(data, &err) == 0);
    AtxDirs dirs;
    memset(&dirs, 0, sizeof dirs);
    dirs.data_home = strdup(data);
    CHECK(dirs.data_home != NULL);

    snprintf(src, sizeof src, "%s/to-trash.txt", root);
    put_file(src, "trash me\n");
    CHECK(atx_op_trash(src, NULL, &dirs, &err) == 0);
    CHECK(!exists(src));
    snprintf(p, sizeof p, "%s/Trash/files/to-trash.txt", data);
    char *s = get_file(p);
    CHECK_STR(s, "trash me\n");
    free(s);
    snprintf(info, sizeof info, "%s/Trash/info/to-trash.txt.trashinfo", data);
    char *in = get_file(info);
    CHECK(in != NULL);
    if (in) {
        CHECK(strstr(in, "[Trash Info]") != NULL);
        CHECK(strstr(in, "DeletionDate=") != NULL);
        CHECK(strstr(in, "Path=") != NULL);
        CHECK(strstr(in, src) != NULL);
        free(in);
    }
    /* Name collision gets a unique suffix. */
    put_file(src, "second trash\n");
    CHECK(atx_op_trash(src, NULL, &dirs, &err) == 0);
    snprintf(p, sizeof p, "%s/Trash/files/to-trash.txt.1", data);
    s = get_file(p);
    CHECK_STR(s, "second trash\n");
    free(s);
    /* Trashing missing path errors cleanly. */
    atx_error_clear(&err);
    CHECK(atx_op_trash(src, NULL, &dirs, &err) != 0);
    CHECK(err.code == ATX_ERR_NOT_FOUND);
    /* Refuse dangerous paths. */
    atx_error_clear(&err);
    CHECK(atx_op_trash("/", NULL, &dirs, &err) != 0);
    CHECK(err.code == ATX_ERR_INVALID);
    atx_error_clear(&err);
    CHECK(atx_op_delete(".", NULL, NULL, NULL, &err) != 0);
    CHECK(err.code == ATX_ERR_INVALID);

    /* Directory trash requires recursive through atx_op_delete. */
    char tdir[512], tf[512];
    snprintf(tdir, sizeof tdir, "%s/trashdir", root);
    snprintf(tf, sizeof tf, "%s/trashdir/f", root);
    put_file(tf, "t\n");
    AtxDeleteOptions dopts;
    atx_delete_options_init(&dopts);
    atx_error_clear(&err);
    CHECK(atx_op_delete(tdir, &dopts, NULL, &dirs, &err) != 0);
    CHECK(err.code == ATX_ERR_IS_DIR);
    CHECK(exists(tdir));
    dopts.recursive = true;
    CHECK(atx_op_delete(tdir, &dopts, NULL, &dirs, &err) == 0);
    CHECK(!exists(tdir));
    snprintf(p, sizeof p, "%s/Trash/files/trashdir/f", data);
    CHECK(exists(p));

    /* Permanent delete file, symlink, nested dir; dir requires recursive. */
    snprintf(src, sizeof src, "%s/perm.txt", root);
    put_file(src, "p\n");
    dopts.recursive = false;
    dopts.permanent = true;
    CHECK(atx_op_delete(src, &dopts, NULL, NULL, &err) == 0);
    CHECK(!exists(src));
    char pd[512], pf[512];
    snprintf(pd, sizeof pd, "%s/permdir", root);
    snprintf(pf, sizeof pf, "%s/permdir/a/b/c.txt", root);
    put_file(pf, "nested\n");
    snprintf(p, sizeof p, "%s/permdir/link", root);
    CHECK(symlink("a", p) == 0);
    atx_error_clear(&err);
    CHECK(atx_op_delete(pd, &dopts, NULL, NULL, &err) != 0);
    CHECK(err.code == ATX_ERR_IS_DIR);
    dopts.recursive = true;
    CHECK(atx_op_delete(pd, &dopts, NULL, NULL, &err) == 0);
    CHECK(!exists(pd));
    /* Missing path is a clean error. */
    atx_error_clear(&err);
    CHECK(atx_op_delete(pd, &dopts, NULL, NULL, &err) != 0);
    CHECK(err.code == ATX_ERR_NOT_FOUND);
    /* Symlink to dir is deleted as a link, not recursed. */
    char realdir[512], linkpath[512];
    snprintf(realdir, sizeof realdir, "%s/real-keep", root);
    CHECK(atx_op_mkdir(realdir, true, &err) == 0);
    snprintf(pf, sizeof pf, "%s/real-keep/f", root);
    put_file(pf, "keep\n");
    snprintf(linkpath, sizeof linkpath, "%s/dir-link", root);
    CHECK(symlink(realdir, linkpath) == 0);
    CHECK(atx_op_delete(linkpath, &dopts, NULL, NULL, &err) == 0);
    CHECK(!exists(linkpath) && is_dir(realdir) && exists(pf));

    /* Cross-device trash uses mount-local .Trash-$uid with a relative Path. */
    struct stat st_root, st_shm;
    if (stat(root, &st_root) == 0 && stat("/dev/shm", &st_shm) == 0 &&
        st_root.st_dev != st_shm.st_dev &&
        access("/dev/shm", W_OK | X_OK) == 0) {
        char shmfile[800], shminfo[512], shmfiles[512], shmroot_dir[256];
        char shmname[128];
        snprintf(shmname, sizeof shmname, "atex-trash-test-%lu.txt",
                 (unsigned long)getpid());
        snprintf(shmfile, sizeof shmfile, "/dev/shm/%s", shmname);
        put_file(shmfile, "shm trash\n");
        /* data dir is on root fs, different from /dev/shm. */
        atx_error_clear(&err);
        CHECK(atx_op_trash(shmfile, NULL, &dirs, &err) == 0);
        CHECK(!exists(shmfile));
        char *uid = malloc(64);
        snprintf(uid, 64, "%lu", (unsigned long)getuid());
        struct stat dts;
        if (lstat("/dev/shm/.Trash", &dts) == 0 && S_ISDIR(dts.st_mode) &&
            !S_ISLNK(dts.st_mode))
            snprintf(shmroot_dir, sizeof shmroot_dir, "/dev/shm/.Trash/%s", uid);
        else
            snprintf(shmroot_dir, sizeof shmroot_dir, "/dev/shm/.Trash-%s", uid);
        free(uid);
        snprintf(shmfiles, sizeof shmfiles, "%s/files/%s", shmroot_dir, shmname);
        snprintf(shminfo, sizeof shminfo, "%s/info/%s.trashinfo", shmroot_dir,
                 shmname);
        char *ts = get_file(shmfiles);
        CHECK_STR(ts, "shm trash\n");
        free(ts);
        char *ti = get_file(shminfo);
        char relcheck[256];
        snprintf(relcheck, sizeof relcheck, "Path=%s\n", shmname);
        CHECK(ti != NULL && strstr(ti, relcheck) != NULL);
        free(ti);
        (void)unlink(shmfiles);
        (void)unlink(shminfo);
    }
    free(dirs.data_home);
}

static void test_copy_cancel_clean(const char *root) {
    char src[512], dst[512];
    AtxError err;
    atx_error_clear(&err);
    snprintf(src, sizeof src, "%s/cancel2.bin", root);
    /* Large enough to cross chunk/cancel boundaries. */
    int fd = open(src, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    CHECK(fd >= 0);
    if (fd >= 0) {
        char buf[65536];
        memset(buf, 'z', sizeof buf);
        for (int i = 0; i < 40; i++) (void)!write(fd, buf, sizeof buf);
        close(fd);
    }
    snprintf(dst, sizeof dst, "%s/cancel2-dst.bin", root);
    CancelState cs = { 0, 2 };
    AtxJob job = { .userdata = &cs, .is_canceled = cancel_cb, .progress = NULL };
    AtxCopyOptions opts;
    atx_copy_options_init(&opts);
    atx_error_clear(&err);
    CHECK(atx_op_copy(src, dst, &opts, &job, &err) != 0);
    CHECK(err.code == ATX_ERR_CANCELED);
    CHECK(!exists(dst));
    CHECK(list_count(root, ".atex.tmp.") == 0);
}

static void test_preflight(const char *root) {
    char base[256], src[512], dst[512], p[800];
    AtxError err;
    atx_error_clear(&err);
    snprintf(base, sizeof base, "%s/pf", root);
    snprintf(src, sizeof src, "%s/pf-src", base);
    snprintf(dst, sizeof dst, "%s/pf-dst", base);
    snprintf(p, sizeof p, "%s/pf-src/a.txt", base);
    put_file(p, "12345");
    snprintf(p, sizeof p, "%s/pf-src/sub/b.txt", base);
    put_file(p, "1234567");
    CHECK(atx_op_mkdir(dst, true, &err) == 0);

    AtxPreflightRequest req;
    memset(&req, 0, sizeof req);
    const char *srcs[1] = { src };
    req.srcs = srcs;
    req.nsrcs = 1;
    req.dst = dst;
    req.recursive = true;
    AtxPreflight pf;
    CHECK(atx_op_preflight(&req, &pf, &err) == 0);
    CHECK(pf.files == 2);
    CHECK(pf.dirs == 2);
    CHECK(pf.bytes == 12);
    CHECK(pf.conflicts == 0);
    CHECK(pf.missing == 0);
    CHECK(pf.unreadable == 0);
    CHECK(pf.free_known == true);
    CHECK(pf.free_bytes > 0);

    /* Conflict detection. */
    snprintf(p, sizeof p, "%s/pf-dst/pf-src", base);
    CHECK(atx_op_mkdir(p, true, &err) == 0);
    atx_error_clear(&err);
    CHECK(atx_op_preflight(&req, &pf, &err) == 0);
    CHECK(pf.conflicts == 1);
    req.conflict = ATX_CONFLICT_REPLACE;
    CHECK(atx_op_preflight(&req, &pf, &err) == 0);
    CHECK(pf.conflicts == 1);

    /* Missing source reported, not fatal. */
    const char *msrcs[2] = { "/no/such/atex-pf", src };
    req.srcs = msrcs;
    req.nsrcs = 2;
    atx_error_clear(&err);
    CHECK(atx_op_preflight(&req, &pf, &err) == 0);
    CHECK(pf.missing == 1);
    CHECK(pf.files == 2);

    /* Non-recursive reports dirs as unsupported. */
    const char *rsrcs[1] = { src };
    req.srcs = rsrcs;
    req.nsrcs = 1;
    req.recursive = false;
    CHECK(atx_op_preflight(&req, &pf, &err) == 0);
    CHECK(pf.unsupported >= 1);

    /* Multiple sources require existing destination dir. */
    const char *twos[2] = { src, src };
    req.srcs = twos;
    req.nsrcs = 2;
    char notdir[512];
    snprintf(notdir, sizeof notdir, "%s/not-a-dir", base);
    put_file(notdir, "x");
    req.dst = notdir;
    req.recursive = true;
    atx_error_clear(&err);
    CHECK(atx_op_preflight(&req, &pf, &err) != 0);
    CHECK(err.code == ATX_ERR_NOT_DIR);
    req.dst = dst;
    atx_error_clear(&err);
    CHECK(atx_op_preflight(&req, &pf, &err) == 0);
    /* Same target twice counts conflicts. */
    CHECK(pf.conflicts >= 1);
    CHECK(pf.files == 4); /* src counted twice */

    /* Invalid args. */
    atx_error_clear(&err);
    CHECK(atx_op_preflight(NULL, &pf, &err) != 0 && err.code == ATX_ERR_INVALID);
    atx_error_clear(&err);
    CHECK(atx_op_preflight(&req, NULL, &err) != 0);
    const char *empty[1] = { "" };
    req.srcs = empty;
    req.nsrcs = 1;
    atx_error_clear(&err);
    CHECK(atx_op_preflight(&req, &pf, &err) != 0);
    CHECK(err.code == ATX_ERR_INVALID);

    /* Symlink loop under follow_symlinks is bounded and counted, not a hang. */
    char lsrc[512], ldst[512], lp[512];
    snprintf(lsrc, sizeof lsrc, "%s/loop-src", base);
    CHECK(atx_op_mkdir(lsrc, true, &err) == 0);
    snprintf(lp, sizeof lp, "%s/loop-src/self", base);
    CHECK(symlink(".", lp) == 0);
    snprintf(ldst, sizeof ldst, "%s/loop-dst", base);
    CHECK(atx_op_mkdir(ldst, true, &err) == 0);
    const char *lsrcs[1] = { lsrc };
    req.srcs = lsrcs;
    req.nsrcs = 1;
    req.dst = ldst;
    req.follow_symlinks = true;
    req.recursive = true;
    atx_error_clear(&err);
    CHECK(atx_op_preflight(&req, &pf, &err) == 0);
    CHECK(pf.unsupported >= 1);

    /* Unreadable dir (when not root). */
    if (geteuid() != 0) {
        char udir[512], up[512];
        snprintf(udir, sizeof udir, "%s/unreadable", base);
        snprintf(up, sizeof up, "%s/unreadable/x", base);
        put_file(up, "secret");
        CHECK(chmod(udir, 0000) == 0);
        const char *usrc[1] = { udir };
        req.srcs = usrc;
        req.nsrcs = 1;
        req.dst = ldst;
        req.follow_symlinks = false;
        req.recursive = true;
        atx_error_clear(&err);
        CHECK(atx_op_preflight(&req, &pf, &err) == 0);
        CHECK(pf.unreadable >= 1);
        /* Copy of unreadable dir fails cleanly with permission error. */
        char ucopy[512];
        snprintf(ucopy, sizeof ucopy, "%s/unreadable-copy", base);
        AtxCopyOptions copts;
        atx_copy_options_init(&copts);
        copts.recursive = true;
        atx_error_clear(&err);
        CHECK(atx_op_copy(udir, ucopy, &copts, NULL, &err) != 0);
        CHECK(err.code == ATX_ERR_PERM);
        CHECK(!exists(ucopy));
        CHECK(chmod(udir, 0755) == 0);
    }
}

static void test_odd_names_permissions(const char *root) {
    char base[256], src[1224], dst[1224], p[1224];
    AtxError err;
    atx_error_clear(&err);
    snprintf(base, sizeof base, "%s/odd", root);
    CHECK(atx_op_mkdir(base, true, &err) == 0);
    /* Newline and spaces in names. */
    snprintf(src, sizeof src, "%s/na me\nline.txt", base);
    put_file(src, "odd\n");
    snprintf(dst, sizeof dst, "%s/copied odd\nline.txt", base);
    AtxCopyOptions opts;
    atx_copy_options_init(&opts);
    CHECK(atx_op_copy(src, dst, &opts, NULL, &err) == 0);
    char *s = get_file(dst);
    CHECK_STR(s, "odd\n");
    free(s);

    if (geteuid() != 0) {
        /* Read-only destination directory: copy fails cleanly, no temp left. */
        char rodir[512], ros[512], rodst[800];
        snprintf(rodir, sizeof rodir, "%s/ro", base);
        CHECK(atx_op_mkdir(rodir, true, &err) == 0);
        snprintf(ros, sizeof ros, "%s/rosrc", base);
        put_file(ros, "data");
        snprintf(rodst, sizeof rodst, "%s/target", rodir);
        CHECK(chmod(rodir, 0555) == 0);
        atx_error_clear(&err);
        CHECK(atx_op_copy(ros, rodst, &opts, NULL, &err) != 0);
        CHECK(err.code == ATX_ERR_PERM);
        CHECK(chmod(rodir, 0755) == 0);
        CHECK(!exists(rodst));

        /* Unreadable source file: permission error, no destination. */
        char nrs[512], nrd[512];
        snprintf(nrs, sizeof nrs, "%s/noread", base);
        put_file(nrs, "secret");
        snprintf(nrd, sizeof nrd, "%s/noread-copy", base);
        CHECK(chmod(nrs, 0000) == 0);
        atx_error_clear(&err);
        CHECK(atx_op_copy(nrs, nrd, &opts, NULL, &err) != 0);
        CHECK(err.code == ATX_ERR_PERM);
        CHECK(!exists(nrd));
        CHECK(chmod(nrs, 0644) == 0);
    }
    (void)p;
}


static void wr16(unsigned char *p, unsigned v) {
    p[0] = (unsigned char)(v & 0xff);
    p[1] = (unsigned char)((v >> 8) & 0xff);
}

static void wr32(unsigned char *p, unsigned long v) {
    p[0] = (unsigned char)(v & 0xff);
    p[1] = (unsigned char)((v >> 8) & 0xff);
    p[2] = (unsigned char)((v >> 16) & 0xff);
    p[3] = (unsigned char)((v >> 24) & 0xff);
}

static unsigned char *raw_deflate(const unsigned char *src, size_t len,
                                  size_t *out_len) {
    z_stream zs;
    memset(&zs, 0, sizeof zs);
    if (deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8,
                     Z_DEFAULT_STRATEGY) != Z_OK)
        return NULL;
    size_t cap = deflateBound(&zs, (uLong)len) + 64;
    unsigned char *out = malloc(cap);
    if (!out) {
        deflateEnd(&zs);
        return NULL;
    }
    zs.next_in = (Bytef *)(uintptr_t)src;
    zs.avail_in = (uInt)len;
    zs.next_out = out;
    zs.avail_out = (uInt)cap;
    int r = deflate(&zs, Z_FINISH);
    deflateEnd(&zs);
    if (r != Z_STREAM_END) {
        free(out);
        return NULL;
    }
    *out_len = (size_t)zs.total_out;
    return out;
}

typedef struct {
    const char *name;
    const char *data;
    int method; /* 0 stored, 8 deflated */
} ZipEnt;

static int build_zip(const char *path, const ZipEnt *ents, int n) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    unsigned long offsets[8];
    unsigned long csz[8], usz[8], crc[8];
    for (int i = 0; i < n; i++) {
        if (i >= 8) { fclose(f); return -1; }
        size_t len = strlen(ents[i].data);
        unsigned char *comp = NULL;
        size_t clen = len;
        if (ents[i].method == 8) {
            comp = raw_deflate((const unsigned char *)ents[i].data, len, &clen);
            if (!comp) { fclose(f); return -1; }
        }
        const unsigned char *payload =
            comp ? comp : (const unsigned char *)ents[i].data;
        uLong c = crc32(0L, Z_NULL, 0);
        c = crc32(c, (const unsigned char *)ents[i].data, (uInt)len);
        size_t nlen = strlen(ents[i].name);
        unsigned char lh[30];
        memset(lh, 0, sizeof lh);
        wr32(lh, 0x04034b50u);
        wr16(lh + 4, 20);
        wr16(lh + 8, (unsigned)(ents[i].method));
        wr32(lh + 14, (unsigned long)c);
        wr32(lh + 18, (unsigned long)clen);
        wr32(lh + 22, (unsigned long)len);
        wr16(lh + 26, (unsigned)nlen);
        offsets[i] = (unsigned long)ftello(f);
        fwrite(lh, 1, 30, f);
        fwrite(ents[i].name, 1, nlen, f);
        fwrite(payload, 1, clen, f);
        free(comp);
        csz[i] = (unsigned long)clen;
        usz[i] = (unsigned long)len;
        crc[i] = (unsigned long)c;
    }
    long cd_off = ftello(f);
    for (int i = 0; i < n; i++) {
        size_t nlen = strlen(ents[i].name);
        unsigned char ch[46];
        memset(ch, 0, sizeof ch);
        wr32(ch, 0x02014b50u);
        wr16(ch + 4, 0x031e);
        wr16(ch + 6, 20);
        wr16(ch + 10, (unsigned)(ents[i].method));
        wr32(ch + 16, (unsigned long)crc[i]);
        wr32(ch + 20, (unsigned long)csz[i]);
        wr32(ch + 24, (unsigned long)usz[i]);
        wr16(ch + 28, (unsigned)nlen);
        wr32(ch + 38, (unsigned long)(0100644u << 16));
        wr32(ch + 42, offsets[i]);
        fwrite(ch, 1, 46, f);
        fwrite(ents[i].name, 1, nlen, f);
    }
    long cd_end = ftello(f);
    unsigned char e[22];
    memset(e, 0, sizeof e);
    wr32(e, 0x06054b50u);
    wr16(e + 8, (unsigned)n);
    wr16(e + 10, (unsigned)n);
    wr32(e + 12, (unsigned long)(cd_end - cd_off));
    wr32(e + 16, (unsigned long)cd_off);
    fwrite(e, 1, 22, f);
    fclose(f);
    return 0;
}

static void tar_write_hdr(FILE *f, const char *name, size_t size,
                          unsigned mode, char type, const char *link) {
    unsigned char h[512];
    memset(h, 0, sizeof h);
    snprintf((char *)h, 100, "%s", name);
    snprintf((char *)h + 100, 8, "%07o", mode & 0777);
    snprintf((char *)h + 108, 8, "%07o", 0);
    snprintf((char *)h + 116, 8, "%07o", 0);
    snprintf((char *)h + 124, 12, "%011llo", (unsigned long long)size);
    snprintf((char *)h + 136, 12, "%011llo", 0ULL);
    memset(h + 148, ' ', 8);
    h[156] = (unsigned char)type;
    if (link) snprintf((char *)h + 157, 100, "%s", link);
    memcpy(h + 257, "ustar", 6);
    memcpy(h + 263, "00", 2);
    unsigned sum = 0;
    for (size_t i = 0; i < 512; i++) sum += h[i];
    snprintf((char *)h + 148, 8, "%06o", sum);
    h[154] = 0;
    h[155] = ' ';
    fwrite(h, 1, 512, f);
}

static int build_tar(const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    tar_write_hdr(f, "folder/", 0, 0755, '5', NULL);
    const char *msg = "hello tar!\n";
    tar_write_hdr(f, "folder/hello.txt", strlen(msg), 0644, '0', NULL);
    fwrite(msg, 1, strlen(msg), f);
    unsigned char pad[512];
    memset(pad, 0, sizeof pad);
    size_t rem = strlen(msg) % 512;
    if (rem) fwrite(pad, 1, 512 - rem, f);
    tar_write_hdr(f, "folder/link", 0, 0777, '2', "hello.txt");
    memset(pad, 0, sizeof pad);
    fwrite(pad, 1, sizeof pad, f);
    fwrite(pad, 1, sizeof pad, f);
    fclose(f);
    return 0;
}

static void test_create_file_archive(const char *root) {
    AtxError err;
    atx_error_clear(&err);
    char base[512];
    snprintf(base, sizeof base, "%s/arch", root);
    CHECK(atx_op_mkdir(base, true, &err) == 0);

    char nf[600];
    snprintf(nf, sizeof nf, "%s/newfile.txt", base);
    CHECK(atx_op_create_file(nf, &err) == 0);
    struct stat st;
    CHECK(stat(nf, &st) == 0 && S_ISREG(st.st_mode) && st.st_size == 0);
    atx_error_clear(&err);
    CHECK(atx_op_create_file(nf, &err) != 0 && err.code == ATX_ERR_EXISTS);
    CHECK(atx_op_create_file("", &err) != 0 && err.code == ATX_ERR_INVALID);
    CHECK(atx_op_create_file(NULL, &err) != 0 && err.code == ATX_ERR_INVALID);

    /* Plain tar + gzip tar. */
    char tar[600], tgz[600], dest[600], sub[700];
    snprintf(tar, sizeof tar, "%s/sample.tar", base);
    snprintf(tgz, sizeof tgz, "%s/sample.tar.gz", base);
    CHECK(build_tar(tar) == 0);
    CHECK(atx_archive_is_supported(tar));
    CHECK(!atx_archive_is_supported(nf));
    FILE *in = fopen(tar, "rb");
    CHECK(in != NULL);
    if (in) {
        gzFile gz = gzopen(tgz, "wb");
        CHECK(gz != NULL);
        unsigned char buf[1024];
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, in)) > 0) {
            if (gz) CHECK(gzwrite(gz, buf, (unsigned)n) == (int)n);
        }
        fclose(in);
        if (gz) CHECK(gzclose(gz) == Z_OK);
    }
    CHECK(atx_archive_is_supported(tgz));
    snprintf(dest, sizeof dest, "%s/out-tar", base);
    atx_error_clear(&err);
    CHECK(atx_op_extract(tar, dest, false, &err) == 0);
    snprintf(sub, sizeof sub, "%s/folder/hello.txt", dest);
    char *got = get_file(sub);
    CHECK_STR(got, "hello tar!\n");
    free(got);
    char *link = NULL;
    snprintf(sub, sizeof sub, "%s/folder/link", dest);
    CHECK(is_link(sub));
    if (is_link(sub)) {
        char lbuf[128];
        ssize_t ln = readlink(sub, lbuf, sizeof lbuf - 1);
        if (ln > 0) {
            lbuf[ln] = 0;
            link = strdup(lbuf);
        }
    }
    CHECK_STR(link, "hello.txt");
    free(link);
    /* Existing destination fails without overwrite, succeeds with it. */
    atx_error_clear(&err);
    CHECK(atx_op_extract(tar, dest, false, &err) != 0 &&
          err.code == ATX_ERR_EXISTS);
    atx_error_clear(&err);
    CHECK(atx_op_extract(tar, dest, true, &err) == 0);

    snprintf(dest, sizeof dest, "%s/out-tgz", base);
    atx_error_clear(&err);
    CHECK(atx_op_extract(tgz, dest, false, &err) == 0);
    snprintf(sub, sizeof sub, "%s/folder/hello.txt", dest);
    got = get_file(sub);
    CHECK_STR(got, "hello tar!\n");
    free(got);

    /* ZIP with stored and deflated entries. */
    ZipEnt ents[2] = {
        {"z.txt", "zip stored data", 0},
        {"deflated.txt", "zip deflated data repeated repeated repeated", 8},
    };
    char zpath[600];
    snprintf(zpath, sizeof zpath, "%s/sample.zip", base);
    CHECK(build_zip(zpath, ents, 2) == 0);
    CHECK(atx_archive_is_supported(zpath));
    snprintf(dest, sizeof dest, "%s/out-zip", base);
    atx_error_clear(&err);
    CHECK(atx_op_extract(zpath, dest, false, &err) == 0);
    snprintf(sub, sizeof sub, "%s/z.txt", dest);
    got = get_file(sub);
    CHECK_STR(got, "zip stored data");
    free(got);
    snprintf(sub, sizeof sub, "%s/deflated.txt", dest);
    got = get_file(sub);
    CHECK_STR(got, "zip deflated data repeated repeated repeated");
    free(got);

    /* Unsafe entry paths are rejected and create nothing outside dest. */
    ZipEnt evil[1] = {{"../zip-escape.txt", "no", 0}};
    char ez[600], edest[600], escaped[700];
    snprintf(ez, sizeof ez, "%s/evil.zip", base);
    CHECK(build_zip(ez, evil, 1) == 0);
    snprintf(edest, sizeof edest, "%s/out-evil", base);
    snprintf(escaped, sizeof escaped, "%s/zip-escape.txt", base);
    atx_error_clear(&err);
    CHECK(atx_op_extract(ez, edest, false, &err) != 0 &&
          err.code == ATX_ERR_INVALID);
    CHECK(!exists(escaped));

    /* Malformed / unsupported archives fail gracefully. */
    char bad[600];
    snprintf(bad, sizeof bad, "%s/bad.zip", base);
    put_file(bad, "not an archive");
    atx_error_clear(&err);
    CHECK(atx_op_extract(bad, edest, false, &err) != 0 &&
          err.code == ATX_ERR_UNSUPPORTED);
    CHECK(atx_op_extract(NULL, edest, false, &err) != 0);
}

int main(void) {
    char tmpl[] = "/tmp/atex-ops-test-XXXXXX";
    char *root = mkdtemp(tmpl);
    if (!root) { perror("mkdtemp"); return 1; }
    test_options();
    test_mkdir(root);
    test_copy_file(root);
    test_copy_tree(root);
    test_rename_move(root);
    test_copy_cancel_clean(root);
    test_trash_permanent(root);
    test_preflight(root);
    test_odd_names_permissions(root);
    test_create_file_archive(root);
    rm_tree(root);
    /* Also clean trash home under root (already inside). */
    printf("atex ops tests: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
