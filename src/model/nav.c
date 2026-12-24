#include "model/nav.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "core/paths.h"

static char *dup_str(const char *s, AtxError *err) {
    size_t n = strlen(s) + 1;
    char *out = malloc(n);
    if (!out) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return NULL;
    }
    memcpy(out, s, n);
    return out;
}

void atx_nav_init(AtxNav *nav, const char *home) {
    if (!nav) return;
    memset(nav, 0, sizeof *nav);
    if (home && home[0]) {
        size_t n = strlen(home) + 1;
        nav->home = malloc(n);
        if (nav->home) memcpy(nav->home, home, n);
    }
}

void atx_nav_free(AtxNav *nav) {
    if (!nav) return;
    free(nav->current);
    free(nav->home);
    for (size_t i = 0; i < nav->back_count; i++) free(nav->back[i]);
    free(nav->back);
    for (size_t i = 0; i < nav->forward_count; i++) free(nav->forward[i]);
    free(nav->forward);
    memset(nav, 0, sizeof *nav);
}

/* Push onto a bounded history stack, dropping the oldest entry when full. */
static int history_push(char ***stack, size_t *count, const char *path,
                        AtxError *err) {
    char *copy = dup_str(path, err);
    if (!copy) return -1;
    size_t new_count = *count >= ATX_NAV_HISTORY_LIMIT ? *count : *count + 1;
    char **n = realloc(*stack, (new_count + 1) * sizeof **stack);
    if (!n) {
        free(copy);
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return -1;
    }
    *stack = n;
    if (*count >= ATX_NAV_HISTORY_LIMIT) {
        free((*stack)[0]);
        memmove(*stack, *stack + 1, (*count - 1) * sizeof **stack);
        (*count)--;
    }
    (*stack)[(*count)++] = copy;
    return 0;
}

/* Resolve a user path to an absolute, lexically normalized path. */
static char *resolve_path(const AtxNav *nav, const char *path, AtxError *err) {
    char *expanded = atx_path_expand_home(path, nav->home, err);
    if (!expanded) return NULL;
    char *joined = NULL;
    if (expanded[0] == '/') {
        joined = expanded;
    } else {
        char cwd[PATH_MAX];
        const char *base = nav->current;
        if (!base) {
            if (getcwd(cwd, sizeof cwd)) base = cwd;
        }
        if (base) {
            joined = atx_path_join(base, expanded, err);
            free(expanded);
            if (!joined) return NULL;
        } else {
            joined = expanded;
        }
    }
    char *norm = atx_path_normalize(joined, err);
    free(joined);
    return norm;
}

int atx_nav_go(AtxNav *nav, const char *path, AtxError *err) {
    if (!nav || !path || !path[0]) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid path");
        return -1;
    }
    char *resolved = resolve_path(nav, path, err);
    if (!resolved) return -1;
    if (nav->current && strcmp(nav->current, resolved) == 0) {
        free(resolved);
        return 0;
    }
    if (nav->current) {
        if (history_push(&nav->back, &nav->back_count, nav->current, err) != 0) {
            free(resolved);
            return -1;
        }
    }
    for (size_t i = 0; i < nav->forward_count; i++) free(nav->forward[i]);
    free(nav->forward);
    nav->forward = NULL;
    nav->forward_count = 0;
    free(nav->current);
    nav->current = resolved;
    return 0;
}

int atx_nav_back(AtxNav *nav, AtxError *err) {
    if (!nav) {
        atx_error_set(err, ATX_ERR_INVALID, "null nav");
        return -1;
    }
    if (nav->back_count == 0) return 0;
    char *target = nav->back[nav->back_count - 1];
    if (nav->current) {
        if (history_push(&nav->forward, &nav->forward_count, nav->current,
                         err) != 0)
            return -1;
    }
    nav->back_count--;
    free(nav->current);
    nav->current = target;
    return 1;
}

