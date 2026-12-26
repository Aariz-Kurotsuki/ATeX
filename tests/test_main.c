#define _XOPEN_SOURCE 700
#include "core/caps.h"
#include "core/config.h"
#include "core/error.h"
#include "core/paths.h"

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
    if (!path || !path[0]) return;
    (void)nftw(path, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
}

static char *expect_path(const char *path) {
    AtxError err;
    AtxError *ep = &err;
    atx_error_clear(ep);
    char *out = atx_path_join("a", "b", ep);
    (void)path;
    return out;
}

static char *norm(const char *in) {
    AtxError err;
    atx_error_clear(&err);
    char *out = atx_path_normalize(in, &err);
    CHECK(out != NULL);
    CHECK(err.code == ATX_OK || out == NULL);
    return out;
}

static void test_errors(void) {
    AtxError err;
    atx_error_set(&err, ATX_ERR_NOT_FOUND, "missing %s", "file");
    CHECK(err.code == ATX_ERR_NOT_FOUND);
    CHECK_STR(err.message, "missing file");
    CHECK_STR(atx_error_code_name(ATX_ERR_PERM), "permission denied");
    atx_error_clear(&err);
    CHECK(err.code == ATX_OK);
}

static void test_join(void) {
    AtxError err;
    atx_error_clear(&err);
    char *p;
    p = atx_path_join("a", "b", &err); CHECK_STR(p, "a/b"); free(p);
    p = atx_path_join("a/", "b", &err); CHECK_STR(p, "a/b"); free(p);
    p = atx_path_join("/", "x", &err); CHECK_STR(p, "/x"); free(p);
    p = atx_path_join("a", "/b", &err); CHECK_STR(p, "/b"); free(p);
    p = atx_path_join("", "b", &err); CHECK_STR(p, "b"); free(p);
    p = atx_path_join("a", "", &err); CHECK_STR(p, "a"); free(p);
    CHECK(atx_path_join(NULL, "b", &err) == NULL);
    CHECK(err.code == ATX_ERR_INVALID);
    free(expect_path("ignored"));
}

static void test_normalize(void) {
    char *p;
    p = norm("/a//b/./c/../"); CHECK_STR(p, "/a/b"); free(p);
    p = norm("/../.."); CHECK_STR(p, "/"); free(p);
    p = norm("a/b/../../c"); CHECK_STR(p, "c"); free(p);
    p = norm("a/../../b"); CHECK_STR(p, "../b"); free(p);
    p = norm("../../x"); CHECK_STR(p, "../../x"); free(p);
    p = norm("."); CHECK_STR(p, "."); free(p);
    p = norm("./a"); CHECK_STR(p, "a"); free(p);
    p = norm("/"); CHECK_STR(p, "/"); free(p);
    p = norm("///"); CHECK_STR(p, "/"); free(p);
    p = norm("a//b/"); CHECK_STR(p, "a/b"); free(p);
    AtxError err;
    atx_error_clear(&err);
    CHECK(atx_path_normalize("", &err) == NULL);
    CHECK(err.code == ATX_ERR_INVALID);
}

static void test_home_display(void) {
    AtxError err;
    atx_error_clear(&err);
    char *p;
    p = atx_path_expand_home("~", "/home/u", &err); CHECK_STR(p, "/home/u"); free(p);
    p = atx_path_expand_home("~/docs", "/home/u", &err); CHECK_STR(p, "/home/u/docs"); free(p);
    p = atx_path_expand_home("~other", "/home/u", &err); CHECK_STR(p, "~other"); free(p);
    p = atx_path_expand_home("rel", "/home/u", &err); CHECK_STR(p, "rel"); free(p);
    CHECK(atx_path_expand_home("~/x", "", &err) == NULL);
    CHECK(err.code == ATX_ERR_INVALID);

    atx_error_clear(&err);
    p = atx_path_display("/home/u", "/home/u/", &err); CHECK_STR(p, "~"); free(p);
    p = atx_path_display("/home/u/docs", "/home/u/", &err); CHECK_STR(p, "~/docs"); free(p);
    p = atx_path_display("/home/user2", "/home/u", &err); CHECK_STR(p, "/home/user2"); free(p);
    p = atx_path_display("rel/path", "/home/u", &err); CHECK_STR(p, "rel/path"); free(p);
}

