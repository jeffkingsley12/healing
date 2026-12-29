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
    const double fs = 1000.0;
    const size_t frames = 4000u;
    double *samples = (double *)calloc(frames * 3u, sizeof(*samples));
    hbme_context_t *ctx = NULL;
    hbme_vib_signal_t sig;
    hbme_vib_options_t opt;
    hbme_vib_result_t res;
    hbme_vib_result_t res2;
    hbme_error_t err;
    size_t i;

    CHECK(samples != NULL);
    CHECK(hbme_context_create(NULL, &ctx, &err) == HBME_OK);

    /* 3-axis synthetic signal:
     *   ch0: 25 Hz sine amp 2.0 (on-bin for N=1000)
     *   ch1: 60.3 Hz sine amp 1.5 (off-bin) + DC offset 5.0
     *   ch2: 120 Hz sine amp 0.8 + linear drift 0.002 * i + 10 Hz sine amp 0.4
     */
    for (i = 0u; i < frames; ++i) {
        double t = (double)i / fs;
        samples[i * 3u + 0u] = 2.0 * sin(2.0 * HBME_PI * 25.0 * t);
        samples[i * 3u + 1u] = 5.0 + 1.5 * sin(2.0 * HBME_PI * 60.3 * t);
        samples[i * 3u + 2u] = 0.002 * (double)i +
                               0.8 * sin(2.0 * HBME_PI * 120.0 * t) +
                               0.4 * sin(2.0 * HBME_PI * 10.0 * t);
    }

    memset(&sig, 0, sizeof(sig));
    sig.struct_size = (uint32_t)sizeof(sig);
    sig.samples_m_s2 = samples;
    sig.frame_count = frames;
    sig.channel_count = 3u;
    sig.sample_rate_hz = fs;
    sig.channel_names[0] = "ax";
    sig.channel_names[1] = "ay";
    sig.channel_names[2] = "az";

    hbme_vib_options_init(&opt);
    opt.segment_length = 1000u;
    opt.hop_length = 0u; /* 50% overlap */
    opt.window = HBME_WINDOW_HANN;
    opt.detrend = HBME_DETREND_MEAN;

    CHECK(hbme_vib_analyze(ctx, &sig, &opt, &res, &err) == HBME_OK);
    CHECK(res.channel_count == 3u);
    CHECK(res.bin_count == 501u);
    CHECK(res.segment_count == 7u);
    CHECK(fabs(res.frequency_resolution_hz - 1.0) < 1e-12);
    CHECK(fabs(res.nyquist_frequency_hz - 500.0) < 1e-12);

    /* ch0: exact 25 Hz peak, RMS = 2/sqrt(2), crest factor = sqrt(2). */
    CHECK(fabs(res.channel_stats[0].dominant_frequency_hz - 25.0) <= res.frequency_resolution_hz);
    CHECK(fabs(res.channel_stats[0].rms_acceleration_m_s2 - (2.0 / sqrt(2.0))) / (2.0 / sqrt(2.0)) <= 0.03);
    CHECK(fabs(res.channel_stats[0].peak_absolute_acceleration_m_s2 - 2.0) < 0.01);
    CHECK(fabs(res.channel_stats[0].crest_factor - sqrt(2.0)) < 0.02);

    /* ch1: DC suppressed by mean detrend, dominant peak at 60 Hz (within 1 bin of 60.3). */
    CHECK(fabs(res.channel_stats[1].dominant_frequency_hz - 60.3) <= res.frequency_resolution_hz);
    CHECK(res.psd_m_s4_per_hz[1u * res.bin_count + 0u] < 1e-3);

    /* Determinism check. */
    CHECK(hbme_vib_analyze(ctx, &sig, &opt, &res2, &err) == HBME_OK);
    for (i = 0u; i < res.bin_count; ++i) {
        CHECK(res.psd_m_s4_per_hz[i] == res2.psd_m_s4_per_hz[i]);
    }
    hbme_vib_result_destroy(&res2);
    hbme_vib_result_destroy(&res);

    /* Linear detrend + band-limited peak selection on ch2. */
    opt.detrend = HBME_DETREND_LINEAR;
    opt.min_frequency_hz = 5.0;
    opt.max_frequency_hz = 50.0;
    CHECK(hbme_vib_analyze(ctx, &sig, &opt, &res, &err) == HBME_OK);
    CHECK(fabs(res.channel_stats[2].dominant_frequency_hz - 10.0) <= res.frequency_resolution_hz);
    hbme_vib_result_destroy(&res);

    opt.min_frequency_hz = 50.0;
    opt.max_frequency_hz = 200.0;
    CHECK(hbme_vib_analyze(ctx, &sig, &opt, &res, &err) == HBME_OK);
    CHECK(fabs(res.channel_stats[2].dominant_frequency_hz - 120.0) <= res.frequency_resolution_hz);
    hbme_vib_result_destroy(&res);

    /* Odd segment length & Hamming/Rectangular windows. */
    hbme_vib_options_init(&opt);
    opt.segment_length = 501u;
    opt.window = HBME_WINDOW_HAMMING;
    CHECK(hbme_vib_analyze(ctx, &sig, &opt, &res, &err) == HBME_OK);
    CHECK(fabs(res.channel_stats[0].dominant_frequency_hz - 25.0) <= res.frequency_resolution_hz);
    hbme_vib_result_destroy(&res);

    opt.window = HBME_WINDOW_RECTANGULAR;
    CHECK(hbme_vib_analyze(ctx, &sig, &opt, &res, &err) == HBME_OK);
    CHECK(fabs(res.channel_stats[0].dominant_frequency_hz - 25.0) <= res.frequency_resolution_hz);
    hbme_vib_result_destroy(&res);

    /* Negative tests: NaN, Inf, bad rate, bad channels, bad segment length, bad enums. */
    samples[10] = 0.0 / 0.0;
    CHECK(hbme_vib_analyze(ctx, &sig, &opt, &res, &err) == HBME_ERR_INVALID_DATA);
    hbme_vib_result_destroy(&res);

    samples[10] = 1.0 / 0.0;
    CHECK(hbme_vib_analyze(ctx, &sig, &opt, &res, &err) == HBME_ERR_INVALID_DATA);
    hbme_vib_result_destroy(&res);

    samples[10] = 0.0;
    sig.sample_rate_hz = -100.0;
    CHECK(hbme_vib_analyze(ctx, &sig, &opt, &res, &err) == HBME_ERR_INVALID_ARGUMENT);
    sig.sample_rate_hz = fs;

    sig.channel_count = 4u;
    CHECK(hbme_vib_analyze(ctx, &sig, &opt, &res, &err) == HBME_ERR_INVALID_ARGUMENT);
    sig.channel_count = 3u;

    opt.segment_length = 8u;
    CHECK(hbme_vib_analyze(ctx, &sig, &opt, &res, &err) == HBME_ERR_INVALID_ARGUMENT);
    opt.segment_length = 10000u;
    CHECK(hbme_vib_analyze(ctx, &sig, &opt, &res, &err) == HBME_ERR_INVALID_ARGUMENT);

    hbme_vib_options_init(&opt);
    opt.window = (hbme_window_type_t)99;
    CHECK(hbme_vib_analyze(ctx, &sig, &opt, &res, &err) == HBME_ERR_INVALID_ARGUMENT);

    hbme_vib_options_init(&opt);
    opt.detrend = (hbme_detrend_type_t)99;
    CHECK(hbme_vib_analyze(ctx, &sig, &opt, &res, &err) == HBME_ERR_INVALID_ARGUMENT);

    hbme_context_destroy(ctx);
    free(samples);
    puts("test_vibration: PASS");
    return 0;
}
