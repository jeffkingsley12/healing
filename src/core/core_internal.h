#ifndef HBME_CORE_INTERNAL_H
#define HBME_CORE_INTERNAL_H

#include "hbme/hbme.h"

#include <stddef.h>
#include <stdint.h>

#define HBME_PI 3.14159265358979323846264338327950288
#define HBME_MM_PER_INCH 25.4
#define HBME_STANDARD_GRAVITY_M_S2 9.80665

#define HBME_DEFAULT_MAX_IMAGE_PIXELS 67108864ULL /* 64 million pixels */
#define HBME_DEFAULT_MAX_SIGNAL_FRAMES 10000000ULL /* 10 million frames */

struct hbme_context {
    hbme_context_config_t config;
};

void hbme_error_clear(hbme_error_t *error);
#if defined(__GNUC__) || defined(__clang__)
#define HBME_PRINTF_LIKE(fmt_index, first_arg) \
    __attribute__((format(printf, fmt_index, first_arg)))
#else
#define HBME_PRINTF_LIKE(fmt_index, first_arg)
#endif

void hbme_error_set(hbme_error_t *error, hbme_status_t code, const char *fmt, ...)
    HBME_PRINTF_LIKE(3, 4);

int hbme_checked_mul_u64(uint64_t a, uint64_t b, uint64_t *out);
int hbme_checked_mul_size(size_t a, size_t b, size_t *out);
int hbme_checked_add_size(size_t a, size_t b, size_t *out);
int hbme_is_finite_array(const double *data, size_t count);

#endif /* HBME_CORE_INTERNAL_H */
