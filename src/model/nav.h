#ifndef ATX_MODEL_NAV_H
#define ATX_MODEL_NAV_H

#include <stdbool.h>
#include <stddef.h>

#include "core/error.h"

#define ATX_NAV_HISTORY_LIMIT 256

typedef struct {
    char *current;
    char *home;
    char **back;
    size_t back_count;
    char **forward;
    size_t forward_count;
} AtxNav;

typedef struct {
    char *label;
    char *path;
} AtxCrumbs;

typedef struct {
    AtxCrumbs *items;
    size_t count;
} AtxBreadcrumb;

void atx_nav_init(AtxNav *nav, const char *home);
void atx_nav_free(AtxNav *nav);

/* Navigate to path. Expands ~, resolves relative paths against current dir
 * (or cwd if none), normalizes lexically, updates back/forward history.
 * Returns 0 on success (including same-path no-op), -1 with err on failure. */
int atx_nav_go(AtxNav *nav, const char *path, AtxError *err);

/* Return 1 when navigation happened, 0 when unavailable/at root, -1 on error. */
int atx_nav_back(AtxNav *nav, AtxError *err);
int atx_nav_forward(AtxNav *nav, AtxError *err);
int atx_nav_up(AtxNav *nav, AtxError *err);

bool atx_nav_can_back(const AtxNav *nav);
bool atx_nav_can_forward(const AtxNav *nav);

/* Build breadcrumb segments for an absolute (or normalized) path.
 * "/" -> [("/", "/")]; "/a/b" -> [("/", "/"), ("a", "/a"), ("b", "/a/b")]. */
int atx_breadcrumb_build(const char *path, AtxBreadcrumb *out, AtxError *err);
void atx_breadcrumb_free(AtxBreadcrumb *crumbs);

#endif
