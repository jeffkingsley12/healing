#include "signal/signal_internal.h"

#include <math.h>
#include <string.h>

void hbme_vib_options_init(hbme_vib_options_t *options)
{
    if (options == NULL) {
        return;
    }
    memset(options, 0, sizeof(*options));
    options->struct_size = (uint32_t)sizeof(*options);
    options->segment_length = 256u;
    options->hop_length = 0u; /* 0 means 50% overlap. */
    options->window = HBME_WINDOW_HANN;
    options->detrend = HBME_DETREND_MEAN;
    options->min_frequency_hz = 0.0;
    options->max_frequency_hz = 0.0;
}

hbme_status_t hbme_vib_validate_inputs(
    const hbme_context_t *context,
    const hbme_vib_signal_t *signal,
    const hbme_vib_options_t *options,
    hbme_vib_options_t *out_effective_options,
    hbme_error_t *error)
{
    hbme_vib_options_t eff;
    size_t total_samples = 0u;
    double nyquist;
    double f_min;
    double f_max;

    if (context == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "context must not be NULL");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (signal == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "signal must not be NULL");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (signal->struct_size != (uint32_t)sizeof(*signal)) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Unsupported hbme_vib_signal_t struct_size: %u (expected %zu)",
                       signal->struct_size, sizeof(*signal));
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (signal->samples_m_s2 == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "signal->samples_m_s2 must not be NULL");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (signal->channel_count == 0u || signal->channel_count > HBME_MAX_VIBRATION_CHANNELS) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "signal->channel_count (%u) must be in 1..%u",
                       signal->channel_count, HBME_MAX_VIBRATION_CHANNELS);
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (signal->frame_count == 0u) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "signal->frame_count must be > 0");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if ((uint64_t)signal->frame_count > context->config.max_signal_frames) {
        hbme_error_set(error, HBME_ERR_LIMIT_EXCEEDED,
                       "signal->frame_count (%zu) exceeds limit (%llu)",
                       signal->frame_count,
                       (unsigned long long)context->config.max_signal_frames);
        return HBME_ERR_LIMIT_EXCEEDED;
    }
    if (!hbme_checked_mul_size(signal->frame_count, (size_t)signal->channel_count, &total_samples)) {
        hbme_error_set(error, HBME_ERR_LIMIT_EXCEEDED,
                       "signal sample count overflow");
        return HBME_ERR_LIMIT_EXCEEDED;
    }
    if (!isfinite(signal->sample_rate_hz) || signal->sample_rate_hz <= 0.0) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "signal->sample_rate_hz must be finite and > 0");
        return HBME_ERR_INVALID_ARGUMENT;
    }

    if (options == NULL) {
        hbme_vib_options_init(&eff);
    } else {
        if (options->struct_size != (uint32_t)sizeof(*options)) {
            hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                           "Unsupported hbme_vib_options_t struct_size: %u (expected %zu)",
                           options->struct_size, sizeof(*options));
            return HBME_ERR_INVALID_ARGUMENT;
        }
        eff = *options;
    }

    if (eff.segment_length < 16u) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "segment_length (%u) must be >= 16", eff.segment_length);
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if ((size_t)eff.segment_length > signal->frame_count) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "segment_length (%u) exceeds frame_count (%zu)",
                       eff.segment_length, signal->frame_count);
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (eff.hop_length > eff.segment_length) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "hop_length (%u) must be <= segment_length (%u)",
                       eff.hop_length, eff.segment_length);
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (eff.window != HBME_WINDOW_HANN &&
        eff.window != HBME_WINDOW_HAMMING &&
        eff.window != HBME_WINDOW_RECTANGULAR) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Unsupported window type: %d", (int)eff.window);
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (eff.detrend != HBME_DETREND_NONE &&
        eff.detrend != HBME_DETREND_MEAN &&
        eff.detrend != HBME_DETREND_LINEAR) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Unsupported detrend type: %d", (int)eff.detrend);
        return HBME_ERR_INVALID_ARGUMENT;
    }

    nyquist = 0.5 * signal->sample_rate_hz;
    if (!isfinite(eff.min_frequency_hz) || !isfinite(eff.max_frequency_hz) ||
        eff.min_frequency_hz < 0.0 || eff.max_frequency_hz < 0.0) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Frequency band limits must be finite and non-negative");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    f_min = eff.min_frequency_hz;
    f_max = (eff.max_frequency_hz == 0.0) ? nyquist : eff.max_frequency_hz;
    if (f_min > nyquist || f_max > nyquist * (1.0 + 1e-12) || f_min >= f_max) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Invalid frequency band [%.6g, %.6g] Hz for Nyquist %.6g Hz",
                       f_min, f_max, nyquist);
        return HBME_ERR_INVALID_ARGUMENT;
    }

    if (!hbme_is_finite_array(signal->samples_m_s2, total_samples)) {
        hbme_error_set(error, HBME_ERR_INVALID_DATA,
                       "signal->samples_m_s2 contains non-finite value (NaN or Inf)");
        return HBME_ERR_INVALID_DATA;
    }

    *out_effective_options = eff;
    return HBME_OK;
}
