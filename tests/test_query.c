#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#include "core/error.h"
#include "core/paths.h"
#include "fs/scan.h"
#include "query/query.h"

#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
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

static void write_file(const char *path, const char *data) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        if (data) (void)!write(fd, data, strlen(data));
        close(fd);
    }
}

static void touch_path(const char *path) {
    write_file(path, "");
}

static double now_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (double)tv.tv_sec * 1000.0 + (double)tv.tv_usec / 1000.0;
}

static void test_matcher(void) {
    CHECK(atx_query_match_name("alpha.c", "*.c", false) == 1);
    CHECK(atx_query_match_name("alpha.c", "*.txt", false) == 0);
    CHECK(atx_query_match_name("alpha.c", "pha", false) == 1);
    CHECK(atx_query_match_name("ALPHA.C", "alpha", false) == 1);
    CHECK(atx_query_match_name("alpha.c", "ALPHA", false) == 0);
    CHECK(atx_query_match_name("alpha.c", "ALPHA", true) == 1);
    CHECK(atx_query_match_name("alpha.c", "?????.c", false) == 1);
    CHECK(atx_query_match_name("alpha.c", "a?pha.c", false) == 1);
    CHECK(atx_query_match_name("alpha.c", "[ab]*", false) == 1);
    CHECK(atx_query_match_name("alpha.c", "[!a]*", false) == 0);
    CHECK(atx_query_match_name("alpha.c", "[!z]*", false) == 1);
    CHECK(atx_query_match_name("alpha.c", "[A-Z]*", false) == 0);
    CHECK(atx_query_match_name("alpha.c", "[A-Z]*", true) == 1);
    CHECK(atx_query_match_name("a[b", "a[b", false) == 1);
    CHECK(atx_query_match_name("", "", false) == 1);
    CHECK(atx_query_match_name(NULL, "x", false) == 0);
    CHECK(atx_query_match_name("x", NULL, false) == 0);
    CHECK(atx_query_match_name("REPORT.md", "REPORT", false) == 1);
    CHECK(atx_query_match_name("report.md", "REPORT", false) == 0);
}

static void test_filter_listing(const char *root, const char *tmp) {
    char dir[600];
    snprintf(dir, sizeof dir, "%s/filter", tmp);
    CHECK(mkdir(dir, 0755) == 0);
    char p[800];
    snprintf(p, sizeof p, "%s/a.c", dir); touch_path(p);
    snprintf(p, sizeof p, "%s/b.txt", dir); touch_path(p);
    snprintf(p, sizeof p, "%s/c.c", dir); touch_path(p);
    snprintf(p, sizeof p, "%s/.hidden.c", dir); touch_path(p);
    (void)root;

    AtxListOptions opts;
    atx_list_options_init(&opts);
    opts.show_hidden = true;
    AtxDirListing listing;
    AtxError err;
    atx_error_clear(&err);
    CHECK(atx_dir_scan(dir, &opts, &listing, &err) == 0);
    CHECK(listing.count == 4);
    CHECK(atx_query_filter_listing(&listing, "*.c", false) == 3);
    CHECK(listing.count == 3);
    int got_a = 0, got_c = 0, got_hidden = 0;
    for (size_t i = 0; i < listing.count; i++) {
        if (strcmp(listing.entries[i].name, "a.c") == 0) got_a++;
        if (strcmp(listing.entries[i].name, "c.c") == 0) got_c++;
        if (strcmp(listing.entries[i].name, ".hidden.c") == 0) got_hidden++;
    }
    CHECK(got_a == 1 && got_c == 1 && got_hidden == 1);
    CHECK(atx_query_filter_listing(&listing, "", false) == 3);
    CHECK(atx_query_filter_listing(&listing, "nomatch", false) == 0);
    CHECK(listing.count == 0);
    atx_dir_listing_free(&listing);
    CHECK(atx_query_filter_listing(NULL, "x", false) == 0);
}

