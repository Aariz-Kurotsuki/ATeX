#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#include "core/config.h"
#include "core/error.h"
#include "core/json.h"
#include "core/paths.h"
#include "fs/entry.h"
#include "fs/scan.h"

#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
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

static int rm_cb(const char *path, const struct stat *st, int flag, struct FTW *ftw) {
    (void)st; (void)flag; (void)ftw;
    return remove(path);
}

static void rm_tree(const char *path) {
    if (path && path[0]) (void)nftw(path, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
}

static void touch_file(const char *dir, const char *name, const char *data, mode_t mode) {
    AtxError err;
    atx_error_clear(&err);
    char *p = atx_path_join(dir, name, &err);
    if (!p) { failures++; return; }
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, mode);
    if (fd >= 0) {
        if (data) (void)!write(fd, data, strlen(data));
        close(fd);
        (void)chmod(p, mode);
    }
    free(p);
}

static void test_json(void) {
    AtxError err;
    atx_error_clear(&err);
    char *q;
    q = atx_json_quote("plain", &err); CHECK_STR(q, "\"plain\""); free(q);
    q = atx_json_quote("a\"b\\c", &err); CHECK_STR(q, "\"a\\\"b\\\\c\""); free(q);
    q = atx_json_quote("line\n\t\x01", &err);
    CHECK_STR(q, "\"line\\n\\t\\u0001\""); free(q);
    q = atx_json_quote("\xEF\xBF\xBD", &err);
    CHECK_STR(q, "\"\xEF\xBF\xBD\""); free(q);
    /* Invalid byte is replaced with U+FFFD, keeping valid JSON/UTF-8. */
    q = atx_json_quote("bad\xFFname", &err);
    CHECK_STR(q, "\"bad\xEF\xBF\xBDname\""); free(q);
    /* Truncated multi-byte sequence. */
    q = atx_json_quote("\xE2\x82", &err);
    CHECK_STR(q, "\"\xEF\xBF\xBD\xEF\xBF\xBD\""); free(q);
    q = atx_json_quote("", &err); CHECK_STR(q, "\"\""); free(q);
}

