#ifndef ATX_CORE_ERROR_H
#define ATX_CORE_ERROR_H

#include <stddef.h>

typedef enum {
    ATX_OK = 0,
    ATX_ERR_INVALID,
    ATX_ERR_NOMEM,
    ATX_ERR_IO,
    ATX_ERR_NOT_FOUND,
    ATX_ERR_PERM,
    ATX_ERR_EXISTS,
    ATX_ERR_NOT_DIR,
    ATX_ERR_IS_DIR,
    ATX_ERR_NOT_EMPTY,
    ATX_ERR_UNSUPPORTED,
    ATX_ERR_CANCELED,
    ATX_ERR_CROSS_DEVICE,
    ATX_ERR_TOO_LARGE
} AtxErrorCode;

typedef struct {
    AtxErrorCode code;
    char message[512];
} AtxError;

void atx_error_clear(AtxError *err);
const char *atx_error_code_name(AtxErrorCode code);
void atx_error_set(AtxError *err, AtxErrorCode code, const char *fmt, ...);
void atx_error_set_errno(AtxError *err, AtxErrorCode code, int saved_errno,
                         const char *path);

#endif
