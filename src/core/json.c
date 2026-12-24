#include "core/json.h"

#include <stdlib.h>
#include <string.h>

/* Validate one UTF-8 sequence at s; return its length or 0 if invalid. */
static size_t utf8_seq_len(const unsigned char *s) {
    unsigned char c = s[0];
    if (c < 0x80) return 1;
    if (c >= 0xC2 && c <= 0xDF) {
        if ((s[1] & 0xC0) == 0x80) return 2;
        return 0;
    }
    if (c >= 0xE0 && c <= 0xEF) {
        unsigned char c1 = s[1], c2 = s[2];
        if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80) return 0;
        if (c == 0xE0 && c1 < 0xA0) return 0;
        if (c == 0xED && c1 >= 0xA0) return 0; /* surrogate */
        return 3;
    }
    if (c >= 0xF0 && c <= 0xF4) {
        unsigned char c1 = s[1], c2 = s[2], c3 = s[3];
        if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80 || (c3 & 0xC0) != 0x80)
            return 0;
        if (c == 0xF0 && c1 < 0x90) return 0;
        if (c == 0xF4 && c1 >= 0x90) return 0;
        return 4;
    }
    return 0;
}

static size_t escaped_len(const unsigned char *s) {
    size_t len = 2; /* quotes */
    while (*s) {
        unsigned char c = *s;
        if (c == '"' || c == '\\' || c == '\b' || c == '\f' ||
            c == '\n' || c == '\r' || c == '\t') {
            len += 2;
            s++;
        } else if (c < 0x20 || c == 0x7F) {
            len += 6; /* \u00XX */
            s++;
        } else if (c < 0x80) {
            len += 1;
            s++;
        } else {
            size_t n = utf8_seq_len(s);
            if (n == 0) {
                len += 3; /* U+FFFD as UTF-8 bytes, no escapes needed */
                s++;
            } else {
                len += n;
                s += n;
            }
        }
    }
    return len;
}

char *atx_json_quote(const char *s, AtxError *err) {
    if (!s) s = "";
    const unsigned char *p = (const unsigned char *)s;
    size_t need = escaped_len(p);
    char *out = malloc(need + 1);
    if (!out) {
        atx_error_set(err, ATX_ERR_NOMEM, "out of memory");
        return NULL;
    }
    char *q = out;
    *q++ = '"';
    while (*p) {
        unsigned char c = *p;
        switch (c) {
            case '"': *q++ = '\\'; *q++ = '"'; p++; break;
            case '\\': *q++ = '\\'; *q++ = '\\'; p++; break;
            case '\b': *q++ = '\\'; *q++ = 'b'; p++; break;
            case '\f': *q++ = '\\'; *q++ = 'f'; p++; break;
            case '\n': *q++ = '\\'; *q++ = 'n'; p++; break;
            case '\r': *q++ = '\\'; *q++ = 'r'; p++; break;
            case '\t': *q++ = '\\'; *q++ = 't'; p++; break;
            default:
                if (c < 0x20 || c == 0x7F) {
                    static const char hex[] = "0123456789abcdef";
                    *q++ = '\\'; *q++ = 'u'; *q++ = '0'; *q++ = '0';
                    *q++ = hex[(c >> 4) & 0xF];
                    *q++ = hex[c & 0xF];
                    p++;
                } else if (c < 0x80) {
                    *q++ = (char)c;
                    p++;
                } else {
                    size_t n = utf8_seq_len(p);
                    if (n == 0) {
                        *q++ = (char)0xEF;
                        *q++ = (char)0xBF;
                        *q++ = (char)0xBD;
                        p++;
                    } else {
                        memcpy(q, p, n);
                        q += n;
                        p += n;
                    }
                }
                break;
        }
    }
    *q++ = '"';
    *q = '\0';
    return out;
}
