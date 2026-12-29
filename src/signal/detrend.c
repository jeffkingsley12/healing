#include "signal/signal_internal.h"

void hbme_detrend_apply(
    hbme_detrend_type_t type,
    double *buf,
    size_t n)
{
    size_t i;
    double sum_y = 0.0;
    double mean_y;

    if (buf == NULL || n == 0u || type == HBME_DETREND_NONE) {
        return;
    }

    for (i = 0u; i < n; ++i) {
        sum_y += buf[i];
    }
    mean_y = sum_y / (double)n;

    if (type == HBME_DETREND_MEAN || n < 2u) {
        for (i = 0u; i < n; ++i) {
            buf[i] -= mean_y;
        }
        return;
    }

    if (type == HBME_DETREND_LINEAR) {
        double center = 0.5 * (double)(n - 1u);
        double sum_ty = 0.0;
        double sum_tt = 0.0;
        double slope;

        for (i = 0u; i < n; ++i) {
            double t = (double)i - center;
            double yc = buf[i] - mean_y;
            sum_ty += t * yc;
            sum_tt += t * t;
        }

        slope = (sum_tt > 0.0) ? (sum_ty / sum_tt) : 0.0;
        for (i = 0u; i < n; ++i) {
            double t = (double)i - center;
            buf[i] -= (mean_y + slope * t);
        }
    }
}
