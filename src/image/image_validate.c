#include "image/image_internal.h"

#include <math.h>
#include <string.h>

void hbme_fp_options_init(hbme_fp_options_t *options)
{
    if (options == NULL) {
        return;
    }
    memset(options, 0, sizeof(*options));
    options->struct_size = (uint32_t)sizeof(*options);
    options->patch_size_px = HBME_FP_DEFAULT_PATCH_SIZE;
    options->patch_step_px = HBME_FP_DEFAULT_PATCH_STEP;
    options->min_ridge_cycles_per_px = 0.0;
    options->max_ridge_cycles_per_px = 0.0;
    options->local_contrast_normalization = 1u;
    options->reject_low_contrast_patches = 1u;
}

hbme_status_t hbme_fp_validate_inputs(
    const hbme_context_t *context,
    const hbme_gray8_image_t *image,
    const hbme_fp_options_t *options,
    hbme_fp_options_t *out_effective_options,
    int *out_physical_scale_available,
    hbme_error_t *error)
{
    hbme_fp_options_t eff;
    uint64_t pixel_count = 0u;
    size_t total_bytes = 0u;
    int has_ppi_x;
    int has_ppi_y;

    if (context == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "context must not be NULL");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (image == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "image must not be NULL");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (image->struct_size != (uint32_t)sizeof(*image)) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Unsupported hbme_gray8_image_t struct_size: %u (expected %zu)",
                       image->struct_size, sizeof(*image));
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (image->pixels == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "image->pixels must not be NULL");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (image->width == 0u || image->height == 0u) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "image dimensions must be positive (got %ux%u)",
                       image->width, image->height);
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (image->stride_bytes < (size_t)image->width) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "image->stride_bytes (%zu) must be >= width (%u)",
                       image->stride_bytes, image->width);
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (!hbme_checked_mul_u64((uint64_t)image->width, (uint64_t)image->height, &pixel_count)) {
        hbme_error_set(error, HBME_ERR_LIMIT_EXCEEDED,
                       "image pixel count overflow for %ux%u",
                       image->width, image->height);
        return HBME_ERR_LIMIT_EXCEEDED;
    }
    if (pixel_count > context->config.max_image_pixels) {
        hbme_error_set(error, HBME_ERR_LIMIT_EXCEEDED,
                       "image pixel count (%llu) exceeds limit (%llu)",
                       (unsigned long long)pixel_count,
                       (unsigned long long)context->config.max_image_pixels);
        return HBME_ERR_LIMIT_EXCEEDED;
    }
    if (!hbme_checked_mul_size(image->stride_bytes, (size_t)image->height, &total_bytes)) {
        hbme_error_set(error, HBME_ERR_LIMIT_EXCEEDED,
                       "image byte size overflow for stride=%zu height=%u",
                       image->stride_bytes, image->height);
        return HBME_ERR_LIMIT_EXCEEDED;
    }

    if (!isfinite(image->ppi_x) || !isfinite(image->ppi_y) ||
        image->ppi_x < 0.0 || image->ppi_y < 0.0) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "image PPI values must be finite and non-negative");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    has_ppi_x = (image->ppi_x > 0.0);
    has_ppi_y = (image->ppi_y > 0.0);
    if (has_ppi_x != has_ppi_y) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Both ppi_x and ppi_y must be positive or both must be zero");
        return HBME_ERR_INVALID_ARGUMENT;
    }

    if (options == NULL) {
        hbme_fp_options_init(&eff);
    } else {
        if (options->struct_size != (uint32_t)sizeof(*options)) {
            hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                           "Unsupported hbme_fp_options_t struct_size: %u (expected %zu)",
                           options->struct_size, sizeof(*options));
            return HBME_ERR_INVALID_ARGUMENT;
        }
        eff = *options;
    }

    if (eff.patch_size_px < HBME_FP_MIN_PATCH_SIZE) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "patch_size_px (%u) must be >= %u",
                       eff.patch_size_px, HBME_FP_MIN_PATCH_SIZE);
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (eff.patch_step_px == 0u) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "patch_step_px must be > 0");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (eff.patch_size_px > image->width || eff.patch_size_px > image->height) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "patch_size_px (%u) exceeds image dimensions (%ux%u)",
                       eff.patch_size_px, image->width, image->height);
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (eff.local_contrast_normalization > 1u || eff.reject_low_contrast_patches > 1u) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Fingerprint boolean options must be 0 or 1");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (!isfinite(eff.min_ridge_cycles_per_px) || !isfinite(eff.max_ridge_cycles_per_px)) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Fingerprint frequency band must be finite");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (!(eff.min_ridge_cycles_per_px == 0.0 && eff.max_ridge_cycles_per_px == 0.0)) {
        if (eff.min_ridge_cycles_per_px <= 0.0 ||
            eff.max_ridge_cycles_per_px <= eff.min_ridge_cycles_per_px ||
            eff.max_ridge_cycles_per_px > 0.5) {
            hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                           "Invalid frequency search band [%.6g, %.6g] cycles/px "
                           "(expected 0 < min < max <= 0.5, or both 0 for auto)",
                           eff.min_ridge_cycles_per_px, eff.max_ridge_cycles_per_px);
            return HBME_ERR_INVALID_ARGUMENT;
        }
    }

    *out_effective_options = eff;
    *out_physical_scale_available = (has_ppi_x && has_ppi_y);
    return HBME_OK;
}
