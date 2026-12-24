#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
/* Milestone 7 hardening/stress tests: large directories, deep trees, cancel,
 * permission errors, bounded search, and a full-disk-like write failure via
 * RLIMIT_FSIZE in a child process. */
#include "core/error.h"
#include "core/paths.h"
#include "fs/scan.h"
#include "ops/ops.h"
#include "query/query.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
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
    if (remove(path) != 0 && errno == EACCES) {
        chmod(path, 0700);
        return remove(path);
    }
    return 0;
}

static void rm_tree(const char *path) {
    if (path && path[0]) (void)nftw(path, rm_cb, 32, FTW_DEPTH | FTW_PHYS);
}

static int exists(const char *path) {
    struct stat st;
    return lstat(path, &st) == 0;
}

static int put_file(const char *path, const void *data, size_t len) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    const unsigned char *p = data;
    while (len > 0) {
        ssize_t n = write(fd, p, len);
        if (n < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        p += (size_t)n;
        len -= (size_t)n;
    }
    return close(fd) == 0 ? 0 : -1;
}

static int count_tmp(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return -1;
    int n = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (strncmp(de->d_name, ".atex.tmp.", 10) == 0) n++;
    }
    closedir(d);
    return n;
}

static void test_large_dir(const char *tmp) {
    char dir[600];
    snprintf(dir, sizeof dir, "%s/large", tmp);
    AtxError err;
    atx_error_clear(&err);
    CHECK(atx_mkdir_p(dir, &err) == 0);
    enum { N = 3000 };
    for (int i = 0; i < N; i++) {
        char p[700];
        snprintf(p, sizeof p, "%s/item%04d.dat", dir, i);
        int fd = open(p, O_WRONLY | O_CREAT | O_EXCL, 0644);
        if (fd < 0) {
            CHECK(0);
            return;
        }
        close(fd);
    }
    AtxListOptions opts;
    atx_list_options_init(&opts);
    AtxDirListing l;
    CHECK(atx_dir_scan(dir, &opts, &l, &err) == 0);
    CHECK(l.count == N);
    CHECK(l.complete);
    CHECK_STR(l.entries[0].name, "item0000.dat");
    CHECK_STR(l.entries[N - 1].name, "item2999.dat");
    CHECK(atx_entry_ensure_stat(&l, &l.entries[0]) == 0);
    CHECK(l.entries[0].stat_ok);

    CHECK(atx_dir_listing_load_stats(&l) == 0);
    CHECK(l.stat_failures == 0);
    size_t ok = 0;
    for (size_t i = 0; i < l.count; i++) ok += l.entries[i].stat_ok ? 1 : 0;
    CHECK(ok == N);
    /* Repeated stat loading is idempotent (failures are not double counted). */
    CHECK(atx_dir_listing_load_stats(&l) == 0);
    CHECK(l.stat_failures == 0);

    opts.sort_key = ATX_SORT_MODIFIED;
    opts.sort_descending = true;
    CHECK(atx_dir_listing_sort(&l, &opts, &err) == 0);
    CHECK(l.count == N);
    opts.sort_key = ATX_SORT_TYPE;
    CHECK(atx_dir_listing_sort(&l, &opts, &err) == 0);
    CHECK(l.count == N);
    opts.sort_key = ATX_SORT_SIZE;
    opts.sort_descending = false;
    CHECK(atx_dir_listing_sort(&l, &opts, &err) == 0);
    CHECK(l.count == N);
    size_t kept = atx_query_filter_listing(&l, "item1*", false);
    CHECK(kept == 1000);
    atx_dir_listing_free(&l);
}