static void test_atfind_paths(const char *tmp) {
    char home[600], cac[600], envpath[700], want[800];
    snprintf(home, sizeof home, "%s/qhome", tmp);
    snprintf(cac, sizeof cac, "%s/qcache", tmp);
    CHECK(atx_mkdir_p(home, NULL) == 0);
    CHECK(atx_mkdir_p(cac, NULL) == 0);

    setenv("HOME", home, 1);
    unsetenv("ATFIND_INDEX");
    unsetenv("ATLAS_FIND_INDEX");
    unsetenv("ATLAS_CACHE_DIR");
    unsetenv("XDG_CACHE_HOME");

    AtxError err;
    atx_error_clear(&err);
    char *p = atx_atfind_index_path(NULL, &err);
    snprintf(want, sizeof want, "%s/.cache/atfind/index.bin", home);
    CHECK_STR(p, want);
    free(p);

    setenv("XDG_CACHE_HOME", cac, 1);
    p = atx_atfind_index_path(NULL, &err);
    snprintf(want, sizeof want, "%s/atfind/index.bin", cac);
    CHECK_STR(p, want);
    free(p);

    setenv("ATLAS_CACHE_DIR", cac, 1);
    p = atx_atfind_index_path(NULL, &err);
    CHECK_STR(p, want);
    free(p);

    snprintf(envpath, sizeof envpath, "%s/custom.bin", cac);
    setenv("ATLAS_FIND_INDEX", envpath, 1);
    p = atx_atfind_index_path(NULL, &err);
    CHECK_STR(p, envpath);
    free(p);

    snprintf(envpath, sizeof envpath, "%s/primary.bin", cac);
    setenv("ATFIND_INDEX", envpath, 1);
    p = atx_atfind_index_path(NULL, &err);
    CHECK_STR(p, envpath);
    free(p);

    char *present = (char *)0x1;
    CHECK(!atx_atfind_index_present(NULL, &present));
    CHECK(present == NULL);
    touch_path(envpath);
    present = NULL;
    CHECK(atx_atfind_index_present(NULL, &present));
    CHECK_STR(present, envpath);
    free(present);
    snprintf(envpath, sizeof envpath, "%s/dir-as-index", cac);
    CHECK(mkdir(envpath, 0755) == 0);
    setenv("ATFIND_INDEX", envpath, 1);
    CHECK(!atx_atfind_index_present(NULL, NULL));

    unsetenv("ATFIND_INDEX");
    unsetenv("ATLAS_FIND_INDEX");
    unsetenv("ATLAS_CACHE_DIR");
    setenv("XDG_CACHE_HOME", cac, 1);
}

static int collect_results(AtxSearch *s, char ***out, size_t *n,
                           AtxError *err) {
    *out = NULL;
    *n = 0;
    size_t cap = 0;
    for (;;) {
        char *p = NULL;
        int r = atx_search_next(s, &p, err);
        if (r < 0) return -1;
        if (r == 0) return 0;
        if (*n == cap) {
            size_t ncap = cap ? cap * 2 : 8;
            char **np = realloc(*out, ncap * sizeof *np);
            if (!np) {
                free(p);
                for (size_t i = 0; i < *n; i++) free((*out)[i]);
                free(*out);
                *out = NULL;
                *n = 0;
                atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
                return -1;
            }
            *out = np;
            cap = ncap;
        }
        (*out)[(*n)++] = p;
    }
}

static void free_results(char **v, size_t n) {
    for (size_t i = 0; i < n; i++) free(v[i]);
    free(v);
}

static int has_path(char **v, size_t n, const char *want) {
    for (size_t i = 0; i < n; i++) {
        if (strcmp(v[i], want) == 0) return 1;
    }
    return 0;
}

