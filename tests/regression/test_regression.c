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

int main(void)
{
    hbme_context_t *ctx = NULL;
    hbme_error_t err;
    hbme_fp_options_t fp_opt;
    hbme_fp_result_t fp1, fp2;
    hbme_vib_options_t vib_opt;
    hbme_vib_result_t vib1, vib2;
    uint8_t img_buf[128 * 128];
    double sig_buf[2048];
    hbme_gray8_image_t img;
    hbme_vib_signal_t sig;
    uint32_t y, x;
    size_t i;

    CHECK(hbme_context_create(NULL, &ctx, &err) == HBME_OK);

    /* Deterministic fingerprint grating: 45 deg, 0.10 cycles/px, 500 PPI. */
    for (y = 0u; y < 128u; ++y) {
        for (x = 0u; x < 128u; ++x) {
            double rad = 45.0 * HBME_PI / 180.0;
            double phase = 2.0 * HBME_PI * 0.10 * (sin(rad) * (double)x - cos(rad) * (double)y);
            img_buf[y * 128u + x] = (uint8_t)lround(128.0 + 70.0 * cos(phase));
        }
    }
    memset(&img, 0, sizeof(img));
    img.struct_size = (uint32_t)sizeof(img);
    img.pixels = img_buf;
    img.width = 128u;
    img.height = 128u;
    img.stride_bytes = 128u;
    img.ppi_x = 500.0;
    img.ppi_y = 500.0;

    hbme_fp_options_init(&fp_opt);
    CHECK(hbme_fp_analyze(ctx, &img, &fp_opt, &fp1, &err) == HBME_OK);
    CHECK(hbme_fp_analyze(ctx, &img, &fp_opt, &fp2, &err) == HBME_OK);
    CHECK(fp1.patch_count == 9u && fp1.valid_patch_count == 9u);
    CHECK(fp1.mean_ridge_frequency_cycles_per_px == fp2.mean_ridge_frequency_cycles_per_px);
    CHECK(fp1.median_ridge_frequency_cycles_per_mm == fp2.median_ridge_frequency_cycles_per_mm);
    CHECK(fabs(fp1.median_ridge_frequency_cycles_per_px - 0.10) < 0.015625);
    CHECK(fabs(fp1.patches[0].ridge_orientation_deg - 45.0) < 3.0);
    hbme_fp_result_destroy(&fp2);
    hbme_fp_result_destroy(&fp1);

    /* Deterministic vibration signal: 31.25 Hz exact bin at fs=1024, N=512. */
    for (i = 0u; i < 2048u; ++i) {
        double t = (double)i / 1024.0;
        sig_buf[i] = 1.2 * sin(2.0 * HBME_PI * 32.0 * t);
    }
    memset(&sig, 0, sizeof(sig));
    sig.struct_size = (uint32_t)sizeof(sig);
    sig.samples_m_s2 = sig_buf;
    sig.frame_count = 2048u;
    sig.channel_count = 1u;
    sig.sample_rate_hz = 1024.0;

    hbme_vib_options_init(&vib_opt);
    vib_opt.segment_length = 512u;
    CHECK(hbme_vib_analyze(ctx, &sig, &vib_opt, &vib1, &err) == HBME_OK);
    CHECK(hbme_vib_analyze(ctx, &sig, &vib_opt, &vib2, &err) == HBME_OK);
    CHECK(vib1.segment_count == 7u);
    CHECK(vib1.bin_count == 257u);
    CHECK(vib1.channel_stats[0].dominant_frequency_hz == 32.0);
    CHECK(vib1.channel_stats[0].dominant_psd_m_s4_per_hz ==
          vib2.channel_stats[0].dominant_psd_m_s4_per_hz);
    CHECK(fabs(vib1.channel_stats[0].rms_acceleration_m_s2 - 1.2 / sqrt(2.0)) < 1e-3);
    hbme_vib_result_destroy(&vib2);
    hbme_vib_result_destroy(&vib1);

    hbme_context_destroy(ctx);
    puts("test_regression: PASS");
    return 0;
}
