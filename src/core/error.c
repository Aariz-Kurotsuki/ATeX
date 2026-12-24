#include "core/error.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void atx_error_clear(AtxError *err) {
    if (!err) return;
    err->code = ATX_OK;
    err->message[0] = '\0';
}

const char *atx_error_code_name(AtxErrorCode code) {
    switch (code) {
        case ATX_OK: return "ok";
        case ATX_ERR_INVALID: return "invalid";
        case ATX_ERR_NOMEM: return "out of memory";
        case ATX_ERR_IO: return "I/O error";
        case ATX_ERR_NOT_FOUND: return "not found";
        case ATX_ERR_PERM: return "permission denied";
        case ATX_ERR_EXISTS: return "already exists";
        case ATX_ERR_NOT_DIR: return "not a directory";
        case ATX_ERR_IS_DIR: return "is a directory";
        case ATX_ERR_NOT_EMPTY: return "directory not empty";
        case ATX_ERR_UNSUPPORTED: return "unsupported";
        case ATX_ERR_CANCELED: return "canceled";
        case ATX_ERR_CROSS_DEVICE: return "cross-device link";
        case ATX_ERR_TOO_LARGE: return "too large";
    }
    return "unknown error";
}

void atx_error_set(AtxError *err, AtxErrorCode code, const char *fmt, ...) {
    if (!err) return;
    err->code = code;
    if (!fmt) {
        snprintf(err->message, sizeof err->message, "%s", atx_error_code_name(code));
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err->message, sizeof err->message, fmt, ap);
    va_end(ap);
}

void atx_error_set_errno(AtxError *err, AtxErrorCode code, int saved_errno,
                         const char *path) {
    if (!err) return;
    err->code = code;
    const char *what = strerror(saved_errno);
    if (path && path[0])
        snprintf(err->message, sizeof err->message, "%s: %s", path, what);
    else
        snprintf(err->message, sizeof err->message, "%s", what);
}