static void test_scan_search(const char *tmp) {
    char root[512];
    snprintf(root, sizeof root, "%s/tree", tmp);
    CHECK(atx_mkdir_p(root, NULL) == 0);
    char p[1400], sub[700], deep[1024];
    snprintf(p, sizeof p, "%s/alpha.c", root); touch_path(p);
    snprintf(p, sizeof p, "%s/readme.md", root); touch_path(p);
    snprintf(p, sizeof p, "%s/.secret.c", root); touch_path(p);
    snprintf(sub, sizeof sub, "%s/sub", root);
    CHECK(mkdir(sub, 0755) == 0);
    snprintf(p, sizeof p, "%s/beta.c", sub); touch_path(p);
    snprintf(p, sizeof p, "%s/.hidden.c", sub); touch_path(p);
    snprintf(deep, sizeof deep, "%s/deep", sub);
    CHECK(mkdir(deep, 0755) == 0);
    snprintf(p, sizeof p, "%s/gamma.c", deep); touch_path(p);
    snprintf(p, sizeof p, "%s/loop", sub);
    CHECK(symlink("..", p) == 0);

    AtxSearchOptions o;
    atx_search_options_init(&o);
    o.backend = ATX_SEARCH_SCAN;
    o.pattern = "*.c";
    o.root = root;
    AtxSearch *s = NULL;
    AtxError err;
    atx_error_clear(&err);
    CHECK(atx_search_open(&s, &o, &err) == 0);
    if (s) {
        CHECK(atx_search_source(s) == ATX_SEARCH_SOURCE_SCAN);
        char **res = NULL;
        size_t n = 0;
        CHECK(collect_results(s, &res, &n, &err) == 0);
        CHECK(n == 3);
        char want[1200];
        snprintf(want, sizeof want, "%s/alpha.c", root);
        CHECK(has_path(res, n, want));
        snprintf(want, sizeof want, "%s/beta.c", sub);
        CHECK(has_path(res, n, want));
        snprintf(want, sizeof want, "%s/gamma.c", deep);
        CHECK(has_path(res, n, want));
        free_results(res, n);
        CHECK(!atx_search_truncated(s));
        CHECK(!atx_search_canceled(s));
        CHECK(atx_search_count(s) == 3);
        CHECK_STR(atx_search_pattern(s), "*.c");
        CHECK_STR(atx_search_root(s), root);
        atx_search_close(s);
    }

    /* Hidden files included on request. */
    atx_error_clear(&err);
    s = NULL;
    o.hidden = true;
    CHECK(atx_search_open(&s, &o, &err) == 0);
    if (s) {
        char **res = NULL;
        size_t n = 0;
        CHECK(collect_results(s, &res, &n, &err) == 0);
        CHECK(n == 5);
        char want[1200];
        snprintf(want, sizeof want, "%s/.secret.c", root);
        CHECK(has_path(res, n, want));
        snprintf(want, sizeof want, "%s/.hidden.c", sub);
        CHECK(has_path(res, n, want));
        free_results(res, n);
        atx_search_close(s);
    }
    o.hidden = false;

    /* Bounded depth: only root children. */
    atx_error_clear(&err);
    s = NULL;
    o.max_depth = 1;
    CHECK(atx_search_open(&s, &o, &err) == 0);
    if (s) {
        char **res = NULL;
        size_t n = 0;
        CHECK(collect_results(s, &res, &n, &err) == 0);
        CHECK(n == 1);
        char want[1200];
        snprintf(want, sizeof want, "%s/alpha.c", root);
        CHECK(has_path(res, n, want));
        free_results(res, n);
        atx_search_close(s);
    }
    o.max_depth = 0;

    /* Limit and accurate truncation flag. */
    atx_error_clear(&err);
    s = NULL;
    o.limit = 1;
    CHECK(atx_search_open(&s, &o, &err) == 0);
    if (s) {
        char *one = NULL;
        CHECK(atx_search_next(s, &one, &err) == 1);
        CHECK(one != NULL);
        free(one);
        char *none = NULL;
        CHECK(atx_search_next(s, &none, &err) == 0);
        CHECK(none == NULL);
        CHECK(atx_search_truncated(s));
        CHECK(atx_search_count(s) == 1);
        atx_search_close(s);
    }
    o.limit = 3;
    atx_error_clear(&err);
    s = NULL;
    CHECK(atx_search_open(&s, &o, &err) == 0);
    if (s) {
        char **res = NULL;
        size_t n = 0;
        CHECK(collect_results(s, &res, &n, &err) == 0);
        CHECK(n == 3);
        CHECK(!atx_search_truncated(s));
        free_results(res, n);
        atx_search_close(s);
    }
    o.limit = 0;
}

static int cancel_flag = 0;

static bool cancel_cb(void *ud) {
    int *hits = ud;
    (*hits)++;
    return cancel_flag != 0;
}