static void test_deep_tree(const char *tmp) {
    char root[600];
    snprintf(root, sizeof root, "%s/deep", tmp);
    AtxError err;
    atx_error_clear(&err);
    CHECK(atx_mkdir_p(root, &err) == 0);
    char path[2048];
    size_t pos = (size_t)snprintf(path, sizeof path, "%s", root);
    enum { DEPTH = 70, SHALLOW = 10 };
    for (int i = 0; i < DEPTH; i++) {
        int n = snprintf(path + pos, sizeof path - pos, "/d%02d", i);
        if (n < 0 || (size_t)n >= sizeof path - pos) {
            CHECK(0);
            return;
        }
        pos += (size_t)n;
        if (mkdir(path, 0755) != 0) {
            CHECK(0);
            return;
        }
        if (i + 1 == SHALLOW) {
            char f[2200];
            snprintf(f, sizeof f, "%s/shallow.txt", path);
            CHECK(put_file(f, "sh", 2) == 0);
        }
    }
    char bottom[2200];
    snprintf(bottom, sizeof bottom, "%s/bottom.txt", path);
    CHECK(put_file(bottom, "bottom\n", 7) == 0);

    /* Bounded scan search finds the shallow file but not the deep one. */
    AtxSearchOptions so;
    atx_search_options_init(&so);
    so.backend = ATX_SEARCH_SCAN;
    so.root = root;
    so.pattern = "*.txt";
    so.max_depth = 64;
    AtxSearch *s = NULL;
    CHECK(atx_search_open(&s, &so, &err) == 0);
    int saw_shallow = 0, saw_bottom = 0;
    if (s) {
        char *r = NULL;
        for (;;) {
            atx_error_clear(&err);
            int n = atx_search_next(s, &r, &err);
            CHECK(n >= 0);
            if (n <= 0) break;
            if (strstr(r, "shallow.txt")) saw_shallow++;
            if (strstr(r, "bottom.txt")) saw_bottom++;
            free(r);
            r = NULL;
        }
        CHECK(!atx_search_canceled(s));
        atx_search_close(s);
    }
    CHECK(saw_shallow == 1);
    CHECK(saw_bottom == 0);

    /* Recursive copy handles the deep tree and preserves the bottom file. */
    char copy[700];
    snprintf(copy, sizeof copy, "%s/deep-copy", tmp);
    AtxCopyOptions co;
    atx_copy_options_init(&co);
    co.recursive = true;
    atx_error_clear(&err);
    CHECK(atx_op_copy(root, copy, &co, NULL, &err) == 0);
    char cbottom[2400];
    snprintf(cbottom, sizeof cbottom, "%s/deep-copy", tmp);
    size_t cpos = strlen(cbottom);
    for (int i = 0; i < DEPTH; i++) {
        int n = snprintf(cbottom + cpos, sizeof cbottom - cpos, "/d%02d", i);
        if (n > 0 && (size_t)n < sizeof cbottom - cpos) cpos += (size_t)n;
    }
    snprintf(cbottom + cpos, sizeof cbottom - cpos, "/bottom.txt");
    CHECK(exists(cbottom));

    /* Recursive delete removes both deep trees cleanly. */
    AtxDeleteOptions dopts;
    atx_delete_options_init(&dopts);
    dopts.recursive = true;
    dopts.permanent = true;
    atx_error_clear(&err);
    CHECK(atx_op_delete(copy, &dopts, NULL, NULL, &err) == 0);
    CHECK(!exists(copy));
    atx_error_clear(&err);
    CHECK(atx_op_delete(root, &dopts, NULL, NULL, &err) == 0);
    CHECK(!exists(root));
}

static bool cancel_always(void *ud) {
    (void)ud;
    return true;
}

static void test_cancel_before_open(const char *tmp) {
    AtxSearchOptions o;
    atx_search_options_init(&o);
    o.backend = ATX_SEARCH_AUTO;
    o.root = tmp;
    o.pattern = "*";
    o.cancel = cancel_always;
    AtxSearch *s = NULL;
    AtxError err;
    atx_error_clear(&err);
    CHECK(atx_search_open(&s, &o, &err) == 0);
    if (s) {
        CHECK(atx_search_canceled(s));
        CHECK(atx_search_source(s) == ATX_SEARCH_SOURCE_SCAN);
        char *r = (char *)1;
        CHECK(atx_search_next(s, &r, &err) == 0);
        CHECK(r == NULL);
        CHECK(atx_search_count(s) == 0);
        atx_search_close(s);
    }
}

static void test_permissions(const char *tmp) {
    if (geteuid() == 0) return;
    char root[600], sub[700], hidden[800], good[800], file[900];
    snprintf(root, sizeof root, "%s/perms", tmp);
    snprintf(sub, sizeof sub, "%s/secret", root);
    snprintf(hidden, sizeof hidden, "%s/inner", sub);
    snprintf(good, sizeof good, "%s/open", root);
    snprintf(file, sizeof file, "%s/findme.xyz", good);
    AtxError err;
    atx_error_clear(&err);
    CHECK(atx_mkdir_p(good, &err) == 0);
    CHECK(put_file(file, "x", 1) == 0);
    CHECK(atx_mkdir_p(hidden, &err) == 0);
    CHECK(chmod(sub, 0000) == 0);

    /* Scanning the unreadable directory itself fails with a clean error. */
    AtxListOptions lo;
    atx_list_options_init(&lo);
    AtxDirListing l;
    atx_error_clear(&err);
    CHECK(atx_dir_scan(sub, &lo, &l, &err) != 0);
    CHECK(err.code == ATX_ERR_PERM);
    CHECK(strstr(err.message, sub) != NULL);

    /* Search skips the unreadable subtree and still finds the sibling. */
    AtxSearchOptions so;
    atx_search_options_init(&so);
    so.backend = ATX_SEARCH_SCAN;
    so.root = root;
    so.pattern = "*.xyz";
    AtxSearch *s = NULL;
    atx_error_clear(&err);
    CHECK(atx_search_open(&s, &so, &err) == 0);
    size_t found = 0;
    if (s) {
        char *r = NULL;
        for (;;) {
            atx_error_clear(&err);
            int n = atx_search_next(s, &r, &err);
            CHECK(n >= 0);
            if (n <= 0) break;
            found++;
            free(r);
            r = NULL;
        }
        CHECK(!atx_search_canceled(s));
        atx_search_close(s);
    }
    CHECK(found == 1);
    CHECK(chmod(sub, 0755) == 0);
}

