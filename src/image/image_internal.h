#ifndef HBME_IMAGE_INTERNAL_H
#define HBME_IMAGE_INTERNAL_H

#include "core/core_internal.h"
#include "fft/fft_backend.h"

#include <stddef.h>
#include <stdint.h>

#define HBME_FP_DEFAULT_PATCH_SIZE 64u
#define HBME_FP_DEFAULT_PATCH_STEP 32u
#define HBME_FP_MIN_PATCH_SIZE 32u
#define HBME_FP_MIN_CONTRAST_STD 5.0
#define HBME_FP_MIN_PEAK_CONTRAST_DB 9.0
#define HBME_FP_MIN_CONFIDENCE 0.25
#define HBME_FP_DEFAULT_MAX_CYCLES_PER_PX 0.45

typedef struct hbme_fft2d_plan {
    size_t n;
    size_t cols; /* n / 2 + 1 */
    hbme_fftr_plan_1d_t *row_plan;
    hbme_fft_plan_1d_t *col_plan;
    hbme_complex_t *col_in;
    hbme_complex_t *col_out;
} hbme_fft2d_plan_t;

hbme_status_t hbme_fp_validate_inputs(
    const hbme_context_t *context,
    const hbme_gray8_image_t *image,
    const hbme_fp_options_t *options,
    hbme_fp_options_t *out_effective_options,
    int *out_physical_scale_available,
    hbme_error_t *error);

void hbme_fp_extract_patch_gray8(
    const hbme_gray8_image_t *image,
    uint32_t x0,
    uint32_t y0,
    uint32_t patch_size,
    double *out_patch,
    double *out_mean,
    double *out_std);

int hbme_fp_patch_passes_contrast(
    double std_dev,
    uint8_t reject_low_contrast);

void hbme_fp_prepare_patch(
    double *patch,
    size_t n,
    double mean,
    double std_dev,
    uint8_t local_contrast_normalization,
    const double *window_1d);

hbme_fft2d_plan_t *hbme_fft2d_plan_create(size_t n);
int hbme_fft2d_exec(
    hbme_fft2d_plan_t *plan,
    const double *in_real,
    hbme_complex_t *out_spectrum);
void hbme_fft2d_plan_destroy(hbme_fft2d_plan_t *plan);

void hbme_fp_analyze_patch_spectrum(
    const hbme_complex_t *spectrum,
    size_t n,
    double min_cycles_per_px,
    double max_cycles_per_px,
    double ppi_x,
    double ppi_y,
    int physical_scale_available,
    uint8_t reject_low_contrast,
    hbme_fp_patch_feature_t *out_feature);

#endif /* HBME_IMAGE_INTERNAL_H */
