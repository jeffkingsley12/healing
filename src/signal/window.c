#include "signal/signal_internal.h"

#include <math.h>

int hbme_window_fill(
    hbme_window_type_t type,
    double *out,
    size_t n,
    double *out_energy_sum_sq)
{
    size_t i;
    double energy = 0.0;
    double inv_n;

    if (out == NULL || n == 0u) {
        return 0;
    }

    inv_n = 1.0 / (double)n;
    switch (type) {
    case HBME_WINDOW_HANN:
        /* Periodic Hann matches scipy.signal.get_window("hann", n, fftbins=True). */
        for (i = 0u; i < n; ++i) {
            double w = 0.5 * (1.0 - cos(2.0 * HBME_PI * (double)i * inv_n));
            out[i] = w;
            energy += w * w;
        }
        break;
    case HBME_WINDOW_HAMMING:
        /* Periodic Hamming matches scipy.signal.get_window("hamming", n, fftbins=True). */
        for (i = 0u; i < n; ++i) {
            double w = 0.54 - 0.46 * cos(2.0 * HBME_PI * (double)i * inv_n);
            out[i] = w;
            energy += w * w;
        }
        break;
    case HBME_WINDOW_RECTANGULAR:
        for (i = 0u; i < n; ++i) {
            out[i] = 1.0;
            energy += 1.0;
        }
        break;
    default:
        return 0;
    }

    if (out_energy_sum_sq != NULL) {
        *out_energy_sum_sq = energy;
    }
    return 1;
}
