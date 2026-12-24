#include "ui/debug.h"

#include <stdarg.h>
#include <stdio.h>

static bool g_debug_enabled = false;
static gint64 g_debug_start = 0;

void atx_ui_debug_init(bool enabled) {
    g_debug_enabled = enabled;
    if (enabled && !g_debug_start) g_debug_start = g_get_monotonic_time();
}

bool atx_ui_debug_enabled(void) { return g_debug_enabled; }

void atx_ui_debug(const char *fmt, ...) {
    if (!g_debug_enabled || !fmt) return;
    if (!g_debug_start) g_debug_start = g_get_monotonic_time();
    gint64 now = g_get_monotonic_time();
    double elapsed = (double)(now - g_debug_start) / 1e6;
    va_list ap;
    va_start(ap, fmt);
    flockfile(stderr);
    fprintf(stderr, "[atex-ui %8.3fs] ", elapsed);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    fflush(stderr);
    funlockfile(stderr);
    va_end(ap);
}
