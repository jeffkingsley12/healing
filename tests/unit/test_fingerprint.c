#include "core/core_internal.h"
#include "hbme/hbme.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            return 1;                                                        \
        }                                                                    \
    } while (0)

static void fill_grating(
    uint8_t *px,
    uint32_t w,
    uint32_t h,
    double freq_cyc_per_px,
    double angle_deg,
    double contrast_amp)
{
    /*
     * Orientation convention: ridge tangent clockwise from +x in image coords (+y down).
     * Wave vector perpendicular to tangent: (sin(a), -cos(a)).
     */
    double rad = angle_deg * HBME_PI / 180.0;
    double fx = freq_cyc_per_px * sin(rad);
    double fy = -freq_cyc_per_px * cos(rad);
    uint32_t y, x;

    for (y = 0u; y < h; ++y) {
        for (x = 0u; x < w; ++x) {
            double v = 128.0 + contrast_amp * cos(2.0 * HBME_PI * (fx * (double)x + fy * (double)y));
            if (v < 0.0) v = 0.0;
            if (v > 255.0) v = 255.0;
            px[(size_t)y * (size_t)w + (size_t)x] = (uint8_t)lround(v);
        }
    }
}

static double angular_diff_deg(double a, double b)
{
    double d = fabs(a - b);
    while (d >= 180.0) d -= 180.0;
    if (d > 90.0) d = 180.0 - d;
    return d;
}

