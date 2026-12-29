#include "core/core_internal.h"

#include <math.h>

int hbme_checked_mul_u64(uint64_t a, uint64_t b, uint64_t *out)
{
    if (out == NULL) {
        return 0;
    }
    if (a != 0u && b > UINT64_MAX / a) {
        return 0;
    }
    *out = a * b;
    return 1;
}

int hbme_checked_mul_size(size_t a, size_t b, size_t *out)
{
    if (out == NULL) {
        return 0;
    }
    if (a != 0u && b > SIZE_MAX / a) {
        return 0;
    }
    *out = a * b;
    return 1;
}

int hbme_checked_add_size(size_t a, size_t b, size_t *out)
{
    if (out == NULL) {
        return 0;
    }
    if (b > SIZE_MAX - a) {
        return 0;
    }
    *out = a + b;
    return 1;
}

int hbme_is_finite_array(const double *data, size_t count)
{
    size_t i;

    if (data == NULL && count > 0u) {
        return 0;
    }
    for (i = 0u; i < count; ++i) {
        if (!isfinite(data[i])) {
            return 0;
        }
    }
    return 1;
}
