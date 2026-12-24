#define _XOPEN_SOURCE 700
#define _POSIX_C_SOURCE 200809L
#include "core/error.h"
#include "core/paths.h"
#include "ops/ops.h"

#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int rm_cb(const char *p, const struct stat *st, int flag, struct FTW *ftw) {
    (void)st; (void)flag; (void)ftw;
    return remove(p);
}

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static void put(const char *path, size_t len) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) { perror(path); exit(1); }
    char buf[65536];
    memset(buf, 'x', sizeof buf);
    size_t left = len;
    while (left > 0) {
        size_t n = left < sizeof buf ? left : sizeof buf;
        if (write(fd, buf, n) != (ssize_t)n) { perror("write"); exit(1); }
        left -= n;
    }
    close(fd);
}

int main(int argc, char **argv) {
    int small = argc > 1 ? atoi(argv[1]) : 2000;
    if (small < 1) small = 2000;
    char tmp[] = "/tmp/atex-bench-copy-XXXXXX";
    char *root = mkdtemp(tmp);
    if (!root) { perror("mkdtemp"); return 1; }
    AtxError err;
    atx_error_clear(&err);
    char big[512], bigdst[512], tree[512], treedst[512], p[768];
    snprintf(big, sizeof big, "%s/big.bin", root);
    snprintf(bigdst, sizeof bigdst, "%s/big-copy.bin", root);
    const size_t bigsize = 64u * 1024u * 1024u;
    put(big, bigsize);

    AtxCopyOptions opts;
    atx_copy_options_init(&opts);
    double t0 = now_ms();
    if (atx_op_copy(big, bigdst, &opts, NULL, &err) != 0) {
        fprintf(stderr, "big copy failed: %s\n", err.message);
        return 1;
    }
    double t1 = now_ms();
    double big_ms = t1 - t0;
    printf("copy 64 MiB: %.2f ms (%.0f MB/s)\n", big_ms,
           big_ms > 0.0 ? (double)bigsize / 1048576.0 / (big_ms / 1000.0) : 0.0);

    snprintf(tree, sizeof tree, "%s/tree", root);
    snprintf(treedst, sizeof treedst, "%s/tree-copy", root);
    for (int d = 0; d * 100 < small; d++) {
        char dir[640];
        snprintf(dir, sizeof dir, "%s/tree/d%03d", root, d);
        AtxError e2;
        atx_error_clear(&e2);
        if (atx_mkdir_p(dir, &e2) != 0) {
            fprintf(stderr, "%s\n", e2.message);
            return 1;
        }
        for (int j = 0; j < 100 && d * 100 + j < small; j++) {
            int i = d * 100 + j;
            snprintf(p, sizeof p, "%s/f%04d.txt", dir, i);
            put(p, 64);
        }
    }
    opts.recursive = true;
    t0 = now_ms();
    if (atx_op_copy(tree, treedst, &opts, NULL, &err) != 0) {
        fprintf(stderr, "tree copy failed: %s\n", err.message);
        return 1;
    }
    t1 = now_ms();
    printf("copy %d small files: %.2f ms\n", small, t1 - t0);

    (void)nftw(root, rm_cb, 32, FTW_DEPTH | FTW_PHYS);
    return 0;
}
