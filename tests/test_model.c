#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#include "core/error.h"
#include "core/paths.h"
#include "core/theme.h"
#include "model/desc.h"
#include "model/foldericons.h"
#include "model/favrecent.h"
#include "model/nav.h"
#include "model/pins.h"
#include "model/sidebar.h"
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


static void test_folder_icons(void) {
    CHECK_STR(atx_folder_icon_for_name("Desktop"), "user-desktop");
    CHECK_STR(atx_folder_icon_for_name("documents"), "folder-documents");
    CHECK_STR(atx_folder_icon_for_name("Downloads"), "folder-download");
    CHECK_STR(atx_folder_icon_for_name("MUSIC"), "folder-music");
    CHECK_STR(atx_folder_icon_for_name("Pictures"), "folder-pictures");
    CHECK_STR(atx_folder_icon_for_name("Videos"), "folder-videos");
    CHECK_STR(atx_folder_icon_for_name("Projects"), "folder-projects");
    CHECK_STR(atx_folder_icon_for_name("Public"), "folder-publicshare");
    CHECK_STR(atx_folder_icon_for_name("Templates"), "folder-templates");
    CHECK_STR(atx_folder_icon_for_name("Home"), "user-home");
    CHECK_STR(atx_folder_icon_for_name("Trash"), "user-trash");
    CHECK_STR(atx_folder_icon_for_name("Photos"), "folder-pictures");
    CHECK(atx_folder_icon_for_name("random") == NULL);
    CHECK(atx_folder_icon_for_name("") == NULL);
    CHECK(atx_folder_icon_for_name(NULL) == NULL);
    CHECK_STR(atx_folder_symbolic_icon_for_name("Projects"),
              "folder-projects-symbolic");
    CHECK_STR(atx_folder_symbolic_icon_for_name("movies"),
              "folder-videos-symbolic");
    CHECK(atx_folder_symbolic_icon_for_name("Other") == NULL);
}

