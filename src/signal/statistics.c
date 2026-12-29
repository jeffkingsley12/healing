#include "signal/signal_internal.h"

#include <math.h>

void hbme_vib_compute_channel_stats(
    const double *samples_m_s2,
    size_t frame_count,
    uint32_t channel_count,
    uint32_t channel_index,
    hbme_vib_channel_stats_t *out_stats)
{
    size_t i;
    double sum_sq = 0.0;
    double peak = 0.0;
    double rms;

    for (i = 0u; i < frame_count; ++i) {
        double v = samples_m_s2[i * (size_t)channel_count + (size_t)channel_index];
        double av = fabs(v);
        sum_sq += v * v;
        if (av > peak) {
            peak = av;
        }
    }

    rms = (frame_count > 0u) ? sqrt(sum_sq / (double)frame_count) : 0.0;
    out_stats->rms_acceleration_m_s2 = rms;
    out_stats->peak_absolute_acceleration_m_s2 = peak;
    out_stats->crest_factor = (rms > 0.0) ? (peak / rms) : 0.0;
}
