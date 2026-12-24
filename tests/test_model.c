#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#include "core/error.h"
#include "core/paths.h"
#include "model/nav.h"
#include "model/places.h"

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

static int rm_cb(const char *path, const struct stat *st, int flag, struct FTW *ftw) {
    (void)st; (void)flag; (void)ftw;
    return remove(path);
}

static void rm_tree(const char *path) {
    if (path && path[0]) (void)nftw(path, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
}

static void make_file(const char *path, const char *content) {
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

static const AtxPlace *find_place(const AtxPlaces *p, const char *path) {
    for (size_t i = 0; i < p->count; i++) {
        if (strcmp(p->items[i].path, path) == 0) return &p->items[i];
    }
    return NULL;
}

static void test_places(const char *tmp) {
    char home[512], cfg[512], data[512], path[600], file[700];
    snprintf(home, sizeof home, "%s/places-home", tmp);
    snprintf(cfg, sizeof cfg, "%s/places-cfg", tmp);
    snprintf(data, sizeof data, "%s/places-data", tmp);
    AtxError err;
    atx_error_clear(&err);
    CHECK(atx_mkdir_p(home, &err) == 0);
    CHECK(atx_mkdir_p(cfg, &err) == 0);
    CHECK(atx_mkdir_p(data, &err) == 0);

    /* Create custom XDG dirs and user-dirs.dirs including invalid lines. */
    snprintf(path, sizeof path, "%s/MyDocs", home);
    CHECK(mkdir(path, 0755) == 0);
    snprintf(path, sizeof path, "%s/MyMusic", home);
    CHECK(mkdir(path, 0755) == 0);
    snprintf(file, sizeof file, "%s/user-dirs.dirs", cfg);
    make_file(file,
        "# comment\n"
        "XDG_DOCUMENTS_DIR=\"$HOME/MyDocs\"\n"
        "XDG_MUSIC_DIR=\"$HOME/MyMusic\"\n"
        "XDG_DOWNLOAD_DIR=\"$HOME/DoesNotExist\"\n"
        "XDG_DESKTOP_DIR=\"relative/ignored\"\n"
        "XDG_VIDEOS_DIR=\"$OTHER/ignored\"\n"
        "not a valid line\n"
        "XDG_PICTURES_DIR=\"/tmp\"\n");

    /* Bookmarks file with URI-escaped path, label, non-file URI, bad URI. */
    snprintf(path, sizeof path, "%s/my docs", home);
    CHECK(mkdir(path, 0755) == 0);
    snprintf(file, sizeof file, "%s/gtk-3.0/bookmarks", cfg);
    make_file(file,
        "file:///tmp\n"
        "file://%s/MyDocs%20Space My Docs Label\n"
        "file://%s/MyDocs\n"
        "smb://server/share Remote\n"
        "http://example.com Web\n"
        "%s/MyDocs bare-path\n"
        "file:///tmp/\n");
    /* Adjust: create a directory with space for the encoded bookmark. */
    {
        char sp[600];
        snprintf(sp, sizeof sp, "%s/MyDocs Space", home);
        CHECK(mkdir(sp, 0755) == 0);
    }
    /* Replace bookmark line with the encoded space path. */
    {
        char content[2048];
        snprintf(content, sizeof content,
            "file:///tmp\n"
            "file://%s/MyDocs%%20Space My Docs Label\n"
            "file://%s/MyDocs\n"
            "smb://server/share Remote\n"
            "http://example.com Web\n"
            "%s/MyDocs bare-path\n"
            "file:///tmp/%%00evil Bad\n"
            "file:///tmp/\n", home, home, home);
        make_file(file, content);
    }

    setenv("HOME", home, 1);
    setenv("XDG_CONFIG_HOME", cfg, 1);
    setenv("XDG_DATA_HOME", data, 1);
    setenv("XDG_CACHE_HOME", data, 1);
    unsetenv("ATLAS_CACHE_DIR");

    AtxDirs dirs;
    CHECK(atx_dirs_init(&dirs, &err) == 0);
    AtxPlaces places;
    CHECK(atx_places_build(&dirs, &places, &err) == 0);
    CHECK(err.code == ATX_OK);
    CHECK(places.count >= 5);

    const AtxPlace *p;
    p = find_place(&places, home);
    CHECK(p != NULL && p->kind == ATX_PLACE_HOME);
    if (p) CHECK_STR(p->label, "Home");

    snprintf(path, sizeof path, "%s/MyDocs", home);
    p = find_place(&places, path);
    CHECK(p != NULL && p->kind == ATX_PLACE_XDG);
    if (p) CHECK_STR(p->label, "Documents");

    snprintf(path, sizeof path, "%s/MyMusic", home);
    p = find_place(&places, path);
    CHECK(p != NULL && p->kind == ATX_PLACE_XDG);

    snprintf(path, sizeof path, "%s/DoesNotExist", home);
    CHECK(find_place(&places, path) == NULL);

    p = find_place(&places, "/");
    CHECK(p != NULL && p->kind == ATX_PLACE_ROOT);

    snprintf(path, sizeof path, "%s/Trash", data);
    p = find_place(&places, path);
    CHECK(p != NULL && p->kind == ATX_PLACE_TRASH);

    snprintf(path, sizeof path, "%s/MyDocs Space", home);
    p = find_place(&places, path);
    CHECK(p != NULL && p->kind == ATX_PLACE_BOOKMARK);
    if (p) CHECK_STR(p->label, "My Docs Label");

    p = find_place(&places, "/tmp");
    CHECK(p != NULL);
    if (p) CHECK(p->kind != ATX_PLACE_MOUNT || strcmp(p->path, "/tmp") == 0);
    /* Non-file bookmark wasn't included. */
    for (size_t i = 0; i < places.count; i++) {
        CHECK(strncmp(places.items[i].path, "smb:", 4) != 0);
        CHECK(strncmp(places.items[i].path, "http:", 5) != 0);
    }
    /* No duplicate paths. */
    for (size_t i = 0; i < places.count; i++)
        for (size_t j = i + 1; j < places.count; j++)
            CHECK(strcmp(places.items[i].path, places.items[j].path) != 0);

    atx_places_free(&places);

    /* Error paths: null args, missing optional files tolerated. */
    CHECK(atx_places_build(NULL, &places, &err) != 0);
    CHECK(err.code == ATX_ERR_INVALID);
    CHECK(atx_places_build(&dirs, NULL, &err) != 0);
    CHECK(err.code == ATX_ERR_INVALID);
    /* Remove optional config files and rebuild: still succeeds. */
    rm_tree(cfg);
    CHECK(atx_mkdir_p(cfg, &err) == 0);
    CHECK(atx_places_build(&dirs, &places, &err) == 0);
    CHECK(find_place(&places, "/") != NULL);
    CHECK(find_place(&places, home) != NULL);
    atx_places_free(&places);
    atx_dirs_free(&dirs);
}

static void test_nav(void) {
    AtxError err;
    atx_error_clear(&err);
    AtxNav nav;
    atx_nav_init(&nav, "/home/u");

    CHECK(!atx_nav_can_back(&nav));
    CHECK(!atx_nav_can_forward(&nav));
    CHECK(atx_nav_back(&nav, &err) == 0);
    CHECK(atx_nav_forward(&nav, &err) == 0);
    CHECK(atx_nav_up(&nav, &err) != 0);
    CHECK(err.code == ATX_ERR_INVALID);
    atx_error_clear(&err);

    CHECK(atx_nav_go(&nav, "/home/u/docs/", &err) == 0);
    CHECK_STR(nav.current, "/home/u/docs");
    CHECK(atx_nav_go(&nav, "/home/u/docs", &err) == 0); /* same path no-op */
    CHECK(nav.back_count == 0);

    CHECK(atx_nav_go(&nav, "~/pics/../music", &err) == 0);
    CHECK_STR(nav.current, "/home/u/music");
    CHECK(atx_nav_can_back(&nav));
    CHECK(atx_nav_back(&nav, &err) == 1);
    CHECK_STR(nav.current, "/home/u/docs");
    CHECK(atx_nav_can_forward(&nav));
    CHECK(atx_nav_forward(&nav, &err) == 1);
    CHECK_STR(nav.current, "/home/u/music");
    CHECK(!atx_nav_can_forward(&nav));

    /* Relative path resolves against current directory. */
    CHECK(atx_nav_go(&nav, "sub/./x", &err) == 0);
    CHECK_STR(nav.current, "/home/u/music/sub/x");
    /* Back then navigating somewhere new clears forward history. */
    CHECK(atx_nav_back(&nav, &err) == 1);
    CHECK_STR(nav.current, "/home/u/music");
    CHECK(atx_nav_can_forward(&nav));
    CHECK(atx_nav_go(&nav, "/tmp", &err) == 0);
    CHECK(!atx_nav_can_forward(&nav));

    /* Up from /tmp -> /, then up at root is a no-op. */
    CHECK(atx_nav_up(&nav, &err) == 1);
    CHECK_STR(nav.current, "/");
    CHECK(atx_nav_up(&nav, &err) == 0);
    CHECK_STR(nav.current, "/");
    CHECK(atx_nav_back(&nav, &err) == 1);
    CHECK_STR(nav.current, "/tmp");

    /* Invalid inputs do not mutate state. */
    CHECK(atx_nav_go(&nav, "", &err) != 0);
    CHECK(err.code == ATX_ERR_INVALID);
    CHECK(atx_nav_go(&nav, NULL, &err) != 0);
    CHECK_STR(nav.current, "/tmp");

    /* History limit: navigate limit+10 unique dirs, oldest dropped. */
    AtxNav nav2;
    atx_nav_init(&nav2, NULL);
    CHECK(atx_nav_go(&nav2, "/base", &err) == 0);
    char p[64];
    for (int i = 0; i < ATX_NAV_HISTORY_LIMIT + 10; i++) {
        snprintf(p, sizeof p, "/base/d%d", i);
        CHECK(atx_nav_go(&nav2, p, &err) == 0);
    }
    CHECK(nav2.back_count == ATX_NAV_HISTORY_LIMIT);
    CHECK_STR(nav2.back[0], "/base/d9");
    atx_nav_free(&nav2);
    atx_nav_free(&nav);

    /* Error handling surfaces cleanly and nav is reusable after a failure. */
    AtxNav nav3;
    atx_nav_init(&nav3, NULL);
    atx_error_clear(&err);
    CHECK(atx_nav_go(&nav3, "relative", &err) == 0); /* resolved against cwd */
    CHECK(nav3.current && nav3.current[0] == '/');
    atx_nav_free(&nav3);
}

static void test_breadcrumbs(void) {
    AtxError err;
    atx_error_clear(&err);
    AtxBreadcrumb b;

    CHECK(atx_breadcrumb_build("/", &b, &err) == 0);
    CHECK(b.count == 1);
    CHECK_STR(b.items[0].label, "/");
    CHECK_STR(b.items[0].path, "/");
    atx_breadcrumb_free(&b);

    CHECK(atx_breadcrumb_build("/a/b/c/", &b, &err) == 0);
    CHECK(b.count == 4);
    CHECK_STR(b.items[0].label, "/");
    CHECK_STR(b.items[0].path, "/");
    CHECK_STR(b.items[1].label, "a");
    CHECK_STR(b.items[1].path, "/a");
    CHECK_STR(b.items[2].label, "b");
    CHECK_STR(b.items[2].path, "/a/b");
    CHECK_STR(b.items[3].label, "c");
    CHECK_STR(b.items[3].path, "/a/b/c");
    atx_breadcrumb_free(&b);

    CHECK(atx_breadcrumb_build("/a//b/./", &b, &err) == 0);
    CHECK(b.count == 3);
    CHECK_STR(b.items[2].path, "/a/b");
    atx_breadcrumb_free(&b);

    CHECK(atx_breadcrumb_build("relative/path", &b, &err) != 0);
    CHECK(err.code == ATX_ERR_INVALID);
    CHECK(b.items == NULL);
    CHECK(atx_breadcrumb_build("", &b, &err) != 0);
    CHECK(err.code == ATX_ERR_INVALID);
    CHECK(atx_breadcrumb_build(NULL, &b, &err) != 0);
    CHECK(atx_breadcrumb_build("/a", NULL, &err) != 0);
    CHECK(err.code == ATX_ERR_INVALID);
    atx_breadcrumb_free(NULL); /* must not crash */
}

int main(void) {
    char tmpl[] = "/tmp/atex-model-test-XXXXXX";
    char *tmp = mkdtemp(tmpl);
    if (!tmp) { perror("mkdtemp"); return 1; }
    test_places(tmp);
    test_nav();
    test_breadcrumbs();
    rm_tree(tmp);
    printf("atex model tests: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