static void test_natural_sort(const char *tmp) {
    char dir[512];
    snprintf(dir, sizeof dir, "%s/sortdir", tmp);
    AtxError err;
    atx_error_clear(&err);
    CHECK(atx_mkdir_p(dir, &err) == 0);
    touch_file(dir, "file10", "x", 0644);
    touch_file(dir, "file2", "xx", 0644);
    touch_file(dir, "File1", "xxx", 0644);
    touch_file(dir, "alpha", "x", 0644);
    touch_file(dir, "BETA", "x", 0644);
    touch_file(dir, ".hidden", "x", 0644);
    char sub[600];
    snprintf(sub, sizeof sub, "%s/zsub", dir);
    CHECK(mkdir(sub, 0755) == 0);
    char sub2[600];
    snprintf(sub2, sizeof sub2, "%s/asub", dir);
    CHECK(mkdir(sub2, 0755) == 0);
    char longname[251];
    memset(longname, 'n', sizeof longname - 1);
    longname[sizeof longname - 1] = '\0';
    touch_file(dir, longname, "x", 0644);
    /* Odd names: spaces, newline, quote, invalid UTF-8. */
    touch_file(dir, "has space", "x", 0644);
    touch_file(dir, "line\nbreak", "x", 0644);
    touch_file(dir, "quo\"te", "x", 0644);
    touch_file(dir, "bad\xFF""byte", "x", 0644);

    AtxListOptions opts;
    atx_list_options_init(&opts);
    AtxDirListing l;
    CHECK(atx_dir_scan(dir, &opts, &l, &err) == 0);
    CHECK(l.complete);
    CHECK(l.count == 12); /* all except .hidden: 2 dirs + 10 files */
    /* dirs first, natural case-insensitive order */
    CHECK_STR(l.entries[0].name, "asub");
    CHECK_STR(l.entries[1].name, "zsub");
    CHECK(l.entries[0].kind == ATX_KIND_DIR);
    CHECK(l.entries[2].kind == ATX_KIND_FILE);
    CHECK_STR(l.entries[2].name, "alpha");
    CHECK_STR(l.entries[3].name, "bad\xFF""byte");
    CHECK_STR(l.entries[4].name, "BETA");
    CHECK_STR(l.entries[5].name, "File1");
    CHECK_STR(l.entries[6].name, "file2");
    CHECK_STR(l.entries[7].name, "file10");
    /* No stat data until requested (scan stage is lazy). */
    int loaded = 0;
    for (size_t i = 0; i < l.count; i++) loaded += l.entries[i].stat_loaded ? 1 : 0;
    CHECK(loaded == 0);

    /* Metadata lazy load works even for invalid-UTF-8 names. */
    for (size_t i = 0; i < l.count; i++) {
        if (strcmp(l.entries[i].name, "bad\xFF""byte") == 0) {
            CHECK(atx_entry_ensure_stat(&l, &l.entries[i]) == 0);
            CHECK(l.entries[i].stat_ok);
            CHECK(l.entries[i].size == 1);
            CHECK((l.entries[i].mode & 07777) == 0644);
        }
    }
    CHECK(atx_dir_listing_load_stats(&l) == 0);
    CHECK(l.stat_failures == 0);
    for (size_t i = 0; i < l.count; i++) CHECK(l.entries[i].stat_ok);

    /* Hidden entries included when requested. */
    atx_list_options_init(&opts);
    opts.show_hidden = true;
    opts.dirs_first = false;
    AtxDirListing l2;
    CHECK(atx_dir_scan(dir, &opts, &l2, &err) == 0);
    CHECK(l2.count == 13);
    CHECK(l2.entries[0].name[0] == '.');
    CHECK_STR(l2.entries[0].name, ".hidden");
    CHECK(l2.entries[0].hidden);
    atx_dir_listing_free(&l2);

    /* Sort by size descending, no dirs-first. */
    atx_list_options_init(&opts);
    opts.sort_key = ATX_SORT_SIZE;
    opts.sort_descending = true;
    opts.dirs_first = false;
    CHECK(atx_dir_listing_sort(&l, &opts, &err) == 0);
    /* Files sort largest first: File1 (3 bytes), file2 (2), rest (1). */
    size_t first_file = 0;
    while (first_file < l.count && l.entries[first_file].kind == ATX_KIND_DIR)
        first_file++;
    CHECK(first_file < l.count && l.count - first_file >= 2);
    if (first_file + 1 < l.count) {
        CHECK(l.entries[first_file].kind == ATX_KIND_FILE);
        CHECK_STR(l.entries[first_file].name, "File1"); /* 3 bytes */
        CHECK_STR(l.entries[first_file + 1].name, "file2"); /* 2 bytes */
        CHECK(l.entries[first_file].size == 3);
        CHECK(l.entries[first_file + 1].size == 2);
    }

    /* Sort by modified, ascending: oldest first; all mtimes similar. */
    atx_list_options_init(&opts);
    opts.sort_key = ATX_SORT_MODIFIED;
    CHECK(atx_dir_listing_sort(&l, &opts, &err) == 0);
    CHECK(l.count == 12);

    /* Sort by type: directories first, then files ordered by extension. */
    atx_list_options_init(&opts);
    opts.sort_key = ATX_SORT_TYPE;
    CHECK(atx_dir_listing_sort(&l, &opts, &err) == 0);
    CHECK(l.entries[0].kind == ATX_KIND_DIR);
    CHECK(l.entries[1].kind == ATX_KIND_DIR);

    /* Missing path: clear error, no crash. */
    AtxDirListing bad;
    CHECK(atx_dir_scan("/no/such/atex/dir", &opts, &bad, &err) != 0);
    CHECK(err.code == ATX_ERR_NOT_FOUND);
    CHECK(bad.entries == NULL);
    /* Path is a file not a directory. */
    char *fp = atx_path_join(dir, "alpha", &err);
    CHECK(fp != NULL);
    if (fp) {
        CHECK(atx_dir_scan(fp, &opts, &bad, &err) != 0);
        CHECK(err.code == ATX_ERR_NOT_DIR);
        free(fp);
    }

    atx_dir_listing_free(&l);
}

/* Simulate a DT_UNKNOWN entry: replace the scanned kind with unknown and let
 * the lazy kind resolver stat it. */
