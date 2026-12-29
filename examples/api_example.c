#include "hbme/hbme.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    hbme_context_config_t cfg;
    hbme_context_t *ctx = NULL;
    hbme_error_t err;
    uint8_t img_buf[64 * 64];
    hbme_gray8_image_t img;
    hbme_fp_options_t fp_opt;
    hbme_fp_result_t fp_res;
    double vib_buf[1024];
    hbme_vib_signal_t sig;
    hbme_vib_options_t vib_opt;
    hbme_vib_result_t vib_res;
    uint32_t y, x;
    size_t i;

    hbme_context_config_init(&cfg);
    if (hbme_context_create(&cfg, &ctx, &err) != HBME_OK) {
        fprintf(stderr, "context_create failed: %s\n", err.message);
        return 1;
    }

    /* 1. Synthetic horizontal ridge grating (0.125 cycles/px at 500 PPI). */
    for (y = 0u; y < 64u; ++y) {
        for (x = 0u; x < 64u; ++x) {
            double v = 128.0 + 80.0 * cos(2.0 * 3.14159265358979323846 * 0.125 * (double)y);
            img_buf[y * 64u + x] = (uint8_t)lround(v);
        }
    }
    memset(&img, 0, sizeof(img));
    img.struct_size = (uint32_t)sizeof(img);
    img.pixels = img_buf;
    img.width = 64u;
    img.height = 64u;
    img.stride_bytes = 64u;
    img.ppi_x = 500.0;
    img.ppi_y = 500.0;

    hbme_fp_options_init(&fp_opt);
    if (hbme_fp_analyze(ctx, &img, &fp_opt, &fp_res, &err) != HBME_OK) {
        fprintf(stderr, "fp_analyze failed: %s\n", err.message);
        hbme_context_destroy(ctx);
        return 1;
    }
    printf("HBME v%s API example\n", hbme_version_string());
    printf("  Fingerprint (spatial): %.4f cycles/px, %.4f cycles/mm, valid=%zu/%zu\n",
           fp_res.median_ridge_frequency_cycles_per_px,
           fp_res.median_ridge_frequency_cycles_per_mm,
           fp_res.valid_patch_count,
           fp_res.patch_count);
    hbme_fp_result_destroy(&fp_res);

    /* 2. Synthetic calibrated 1-axis vibration (50 Hz at fs=1000 Hz). */
    for (i = 0u; i < 1024u; ++i) {
        double t = (double)i / 1000.0;
        vib_buf[i] = 1.0 * sin(2.0 * 3.14159265358979323846 * 50.0 * t);
    }
    memset(&sig, 0, sizeof(sig));
    sig.struct_size = (uint32_t)sizeof(sig);
    sig.samples_m_s2 = vib_buf;
    sig.frame_count = 1024u;
    sig.channel_count = 1u;
    sig.sample_rate_hz = 1000.0;
    sig.channel_names[0] = "az";

    hbme_vib_options_init(&vib_opt);
    vib_opt.segment_length = 256u;
    if (hbme_vib_analyze(ctx, &sig, &vib_opt, &vib_res, &err) != HBME_OK) {
        fprintf(stderr, "vib_analyze failed: %s\n", err.message);
        hbme_context_destroy(ctx);
        return 1;
    }
    printf("  Vibration (temporal):  peak=%.2f Hz, rms=%.4f m/s^2, df=%.3f Hz\n",
           vib_res.channel_stats[0].dominant_frequency_hz,
           vib_res.channel_stats[0].rms_acceleration_m_s2,
           vib_res.frequency_resolution_hz);
    hbme_vib_result_destroy(&vib_res);
    hbme_context_destroy(ctx);
    return 0;
}