static void test_basename_dirname(void) {
    AtxError err;
    atx_error_clear(&err);
    char *p;
    p = atx_path_basename_dup("/a/b/", &err); CHECK_STR(p, "b"); free(p);
    p = atx_path_basename_dup("/", &err); CHECK_STR(p, "/"); free(p);
    p = atx_path_basename_dup("a", &err); CHECK_STR(p, "a"); free(p);
    p = atx_path_dirname_dup("/a/b", &err); CHECK_STR(p, "/a"); free(p);
    p = atx_path_dirname_dup("/a", &err); CHECK_STR(p, "/"); free(p);
    p = atx_path_dirname_dup("a", &err); CHECK_STR(p, "."); free(p);
    p = atx_path_dirname_dup("/", &err); CHECK_STR(p, "/"); free(p);
    CHECK(atx_path_basename_dup("", &err) == NULL);
    CHECK(err.code == ATX_ERR_INVALID);
}

static void test_dirs(const char *tmp) {
    AtxDirs dirs;
    AtxError err;
    char path[512];
    char *p;

    setenv("HOME", tmp, 1);
    unsetenv("XDG_CONFIG_HOME");
    unsetenv("XDG_CACHE_HOME");
    unsetenv("XDG_DATA_HOME");
    unsetenv("XDG_STATE_HOME");
    unsetenv("ATLAS_CACHE_DIR");
    CHECK(atx_dirs_init(&dirs, &err) == 0);
    CHECK_STR(dirs.home, tmp);
    snprintf(path, sizeof path, "%s/.config", tmp);
    CHECK_STR(dirs.config_home, path);
    snprintf(path, sizeof path, "%s/.cache", tmp);
    CHECK_STR(dirs.cache_home, path);
    snprintf(path, sizeof path, "%s/.local/share", tmp);
    CHECK_STR(dirs.data_home, path);
    snprintf(path, sizeof path, "%s/.local/state", tmp);
    CHECK_STR(dirs.state_home, path);
    atx_dirs_free(&dirs);

    setenv("XDG_CONFIG_HOME", "/tmp/cfg-x", 1);
    setenv("XDG_CACHE_HOME", "/tmp/cache-x", 1);
    setenv("XDG_DATA_HOME", "/tmp/data-x", 1);
    setenv("XDG_STATE_HOME", "/tmp/state-x", 1);
    setenv("ATLAS_CACHE_DIR", "/tmp/atlas-cache-x", 1);
    CHECK(atx_dirs_init(&dirs, &err) == 0);
    CHECK_STR(dirs.config_home, "/tmp/cfg-x");
    CHECK_STR(dirs.cache_home, "/tmp/atlas-cache-x");
    CHECK_STR(dirs.data_home, "/tmp/data-x");
    CHECK_STR(dirs.state_home, "/tmp/state-x");
    p = atx_config_path(&dirs, &err);
    CHECK_STR(p, "/tmp/cfg-x/atex/atex.conf");
    free(p);
    atx_dirs_free(&dirs);

    /* Relative XDG paths are ignored. */
    setenv("XDG_CONFIG_HOME", "relative", 1);
    unsetenv("ATLAS_CACHE_DIR");
    unsetenv("XDG_CACHE_HOME");
    CHECK(atx_dirs_init(&dirs, &err) == 0);
    snprintf(path, sizeof path, "%s/.config", tmp);
    CHECK_STR(dirs.config_home, path);
    snprintf(path, sizeof path, "%s/.cache", tmp);
    CHECK_STR(dirs.cache_home, path);
    atx_dirs_free(&dirs);
}

