#include "image/image_internal.h"

#include <stdlib.h>

hbme_fft2d_plan_t *hbme_fft2d_plan_create(size_t n)
{
    hbme_fft2d_plan_t *plan;

    if (n == 0u) {
        return NULL;
    }

    plan = (hbme_fft2d_plan_t *)calloc(1u, sizeof(*plan));
    if (plan == NULL) {
        return NULL;
    }
    plan->n = n;
    plan->cols = n / 2u + 1u;
    plan->row_plan = hbme_fftr_plan_1d_create(n);
    plan->col_plan = hbme_fft_plan_1d_create(n, 0);
    plan->col_in = (hbme_complex_t *)calloc(n, sizeof(*plan->col_in));
    plan->col_out = (hbme_complex_t *)calloc(n, sizeof(*plan->col_out));

    if (plan->row_plan == NULL || plan->col_plan == NULL ||
        plan->col_in == NULL || plan->col_out == NULL) {
        hbme_fft2d_plan_destroy(plan);
        return NULL;
    }
    return plan;
}

int hbme_fft2d_exec(
    hbme_fft2d_plan_t *plan,
    const double *in_real,
    hbme_complex_t *out_spectrum)
{
    size_t r;
    size_t c;

    if (plan == NULL || in_real == NULL || out_spectrum == NULL) {
        return 0;
    }

    /* Row pass: real-to-complex FFT of each row. */
    for (r = 0u; r < plan->n; ++r) {
        if (!hbme_fftr_plan_1d_exec(
                plan->row_plan,
                in_real + r * plan->n,
                out_spectrum + r * plan->cols)) {
            return 0;
        }
    }

    /* Column pass: complex-to-complex FFT of each column. */
    for (c = 0u; c < plan->cols; ++c) {
        for (r = 0u; r < plan->n; ++r) {
            plan->col_in[r] = out_spectrum[r * plan->cols + c];
        }
        if (!hbme_fft_plan_1d_exec(plan->col_plan, plan->col_in, plan->col_out)) {
            return 0;
        }
        for (r = 0u; r < plan->n; ++r) {
            out_spectrum[r * plan->cols + c] = plan->col_out[r];
        }
    }

    return 1;
}

void hbme_fft2d_plan_destroy(hbme_fft2d_plan_t *plan)
{
    if (plan == NULL) {
        return;
    }
    hbme_fftr_plan_1d_destroy(plan->row_plan);
    hbme_fft_plan_1d_destroy(plan->col_plan);
    free(plan->col_in);
    free(plan->col_out);
    free(plan);
}