static void test_theme_palettes(void) {
    CHECK(atx_theme_count() >= 14);
    CHECK(atx_theme_at(atx_theme_count()) == NULL);
    static const char *const atlas_ids[] = {
        "black", "black-blue", "black-gold", "black-rose",
        "white", "white-blue", "white-gold", "white-rose"};
    const AtxThemePreset *atlas[8];
    for (size_t i = 0; i < 8; i++) {
        atlas[i] = atx_theme_find(atlas_ids[i]);
        CHECK(atlas[i] != NULL);
        if (!atlas[i]) return;
        CHECK(strcmp(atlas[i]->id, atlas_ids[i]) == 0);
        CHECK(atx_color_parse_hex(atlas[i]->bg, (char[ATX_COLOR_LEN]){0}));
    }
    /* Monochrome canvases and text are shared; only accent/fading slots
     * differ between the accent variants. */
    for (size_t i = 0; i < 2; i++) {
        const AtxThemePreset *base = atlas[i * 4];
        for (size_t j = 1; j < 4; j++) {
            const AtxThemePreset *v = atlas[i * 4 + j];
            CHECK_STR(v->bg, base->bg);
            CHECK_STR(v->surface, base->surface);
            CHECK_STR(v->sidebar, base->sidebar);
            CHECK_STR(v->header, base->header);
            CHECK_STR(v->text, base->text);
            CHECK_STR(v->text_dim, base->text_dim);
            CHECK_STR(v->border, base->border);
            CHECK_STR(v->menu, base->menu);
            CHECK_STR(v->tab, base->tab);
            CHECK_STR(v->status, base->status);
            CHECK_STR(v->field, base->field);
            CHECK(strcmp(v->accent, base->accent) != 0);
            CHECK(strcmp(v->selection, base->selection) != 0);
        }
    }
    CHECK_STR(atlas[0]->bg, "#050505");
    CHECK_STR(atlas[4]->bg, "#f0f0f0");
    CHECK_STR(atlas[1]->accent, "#60a5fa");
    CHECK_STR(atlas[2]->accent, "#fbbf24");
    CHECK_STR(atlas[3]->accent, "#f472b6");
    CHECK_STR(atlas[5]->accent, "#2563eb");
    CHECK_STR(atlas[6]->accent, "#b45309");
    CHECK_STR(atlas[7]->accent, "#db2777");
    const AtxThemePreset *dark = atx_theme_find("dark");
    CHECK(dark != NULL);
    if (dark) {
        CHECK_STR(dark->id, "dark");
        CHECK_STR(dark->bg, "#20242c");
    }
    const AtxThemePreset *nord = atx_theme_find("NORD");
    CHECK(nord != NULL && strcmp(nord->id, "nord") == 0);
    CHECK(atx_theme_find("nope") == NULL);
    CHECK(atx_theme_find(NULL) == NULL);
    char out[ATX_COLOR_LEN];
    CHECK(atx_color_parse_hex("#AbCdEf", out));
    CHECK_STR(out, "#abcdef");
    CHECK(atx_color_parse_hex("123456", out));
    CHECK_STR(out, "#123456");
    CHECK(!atx_color_parse_hex("#12345", out));
    CHECK(!atx_color_parse_hex("#gggggg", out));
    CHECK(!atx_color_parse_hex("", out));
    CHECK(!atx_color_parse_hex(NULL, out));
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

static void test_descriptions(const char *tmp) {
    char data[512], patha[600], pathb[600], file[700], buf[700];
    snprintf(data, sizeof data, "%s/desc-data", tmp);
    snprintf(patha, sizeof patha, "%s/folder/a.txt", tmp);
    snprintf(pathb, sizeof pathb, "%s/folder/b.txt", tmp);
    AtxDirs dirs;
    memset(&dirs, 0, sizeof dirs);
    dirs.home = strdup(tmp);
    dirs.data_home = strdup(data);
    AtxError err;
    atx_error_clear(&err);

    AtxDescriptionStore store;
    atx_desc_init(&store);
    CHECK(atx_desc_load(&store, &dirs, &err) == 0); /* missing file → empty */
    CHECK(store.count == 0);
    CHECK(atx_desc_get(&store, patha) == NULL);

    /* Set, sanitize, persist. */
    CHECK(atx_desc_set(&store, &dirs, patha, "  Hello\tworld\n ", &err) == 0);
    CHECK_STR(atx_desc_get(&store, patha), "Hello world");
    CHECK(store.count == 1);
    char *sp = atx_desc_store_path(&dirs, &err);
    CHECK(sp != NULL);
    if (sp) CHECK(access(sp, F_OK) == 0);
    free(sp);

    /* Reload from disk. */
    AtxDescriptionStore loaded;
    atx_desc_init(&loaded);
    CHECK(atx_desc_load(&loaded, &dirs, &err) == 0);
    CHECK(loaded.count == 1);
    CHECK_STR(atx_desc_get(&loaded, patha), "Hello world");

    /* Length limit: 160 chars ok, 161 rejected (ASCII and UTF-8). */
    char text[700], toolong[700];
    memset(text, 'a', ATX_DESC_MAX_CHARS);
    text[ATX_DESC_MAX_CHARS] = '\0';
    CHECK(atx_desc_set(&store, &dirs, pathb, text, &err) == 0);
    CHECK_STR(atx_desc_get(&store, pathb), text);

    memset(toolong, 'b', ATX_DESC_MAX_CHARS + 1);
    toolong[ATX_DESC_MAX_CHARS + 1] = '\0';
    CHECK(atx_desc_set(&store, &dirs, pathb, toolong, &err) != 0);
    CHECK(err.code == ATX_ERR_INVALID);
    /* The failed call must not change the previous value. */
    CHECK_STR(atx_desc_get(&store, pathb), text);

    /* UTF-8 code points count as one character each. */
    char utf8[700], utf8long[700];
    size_t u = 0;
    for (int i = 0; i < ATX_DESC_MAX_CHARS; i++) {
        utf8[u++] = (char)0xC3;
        utf8[u++] = (char)0xA9;
    }
    utf8[u] = '\0';
    CHECK(atx_desc_char_count(utf8) == ATX_DESC_MAX_CHARS);
    CHECK(atx_desc_set(&store, &dirs, pathb, utf8, &err) == 0);
    CHECK_STR(atx_desc_get(&store, pathb), utf8);
    memcpy(utf8long, utf8, u);
    utf8long[u] = 'x';
    utf8long[u + 1] = '\0';
    CHECK(atx_desc_set(&store, &dirs, pathb, utf8long, &err) != 0);
    CHECK(err.code == ATX_ERR_INVALID);
    CHECK_STR(atx_desc_get(&store, pathb), utf8);

    /* Normalized key: extra slashes/dots resolve to the same path. */
    snprintf(buf, sizeof buf, "%s/folder/../folder//a.txt", tmp);
    CHECK(atx_desc_get(&store, buf) == NULL); /* get expects normalized */
    CHECK(atx_desc_set(&store, &dirs, buf, "via dotdot", &err) == 0);
    CHECK_STR(atx_desc_get(&store, patha), "via dotdot");

    /* Remove clears and removes the empty store file. */
    CHECK(atx_desc_remove(&store, &dirs, patha, &err) == 0);
    CHECK(atx_desc_get(&store, patha) == NULL);
    CHECK(atx_desc_remove(&store, &dirs, patha, &err) == 0); /* idempotent */

    /* Rename follows the file. */
    atx_error_clear(&err);
    CHECK(atx_desc_set(&store, &dirs, patha, "old name desc", &err) == 0);
    char pathc[600];
    snprintf(pathc, sizeof pathc, "%s/folder/c.txt", tmp);
    CHECK(atx_desc_rename(&store, &dirs, patha, pathc, &err) == 0);
    CHECK(atx_desc_get(&store, patha) == NULL);
    CHECK_STR(atx_desc_get(&store, pathc), "old name desc");
    CHECK(atx_desc_rename(&store, &dirs, "/nonexistent/x", "/nonexistent/y",
                          &err) == 0);
    atx_desc_free(&loaded);
    atx_desc_free(&store);

    /* Malformed store file: junk lines skipped, valid entries survive. */
    char *sp2 = atx_desc_store_path(&dirs, &err);
    CHECK(sp2 != NULL);
    if (sp2) {
        make_file(sp2, "# atex descriptions v1\nnot-a-pair\n"
                       "/tmp/atex-esc test\tline\\ttab\\\\slash\n"
                       "relative/path\tignored\n"
                       "/tmp/too-long\t");
        atx_desc_init(&store);
        CHECK(atx_desc_load(&store, &dirs, &err) == 0);
        CHECK(store.count >= 1);
        CHECK_STR(atx_desc_get(&store, "/tmp/atex-esc test"),
                  "line\ttab\\slash");
        atx_desc_free(&store);
        free(sp2);
    }

    /* Save failure rolls back the in-memory store. */
    char bad[512];
    snprintf(bad, sizeof bad, "%s/desc-bad", tmp);
    char badfile[600];
    snprintf(badfile, sizeof badfile, "%s/atex", bad);
    make_file(badfile, "not a directory");
    AtxDirs baddirs;
    memset(&baddirs, 0, sizeof baddirs);
    baddirs.home = strdup(tmp);
    baddirs.data_home = strdup(bad);
    atx_desc_init(&store);
    CHECK(atx_desc_set(&store, &baddirs, patha, "wont save", &err) != 0);
    CHECK(store.count == 0);
    CHECK(atx_desc_get(&store, patha) == NULL);
    atx_desc_free(&store);
    free(baddirs.home);
    free(baddirs.data_home);

    /* Invalid arguments. */
    atx_desc_init(&store);
    CHECK(atx_desc_set(NULL, &dirs, patha, "x", &err) != 0);
    CHECK(atx_desc_set(&store, NULL, patha, "x", &err) != 0);
    CHECK(atx_desc_set(&store, &dirs, NULL, "x", &err) != 0);
    free(dirs.home);
    free(dirs.data_home);
    (void)file;
    (void)buf;
}

static void test_sidebar(const char *tmp) {
    AtxDirs dirs = {0};
    dirs.data_home = (char *)tmp;
    AtxError err;
    AtxSidebarLayout lay;
    atx_sidebar_init(&lay);
    atx_error_clear(&err);
    CHECK(atx_sidebar_load(&lay, &dirs, &err) == 0);
    CHECK(lay.count == 0);

    /* Insert into categories and at explicit positions. */
    CHECK(atx_sidebar_insert(&lay, ATX_SB_CAT_MAIN, 0, "/a", &err) == 1);
    CHECK(atx_sidebar_insert(&lay, ATX_SB_CAT_MAIN, 0, "/b", &err) == 1);
    CHECK(atx_sidebar_insert(&lay, ATX_SB_CAT_MAIN, 1, "/c", &err) == 1);
    CHECK(lay.count == 3);
    CHECK(strcmp(lay.items[0].path, "/b") == 0);
    CHECK(strcmp(lay.items[1].path, "/c") == 0);
    CHECK(strcmp(lay.items[2].path, "/a") == 0);

    /* Move existing path into another category at a position. */
    CHECK(atx_sidebar_insert(&lay, ATX_SB_CAT_THISPC, 0, "/c", &err) == 1);
    CHECK(lay.count == 3);
    CHECK(lay.items[0].cat == ATX_SB_CAT_MAIN);
    CHECK(strcmp(lay.items[0].path, "/b") == 0);
    CHECK(lay.items[1].cat == ATX_SB_CAT_MAIN);
    CHECK(strcmp(lay.items[1].path, "/a") == 0);
    CHECK(lay.items[2].cat == ATX_SB_CAT_THISPC);
    CHECK(strcmp(lay.items[2].path, "/c") == 0);

    /* Append via place, then insert at end index. */
    CHECK(atx_sidebar_place(&lay, ATX_SB_CAT_NETWORK, "/d", &err) == 1);
    CHECK(atx_sidebar_place(&lay, ATX_SB_CAT_NETWORK, "/d", &err) == 0);
    CHECK(atx_sidebar_place(&lay, ATX_SB_CAT_NETWORK, "/e", &err) == 1);
    CHECK(lay.items[3].cat == ATX_SB_CAT_NETWORK);
    CHECK(strcmp(lay.items[3].path, "/d") == 0);
    CHECK(strcmp(lay.items[4].path, "/e") == 0);

    /* Remove. */
    CHECK(atx_sidebar_remove(&lay, "/d") == 1);
    CHECK(atx_sidebar_remove(&lay, "/d") == 0);
    CHECK(lay.count == 4);

    /* Invalid input rejected. */
    CHECK(atx_sidebar_insert(&lay, ATX_SB_CAT_COUNT, 0, "/x", &err) == -1);
    CHECK(atx_sidebar_insert(&lay, ATX_SB_CAT_MAIN, 0, "relative", &err) ==
          -1);
    CHECK(atx_sidebar_place(&lay, ATX_SB_CAT_MAIN, "relative2", &err) == -1);

    /* Save + load round trip preserves order and category. */
    CHECK(atx_sidebar_save(&lay, &dirs, &err) == 0);
    AtxSidebarLayout back;
    atx_sidebar_init(&back);
    CHECK(atx_sidebar_load(&back, &dirs, &err) == 0);
    CHECK(back.count == lay.count);
    for (size_t i = 0; i < lay.count && i < back.count; i++) {
        CHECK(back.items[i].cat == lay.items[i].cat);
        CHECK(strcmp(back.items[i].path, lay.items[i].path) == 0);
    }

    /* Load skips duplicates, bad categories, relative paths. */
    char *sp = atx_sidebar_store_path(&dirs, &err);
    CHECK(sp != NULL);
    if (sp) {
        const char *bad = "# header\n0\t/dup\n0\t/dup\n9\t/badcat\n"
                          "1\trelative\n1\t/ok\n";
        FILE *f = fopen(sp, "wb");
        CHECK(f != NULL);
        if (f) {
            fwrite(bad, 1, strlen(bad), f);
            fclose(f);
        }
        AtxSidebarLayout parsed;
        atx_sidebar_init(&parsed);
        CHECK(atx_sidebar_load(&parsed, &dirs, &err) == 0);
        CHECK(parsed.count == 2);
        if (parsed.count == 2) {
            CHECK(strcmp(parsed.items[0].path, "/dup") == 0);
            CHECK(strcmp(parsed.items[1].path, "/ok") == 0);
            CHECK(parsed.items[1].cat == ATX_SB_CAT_THISPC);
        }
        atx_sidebar_free(&parsed);
        free(sp);
    }

    /* Hide persists; re-inserting un-hides; invalid paths rejected. */
    AtxSidebarLayout hid;
    atx_sidebar_init(&hid);
    CHECK(atx_sidebar_hide(&hid, "/hidden", &err) == 1);
    CHECK(atx_sidebar_is_hidden(&hid, "/hidden"));
    CHECK(atx_sidebar_hide(&hid, "/hidden", &err) == 0);
    CHECK(atx_sidebar_place(&hid, ATX_SB_CAT_MAIN, "/vis", &err) == 1);
    CHECK(atx_sidebar_hide(&hid, "/vis", &err) == 1);
    CHECK(hid.count == 0);
    CHECK(hid.hidden_count == 2);
    CHECK(atx_sidebar_hide(&hid, "relative", &err) == -1);
    CHECK(atx_sidebar_save(&hid, &dirs, &err) == 0);
    AtxSidebarLayout hback;
    atx_sidebar_init(&hback);
    CHECK(atx_sidebar_load(&hback, &dirs, &err) == 0);
    CHECK(hback.count == 0);
    CHECK(hback.hidden_count == 2);
    CHECK(atx_sidebar_is_hidden(&hback, "/vis"));
    CHECK(atx_sidebar_is_hidden(&hback, "/hidden"));
    CHECK(atx_sidebar_insert(&hback, ATX_SB_CAT_MAIN, 0, "/vis", &err) == 1);
    CHECK(!atx_sidebar_is_hidden(&hback, "/vis"));
    CHECK(atx_sidebar_is_hidden(&hback, "/hidden"));
    atx_sidebar_free(&hback);
    atx_sidebar_free(&hid);
    atx_sidebar_free(&back);
    atx_sidebar_free(&lay);
}

static void test_pins(const char *tmp) {
    char home[512], data[512];
    snprintf(home, sizeof home, "%s/pins-home", tmp);
    snprintf(data, sizeof data, "%s/pins-data", tmp);
    AtxDirs dirs;
    memset(&dirs, 0, sizeof dirs);
    dirs.home = strdup(home);
    dirs.data_home = strdup(data);
    AtxError err;
    atx_error_clear(&err);

    char dpath[600];
    snprintf(dpath, sizeof dpath, "%s/Desktop", home);
    mkdir(home, 0755);
    mkdir(dpath, 0755);
    char ppath[600];
    snprintf(ppath, sizeof ppath, "%s/Projects", tmp);
    mkdir(ppath, 0755);

    AtxPinStore store;
    atx_pin_init(&store);
    /* Missing file → default pins for existing main folders only. */
    CHECK(atx_pin_load(&store, &dirs, &err) == 0);
    CHECK(store.count == 1);
    if (store.count == 1) CHECK_STR(store.paths[0], dpath);
    CHECK(atx_pin_contains(&store, dpath));
    CHECK(!atx_pin_contains(&store, ppath));

    /* Add, persist, dedupe, lookup. */
    CHECK(atx_pin_add(&store, &dirs, ppath, &err) == 0);
    CHECK(store.count == 2);
    CHECK(atx_pin_contains(&store, ppath));
    CHECK(atx_pin_add(&store, &dirs, ppath, &err) == 0);
    CHECK(store.count == 2);
    CHECK(atx_pin_add(&store, &dirs, "/tmp//x/../y/", &err) == 0);
    CHECK(atx_pin_contains(&store, "/tmp/y"));

    char *sp = atx_pin_store_path(&dirs, &err);
    CHECK(sp != NULL);
    if (sp) CHECK(access(sp, F_OK) == 0);
    free(sp);

    AtxPinStore loaded;
    atx_pin_init(&loaded);
    CHECK(atx_pin_load(&loaded, &dirs, &err) == 0);
    CHECK(loaded.count == 3);
    CHECK(atx_pin_contains(&loaded, ppath));

    /* Remove and persist; removing a missing path is a no-op. */
    CHECK(atx_pin_remove(&loaded, &dirs, ppath, &err) == 0);
    CHECK(!atx_pin_contains(&loaded, ppath));
    CHECK(atx_pin_remove(&loaded, &dirs, ppath, &err) == 0);
    atx_pin_free(&loaded);
    atx_pin_init(&loaded);
    CHECK(atx_pin_load(&loaded, &dirs, &err) == 0);
    CHECK(loaded.count == 2);
    CHECK(!atx_pin_contains(&loaded, ppath));

    /* Existing but empty file → no defaults (user unpinned everything). */
    char edata[600], epath[700], efile[800];
    snprintf(edata, sizeof edata, "%s/empty-data", tmp);
    snprintf(epath, sizeof epath, "%s/atex", edata);
    snprintf(efile, sizeof efile, "%s/pins.tsv", epath);
    mkdir(epath, 0755);
    make_file(efile, "# atex pinned folders v1\n");
    AtxDirs edirs;
    memset(&edirs, 0, sizeof edirs);
    edirs.home = strdup(home);
    edirs.data_home = strdup(edata);
    AtxPinStore empty;
    atx_pin_init(&empty);
    CHECK(atx_pin_load(&empty, &edirs, &err) == 0);
    CHECK(empty.count == 0);
    atx_pin_free(&empty);
    free(edirs.home);
    free(edirs.data_home);

    /* Malformed lines skipped; non-absolute ignored. */
    char mfile[700];
    snprintf(mfile, sizeof mfile, "%s/atex/pins.tsv", data);
    make_file(mfile, "# header\nrelative/path\n/tmp/ok-pin/\n/tmp/ok-pin\n\r\n");
    atx_pin_init(&loaded);
    CHECK(atx_pin_load(&loaded, &dirs, &err) == 0);
    CHECK(loaded.count == 1);
    CHECK(atx_pin_contains(&loaded, "/tmp/ok-pin"));
    atx_pin_free(&loaded);

    /* Save failure rolls back add and remove. */
    char bad[512];
    snprintf(bad, sizeof bad, "%s/pins-bad", tmp);
    mkdir(bad, 0755);
    char badfile[600];
    snprintf(badfile, sizeof badfile, "%s/atex", bad);
    make_file(badfile, "not a directory");
    AtxDirs baddirs;
    memset(&baddirs, 0, sizeof baddirs);
    baddirs.home = strdup(home);
    baddirs.data_home = strdup(bad);
    atx_pin_init(&store);
    CHECK(atx_pin_add(&store, &baddirs, "/pinned-before-fail", &err) != 0);
    CHECK(store.count == 0);
    CHECK(atx_pin_add(&store, &baddirs, dpath, &err) != 0);
    CHECK(store.count == 0);
    atx_pin_free(&store);
    free(baddirs.home);
    free(baddirs.data_home);

    /* Invalid arguments. */
    atx_pin_init(&store);
    CHECK(atx_pin_add(NULL, &dirs, "/x", &err) != 0);
    CHECK(atx_pin_add(&store, NULL, "/x", &err) != 0);
    CHECK(atx_pin_add(&store, &dirs, "", &err) != 0);
    CHECK(atx_pin_remove(&store, &dirs, NULL, &err) != 0);
    atx_pin_free(&store);
    atx_pin_free(&store);
    free(dirs.home);
    free(dirs.data_home);
}

static void test_favrecent(const char *tmp) {
    char data[512];
    snprintf(data, sizeof data, "%s/fr-data", tmp);
    AtxDirs dirs;
    memset(&dirs, 0, sizeof dirs);
    dirs.home = strdup(tmp);
    dirs.data_home = strdup(data);
    AtxError err;
    atx_error_clear(&err);

    AtxFavoriteStore fav;
    atx_fav_init(&fav);
    CHECK(atx_fav_load(&fav, &dirs, &err) == 0);
    CHECK(fav.count == 0);
    CHECK(atx_fav_add(&fav, &dirs, "/tmp/a//b/", &err) == 0);
    CHECK(fav.count == 1);
    CHECK(atx_fav_contains(&fav, "/tmp/a/b"));
    CHECK(atx_fav_add(&fav, &dirs, "/tmp/a/b", &err) == 0);
    CHECK(fav.count == 1);
    CHECK(atx_fav_add(&fav, &dirs, "/tmp/a/b/c.txt", &err) == 0);
    CHECK(fav.count == 2);
    AtxFavoriteStore fload;
    atx_fav_init(&fload);
    CHECK(atx_fav_load(&fload, &dirs, &err) == 0);
    CHECK(fload.count == 2);
    CHECK(atx_fav_contains(&fload, "/tmp/a/b/c.txt"));
    CHECK(atx_fav_remove(&fload, &dirs, "/tmp/a/b", &err) == 0);
    CHECK(fload.count == 1);
    CHECK(atx_fav_remove(&fload, &dirs, "/tmp/a/b", &err) == 0);
    atx_fav_free(&fload);
    atx_fav_init(&fload);
    CHECK(atx_fav_load(&fload, &dirs, &err) == 0);
    CHECK(fload.count == 1);
    CHECK(atx_fav_contains(&fload, "/tmp/a/b/c.txt"));
    /* Invalid input rejected without changing the store. */
    CHECK(atx_fav_add(&fav, &dirs, "", &err) != 0);
    CHECK(atx_fav_add(&fav, &dirs, "relative", &err) != 0);
    CHECK(atx_fav_add(NULL, &dirs, "/x", &err) != 0);
    atx_fav_free(&fload);
    atx_fav_free(&fav);

    AtxRecentStore rec;
    atx_recent_init(&rec);
    CHECK(atx_recent_load(&rec, &dirs, &err) == 0);
    CHECK(rec.count == 0);
    CHECK(atx_recent_add(&rec, &dirs, "/tmp/one", &err) == 0);
    CHECK(atx_recent_add(&rec, &dirs, "/tmp/two", &err) == 0);
    CHECK(rec.count == 2);
    CHECK_STR(rec.paths[0], "/tmp/two");
    /* Re-adding moves the entry to the front without duplicating. */
    CHECK(atx_recent_add(&rec, &dirs, "/tmp/one", &err) == 0);
    CHECK(rec.count == 2);
    CHECK_STR(rec.paths[0], "/tmp/one");
    CHECK_STR(rec.paths[1], "/tmp/two");
    /* Bounded list drops the oldest entry. */
    for (int i = 0; i < ATX_RECENT_MAX + 4; i++) {
        char p[64];
        snprintf(p, sizeof p, "/tmp/rec-%d", i);
        CHECK(atx_recent_add(&rec, &dirs, p, &err) == 0);
    }
    CHECK(rec.count == ATX_RECENT_MAX);
    CHECK(atx_recent_contains(&rec, "/tmp/rec-19"));
    CHECK(!atx_recent_contains(&rec, "/tmp/one"));
    AtxRecentStore rload;
    atx_recent_init(&rload);
    CHECK(atx_recent_load(&rload, &dirs, &err) == 0);
    CHECK(rload.count == ATX_RECENT_MAX);
    CHECK_STR(rload.paths[0], "/tmp/rec-19");
    CHECK(atx_recent_remove(&rload, &dirs, "/tmp/rec-19", &err) == 0);
    CHECK(!atx_recent_contains(&rload, "/tmp/rec-19"));
    atx_recent_free(&rload);
    atx_recent_free(&rec);

    /* Malformed lines ignored on load. */
    char rfile[700];
    snprintf(rfile, sizeof rfile, "%s/atex/recent.tsv", data);
    make_file(rfile, "# hdr\nrelative\n/tmp/good/\n/tmp/good\n\n");
    atx_recent_init(&rload);
    CHECK(atx_recent_load(&rload, &dirs, &err) == 0);
    CHECK(rload.count == 1);
    CHECK(atx_recent_contains(&rload, "/tmp/good"));
    atx_recent_free(&rload);

    /* Save failure rolls back add/remove for both stores. */
    char bad[512];
    snprintf(bad, sizeof bad, "%s/fr-bad", tmp);
    mkdir(bad, 0755);
    char badfile[600];
    snprintf(badfile, sizeof badfile, "%s/atex", bad);
    make_file(badfile, "not a directory");
    AtxDirs baddirs;
    memset(&baddirs, 0, sizeof baddirs);
    baddirs.home = strdup(tmp);
    baddirs.data_home = strdup(bad);
    atx_fav_init(&fav);
    CHECK(atx_fav_add(&fav, &baddirs, "/f/x", &err) != 0);
    CHECK(fav.count == 0);
    atx_fav_free(&fav);
    atx_recent_init(&rec);
    CHECK(atx_recent_add(&rec, &baddirs, "/r/x", &err) != 0);
    CHECK(rec.count == 0);
    atx_recent_free(&rec);
    free(baddirs.home);
    free(baddirs.data_home);

    free(dirs.home);
    free(dirs.data_home);
}

int main(void) {
    char tmpl[] = "/tmp/atex-model-test-XXXXXX";
    char *tmp = mkdtemp(tmpl);
    if (!tmp) { perror("mkdtemp"); return 1; }
    test_folder_icons();
    test_theme_palettes();
    test_places(tmp);
    test_nav();
    test_breadcrumbs();
    test_descriptions(tmp);
    test_pins(tmp);
    test_sidebar(tmp);
    test_favrecent(tmp);
    rm_tree(tmp);
    printf("atex model tests: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
