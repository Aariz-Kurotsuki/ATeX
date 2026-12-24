#ifndef ATX_CORE_JSON_H
#define ATX_CORE_JSON_H

#include "core/error.h"

/* Return a malloc'd JSON string literal (including quotes) for a byte string.
 * Valid UTF-8 passes through; control bytes and JSON metacharacters are
 * escaped; invalid UTF-8 bytes are replaced with U+FFFD so output is always
 * valid JSON. */
char *atx_json_quote(const char *s, AtxError *err);

#endif