int atx_nav_forward(AtxNav *nav, AtxError *err) {
    if (!nav) {
        atx_error_set(err, ATX_ERR_INVALID, "null nav");
        return -1;
    }
    if (nav->forward_count == 0) return 0;
    char *target = nav->forward[nav->forward_count - 1];
    if (nav->current) {
        if (history_push(&nav->back, &nav->back_count, nav->current, err) != 0)
            return -1;
    }
    nav->forward_count--;
    free(nav->current);
    nav->current = target;
    return 1;
}

int atx_nav_up(AtxNav *nav, AtxError *err) {
    if (!nav || !nav->current) {
        atx_error_set(err, ATX_ERR_INVALID, "no current directory");
        return -1;
    }
    if (strcmp(nav->current, "/") == 0) return 0;
    char *parent = atx_path_dirname_dup(nav->current, err);
    if (!parent) return -1;
    if (strcmp(parent, nav->current) == 0) {
        free(parent);
        return 0;
    }
    int rc = atx_nav_go(nav, parent, err);
    free(parent);
    if (rc != 0) return -1;
    return 1;
}

bool atx_nav_can_back(const AtxNav *nav) {
    return nav && nav->back_count > 0;
}

bool atx_nav_can_forward(const AtxNav *nav) {
    return nav && nav->forward_count > 0;
}

int atx_breadcrumb_build(const char *path, AtxBreadcrumb *out, AtxError *err) {
    if (!path || !path[0] || !out) {
        atx_error_set(err, ATX_ERR_INVALID, "invalid path");
        return -1;
    }
    memset(out, 0, sizeof *out);
    char *norm = atx_path_normalize(path, err);
    if (!norm) return -1;
    if (norm[0] != '/') {
        free(norm);
        atx_error_set(err, ATX_ERR_INVALID, "path must be absolute: %s", path);
        return -1;
    }

    /* Count components (plus root) to allocate once. */
    size_t parts = 1;
    int in_component = 0;
    for (const char *p = norm + 1; *p; p++) {
        if (*p == '/') {
            in_component = 0;
        } else if (!in_component) {
            in_component = 1;
            parts++;
        }
    }
    char *prefix = NULL;
    AtxCrumbs *items = calloc(parts, sizeof *items);
    if (!items) {
        free(norm);
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return -1;
    }

    /* Root crumb. Count it now so partial allocations are freed on failure. */
    out->items = items;
    out->count = 1;
    items[0].label = dup_str("/", err);
    if (!items[0].label) goto fail;
    items[0].path = dup_str("/", err);
    if (!items[0].path) goto fail;

    const char *p = norm + 1;
    while (*p) {
        const char *start = p;
        while (*p && *p != '/') p++;
        size_t len = (size_t)(p - start);
        if (len > 0) {
            size_t plen = prefix ? strlen(prefix) : 0;
            char *nprefix = malloc(plen + len + 2);
            if (!nprefix) {
                atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
                goto fail;
            }
            if (prefix) memcpy(nprefix, prefix, plen);
            nprefix[plen] = '/';
            memcpy(nprefix + plen + 1, start, len);
            nprefix[plen + len + 1] = '\0';
            free(prefix);
            prefix = nprefix;

            char *label = malloc(len + 1);
            if (!label) {
                atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
                goto fail;
            }
            memcpy(label, start, len);
            label[len] = '\0';
            char *crumb_path = dup_str(prefix, err);
            if (!crumb_path) {
                free(label);
                goto fail;
            }
            items[out->count].label = label;
            items[out->count].path = crumb_path;
            out->count++;
        }
        if (*p == '/') p++;
    }
    free(prefix);
    free(norm);
    return 0;

fail:
    free(prefix);
    free(norm);
    atx_breadcrumb_free(out);
    return -1;
}

void atx_breadcrumb_free(AtxBreadcrumb *crumbs) {
    if (!crumbs) return;
    for (size_t i = 0; i < crumbs->count; i++) {
        free(crumbs->items[i].label);
        free(crumbs->items[i].path);
    }
    free(crumbs->items);
    memset(crumbs, 0, sizeof *crumbs);
}
