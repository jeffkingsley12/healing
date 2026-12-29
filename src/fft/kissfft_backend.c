#include "fft/fft_backend.h"

#include "kiss_fft.h"
#include "kiss_fftr.h"

#include <limits.h>
#include <stdlib.h>

struct hbme_fft_plan_1d {
    size_t n;
    int inverse;
    kiss_fft_cfg cfg;
};

struct hbme_fftr_plan_1d {
    size_t n;
    int is_even;
    kiss_fftr_cfg rcfg;
    kiss_fft_cfg ccfg;
    kiss_fft_cpx *cin;
    kiss_fft_cpx *cout;
};

const char *hbme_fft_backend_name(void)
{
    return "kissfft-131.2.0 (double)";
}

hbme_fft_plan_1d_t *hbme_fft_plan_1d_create(size_t n, int inverse)
{
    hbme_fft_plan_1d_t *plan;

    if (n == 0u || n > (size_t)INT_MAX) {
        return NULL;
    }

    plan = (hbme_fft_plan_1d_t *)calloc(1u, sizeof(*plan));
    if (plan == NULL) {
        return NULL;
    }
    plan->n = n;
    plan->inverse = (inverse != 0) ? 1 : 0;
    plan->cfg = kiss_fft_alloc((int)n, plan->inverse, NULL, NULL);
    if (plan->cfg == NULL) {
        free(plan);
        return NULL;
    }
    return plan;
}

int hbme_fft_plan_1d_exec(
    const hbme_fft_plan_1d_t *plan,
    const hbme_complex_t *in,
    hbme_complex_t *out)
{
    if (plan == NULL || in == NULL || out == NULL) {
        return 0;
    }
    /* kiss_fft_cpx has layout { kiss_fft_scalar r; kiss_fft_scalar i; } == { double re; double im; } */
    kiss_fft(plan->cfg, (const kiss_fft_cpx *)in, (kiss_fft_cpx *)out);
    return 1;
}

void hbme_fft_plan_1d_destroy(hbme_fft_plan_1d_t *plan)
{
    if (plan == NULL) {
        return;
    }
    kiss_fft_free(plan->cfg);
    free(plan);
}

hbme_fftr_plan_1d_t *hbme_fftr_plan_1d_create(size_t n)
{
    hbme_fftr_plan_1d_t *plan;

    if (n == 0u || n > (size_t)INT_MAX) {
        return NULL;
    }

    plan = (hbme_fftr_plan_1d_t *)calloc(1u, sizeof(*plan));
    if (plan == NULL) {
        return NULL;
    }
    plan->n = n;
    plan->is_even = ((n % 2u) == 0u);

    if (plan->is_even) {
        plan->rcfg = kiss_fftr_alloc((int)n, 0, NULL, NULL);
        if (plan->rcfg == NULL) {
            free(plan);
            return NULL;
        }
    } else {
        plan->ccfg = kiss_fft_alloc((int)n, 0, NULL, NULL);
        plan->cin = (kiss_fft_cpx *)calloc(n, sizeof(*plan->cin));
        plan->cout = (kiss_fft_cpx *)calloc(n, sizeof(*plan->cout));
        if (plan->ccfg == NULL || plan->cin == NULL || plan->cout == NULL) {
            kiss_fft_free(plan->ccfg);
            free(plan->cin);
            free(plan->cout);
            free(plan);
            return NULL;
        }
    }
    return plan;
}

int hbme_fftr_plan_1d_exec(
    hbme_fftr_plan_1d_t *plan,
    const double *in,
    hbme_complex_t *out)
{
    size_t i;
    size_t bins;

    if (plan == NULL || in == NULL || out == NULL) {
        return 0;
    }

    if (plan->is_even) {
        kiss_fftr(plan->rcfg, in, (kiss_fft_cpx *)out);
    } else {
        for (i = 0u; i < plan->n; ++i) {
            plan->cin[i].r = in[i];
            plan->cin[i].i = 0.0;
        }
        kiss_fft(plan->ccfg, plan->cin, plan->cout);
        bins = plan->n / 2u + 1u;
        for (i = 0u; i < bins; ++i) {
            out[i].re = plan->cout[i].r;
            out[i].im = plan->cout[i].i;
        }
    }
    return 1;
}

void hbme_fftr_plan_1d_destroy(hbme_fftr_plan_1d_t *plan)
{
    if (plan == NULL) {
        return;
    }
    if (plan->rcfg != NULL) {
        kiss_fftr_free(plan->rcfg);
    }
    if (plan->ccfg != NULL) {
        kiss_fft_free(plan->ccfg);
    }
    free(plan->cin);
    free(plan->cout);
    free(plan);
}
