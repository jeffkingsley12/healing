#include "core/core_internal.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

const char *hbme_status_string(hbme_status_t status)
{
    switch (status) {
    case HBME_OK:
        return "HBME_OK";
    case HBME_ERR_INVALID_ARGUMENT:
        return "HBME_ERR_INVALID_ARGUMENT";
    case HBME_ERR_OUT_OF_MEMORY:
        return "HBME_ERR_OUT_OF_MEMORY";
    case HBME_ERR_LIMIT_EXCEEDED:
        return "HBME_ERR_LIMIT_EXCEEDED";
    case HBME_ERR_UNSUPPORTED_FORMAT:
        return "HBME_ERR_UNSUPPORTED_FORMAT";
    case HBME_ERR_INVALID_DATA:
        return "HBME_ERR_INVALID_DATA";
    case HBME_ERR_NUMERIC_FAILURE:
        return "HBME_ERR_NUMERIC_FAILURE";
    case HBME_ERR_IO:
        return "HBME_ERR_IO";
    case HBME_ERR_INTERNAL:
        return "HBME_ERR_INTERNAL";
    default:
        return "HBME_ERR_UNKNOWN";
    }
}

void hbme_error_clear(hbme_error_t *error)
{
    if (error == NULL) {
        return;
    }
    error->code = HBME_OK;
    error->message[0] = '\0';
}

void hbme_error_set(hbme_error_t *error, hbme_status_t code, const char *fmt, ...)
{
    va_list args;

    if (error == NULL) {
        return;
    }
    error->code = code;
    if (fmt == NULL) {
        error->message[0] = '\0';
        return;
    }
    va_start(args, fmt);
    (void)vsnprintf(error->message, sizeof(error->message), fmt, args);
    va_end(args);
    error->message[sizeof(error->message) - 1u] = '\0';
}