static void test_unknown_kind_fallback(const char *tmp) {
    char dir[512];
    snprintf(dir, sizeof dir, "%s/unk", tmp);
    AtxError err;
    atx_error_clear(&err);
    CHECK(atx_mkdir_p(dir, &err) == 0);
    touch_file(dir, "regular", "abc", 0644);
    char sub[600];
    snprintf(sub, sizeof sub, "%s/subdir", dir);
    CHECK(mkdir(sub, 0755) == 0);
    char linkp[600];
    snprintf(linkp, sizeof linkp, "%s/link", dir);
    CHECK(symlink(sub, linkp) == 0);

    AtxListOptions opts;
    atx_list_options_init(&opts);
    AtxDirListing l;
    CHECK(atx_dir_scan(dir, &opts, &l, &err) == 0);
    for (size_t i = 0; i < l.count; i++) {
        l.entries[i].kind = ATX_KIND_UNKNOWN;
        l.entries[i].kind_known = false;
        l.entries[i].stat_loaded = false;
        l.entries[i].stat_ok = false;
    }
    for (size_t i = 0; i < l.count; i++) {
        AtxEntryKind k = (AtxEntryKind)atx_entry_ensure_kind(&l, &l.entries[i]);
        CHECK(k != ATX_KIND_UNKNOWN);
        if (strcmp(l.entries[i].name, "regular") == 0) CHECK(k == ATX_KIND_FILE);
        if (strcmp(l.entries[i].name, "subdir") == 0) CHECK(k == ATX_KIND_DIR);
        if (strcmp(l.entries[i].name, "link") == 0) CHECK(k == ATX_KIND_SYMLINK);
    }
    atx_dir_listing_free(&l);
}

static void test_symlinks_and_readlink(const char *tmp) {
    char dir[512];
    snprintf(dir, sizeof dir, "%s/links", tmp);
    AtxError err;
    atx_error_clear(&err);
    CHECK(atx_mkdir_p(dir, &err) == 0);
    char target[600], linkp[600], broken[600];
    snprintf(target, sizeof target, "%s/target.txt", dir);
    snprintf(linkp, sizeof linkp, "%s/good", dir);
    snprintf(broken, sizeof broken, "%s/broken", dir);
    touch_file(dir, "target.txt", "hello", 0644);
    CHECK(symlink("target.txt", linkp) == 0);
    CHECK(symlink("missing-target", broken) == 0);

    AtxListOptions opts;
    atx_list_options_init(&opts);
    AtxDirListing l;
    CHECK(atx_dir_scan(dir, &opts, &l, &err) == 0);
    CHECK(atx_dir_listing_load_stats(&l) == 0);
    int good = 0, brk = 0;
    for (size_t i = 0; i < l.count; i++) {
        AtxEntry *e = &l.entries[i];
        if (strcmp(e->name, "good") == 0) {
            good++;
            CHECK(e->kind == ATX_KIND_SYMLINK);
            /* lstat metadata describes the link itself, not the target. */
            CHECK(e->size == strlen("target.txt"));
            CHECK(!S_ISDIR(e->mode));
            char *t = atx_entry_readlink(&l, e, &err);
            CHECK_STR(t, "target.txt");
            free(t);
        }
        if (strcmp(e->name, "broken") == 0) {
            brk++;
            CHECK(e->kind == ATX_KIND_SYMLINK);
            char *t = atx_entry_readlink(&l, e, &err);
            CHECK_STR(t, "missing-target");
            free(t);
        }
    }
    CHECK(good == 1 && brk == 1);
    atx_dir_listing_free(&l);

    /* stat_path on symlink reports link, not target. */
    AtxEntry e;
    CHECK(atx_stat_path(linkp, &e, &err) == 0);
    CHECK(e.kind == ATX_KIND_SYMLINK);
    atx_entry_clear(&e);
    CHECK(atx_stat_path("/no/such/atex/path", &e, &err) != 0);
    CHECK(err.code == ATX_ERR_NOT_FOUND);
    /* readlink on non-symlink errors cleanly. */
    CHECK(atx_stat_path(target, &e, &err) == 0);
    char *t = atx_entry_readlink(&l, &e, &err);
    CHECK(t == NULL);
    CHECK(err.code == ATX_ERR_INVALID);
    atx_entry_clear(&e);
}

/* Exercise the parallel metadata path (>= 256 entries) and ensure one
 * vanished entry is counted as a failure without affecting the others. */
