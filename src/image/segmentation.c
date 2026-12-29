#include "image/image_internal.h"

int hbme_fp_patch_passes_contrast(
    double std_dev,
    uint8_t reject_low_contrast)
{
    if (!reject_low_contrast) {
        return 1;
    }
    return (std_dev >= HBME_FP_MIN_CONTRAST_STD);
}

void hbme_fp_prepare_patch(
    double *patch,
    size_t n,
    double mean,
    double std_dev,
    uint8_t local_contrast_normalization,
    const double *window_1d)
{
    size_t r;
    size_t c;
    double inv_std = 1.0;

    if (local_contrast_normalization && std_dev > 1e-12) {
        inv_std = 1.0 / std_dev;
    }

    for (r = 0u; r < n; ++r) {
        double wr = window_1d[r];
        double *row = patch + r * n;
        for (c = 0u; c < n; ++c) {
            row[c] = ((row[c] - mean) * inv_std) * (wr * window_1d[c]);
        }
    }
}