static void test_fs_helpers(const char *tmp) {
    AtxError err;
    char path[512];
    char file[512];

    snprintf(path, sizeof path, "%s/a/b/c/", tmp);
    CHECK(atx_mkdir_p(path, &err) == 0);
    struct stat st;
    CHECK(stat(path, &st) == 0 && S_ISDIR(st.st_mode));
    CHECK(atx_mkdir_p(path, &err) == 0);

    snprintf(file, sizeof path, "%s/a/plain", tmp);
    int fd = open(file, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    CHECK(fd >= 0);
    if (fd >= 0) close(fd);
    CHECK(atx_mkdir_p(file, &err) != 0);
    CHECK(err.code == ATX_ERR_NOT_DIR);

    snprintf(file, sizeof path, "%s/atomic.txt", tmp);
    const char *a = "hello";
    const char *b = "world-longer";
    CHECK(atx_write_file_atomic(file, a, strlen(a), &err) == 0);
    char buf[64] = {0};
    FILE *f = fopen(file, "rb");
    CHECK(f != NULL);
    if (f) {
        size_t n = fread(buf, 1, sizeof buf - 1, f);
        buf[n] = '\0';
        fclose(f);
        CHECK_STR(buf, "hello");
    }
    CHECK(atx_write_file_atomic(file, b, strlen(b), &err) == 0);
    memset(buf, 0, sizeof buf);
    f = fopen(file, "rb");
    CHECK(f != NULL);
    if (f) {
        size_t n = fread(buf, 1, sizeof buf - 1, f);
        buf[n] = '\0';
        fclose(f);
        CHECK_STR(buf, "world-longer");
    }
    CHECK(atx_write_file_atomic("/no/such/dir/x", "x", 1, &err) != 0);
    CHECK(atx_write_file_atomic("bad/", "x", 1, &err) != 0);
}

static void test_config(const char *tmp) {
    AtxDirs dirs;
    AtxConfig cfg;
    AtxError err;
    char dir[256], path[512];

    setenv("HOME", tmp, 1);
    snprintf(dir, sizeof dir, "%s/cfg", tmp);
    setenv("XDG_CONFIG_HOME", dir, 1);
    CHECK(atx_dirs_init(&dirs, &err) == 0);

    CHECK(atx_config_load(&cfg, &dirs, &err) == 0);
    CHECK(cfg.show_hidden == false);
    CHECK(cfg.sort_key == ATX_SORT_NAME);
    CHECK(cfg.sort_descending == false);
    CHECK(cfg.view == ATX_VIEW_GRID);
    CHECK(cfg.icon_size == 88);
    CHECK(cfg.density == ATX_DENSITY_NORMAL);
    CHECK(cfg.sidebar_width == 214);
    CHECK_STR(cfg.theme, "system");
    CHECK_STR(cfg.color_bg, "");
    CHECK_STR(cfg.color_accent, "");
    CHECK(cfg.header_transparency == 0);
    CHECK(cfg.header_blur == false);
    CHECK(cfg.confirm_delete == true);
    CHECK(cfg.follow_symlinks == false);
    CHECK(cfg.durable_copies == false);
    CHECK(cfg.watch == true);
    CHECK(cfg.thumbnails == false);
    CHECK(cfg.terminal == false);
    CHECK_STR(cfg.editor, "ask");
    CHECK_STR(cfg.terminal_app, "atlas");

    snprintf(path, sizeof path, "%s/atex/atex.conf", dir);
    char *p = atx_path_dirname_dup(path, &err);
    CHECK(p != NULL);
    if (p) {
        CHECK(atx_mkdir_p(p, &err) == 0);
        free(p);
    }
    const char *conf =
        "# comment\r\n"
        "  show_hidden = yes  \r\n"
        "unknown_key = whatever\n"
        "sort = size\n"
        "sort_descending = 1\n"
        "view = \"grid\"\n"
        "icon_size = 104\n"
        "density = comfortable\n"
        "sidebar_width = 300\n"
        "theme = custom\n"
        "color_bg = #AbCdEf\n"
        "color_surface = \"123456\"\n"
        "color_sidebar = not-a-color\n"
        "color_header = #112233\n"
        "color_text = #445566\n"
        "color_accent = #778899\n"
        "color_selection_text = #ffffff\n"
        "color_border = #aabbcc\n"
        "color_hover = #111111\n"
        "color_selection = #222222\n"
        "color_text_dim = not-a-color\n"
        "color_menu = #333333\n"
        "color_tab = #444444\n"
        "color_status = #555555\n"
        "color_scrollbar = #666666\n"
        "color_field = #777777\n"
        "header_transparency = 95\n"
        "header_blur = yes\n"
        "confirm_delete = no\n"
        "follow_symlinks = true\n"
        "durable_copies = on\n"
        "watch = off\n"
        "thumbnails = true\n"
        "terminal = yes\n"
        "editor = cosmic-edit\n"
        "terminal_app = kitty\n"
        "malformed line without equals\n";
    CHECK(atx_write_file_atomic(path, conf, strlen(conf), &err) == 0);
    CHECK(atx_config_load(&cfg, &dirs, &err) == 0);
    CHECK(cfg.show_hidden == true);
    CHECK(cfg.sort_key == ATX_SORT_SIZE);
    CHECK(cfg.sort_descending == true);
    CHECK(cfg.view == ATX_VIEW_GRID);
    CHECK(cfg.icon_size == 104);
    CHECK(cfg.density == ATX_DENSITY_COMFORTABLE);
    CHECK(cfg.sidebar_width == 300);
    CHECK_STR(cfg.theme, "custom");
    CHECK_STR(cfg.color_bg, "#abcdef");
    CHECK_STR(cfg.color_surface, "#123456");
    CHECK_STR(cfg.color_sidebar, "#e2e7ee"); /* invalid value -> fallback */
    CHECK_STR(cfg.color_header, "#112233");
    CHECK_STR(cfg.color_text, "#445566");
    CHECK_STR(cfg.color_accent, "#778899");
    CHECK_STR(cfg.color_selection_text, "#ffffff");
    CHECK_STR(cfg.color_border, "#aabbcc");
    CHECK_STR(cfg.color_hover, "#111111");
    CHECK_STR(cfg.color_selection, "#222222");
    CHECK_STR(cfg.color_text_dim, "#5c6677"); /* invalid -> preset fallback */
    CHECK_STR(cfg.color_menu, "#333333");
    CHECK_STR(cfg.color_tab, "#444444");
    CHECK_STR(cfg.color_status, "#555555");
    CHECK_STR(cfg.color_scrollbar, "#666666");
    CHECK_STR(cfg.color_field, "#777777");
    CHECK(cfg.header_transparency == 80);
    CHECK(cfg.header_blur == true);
    CHECK(cfg.confirm_delete == false);
    CHECK(cfg.follow_symlinks == true);
    CHECK(cfg.durable_copies == true);
    CHECK(cfg.watch == false);
    CHECK(cfg.thumbnails == true);
    CHECK(cfg.terminal == true);
    CHECK_STR(cfg.editor, "cosmic-edit");
    CHECK_STR(cfg.terminal_app, "kitty");

    const char *conf2 =
        "view = compact\nsort = bogus\nshow_hidden = maybe\neditor = lyra\n";
    CHECK(atx_write_file_atomic(path, conf2, strlen(conf2), &err) == 0);
    CHECK(atx_config_load(&cfg, &dirs, &err) == 0);
    CHECK(cfg.view == ATX_VIEW_LIST);
    CHECK(cfg.sort_key == ATX_SORT_NAME);
    CHECK(cfg.show_hidden == false);
    CHECK(cfg.icon_size == 88);
    CHECK(cfg.density == ATX_DENSITY_NORMAL);
    CHECK(cfg.sidebar_width == 214);
    CHECK_STR(cfg.theme, "system");
    CHECK_STR(cfg.color_bg, "");
    CHECK_STR(cfg.editor, "atlas-edit"); /* legacy lyra alias */
    CHECK_STR(cfg.terminal_app, "atlas"); /* default */

    /* Preset names canonicalize colors; invalid values are ignored. */
    const char *conf3 =
        "theme = NORD\n"
        "color_bg = #000000\n"
        "density = spacious\n"
        "sidebar_width = 9999\n";
    CHECK(atx_write_file_atomic(path, conf3, strlen(conf3), &err) == 0);
    CHECK(atx_config_load(&cfg, &dirs, &err) == 0);
    CHECK_STR(cfg.theme, "nord");
    CHECK_STR(cfg.color_bg, "#2e3440");
    CHECK_STR(cfg.color_accent, "#88c0d0");
    CHECK_STR(cfg.color_hover, "#434c5e");
    CHECK_STR(cfg.color_menu, "#3b4252");
    CHECK(cfg.density == ATX_DENSITY_COMFORTABLE);
    CHECK(cfg.sidebar_width == 400);

    const char *conf4 = "theme = bogus\ncolor_bg = #ffffff\n";
    CHECK(atx_write_file_atomic(path, conf4, strlen(conf4), &err) == 0);
    CHECK(atx_config_load(&cfg, &dirs, &err) == 0);
    CHECK_STR(cfg.theme, "system");
    CHECK_STR(cfg.color_bg, "");

    cfg.icon_size = 72;
    cfg.view = ATX_VIEW_DETAILS;
    snprintf(cfg.editor, sizeof cfg.editor, "%s", "atlas-edit");
    snprintf(cfg.terminal_app, sizeof cfg.terminal_app, "%s",
             "xfce4-terminal");
    CHECK(atx_config_save(&cfg, &dirs, &err) == 0);
    CHECK(atx_config_save(&cfg, NULL, &err) != 0);
    CHECK(atx_config_load(&cfg, &dirs, &err) == 0);
    CHECK(cfg.icon_size == 72);
    CHECK(cfg.view == ATX_VIEW_DETAILS);
    CHECK(cfg.density == ATX_DENSITY_NORMAL);
    CHECK(cfg.sidebar_width == 214);
    CHECK_STR(cfg.theme, "system");
    CHECK(cfg.header_transparency == 0);
    CHECK(cfg.header_blur == false);
    CHECK(cfg.watch == true);
    CHECK_STR(cfg.editor, "atlas-edit");
    CHECK_STR(cfg.terminal_app, "xfce4-terminal");

    snprintf(cfg.theme, sizeof cfg.theme, "%s", "custom");
    strcpy(cfg.color_bg, "#101010");
    strcpy(cfg.color_surface, "#202020");
    strcpy(cfg.color_sidebar, "#303030");
    strcpy(cfg.color_header, "#404040");
    strcpy(cfg.color_text, "#f0f0f0");
    strcpy(cfg.color_accent, "#00aaff");
    strcpy(cfg.color_selection_text, "#ffffff");
    strcpy(cfg.color_border, "#505050");
    strcpy(cfg.color_hover, "#606060");
    strcpy(cfg.color_selection, "#707070");
    strcpy(cfg.color_text_dim, "#b0b0b0");
    strcpy(cfg.color_menu, "#282828");
    strcpy(cfg.color_tab, "#383838");
    strcpy(cfg.color_status, "#484848");
    strcpy(cfg.color_scrollbar, "#585858");
    strcpy(cfg.color_field, "#686868");
    cfg.density = ATX_DENSITY_COMPACT;
    cfg.sidebar_width = 180;
    cfg.header_transparency = 45;
    cfg.header_blur = true;
    CHECK(atx_config_save(&cfg, &dirs, &err) == 0);
    CHECK(atx_config_load(&cfg, &dirs, &err) == 0);
    CHECK_STR(cfg.theme, "custom");
    CHECK_STR(cfg.color_bg, "#101010");
    CHECK_STR(cfg.color_border, "#505050");
    CHECK_STR(cfg.color_hover, "#606060");
    CHECK_STR(cfg.color_selection, "#707070");
    CHECK_STR(cfg.color_text_dim, "#b0b0b0");
    CHECK_STR(cfg.color_menu, "#282828");
    CHECK_STR(cfg.color_tab, "#383838");
    CHECK_STR(cfg.color_status, "#484848");
    CHECK_STR(cfg.color_scrollbar, "#585858");
    CHECK_STR(cfg.color_field, "#686868");
    CHECK(cfg.density == ATX_DENSITY_COMPACT);
    CHECK(cfg.sidebar_width == 180);
    CHECK(cfg.header_transparency == 45);
    CHECK(cfg.header_blur == true);
    CHECK_STR(cfg.editor, "atlas-edit");
    CHECK_STR(cfg.terminal_app, "xfce4-terminal");
    const char *conf5 =
        "header_transparency = -4\nheader_blur = no\nlyra_suggest = no\nopen_terminal = system\n";
    CHECK(atx_write_file_atomic(path, conf5, strlen(conf5), &err) == 0);
    CHECK(atx_config_load(&cfg, &dirs, &err) == 0);
    CHECK(cfg.header_transparency == 0);
    CHECK(cfg.header_blur == false);
    CHECK_STR(cfg.editor, "ask"); /* legacy lyra_suggest = no */
    CHECK_STR(cfg.terminal_app, "embedded"); /* legacy system choice */

    /* Malformed app ids are ignored, leaving defaults. */
    const char *conf6 = "editor = ../evil\nterminal_app = bad id\n";
    CHECK(atx_write_file_atomic(path, conf6, strlen(conf6), &err) == 0);
    CHECK(atx_config_load(&cfg, &dirs, &err) == 0);
    CHECK_STR(cfg.editor, "ask");
    CHECK_STR(cfg.terminal_app, "atlas");

    atx_dirs_free(&dirs);
}

static void test_caps(void) {
    AtxCaps caps;
    AtxError err;
    CHECK(atx_caps_probe(&caps, &err) == 0);
    CHECK(caps.linux == 0 || caps.linux == 1);
    CHECK(caps.sysname[0] != '\0');
    CHECK(caps.release[0] != '\0');
    CHECK(caps.machine[0] != '\0');
}

int main(void) {
    char tmpl[] = "/tmp/atex-test-XXXXXX";
    char *tmp = mkdtemp(tmpl);
    if (!tmp) {
        perror("mkdtemp");
        return 1;
    }
    test_errors();
    test_join();
    test_normalize();
    test_home_display();
    test_basename_dirname();
    test_dirs(tmp);
    test_fs_helpers(tmp);
    test_config(tmp);
    test_caps();
    rm_tree(tmp);

    printf("atex tests: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
