#include "image/image_internal.h"

#include <math.h>

void hbme_fp_extract_patch_gray8(
    const hbme_gray8_image_t *image,
    uint32_t x0,
    uint32_t y0,
    uint32_t patch_size,
    double *out_patch,
    double *out_mean,
    double *out_std)
{
    uint32_t r;
    uint32_t c;
    double sum = 0.0;
    double sum_sq = 0.0;
    double count = (double)patch_size * (double)patch_size;
    double mean;
    double var;

    for (r = 0u; r < patch_size; ++r) {
        const uint8_t *row = image->pixels + (size_t)(y0 + r) * image->stride_bytes + (size_t)x0;
        double *dst = out_patch + (size_t)r * (size_t)patch_size;
        for (c = 0u; c < patch_size; ++c) {
            double v = (double)row[c];
            dst[c] = v;
            sum += v;
        }
    }

    mean = sum / count;
    for (r = 0u; r < patch_size; ++r) {
        const double *dst = out_patch + (size_t)r * (size_t)patch_size;
        for (c = 0u; c < patch_size; ++c) {
            double d = dst[c] - mean;
            sum_sq += d * d;
        }
    }
    var = sum_sq / count;
    *out_mean = mean;
    *out_std = (var > 0.0) ? sqrt(var) : 0.0;
}
