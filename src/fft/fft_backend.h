#ifndef HBME_FFT_BACKEND_H
#define HBME_FFT_BACKEND_H

#include <stddef.h>

typedef struct hbme_complex {
    double re;
    double im;
} hbme_complex_t;

typedef struct hbme_fft_plan_1d hbme_fft_plan_1d_t;
typedef struct hbme_fftr_plan_1d hbme_fftr_plan_1d_t;

const char *hbme_fft_backend_name(void);

hbme_fft_plan_1d_t *hbme_fft_plan_1d_create(size_t n, int inverse);
int hbme_fft_plan_1d_exec(
    const hbme_fft_plan_1d_t *plan,
    const hbme_complex_t *in,
    hbme_complex_t *out);
void hbme_fft_plan_1d_destroy(hbme_fft_plan_1d_t *plan);

/* Real-to-complex forward 1D FFT. Output length is n/2 + 1. */
hbme_fftr_plan_1d_t *hbme_fftr_plan_1d_create(size_t n);
int hbme_fftr_plan_1d_exec(
    hbme_fftr_plan_1d_t *plan,
    const double *in,
    hbme_complex_t *out);
void hbme_fftr_plan_1d_destroy(hbme_fftr_plan_1d_t *plan);

#endif /* HBME_FFT_BACKEND_H */