static int child_disk_full(const char *dir, const char *src) {
    signal(SIGXFSZ, SIG_IGN);
    struct rlimit rl;
    rl.rlim_cur = 65536;
    rl.rlim_max = 65536;
    if (setrlimit(RLIMIT_FSIZE, &rl) != 0) return 90;
    if (chdir(dir) != 0) return 91;

    size_t big = 128 * 1024;
    unsigned char *buf = malloc(big);
    if (!buf) return 92;
    memset(buf, 'Q', big);
    AtxError err;
    atx_error_clear(&err);
    char target[1024];
    snprintf(target, sizeof target, "%s/atomic.bin", dir);
    if (atx_write_file_atomic(target, buf, big, &err) == 0) {
        free(buf);
        return 1;
    }
    if (err.code != ATX_ERR_TOO_LARGE && err.code != ATX_ERR_IO) {
        free(buf);
        return 2;
    }
    if (err.message[0] == '\0' || strstr(err.message, target) == NULL) {
        free(buf);
        return 3;
    }
    free(buf);
    if (exists(target)) return 4;
    if (count_tmp(dir) != 0) return 5;

    char dst[1024];
    snprintf(dst, sizeof dst, "%s/copy.bin", dir);
    AtxCopyOptions co;
    atx_copy_options_init(&co);
    atx_error_clear(&err);
    if (atx_op_copy(src, dst, &co, NULL, &err) == 0) return 6;
    if (err.code != ATX_ERR_TOO_LARGE && err.code != ATX_ERR_IO) return 7;
    if (err.message[0] == '\0') return 8;
    if (exists(dst)) return 9;
    if (count_tmp(dir) != 0) return 10;
    return 0;
}

static void test_full_disk_simulation(const char *tmp) {
    char dir[600], src[700];
    snprintf(dir, sizeof dir, "%s/full", tmp);
    snprintf(src, sizeof src, "%s/full-src.bin", tmp);
    AtxError err;
    atx_error_clear(&err);
    CHECK(atx_mkdir_p(dir, &err) == 0);
    size_t len = 256 * 1024;
    unsigned char *buf = malloc(len);
    CHECK(buf != NULL);
    if (!buf) return;
    memset(buf, 'S', len);
    CHECK(put_file(src, buf, len) == 0);
    free(buf);

    fflush(stdout);
    pid_t pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        _exit(child_disk_full(dir, src));
    }
    if (pid > 0) {
        int st = 0;
        pid_t r = waitpid(pid, &st, 0);
        CHECK(r == pid);
        CHECK(WIFEXITED(st));
        CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0);
    }
    CHECK(exists(src));
    CHECK(count_tmp(dir) == 0);
}


static void test_destination_dir_symlink(const char *tmp) {
    char base[600], src[700], real[700], link[700], out[800];
    snprintf(base, sizeof base, "%s/dstlink", tmp);
    AtxError err;
    atx_error_clear(&err);
    CHECK(atx_mkdir_p(base, &err) == 0);
    snprintf(src, sizeof src, "%s/source.txt", base);
    CHECK(put_file(src, "linked\n", 7) == 0);
    snprintf(real, sizeof real, "%s/real", base);
    snprintf(link, sizeof link, "%s/link", base);
    CHECK(atx_mkdir_p(real, &err) == 0);
    CHECK(symlink(real, link) == 0);
    AtxCopyOptions co;
    atx_copy_options_init(&co);
    atx_error_clear(&err);
    CHECK(atx_op_copy(src, link, &co, NULL, &err) == 0);
    snprintf(out, sizeof out, "%s/source.txt", real);
    CHECK(exists(out));
    /* The symlink itself remains a symlink to the real directory. */
    struct stat st;
    CHECK(lstat(link, &st) == 0 && S_ISLNK(st.st_mode));
}

int main(void) {
    char tmpl[] = "/tmp/atex-m7-test-XXXXXX";
    char *tmp = mkdtemp(tmpl);
    if (!tmp) { perror("mkdtemp"); return 1; }
    test_large_dir(tmp);
    test_deep_tree(tmp);
    test_cancel_before_open(tmp);
    test_permissions(tmp);
    test_full_disk_simulation(tmp);
    test_destination_dir_symlink(tmp);
    rm_tree(tmp);
    printf("atex m7 hardening tests: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
