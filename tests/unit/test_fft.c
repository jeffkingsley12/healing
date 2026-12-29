#include "core/core_internal.h"
#include "fft/fft_backend.h"
#include "image/image_internal.h"
#include "signal/signal_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            return 1;                                                        \
        }                                                                    \
    } while (0)

static int test_c2c_roundtrip(size_t n)
{
    hbme_fft_plan_1d_t *fwd = hbme_fft_plan_1d_create(n, 0);
    hbme_fft_plan_1d_t *inv = hbme_fft_plan_1d_create(n, 1);
    hbme_complex_t *in = (hbme_complex_t *)calloc(n, sizeof(*in));
    hbme_complex_t *mid = (hbme_complex_t *)calloc(n, sizeof(*mid));
    hbme_complex_t *out = (hbme_complex_t *)calloc(n, sizeof(*out));
    double e_time = 0.0;
    double e_freq = 0.0;
    size_t i;

    CHECK(fwd != NULL && inv != NULL && in != NULL && mid != NULL && out != NULL);
    for (i = 0u; i < n; ++i) {
        in[i].re = sin(2.0 * HBME_PI * 3.0 * (double)i / (double)n) +
                   0.5 * cos(2.0 * HBME_PI * 7.0 * (double)i / (double)n);
        in[i].im = 0.25 * cos(2.0 * HBME_PI * 5.0 * (double)i / (double)n);
        e_time += in[i].re * in[i].re + in[i].im * in[i].im;
    }

    CHECK(hbme_fft_plan_1d_exec(fwd, in, mid));
    for (i = 0u; i < n; ++i) {
        e_freq += mid[i].re * mid[i].re + mid[i].im * mid[i].im;
    }
    e_freq /= (double)n;
    CHECK(fabs(e_time - e_freq) < 1e-9);

    CHECK(hbme_fft_plan_1d_exec(inv, mid, out));
    for (i = 0u; i < n; ++i) {
        double re = out[i].re / (double)n;
        double im = out[i].im / (double)n;
        CHECK(fabs(re - in[i].re) < 1e-10);
        CHECK(fabs(im - in[i].im) < 1e-10);
    }

    free(out);
    free(mid);
    free(in);
    hbme_fft_plan_1d_destroy(inv);
    hbme_fft_plan_1d_destroy(fwd);
    return 0;
}

static int test_r2c_tone(size_t n, size_t k_target)
{
    size_t bins = n / 2u + 1u;
    hbme_fftr_plan_1d_t *plan = hbme_fftr_plan_1d_create(n);
    double *in = (double *)calloc(n, sizeof(*in));
    hbme_complex_t *out = (hbme_complex_t *)calloc(bins, sizeof(*out));
    size_t best = 0u;
    double best_p = -1.0;
    size_t i;

    CHECK(plan != NULL && in != NULL && out != NULL);
    for (i = 0u; i < n; ++i) {
        in[i] = cos(2.0 * HBME_PI * (double)k_target * (double)i / (double)n);
    }
    CHECK(hbme_fftr_plan_1d_exec(plan, in, out));
    for (i = 0u; i < bins; ++i) {
        double p = out[i].re * out[i].re + out[i].im * out[i].im;
        if (p > best_p) {
            best_p = p;
            best = i;
        }
    }
    CHECK(best == k_target);
    CHECK(fabs(sqrt(best_p) - 0.5 * (double)n) < 1e-9);

    free(out);
    free(in);
    hbme_fftr_plan_1d_destroy(plan);
    return 0;
}

static int test_fft2d_peak(size_t n, size_t kx_t, int ky_t)
{
    size_t cols = n / 2u + 1u;
    hbme_fft2d_plan_t *plan = hbme_fft2d_plan_create(n);
    double *img = (double *)calloc(n * n, sizeof(*img));
    hbme_complex_t *spec = (hbme_complex_t *)calloc(n * cols, sizeof(*spec));
    size_t ky_expected = (ky_t >= 0) ? (size_t)ky_t : (size_t)((int)n + ky_t);
    size_t y, x;
    size_t best_x = 0u, best_y = 0u;
    double best_p = -1.0;

    CHECK(plan != NULL && img != NULL && spec != NULL);
    for (y = 0u; y < n; ++y) {
        for (x = 0u; x < n; ++x) {
            img[y * n + x] = cos(2.0 * HBME_PI * ((double)kx_t * (double)x + (double)ky_t * (double)y) / (double)n);
        }
    }
    CHECK(hbme_fft2d_exec(plan, img, spec));
    for (y = 0u; y < n; ++y) {
        for (x = 0u; x < cols; ++x) {
            double p = spec[y * cols + x].re * spec[y * cols + x].re +
                       spec[y * cols + x].im * spec[y * cols + x].im;
            if (p > best_p) {
                best_p = p;
                best_x = x;
                best_y = y;
            }
        }
    }
    CHECK(best_x == kx_t && best_y == ky_expected);

    free(spec);
    free(img);
    hbme_fft2d_plan_destroy(plan);
    return 0;
}

int main(void)
{
    double win[64];
    double energy = 0.0;
    double sig[128];
    size_t i;

    CHECK(hbme_fft_backend_name() != NULL);
    CHECK(test_c2c_roundtrip(64u) == 0);
    CHECK(test_c2c_roundtrip(75u) == 0);
    CHECK(test_r2c_tone(64u, 7u) == 0);
    CHECK(test_r2c_tone(63u, 9u) == 0);
    CHECK(test_r2c_tone(256u, 19u) == 0);
    CHECK(test_fft2d_peak(64u, 8u, 5) == 0);
    CHECK(test_fft2d_peak(64u, 6u, -4) == 0);

    /* Window properties (periodic Hann/Hamming/Rect). */
    CHECK(hbme_window_fill(HBME_WINDOW_HANN, win, 64u, &energy));
    CHECK(fabs(win[0]) < 1e-12);
    CHECK(fabs(win[32] - 1.0) < 1e-12);
    CHECK(fabs(energy - 0.375 * 64.0) < 1e-9);

    CHECK(hbme_window_fill(HBME_WINDOW_HAMMING, win, 64u, &energy));
    CHECK(fabs(win[0] - 0.08) < 1e-12);
    CHECK(fabs(win[32] - 1.0) < 1e-12);

    CHECK(hbme_window_fill(HBME_WINDOW_RECTANGULAR, win, 64u, &energy));
    CHECK(fabs(energy - 64.0) < 1e-12);

    /* Detrend linear removes pure linear ramp to machine precision. */
    for (i = 0u; i < 128u; ++i) {
        sig[i] = 3.5 + 0.125 * (double)i;
    }
    hbme_detrend_apply(HBME_DETREND_LINEAR, sig, 128u);
    for (i = 0u; i < 128u; ++i) {
        CHECK(fabs(sig[i]) < 1e-10);
    }

    puts("test_fft: PASS");
    return 0;
}