static void test_cancel_and_errors(const char *tmp) {
    char root[600], missing[700], file[700];
    snprintf(root, sizeof root, "%s/cancel", tmp);
    CHECK(atx_mkdir_p(root, NULL) == 0);
    char p[800];
    for (int i = 0; i < 5; i++) {
        snprintf(p, sizeof p, "%s/f%d.c", root, i);
        touch_path(p);
    }
    snprintf(missing, sizeof missing, "%s/no-such-dir", tmp);
    snprintf(file, sizeof file, "%s/cancel-file", tmp);
    touch_path(file);

    AtxSearchOptions o;
    atx_search_options_init(&o);
    o.backend = ATX_SEARCH_SCAN;
    o.pattern = "*.c";
    o.root = root;
    int hits = 0;
    cancel_flag = 1;
    o.cancel = cancel_cb;
    o.cancel_ud = &hits;
    AtxSearch *s = NULL;
    AtxError err;
    atx_error_clear(&err);
    CHECK(atx_search_open(&s, &o, &err) == 0);
    if (s) {
        char *one = NULL;
        CHECK(atx_search_next(s, &one, &err) == 0);
        CHECK(one == NULL);
        CHECK(atx_search_canceled(s));
        CHECK(hits > 0);
        atx_search_close(s);
    }
    cancel_flag = 0;
    o.cancel = NULL;
    o.cancel_ud = NULL;

    s = NULL;
    atx_error_clear(&err);
    o.pattern = "";
    CHECK(atx_search_open(&s, &o, &err) != 0);
    CHECK(err.code == ATX_ERR_INVALID);
    o.pattern = "*.c";
    o.root = missing;
    atx_error_clear(&err);
    CHECK(atx_search_open(&s, &o, &err) != 0);
    CHECK(err.code == ATX_ERR_NOT_FOUND);
    o.root = file;
    atx_error_clear(&err);
    CHECK(atx_search_open(&s, &o, &err) != 0);
    CHECK(err.code == ATX_ERR_NOT_DIR);
    o.root = root;
    char *longpat = malloc(5000);
    CHECK(longpat != NULL);
    if (longpat) {
        memset(longpat, 'a', 4999);
        longpat[4999] = '\0';
        o.pattern = longpat;
        atx_error_clear(&err);
        CHECK(atx_search_open(&s, &o, &err) != 0);
        CHECK(err.code == ATX_ERR_TOO_LARGE);
        free(longpat);
        o.pattern = "*.c";
    }
    atx_error_clear(&err);
    CHECK(atx_search_open(NULL, &o, &err) != 0);
    CHECK(err.code == ATX_ERR_INVALID);
    CHECK(atx_search_open(&s, &o, &err) == 0);
    if (s) {
        atx_error_clear(&err);
        CHECK(atx_search_next(NULL, NULL, &err) != 0);
        CHECK(err.code == ATX_ERR_INVALID);
        atx_error_clear(&err);
        CHECK(atx_search_next(s, NULL, &err) != 0);
        CHECK(err.code == ATX_ERR_INVALID);
        atx_search_close(s);
    }
    atx_search_close(NULL);
    CHECK(atx_search_source(NULL) == ATX_SEARCH_SOURCE_SCAN);
    CHECK(!atx_search_truncated(NULL));
    CHECK(!atx_search_canceled(NULL));
    CHECK(atx_search_count(NULL) == 0);
    CHECK_STR(atx_search_root(NULL), "");
    CHECK_STR(atx_search_pattern(NULL), "");
}

static void write_script(const char *path, const char *body) {
    write_file(path, body);
    CHECK(chmod(path, 0755) == 0);
}