static void test_parallel_stats(const char *tmp) {
    char dir[512], p[700];
    snprintf(dir, sizeof dir, "%s/parstats", tmp);
    AtxError err;
    atx_error_clear(&err);
    CHECK(atx_mkdir_p(dir, &err) == 0);
    enum { N = 300 };
    for (int i = 0; i < N; i++) {
        char name[32];
        snprintf(name, sizeof name, "f%03d", i);
        char data[16];
        int n = snprintf(data, sizeof data, "%d", i % 9);
        (void)n;
        touch_file(dir, name, data, 0644);
    }
    char gone[700];
    snprintf(gone, sizeof gone, "%s/f123", dir);

    AtxListOptions opts;
    atx_list_options_init(&opts);
    AtxDirListing l;
    CHECK(atx_dir_scan(dir, &opts, &l, &err) == 0);
    CHECK(l.count == N);
    CHECK(unlink(gone) == 0);
    CHECK(atx_dir_listing_load_stats(&l) == 0);
    int ok = 0, failed = 0, badsize = 0;
    for (size_t i = 0; i < l.count; i++) {
        AtxEntry *e = &l.entries[i];
        if (strcmp(e->name, "f123") == 0) {
            CHECK(e->stat_loaded && !e->stat_ok);
            failed++;
            continue;
        }
        if (!e->stat_loaded || !e->stat_ok) {
            failed++;
            continue;
        }
        ok++;
        int idx = atoi(e->name + 1);
        char want[16];
        int n = snprintf(want, sizeof want, "%d", idx % 9);
        if (e->size != (uint64_t)n) badsize++;
    }
    CHECK(ok == N - 1);
    CHECK(failed == 1);
    CHECK(badsize == 0);
    CHECK(l.stat_failures == 1);
    atx_dir_listing_free(&l);
    (void)p;
}

static void test_entry_metadata(void) {
    char buf[64];
    atx_format_size(0, buf, sizeof buf);
    CHECK_STR(buf, "0 B");
    atx_format_size(999, buf, sizeof buf);
    CHECK_STR(buf, "999 B");
    atx_format_size(1024, buf, sizeof buf);
    CHECK_STR(buf, "1.0 KB");
    atx_format_size(1536, buf, sizeof buf);
    CHECK_STR(buf, "1.5 KB");
    atx_format_size((uint64_t)5 * 1024 * 1024, buf, sizeof buf);
    CHECK_STR(buf, "5.0 MB");
    atx_format_size((uint64_t)3 * 1024 * 1024 * 1024, buf, sizeof buf);
    CHECK_STR(buf, "3.0 GB");
    atx_format_size((uint64_t)1024 * 1024 * 1024 * 1024, buf, sizeof buf);
    CHECK_STR(buf, "1.0 TB");

    atx_entry_type_label("Photos", ATX_KIND_DIR, true, buf, sizeof buf);
    CHECK_STR(buf, "File folder");
    atx_entry_type_label("archive.tar.gz", ATX_KIND_FILE, true, buf,
                         sizeof buf);
    CHECK_STR(buf, "GZ archive");
    atx_entry_type_label("shot.png", ATX_KIND_FILE, true, buf, sizeof buf);
    CHECK_STR(buf, "PNG image");
    atx_entry_type_label("code.rs", ATX_KIND_FILE, true, buf, sizeof buf);
    CHECK_STR(buf, "RS file");
    atx_entry_type_label("link", ATX_KIND_SYMLINK, true, buf, sizeof buf);
    CHECK_STR(buf, "Symbolic link");
    CHECK_STR(atx_entry_icon_name("a.zip", ATX_KIND_FILE, true),
              "package-x-generic");
    CHECK_STR(atx_entry_icon_name("a.png", ATX_KIND_FILE, true),
              "image-x-generic");
    CHECK_STR(atx_entry_icon_name("x", ATX_KIND_DIR, true), "folder");
    CHECK(atx_entry_is_image_name("photo.PNG"));
    CHECK(atx_entry_is_image_name("pic.jpeg"));
    CHECK(atx_entry_is_image_name("icon.svg"));
    CHECK(!atx_entry_is_image_name("archive.tar.gz"));
    CHECK(!atx_entry_is_image_name("readme"));
    CHECK(!atx_entry_is_image_name(NULL));
}

int main(int argc, char **argv) {
    const char *base = argc > 1 ? argv[1] : NULL;
    char tmpl[] = "/tmp/atex-fs-test-XXXXXX";
    char *tmp;
    if (base) {
        tmp = strdup(base);
        if (!tmp) return 1;
        AtxError err;
        atx_error_clear(&err);
        if (atx_mkdir_p(tmp, &err) != 0) return 1;
    } else {
        tmp = mkdtemp(tmpl);
        if (!tmp) { perror("mkdtemp"); return 1; }
    }
    test_json();
    test_natural_sort(tmp);
    test_unknown_kind_fallback(tmp);
    test_symlinks_and_readlink(tmp);
    test_parallel_stats(tmp);
    test_entry_metadata();

    if (!base) rm_tree(tmp);
    else free(tmp);

    printf("atex fs tests: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
