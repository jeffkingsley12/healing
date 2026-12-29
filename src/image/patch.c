#include "image/image_internal.h"
#include "signal/signal_internal.h"

#include <stdlib.h>
#include <string.h>

static int cmp_double_asc(const void *a, const void *b)
{
    double da = *(const double *)a;
    double db = *(const double *)b;
    if (da < db) {
        return -1;
    }
    if (da > db) {
        return 1;
    }
    return 0;
}

static double compute_median(double *values, size_t count)
{
    if (count == 0u) {
        return 0.0;
    }
    qsort(values, count, sizeof(*values), cmp_double_asc);
    if ((count % 2u) == 1u) {
        return values[count / 2u];
    }
    return 0.5 * (values[count / 2u - 1u] + values[count / 2u]);
}

void hbme_fp_result_destroy(hbme_fp_result_t *result)
{
    if (result == NULL) {
        return;
    }
    free(result->patches);
    memset(result, 0, sizeof(*result));
}

hbme_status_t hbme_fp_analyze(
    hbme_context_t *context,
    const hbme_gray8_image_t *image,
    const hbme_fp_options_t *options,
    hbme_fp_result_t *out_result,
    hbme_error_t *error)
{
    hbme_fp_options_t eff;
    int physical_scale = 0;
    hbme_status_t st;
    uint32_t patch_sz;
    uint32_t step;
    size_t n;
    size_t cols;
    size_t nx;
    size_t ny;
    size_t patch_count;
    size_t patch_area;
    size_t spec_count;
    double min_f;
    double max_f;
    double *window_1d = NULL;
    double *patch_buf = NULL;
    hbme_complex_t *spectrum = NULL;
    hbme_fft2d_plan_t *fft_plan = NULL;
    hbme_fp_patch_feature_t *patches = NULL;
    double *valid_px = NULL;
    double *valid_mm = NULL;
    size_t valid_count = 0u;
    double sum_px = 0.0;
    double sum_mm = 0.0;
    size_t ry;
    size_t rx;
    size_t idx = 0u;

    hbme_error_clear(error);
    if (out_result == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "out_result must not be NULL");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    memset(out_result, 0, sizeof(*out_result));
    out_result->struct_size = (uint32_t)sizeof(*out_result);

    st = hbme_fp_validate_inputs(context, image, options, &eff, &physical_scale, error);
    if (st != HBME_OK) {
        return st;
    }

    patch_sz = eff.patch_size_px;
    step = eff.patch_step_px;
    n = (size_t)patch_sz;
    cols = n / 2u + 1u;

    nx = (size_t)((image->width - patch_sz) / step) + 1u;
    ny = (size_t)((image->height - patch_sz) / step) + 1u;

    if (!hbme_checked_mul_size(nx, ny, &patch_count) ||
        !hbme_checked_mul_size(n, n, &patch_area) ||
        !hbme_checked_mul_size(n, cols, &spec_count)) {
        hbme_error_set(error, HBME_ERR_LIMIT_EXCEEDED,
                       "Fingerprint patch workspace size overflow");
        return HBME_ERR_LIMIT_EXCEEDED;
    }

    if (eff.min_ridge_cycles_per_px == 0.0 && eff.max_ridge_cycles_per_px == 0.0) {
        min_f = 2.0 / (double)n;
        max_f = HBME_FP_DEFAULT_MAX_CYCLES_PER_PX;
    } else {
        min_f = eff.min_ridge_cycles_per_px;
        max_f = eff.max_ridge_cycles_per_px;
    }

    window_1d = (double *)calloc(n, sizeof(*window_1d));
    patch_buf = (double *)calloc(patch_area, sizeof(*patch_buf));
    spectrum = (hbme_complex_t *)calloc(spec_count, sizeof(*spectrum));
    patches = (hbme_fp_patch_feature_t *)calloc(patch_count, sizeof(*patches));
    fft_plan = hbme_fft2d_plan_create(n);
    if (window_1d == NULL || patch_buf == NULL || spectrum == NULL ||
        patches == NULL || fft_plan == NULL) {
        hbme_error_set(error, HBME_ERR_OUT_OF_MEMORY,
                       "Failed to allocate fingerprint analysis workspace");
        st = HBME_ERR_OUT_OF_MEMORY;
        goto cleanup;
    }

    if (!hbme_window_fill(HBME_WINDOW_HANN, window_1d, n, NULL)) {
        hbme_error_set(error, HBME_ERR_INTERNAL,
                       "Failed to initialize 2D Hann window");
        st = HBME_ERR_INTERNAL;
        goto cleanup;
    }

    for (ry = 0u; ry < ny; ++ry) {
        uint32_t y0 = (uint32_t)(ry * (size_t)step);
        for (rx = 0u; rx < nx; ++rx) {
            uint32_t x0 = (uint32_t)(rx * (size_t)step);
            hbme_fp_patch_feature_t *feat = &patches[idx++];
            double mean = 0.0;
            double std_dev = 0.0;

            feat->x_px = x0;
            feat->y_px = y0;
            feat->width_px = patch_sz;
            feat->height_px = patch_sz;

            hbme_fp_extract_patch_gray8(image, x0, y0, patch_sz, patch_buf, &mean, &std_dev);
            if (!hbme_fp_patch_passes_contrast(std_dev, eff.reject_low_contrast_patches)) {
                feat->flags = 0u;
                continue;
            }

            hbme_fp_prepare_patch(
                patch_buf,
                n,
                mean,
                std_dev,
                eff.local_contrast_normalization,
                window_1d);

            if (!hbme_fft2d_exec(fft_plan, patch_buf, spectrum)) {
                hbme_error_set(error, HBME_ERR_NUMERIC_FAILURE,
                               "2D FFT failed on patch (%u, %u)", x0, y0);
                st = HBME_ERR_NUMERIC_FAILURE;
                goto cleanup;
            }

            hbme_fp_analyze_patch_spectrum(
                spectrum,
                n,
                min_f,
                max_f,
                image->ppi_x,
                image->ppi_y,
                physical_scale,
                eff.reject_low_contrast_patches,
                feat);

            if ((feat->flags & HBME_FP_FEATURE_VALID) != 0u) {
                valid_count += 1u;
                sum_px += feat->ridge_frequency_cycles_per_px;
                if (physical_scale) {
                    sum_mm += feat->ridge_frequency_cycles_per_mm;
                }
            }
        }
    }

    if (valid_count > 0u) {
        size_t i;
        size_t k = 0u;
        valid_px = (double *)calloc(valid_count, sizeof(*valid_px));
        if (valid_px == NULL) {
            hbme_error_set(error, HBME_ERR_OUT_OF_MEMORY,
                           "Failed to allocate fingerprint summary buffer");
            st = HBME_ERR_OUT_OF_MEMORY;
            goto cleanup;
        }
        if (physical_scale) {
            valid_mm = (double *)calloc(valid_count, sizeof(*valid_mm));
            if (valid_mm == NULL) {
                hbme_error_set(error, HBME_ERR_OUT_OF_MEMORY,
                               "Failed to allocate fingerprint summary buffer");
                st = HBME_ERR_OUT_OF_MEMORY;
                goto cleanup;
            }
        }
        for (i = 0u; i < patch_count; ++i) {
            if ((patches[i].flags & HBME_FP_FEATURE_VALID) != 0u) {
                valid_px[k] = patches[i].ridge_frequency_cycles_per_px;
                if (physical_scale) {
                    valid_mm[k] = patches[i].ridge_frequency_cycles_per_mm;
                }
                k += 1u;
            }
        }
        out_result->mean_ridge_frequency_cycles_per_px = sum_px / (double)valid_count;
        out_result->median_ridge_frequency_cycles_per_px = compute_median(valid_px, valid_count);
        if (physical_scale) {
            out_result->mean_ridge_frequency_cycles_per_mm = sum_mm / (double)valid_count;
            out_result->median_ridge_frequency_cycles_per_mm = compute_median(valid_mm, valid_count);
        }
    }

    out_result->patch_count = patch_count;
    out_result->valid_patch_count = valid_count;
    out_result->patches = patches;
    out_result->valid_area_fraction = (patch_count > 0u)
                                          ? ((double)valid_count / (double)patch_count)
                                          : 0.0;
    out_result->physical_scale_available = physical_scale ? 1u : 0u;
    patches = NULL; /* Ownership transferred to out_result. */
    st = HBME_OK;

cleanup:
    free(valid_mm);
    free(valid_px);
    free(patches);
    hbme_fft2d_plan_destroy(fft_plan);
    free(spectrum);
    free(patch_buf);
    free(window_1d);
    return st;
}
