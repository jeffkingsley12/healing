#ifndef HBME_SIGNAL_INTERNAL_H
#define HBME_SIGNAL_INTERNAL_H

#include "core/core_internal.h"

#include <stddef.h>

int hbme_window_fill(
    hbme_window_type_t type,
    double *out,
    size_t n,
    double *out_energy_sum_sq);

void hbme_detrend_apply(
    hbme_detrend_type_t type,
    double *buf,
    size_t n);

hbme_status_t hbme_vib_validate_inputs(
    const hbme_context_t *context,
    const hbme_vib_signal_t *signal,
    const hbme_vib_options_t *options,
    hbme_vib_options_t *out_effective_options,
    hbme_error_t *error);

void hbme_vib_compute_channel_stats(
    const double *samples_m_s2,
    size_t frame_count,
    uint32_t channel_count,
    uint32_t channel_index,
    hbme_vib_channel_stats_t *out_stats);

void hbme_vib_find_dominant_peak(
    const double *frequency_hz,
    const double *psd_channel,
    size_t bin_count,
    double min_frequency_hz,
    double max_frequency_hz,
    hbme_vib_channel_stats_t *inout_stats);

#endif /* HBME_SIGNAL_INTERNAL_H */
