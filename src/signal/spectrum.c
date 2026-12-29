#include "signal/signal_internal.h"

void hbme_vib_find_dominant_peak(
    const double *frequency_hz,
    const double *psd_channel,
    size_t bin_count,
    double min_frequency_hz,
    double max_frequency_hz,
    hbme_vib_channel_stats_t *inout_stats)
{
    size_t b;
    int found = 0;
    double best_freq = 0.0;
    double best_psd = -1.0;
    double eps = 1e-12 * ((max_frequency_hz > 1.0) ? max_frequency_hz : 1.0);

    for (b = 0u; b < bin_count; ++b) {
        double f = frequency_hz[b];
        if (f + eps < min_frequency_hz || f - eps > max_frequency_hz) {
            continue;
        }
        if (!found || psd_channel[b] > best_psd) {
            found = 1;
            best_psd = psd_channel[b];
            best_freq = f;
        }
    }

    if (found) {
        inout_stats->dominant_frequency_hz = best_freq;
        inout_stats->dominant_psd_m_s4_per_hz = best_psd;
    } else {
        inout_stats->dominant_frequency_hz = 0.0;
        inout_stats->dominant_psd_m_s4_per_hz = 0.0;
    }
}