int main(void)
{
    static const double angles[8] = { 0.0, 30.0, 45.0, 60.0, 90.0, 120.0, 135.0, 150.0 };
    const uint32_t w = 128u;
    const uint32_t h = 128u;
    const double target_f = 0.125; /* 8 cycles per 64 px patch */
    uint8_t *px = (uint8_t *)calloc((size_t)w * (size_t)h, 1u);
    hbme_context_t *ctx = NULL;
    hbme_fp_options_t opt;
    hbme_gray8_image_t img;
    hbme_fp_result_t res;
    hbme_fp_result_t res2;
    hbme_error_t err;
    size_t a;
    size_t p;

    CHECK(px != NULL);
    CHECK(hbme_context_create(NULL, &ctx, &err) == HBME_OK);
    hbme_fp_options_init(&opt);

    /* Test all 8 orientations at 500 PPI. */
    for (a = 0u; a < 8u; ++a) {
        double max_ang_err = 0.0;
        double bin_width = 1.0 / (double)opt.patch_size_px;
        double expected_mm = target_f * 500.0 / 25.4;

        fill_grating(px, w, h, target_f, angles[a], 80.0);
        memset(&img, 0, sizeof(img));
        img.struct_size = (uint32_t)sizeof(img);
        img.pixels = px;
        img.width = w;
        img.height = h;
        img.stride_bytes = w;
        img.ppi_x = 500.0;
        img.ppi_y = 500.0;

        CHECK(hbme_fp_analyze(ctx, &img, &opt, &res, &err) == HBME_OK);
        CHECK(res.physical_scale_available == 1u);
        CHECK(res.valid_patch_count == res.patch_count);
        CHECK(fabs(res.valid_area_fraction - 1.0) < 1e-12);
        CHECK(fabs(res.median_ridge_frequency_cycles_per_px - target_f) < bin_width);
        CHECK(fabs(res.median_ridge_frequency_cycles_per_mm - expected_mm) < bin_width * 500.0 / 25.4);
        CHECK(fabs(res.mean_ridge_frequency_cycles_per_mm -
                   res.mean_ridge_frequency_cycles_per_px * 500.0 / 25.4) < 1e-9);

        for (p = 0u; p < res.patch_count; ++p) {
            double ae = angular_diff_deg(res.patches[p].ridge_orientation_deg, angles[a]);
            if (ae > max_ang_err) max_ang_err = ae;
            CHECK(res.patches[p].confidence > 0.5);
            CHECK(res.patches[p].peak_contrast_db > 15.0);
            CHECK((res.patches[p].flags & HBME_FP_FEATURE_HAS_CYCLES_PER_MM) != 0u);
        }
        CHECK(max_ang_err < 3.0);
        hbme_fp_result_destroy(&res);
    }

    /* Missing PPI: must NOT emit cycles/mm. */
    fill_grating(px, w, h, 0.140625, 37.0, 75.0);
    memset(&img, 0, sizeof(img));
    img.struct_size = (uint32_t)sizeof(img);
    img.pixels = px;
    img.width = w;
    img.height = h;
    img.stride_bytes = w;
    img.ppi_x = 0.0;
    img.ppi_y = 0.0;
    CHECK(hbme_fp_analyze(ctx, &img, &opt, &res, &err) == HBME_OK);
    CHECK(res.physical_scale_available == 0u);
    CHECK(res.mean_ridge_frequency_cycles_per_mm == 0.0);
    CHECK(res.median_ridge_frequency_cycles_per_mm == 0.0);
    for (p = 0u; p < res.patch_count; ++p) {
        CHECK(res.patches[p].ridge_frequency_cycles_per_mm == 0.0);
        CHECK((res.patches[p].flags & HBME_FP_FEATURE_HAS_CYCLES_PER_MM) == 0u);
    }

    /* Determinism check: identical repeat run. */
    CHECK(hbme_fp_analyze(ctx, &img, &opt, &res2, &err) == HBME_OK);
    CHECK(res.patch_count == res2.patch_count);
    CHECK(res.mean_ridge_frequency_cycles_per_px == res2.mean_ridge_frequency_cycles_per_px);
    CHECK(res.median_ridge_frequency_cycles_per_px == res2.median_ridge_frequency_cycles_per_px);
    hbme_fp_result_destroy(&res2);
    hbme_fp_result_destroy(&res);

    /* Blank image: all patches rejected. */
    memset(px, 200, (size_t)w * (size_t)h);
    CHECK(hbme_fp_analyze(ctx, &img, &opt, &res, &err) == HBME_OK);
    CHECK(res.patch_count > 0u);
    CHECK(res.valid_patch_count == 0u);
    CHECK(res.valid_area_fraction == 0.0);
    hbme_fp_result_destroy(&res);

    /* Half blank, half grating: partial valid coverage. */
    {
        uint32_t y, x;
        fill_grating(px, w, h, 0.125, 20.0, 80.0);
        for (y = 0u; y < h; ++y) {
            for (x = w / 2u; x < w; ++x) {
                px[(size_t)y * (size_t)w + (size_t)x] = 128u;
            }
        }
        CHECK(hbme_fp_analyze(ctx, &img, &opt, &res, &err) == HBME_OK);
        CHECK(res.valid_patch_count > 0u);
        CHECK(res.valid_patch_count < res.patch_count);
        CHECK(res.valid_area_fraction > 0.0 && res.valid_area_fraction < 1.0);
        hbme_fp_result_destroy(&res);
    }

    /* Negative tests. */
    img.ppi_x = 500.0;
    img.ppi_y = 0.0;
    CHECK(hbme_fp_analyze(ctx, &img, &opt, &res, &err) == HBME_ERR_INVALID_ARGUMENT);
    hbme_fp_result_destroy(&res);

    img.ppi_x = 500.0;
    img.ppi_y = 500.0;
    opt.patch_size_px = 16u;
    CHECK(hbme_fp_analyze(ctx, &img, &opt, &res, &err) == HBME_ERR_INVALID_ARGUMENT);
    hbme_fp_result_destroy(&res);

    hbme_fp_options_init(&opt);
    opt.min_ridge_cycles_per_px = 0.3;
    opt.max_ridge_cycles_per_px = 0.2;
    CHECK(hbme_fp_analyze(ctx, &img, &opt, &res, &err) == HBME_ERR_INVALID_ARGUMENT);
    hbme_fp_result_destroy(&res);

    hbme_context_destroy(ctx);
    free(px);
    puts("test_fingerprint: PASS");
    return 0;
}
