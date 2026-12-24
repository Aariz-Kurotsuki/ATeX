#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
/* Scan/sort benchmark. Creates a temporary directory with N entries (default
 * 10000), then measures scan (names only), stat-all, and each sort key. */
#include "core/config.h"
#include "core/error.h"
#include "core/paths.h"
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

static int rm_cb(const char *path, const struct stat *st, int flag, struct FTW *ftw) {
    (void)st; (void)flag; (void)ftw;
    return remove(path);
}

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

int main(int argc, char **argv) {
    size_t n = 10000;
    if (argc > 1) {
        long v = strtol(argv[1], NULL, 10);
        if (v > 0) n = (size_t)v;
    }
    char tmpl[] = "/tmp/atex-bench-XXXXXX";
    char *dir = mkdtemp(tmpl);
    if (!dir) { perror("mkdtemp"); return 1; }

    double t0 = now_ms();
    char path[512];
    for (size_t i = 0; i < n; i++) {
        snprintf(path, sizeof path, "%s/file%zu.dat", dir, i);
        int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) { perror("create"); return 1; }
        close(fd);
    }
    double t_create = now_ms() - t0;

    AtxListOptions opts;
    atx_list_options_init(&opts);
    AtxError err;
    atx_error_clear(&err);

    double t1 = now_ms();
    AtxDirListing l;
    if (atx_dir_scan(dir, &opts, &l, &err) != 0) {
        fprintf(stderr, "scan failed: %s\n", err.message);
        return 1;
    }
    double t_scan = now_ms() - t1;
    if (l.count != n) {
        fprintf(stderr, "count mismatch: %zu != %zu\n", l.count, n);
        return 1;
    }

    double t2 = now_ms();
    atx_dir_listing_load_stats(&l);
    double t_stat = now_ms() - t2;

    double t3 = now_ms();
    atx_list_options_init(&opts);
    opts.sort_key = ATX_SORT_NAME;
    opts.sort_descending = false;
    atx_dir_listing_sort(&l, &opts, &err);
    double t_sort_name = now_ms() - t3;

    double t4 = now_ms();
    opts.sort_key = ATX_SORT_SIZE;
    atx_dir_listing_sort(&l, &opts, &err);
    double t_sort_size = now_ms() - t4;

    double t5 = now_ms();
    opts.sort_key = ATX_SORT_MODIFIED;
    atx_dir_listing_sort(&l, &opts, &err);
    double t_sort_mtime = now_ms() - t5;

    printf("entries: %zu\n", n);
    printf("create:       %8.2f ms\n", t_create);
    printf("scan+sort:    %8.2f ms (names + d_type only)\n", t_scan);
    printf("stat all:     %8.2f ms\n", t_stat);
    printf("sort name:    %8.2f ms\n", t_sort_name);
    printf("sort size:    %8.2f ms\n", t_sort_size);
    printf("sort mtime:   %8.2f ms\n", t_sort_mtime);
    printf("stat failures: %zu\n", l.stat_failures);

    atx_dir_listing_free(&l);
    (void)nftw(dir, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
    return 0;
}