static void test_atfind_bridge(const char *tmp) {
    char root[600], bin[600], script[700], index[700], oldpath[2048];
    snprintf(root, sizeof root, "%s/bridgetree", tmp);
    snprintf(bin, sizeof bin, "%s/fakebin", tmp);
    snprintf(script, sizeof script, "%s/atfind", bin);
    snprintf(index, sizeof index, "%s/fake-index.bin", tmp);
    CHECK(atx_mkdir_p(root, NULL) == 0);
    CHECK(atx_mkdir_p(bin, NULL) == 0);
    touch_path(index);
    const char *orig = getenv("PATH");
    snprintf(oldpath, sizeof oldpath, "%s", orig ? orig : "");
    char newpath[4096];
    snprintf(newpath, sizeof newpath, "%s:%s", bin, oldpath);
    setenv("PATH", newpath, 1);
    setenv("ATFIND_INDEX", index, 1);

    /* Fake atfind streams NUL-separated paths, parsing --in from args. */
    write_script(script,
        "#!/bin/sh\n"
        "root=\".\"\n"
        "prev=\"\"\n"
        "for a in \"$@\"; do\n"
        "  if [ \"$prev\" = \"--in\" ]; then root=\"$a\"; fi\n"
        "  prev=\"$a\"\n"
        "done\n"
        "printf '%s\\0' \"$root/one.c\" \"$root/.hidden.c\" \"$root/sub/two.c\"\n"
        "exit 0\n");

    AtxSearchOptions o;
    atx_search_options_init(&o);
    o.pattern = "*.c";
    o.root = root;
    AtxSearch *s = NULL;
    AtxError err;
    atx_error_clear(&err);
    CHECK(atx_search_open(&s, &o, &err) == 0);
    if (s) {
        CHECK(atx_search_source(s) == ATX_SEARCH_SOURCE_ATFIND);
        char **res = NULL;
        size_t n = 0;
        CHECK(collect_results(s, &res, &n, &err) == 0);
        CHECK(n == 2);
        char want[900];
        snprintf(want, sizeof want, "%s/one.c", root);
        CHECK(has_path(res, n, want));
        snprintf(want, sizeof want, "%s/sub/two.c", root);
        CHECK(has_path(res, n, want));
        snprintf(want, sizeof want, "%s/.hidden.c", root);
        CHECK(!has_path(res, n, want));
        free_results(res, n);
        CHECK(atx_search_count(s) == 2);
        CHECK(!atx_search_truncated(s));
        atx_search_close(s);
    }

    /* Hidden included and limit/truncation across hidden entries. */
    atx_error_clear(&err);
    s = NULL;
    o.hidden = true;
    o.limit = 1;
    CHECK(atx_search_open(&s, &o, &err) == 0);
    if (s) {
        char **res = NULL;
        size_t n = 0;
        CHECK(collect_results(s, &res, &n, &err) == 0);
        CHECK(n == 1);
        free_results(res, n);
        CHECK(atx_search_truncated(s));
        atx_search_close(s);
    }
    o.hidden = false;
    o.limit = 0;

    /* A failing atfind degrades to the direct scan with zero prior results. */
    write_script(script,
        "#!/bin/sh\n"
        "echo 'broken index' >&2\n"
        "exit 1\n");
    atx_error_clear(&err);
    s = NULL;
    CHECK(atx_search_open(&s, &o, &err) == 0);
    if (s) {
        char **res = NULL;
        size_t n = 0;
        CHECK(collect_results(s, &res, &n, &err) == 0);
        CHECK(n == 0); /* bridgetree itself has no .c files */
        CHECK(atx_search_source(s) == ATX_SEARCH_SOURCE_SCAN);
        free_results(res, n);
        atx_search_close(s);
    }

    /* Missing binary also degrades to scan. */
    char emptybin[700];
    snprintf(emptybin, sizeof emptybin, "%s/emptybin", tmp);
    CHECK(atx_mkdir_p(emptybin, NULL) == 0);
    setenv("PATH", emptybin, 1);
    atx_error_clear(&err);
    s = NULL;
    CHECK(atx_search_open(&s, &o, &err) == 0);
    if (s) {
        CHECK(atx_search_source(s) == ATX_SEARCH_SOURCE_SCAN);
        atx_search_close(s);
    }

    /* Explicit --scan never spawns atfind. */
    setenv("PATH", newpath, 1);
    write_script(script, "#!/bin/sh\nexit 0\n");
    atx_error_clear(&err);
    s = NULL;
    o.backend = ATX_SEARCH_SCAN;
    CHECK(atx_search_open(&s, &o, &err) == 0);
    if (s) {
        CHECK(atx_search_source(s) == ATX_SEARCH_SOURCE_SCAN);
        atx_search_close(s);
    }
    o.backend = ATX_SEARCH_AUTO;

    /* Early close terminates a slow child promptly (no hang/leak). */
    write_script(script, "#!/bin/sh\nexec sleep 30\n");
    atx_error_clear(&err);
    s = NULL;
    CHECK(atx_search_open(&s, &o, &err) == 0);
    if (s) {
        double t0 = now_ms();
        atx_search_close(s);
        double elapsed = now_ms() - t0;
        CHECK(elapsed < 1500.0);
    }

    setenv("PATH", oldpath, 1);
    unsetenv("ATFIND_INDEX");
}

int main(int argc, char **argv) {
    const char *base = argc > 1 ? argv[1] : NULL;
    char tmpl[] = "/tmp/atex-query-test-XXXXXX";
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
    test_matcher();
    test_filter_listing(NULL, tmp);
    test_atfind_paths(tmp);
    test_scan_search(tmp);
    test_cancel_and_errors(tmp);
    test_atfind_bridge(tmp);
    if (own) rm_tree(tmp);
    else free(tmp);

    printf("atex query tests: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
