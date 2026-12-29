#include "fft/fft_backend.h"
#include "signal/signal_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

void hbme_vib_result_destroy(hbme_vib_result_t *result)
{
    if (result == NULL) {
        return;
    }
    free(result->frequency_hz);
    free(result->psd_m_s4_per_hz);
    free(result->channel_stats);
    memset(result, 0, sizeof(*result));
}

hbme_status_t hbme_vib_analyze(
    hbme_context_t *context,
    const hbme_vib_signal_t *signal,
    const hbme_vib_options_t *options,
    hbme_vib_result_t *out_result,
    hbme_error_t *error)
{
    hbme_vib_options_t eff;
    hbme_status_t st;
    size_t seg_len;
    size_t hop_len;
    size_t seg_count;
    size_t bin_count;
    size_t total_psd_bins;
    int is_even;
    double df;
    double nyquist;
    double f_min;
    double f_max;
    double window_energy = 0.0;
    double norm_denom;
    double *window = NULL;
    double *seg_buf = NULL;
    hbme_complex_t *fft_out = NULL;
    hbme_fftr_plan_1d_t *plan = NULL;
    double *freq_hz = NULL;
    double *psd = NULL;
    hbme_vib_channel_stats_t *stats = NULL;
    uint32_t ch;
    size_t k;
    size_t b;
    size_t i;

    hbme_error_clear(error);
    if (out_result == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "out_result must not be NULL");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    memset(out_result, 0, sizeof(*out_result));
    out_result->struct_size = (uint32_t)sizeof(*out_result);

    st = hbme_vib_validate_inputs(context, signal, options, &eff, error);
    if (st != HBME_OK) {
        return st;
    }

    seg_len = (size_t)eff.segment_length;
    hop_len = (eff.hop_length == 0u) ? (seg_len / 2u) : (size_t)eff.hop_length;
    seg_count = 1u + (signal->frame_count - seg_len) / hop_len;
    if (seg_count > (size_t)UINT32_MAX) {
        hbme_error_set(error, HBME_ERR_LIMIT_EXCEEDED,
                       "Welch segment count exceeds uint32_t range");
        return HBME_ERR_LIMIT_EXCEEDED;
    }
    bin_count = seg_len / 2u + 1u;
    is_even = ((seg_len % 2u) == 0u);
    df = signal->sample_rate_hz / (double)seg_len;
    nyquist = 0.5 * signal->sample_rate_hz;
    f_min = eff.min_frequency_hz;
    f_max = (eff.max_frequency_hz == 0.0) ? nyquist : eff.max_frequency_hz;

    if (!hbme_checked_mul_size((size_t)signal->channel_count, bin_count, &total_psd_bins)) {
        hbme_error_set(error, HBME_ERR_LIMIT_EXCEEDED,
                       "PSD output size overflow");
        return HBME_ERR_LIMIT_EXCEEDED;
    }

    window = (double *)calloc(seg_len, sizeof(*window));
    seg_buf = (double *)calloc(seg_len, sizeof(*seg_buf));
    fft_out = (hbme_complex_t *)calloc(bin_count, sizeof(*fft_out));
    freq_hz = (double *)calloc(bin_count, sizeof(*freq_hz));
    psd = (double *)calloc(total_psd_bins, sizeof(*psd));
    stats = (hbme_vib_channel_stats_t *)calloc((size_t)signal->channel_count, sizeof(*stats));
    plan = hbme_fftr_plan_1d_create(seg_len);

    if (window == NULL || seg_buf == NULL || fft_out == NULL ||
        freq_hz == NULL || psd == NULL || stats == NULL || plan == NULL) {
        hbme_error_set(error, HBME_ERR_OUT_OF_MEMORY,
                       "Failed to allocate Welch PSD workspace");
        st = HBME_ERR_OUT_OF_MEMORY;
        goto cleanup;
    }

    if (!hbme_window_fill(eff.window, window, seg_len, &window_energy) || window_energy <= 0.0) {
        hbme_error_set(error, HBME_ERR_NUMERIC_FAILURE,
                       "Invalid window energy");
        st = HBME_ERR_NUMERIC_FAILURE;
        goto cleanup;
    }

    norm_denom = signal->sample_rate_hz * window_energy;
    if (!isfinite(norm_denom) || norm_denom <= 0.0) {
        hbme_error_set(error, HBME_ERR_NUMERIC_FAILURE,
                       "Invalid PSD normalization factor");
        st = HBME_ERR_NUMERIC_FAILURE;
        goto cleanup;
    }

    for (b = 0u; b < bin_count; ++b) {
        freq_hz[b] = (double)b * df;
    }

    for (ch = 0u; ch < signal->channel_count; ++ch) {
        double *psd_ch = psd + (size_t)ch * bin_count;

        hbme_vib_compute_channel_stats(
            signal->samples_m_s2,
            signal->frame_count,
            signal->channel_count,
            ch,
            &stats[ch]);

        for (k = 0u; k < seg_count; ++k) {
            size_t start = k * hop_len;

            for (i = 0u; i < seg_len; ++i) {
                seg_buf[i] = signal->samples_m_s2[
                    (start + i) * (size_t)signal->channel_count + (size_t)ch];
            }

            hbme_detrend_apply(eff.detrend, seg_buf, seg_len);

            for (i = 0u; i < seg_len; ++i) {
                seg_buf[i] *= window[i];
            }

            if (!hbme_fftr_plan_1d_exec(plan, seg_buf, fft_out)) {
                hbme_error_set(error, HBME_ERR_NUMERIC_FAILURE,
                               "1D real FFT failed on channel %u segment %zu", ch, k);
                st = HBME_ERR_NUMERIC_FAILURE;
                goto cleanup;
            }

            for (b = 0u; b < bin_count; ++b) {
                double p = (fft_out[b].re * fft_out[b].re + fft_out[b].im * fft_out[b].im) / norm_denom;
                double scale = 2.0;
                if (b == 0u || (is_even && b == bin_count - 1u)) {
                    scale = 1.0;
                }
                psd_ch[b] += p * scale;
            }
        }

        for (b = 0u; b < bin_count; ++b) {
            psd_ch[b] /= (double)seg_count;
            if (!isfinite(psd_ch[b])) {
                hbme_error_set(error, HBME_ERR_NUMERIC_FAILURE,
                               "Non-finite PSD value at channel %u bin %zu", ch, b);
                st = HBME_ERR_NUMERIC_FAILURE;
                goto cleanup;
            }
        }

        hbme_vib_find_dominant_peak(
            freq_hz,
            psd_ch,
            bin_count,
            f_min,
            f_max,
            &stats[ch]);
    }

    out_result->bin_count = bin_count;
    out_result->channel_count = signal->channel_count;
    out_result->segment_count = (uint32_t)seg_count;
    out_result->frequency_hz = freq_hz;
    out_result->psd_m_s4_per_hz = psd;
    out_result->channel_stats = stats;
    out_result->frequency_resolution_hz = df;
    out_result->nyquist_frequency_hz = nyquist;

    freq_hz = NULL;
    psd = NULL;
    stats = NULL;
    st = HBME_OK;

cleanup:
    free(stats);
    free(psd);
    free(freq_hz);
    hbme_fftr_plan_1d_destroy(plan);
    free(fft_out);
    free(seg_buf);
    free(window);
    return st;
}
