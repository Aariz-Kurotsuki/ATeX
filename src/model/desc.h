#ifndef ATX_MODEL_DESC_H
#define ATX_MODEL_DESC_H

#include <stddef.h>

#include "core/error.h"
#include "core/paths.h"

/* Maximum length of one description, in UTF-8 characters. */
#define ATX_DESC_MAX_CHARS 160

typedef struct {
    char *path;
    char *text;
} AtxDescription;

/* Sorted list of absolute normalized path -> short description pairs. Lookups
 * use binary search, so drawing a directory costs O(log n) per item. */
typedef struct {
    AtxDescription *items;
    size_t count;
    size_t cap;
} AtxDescriptionStore;

void atx_desc_init(AtxDescriptionStore *store);
void atx_desc_free(AtxDescriptionStore *store);

/* <data_home>/atex/descriptions.tsv  (allocated; free with free()). */
char *atx_desc_store_path(const AtxDirs *dirs, AtxError *err);

/* Missing store file is not an error (empty store). Malformed lines and
 * entries over the limit are skipped defensively. */
int atx_desc_load(AtxDescriptionStore *store, const AtxDirs *dirs,
                  AtxError *err);
int atx_desc_save(const AtxDescriptionStore *store, const AtxDirs *dirs,
                  AtxError *err);

/* Exact lookup by normalized absolute path. Returns borrowed pointer or NULL. */
const char *atx_desc_get(const AtxDescriptionStore *store, const char *path);

/* UTF-8 character count (never touches the text). */
size_t atx_desc_char_count(const char *text);

/* Set or clear (empty/whitespace text removes) a description and persist the
 * store. Input is trimmed, control characters become spaces, and more than
 * ATX_DESC_MAX_CHARS characters is rejected with ATX_ERR_INVALID. On a save
 * failure the in-memory store is rolled back. */
int atx_desc_set(AtxDescriptionStore *store, const AtxDirs *dirs,
                 const char *path, const char *text, AtxError *err);
int atx_desc_remove(AtxDescriptionStore *store, const AtxDirs *dirs,
                    const char *path, AtxError *err);
/* Follow a rename/move of the file itself. Does nothing if old has no entry. */
int atx_desc_rename(AtxDescriptionStore *store, const AtxDirs *dirs,
                    const char *old_path, const char *new_path, AtxError *err);

#endif
