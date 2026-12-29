#include "core/core_internal.h"
#include "hbme/hbme_synth.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define HBME_SYNTH_MAX_AMPLITUDE 0.8
#define HBME_SYNTH_MIN_DURATION_S 0.05
#define HBME_SYNTH_MAX_DURATION_S 60.0
#define HBME_SYNTH_MIN_FADE_MS 5.0
#define HBME_SYNTH_MIN_FS_HZ 100.0
#define HBME_SYNTH_MAX_FS_HZ 192000.0

typedef struct hbme_pink_noise {
    uint64_t rng;
    double b0, b1, b2, b3, b4, b5, b6;
    double lp;
} hbme_pink_noise_t;

static void pink_init(hbme_pink_noise_t *pn, uint64_t seed)
{
    memset(pn, 0, sizeof(*pn));
    pn->rng = (seed != 0u) ? seed : 0x9e3779b97f4a7c15ULL;
}

static double pink_next(hbme_pink_noise_t *pn, double lp_alpha)
{
    uint64_t x = pn->rng;
    double white;
    double pink;

    /* xorshift64* deterministic PRNG in [-1, 1]. */
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    pn->rng = x;
    white = ((double)((x * 2685821657736338717ULL) >> 11) / 9007199254740992.0) * 2.0 - 1.0;

    /* Paul Kellet 7-stage pink noise filter. */
    pn->b0 = 0.99886 * pn->b0 + white * 0.0555179;
    pn->b1 = 0.99332 * pn->b1 + white * 0.0750759;
    pn->b2 = 0.96900 * pn->b2 + white * 0.1538520;
    pn->b3 = 0.86650 * pn->b3 + white * 0.3104856;
    pn->b4 = 0.55000 * pn->b4 + white * 0.5329522;
    pn->b5 = -0.7616 * pn->b5 - white * 0.0168980;
    pink = (pn->b0 + pn->b1 + pn->b2 + pn->b3 + pn->b4 + pn->b5 + pn->b6 + white * 0.5362) * 0.11;
    pn->b6 = white * 0.115926;

    /* Soft one-pole low-pass to remove harsh upper hiss (warm air/rain feel). */
    pn->lp += lp_alpha * (pink - pn->lp);
    return pn->lp;
}

const char *hbme_synth_mode_string(hbme_synth_mode_t mode)
{
    switch (mode) {
    case HBME_SYNTH_MODE_SOUND:
        return "sound";
    case HBME_SYNTH_MODE_VIBRATION:
        return "vibration";
    default:
        return "unknown";
    }
}

const char *hbme_waveform_type_string(hbme_waveform_type_t waveform)
{
    switch (waveform) {
    case HBME_WAVE_SINE:
        return "sine";
    case HBME_WAVE_SMOOTH_PULSE:
        return "smooth-pulse";
    case HBME_WAVE_WARM_BOWL:
        return "warm-bowl";
    case HBME_WAVE_BREATH_PAD:
        return "breath-pad";
    case HBME_WAVE_PINK_RAIN:
        return "pink-rain";
    case HBME_WAVE_BINAURAL:
        return "binaural";
    case HBME_WAVE_TANPURA:
        return "tanpura-drone";
    default:
        return "unknown";
    }
}

void hbme_synth_config_init(hbme_synth_config_t *config, hbme_synth_mode_t mode)
{
    if (config == NULL) {
        return;
    }
    memset(config, 0, sizeof(*config));
    config->struct_size = (uint32_t)sizeof(*config);
    config->mode = mode;
    config->waveform = HBME_WAVE_SINE;
    config->frequency_hz = (mode == HBME_SYNTH_MODE_VIBRATION) ? 50.0 : 440.0;
    config->sample_rate_hz = (mode == HBME_SYNTH_MODE_VIBRATION) ? 4000.0 : 48000.0;
    config->duration_s = 3.0;
    config->amplitude = 0.5;
    config->fade_ms = 25.0;
    config->pulse_rate_hz = 0.0;
    config->channel_count = 1u;
    config->beat_hz = 0.0;
    config->breath_rate_hz = 0.0;
    config->noise_mix = 0.0;
}

void hbme_synth_apply_preset(hbme_synth_config_t *config, hbme_waveform_type_t preset)
{
    if (config == NULL) {
        return;
    }
    config->waveform = preset;
    config->channel_count = 2u;
    config->amplitude = 0.45;
    config->fade_ms = 800.0;
    config->pulse_rate_hz = 0.0;

    switch (preset) {
    case HBME_WAVE_WARM_BOWL:
        config->beat_hz = 0.6;
        config->breath_rate_hz = 0.1;
        config->noise_mix = 0.04;
        break;
    case HBME_WAVE_BREATH_PAD:
        config->beat_hz = 0.4;
        config->breath_rate_hz = 0.1;
        config->noise_mix = 0.06;
        break;
    case HBME_WAVE_PINK_RAIN:
        config->beat_hz = 0.3;
        config->breath_rate_hz = 0.08;
        config->noise_mix = 0.90;
        break;
    case HBME_WAVE_BINAURAL:
        config->beat_hz = 4.0;
        config->breath_rate_hz = 0.0;
        config->noise_mix = 0.03;
        break;
    case HBME_WAVE_TANPURA:
        config->beat_hz = 0.5;
        config->breath_rate_hz = 0.15; /* Rolling 4-string cycle (~6.7 s). */
        config->noise_mix = 0.03;
        break;
    case HBME_WAVE_SINE:
    case HBME_WAVE_SMOOTH_PULSE:
    default:
        config->channel_count = 1u;
        config->beat_hz = 0.0;
        config->breath_rate_hz = 0.0;
        config->noise_mix = 0.0;
        config->fade_ms = 25.0;
        break;
    }
}

hbme_status_t hbme_synth_spatial_to_temporal_hz(
    double spatial_cycles_per_mm,
    double scan_velocity_mm_s,
    double *out_frequency_hz,
    hbme_error_t *error)
{
    double f_hz;

    hbme_error_clear(error);
    if (out_frequency_hz == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "out_frequency_hz must not be NULL");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    *out_frequency_hz = 0.0;

    if (!isfinite(spatial_cycles_per_mm) || spatial_cycles_per_mm <= 0.0) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "spatial_cycles_per_mm must be finite and > 0");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (!isfinite(scan_velocity_mm_s) || scan_velocity_mm_s <= 0.0) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Explicit positive scan_velocity_mm_s is required to map cycles/mm to Hz");
        return HBME_ERR_INVALID_ARGUMENT;
    }

    f_hz = spatial_cycles_per_mm * scan_velocity_mm_s;
    if (!isfinite(f_hz) || f_hz <= 0.0) {
        hbme_error_set(error, HBME_ERR_NUMERIC_FAILURE,
                       "Mapped temporal frequency overflowed or is non-positive");
        return HBME_ERR_NUMERIC_FAILURE;
    }
    *out_frequency_hz = f_hz;
    return HBME_OK;
}

void hbme_synth_result_destroy(hbme_synth_result_t *result)
{
    if (result == NULL) {
        return;
    }
    free(result->samples);
    memset(result, 0, sizeof(*result));
}

hbme_status_t hbme_synth_generate(
    hbme_context_t *context,
    const hbme_synth_config_t *config,
    hbme_synth_result_t *out_result,
    hbme_error_t *error)
{
    double min_freq;
    double max_freq;
    double sample_count_d;
    size_t sample_count;
    size_t total_values = 0u;
    size_t fade_samples;
    uint32_t channels;
    double *samples = NULL;
    double nyq_guard;
    double fs;
    double f0;
    double raw_peak = 0.0;
    double norm = 1.0;
    double peak = 0.0;
    double sum_sq = 0.0;
    hbme_pink_noise_t pn[2];
    int use_h15;
    int use_h20;
    int use_h30;
    size_t i;
    uint32_t ch;

    hbme_error_clear(error);
    if (out_result == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "out_result must not be NULL");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    memset(out_result, 0, sizeof(*out_result));
    out_result->struct_size = (uint32_t)sizeof(*out_result);

    if (context == NULL || config == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "context and config must not be NULL");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (config->struct_size != (uint32_t)sizeof(*config)) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Unsupported hbme_synth_config_t struct_size: %u (expected %zu)",
                       config->struct_size, sizeof(*config));
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (config->mode == HBME_SYNTH_MODE_SOUND) {
        min_freq = 20.0;
        max_freq = 20000.0;
    } else if (config->mode == HBME_SYNTH_MODE_VIBRATION) {
        min_freq = 1.0;
        max_freq = 1000.0;
    } else {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Unsupported synthesis mode: %d", (int)config->mode);
        return HBME_ERR_INVALID_ARGUMENT;
    }

    if (config->waveform != HBME_WAVE_SINE &&
        config->waveform != HBME_WAVE_SMOOTH_PULSE &&
        config->waveform != HBME_WAVE_WARM_BOWL &&
        config->waveform != HBME_WAVE_BREATH_PAD &&
        config->waveform != HBME_WAVE_PINK_RAIN &&
        config->waveform != HBME_WAVE_BINAURAL &&
        config->waveform != HBME_WAVE_TANPURA) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Unsupported waveform type: %d", (int)config->waveform);
        return HBME_ERR_INVALID_ARGUMENT;
    }

    channels = (config->channel_count == 0u) ? 1u : config->channel_count;
    if (channels != 1u && channels != 2u) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "channel_count (%u) must be 1 (mono) or 2 (stereo)",
                       config->channel_count);
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (config->waveform == HBME_WAVE_BINAURAL && channels != 2u) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "binaural waveform requires stereo output (channel_count = 2)");
        return HBME_ERR_INVALID_ARGUMENT;
    }

    fs = config->sample_rate_hz;
    f0 = config->frequency_hz;
    if (!isfinite(fs) || fs < HBME_SYNTH_MIN_FS_HZ || fs > HBME_SYNTH_MAX_FS_HZ) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "sample_rate_hz (%.6g) must be in [%.0f, %.0f]",
                       fs, HBME_SYNTH_MIN_FS_HZ, HBME_SYNTH_MAX_FS_HZ);
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (!isfinite(f0) || f0 < min_freq || f0 > max_freq) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Frequency %.6g Hz is outside %s safety band [%.0f, %.0f] Hz",
                       f0, hbme_synth_mode_string(config->mode), min_freq, max_freq);
        return HBME_ERR_INVALID_ARGUMENT;
    }
    nyq_guard = 0.45 * fs;
    if (f0 >= nyq_guard) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Frequency %.6g Hz must be < 0.45 * sample_rate_hz (%.6g Hz)",
                       f0, nyq_guard);
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (!isfinite(config->duration_s) ||
        config->duration_s < HBME_SYNTH_MIN_DURATION_S ||
        config->duration_s > HBME_SYNTH_MAX_DURATION_S) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "duration_s (%.6g) must be in [%.2f, %.1f] s",
                       config->duration_s, HBME_SYNTH_MIN_DURATION_S, HBME_SYNTH_MAX_DURATION_S);
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (!isfinite(config->amplitude) ||
        config->amplitude <= 0.0 ||
        config->amplitude > HBME_SYNTH_MAX_AMPLITUDE) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "amplitude (%.6g) must be in (0, %.1f] for safe headroom",
                       config->amplitude, HBME_SYNTH_MAX_AMPLITUDE);
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (!isfinite(config->fade_ms) || config->fade_ms < HBME_SYNTH_MIN_FADE_MS) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "fade_ms (%.6g) must be >= %.1f ms to avoid clicks/transients",
                       config->fade_ms, HBME_SYNTH_MIN_FADE_MS);
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (!isfinite(config->pulse_rate_hz) || config->pulse_rate_hz < 0.0 ||
        (config->pulse_rate_hz > 0.0 && config->pulse_rate_hz >= 0.25 * f0)) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "pulse_rate_hz (%.6g) must be 0 or < 0.25 * frequency_hz (%.6g)",
                       config->pulse_rate_hz, 0.25 * f0);
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (!isfinite(config->beat_hz) || config->beat_hz < 0.0 || config->beat_hz > 40.0) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "beat_hz (%.6g) must be in [0, 40] Hz", config->beat_hz);
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (config->waveform == HBME_WAVE_BINAURAL) {
        double f_lo = f0 - 0.5 * config->beat_hz;
        double f_hi = f0 + 0.5 * config->beat_hz;
        if (f_lo < min_freq || f_hi >= nyq_guard || f_hi > max_freq) {
            hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                           "Binaural carrier pair [%.2f, %.2f] Hz exceeds safe band",
                           f_lo, f_hi);
            return HBME_ERR_INVALID_ARGUMENT;
        }
    }
    if (!isfinite(config->breath_rate_hz) || config->breath_rate_hz < 0.0 || config->breath_rate_hz > 1.0) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "breath_rate_hz (%.6g) must be in [0, 1.0] Hz", config->breath_rate_hz);
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (!isfinite(config->noise_mix) || config->noise_mix < 0.0 || config->noise_mix > 1.0) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "noise_mix (%.6g) must be in [0, 1.0]", config->noise_mix);
        return HBME_ERR_INVALID_ARGUMENT;
    }

    sample_count_d = round(config->duration_s * fs);
    if (!isfinite(sample_count_d) || sample_count_d < 2.0) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT, "Computed sample_count is too small");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (sample_count_d > (double)context->config.max_signal_frames) {
        hbme_error_set(error, HBME_ERR_LIMIT_EXCEEDED,
                       "Requested synthesis length (%.0f frames) exceeds context limit (%llu)",
                       sample_count_d, (unsigned long long)context->config.max_signal_frames);
        return HBME_ERR_LIMIT_EXCEEDED;
    }
    sample_count = (size_t)sample_count_d;
    if (!hbme_checked_mul_size(sample_count, (size_t)channels, &total_values)) {
        hbme_error_set(error, HBME_ERR_LIMIT_EXCEEDED, "Synthesis buffer size overflow");
        return HBME_ERR_LIMIT_EXCEEDED;
    }

    samples = (double *)calloc(total_values, sizeof(*samples));
    if (samples == NULL) {
        hbme_error_set(error, HBME_ERR_OUT_OF_MEMORY,
                       "Failed to allocate synthesis buffer (%zu values)", total_values);
        return HBME_ERR_OUT_OF_MEMORY;
    }

    pink_init(&pn[0], 0x243f6a8885a308d3ULL);
    pink_init(&pn[1], 0x13198a2e03707344ULL);

    use_h15 = (1.5 * f0 < nyq_guard);
    use_h20 = (2.0 * f0 < nyq_guard);
    use_h30 = (3.0 * f0 < nyq_guard);

    /* First pass: synthesize raw waveform across channels and track global peak. */
    for (i = 0u; i < sample_count; ++i) {
        double t = (double)i / fs;
        double breath_env = (config->breath_rate_hz > 0.0)
                                ? (0.5 * (1.0 - cos(2.0 * HBME_PI * config->breath_rate_hz * t)))
                                : 1.0;
        int use_h40 = (4.0 * f0 < nyq_guard);

        for (ch = 0u; ch < channels; ++ch) {
            double side = (ch == 0u) ? -1.0 : 1.0;
            double v = 0.0;
            double air = 0.0;

            switch (config->waveform) {
            case HBME_WAVE_SINE:
                v = sin(2.0 * HBME_PI * f0 * t);
                break;

            case HBME_WAVE_SMOOTH_PULSE:
                v = 0.75 * sin(2.0 * HBME_PI * f0 * t);
                if (use_h20) {
                    v += 0.18 * sin(4.0 * HBME_PI * f0 * t);
                }
                if (use_h30) {
                    v += 0.07 * sin(6.0 * HBME_PI * f0 * t);
                }
                break;

            case HBME_WAVE_WARM_BOWL: {
                double detune = 0.5 * config->beat_hz * side;
                double phase_off = (ch == 0u) ? 0.0 : 0.7;
                double swell = (config->breath_rate_hz > 0.0) ? (0.75 + 0.25 * breath_env) : 1.0;
                double tone = 0.35 * sin(2.0 * HBME_PI * (0.5 * f0) * t + phase_off * 0.5) +
                              0.65 * sin(2.0 * HBME_PI * f0 * t) +
                              0.35 * sin(2.0 * HBME_PI * (f0 + detune) * t + phase_off);
                if (use_h15) {
                    tone += 0.18 * sin(2.0 * HBME_PI * (1.5 * f0 + 0.5 * detune) * t + phase_off);
                }
                if (use_h20) {
                    tone += 0.08 * sin(2.0 * HBME_PI * (2.0 * f0 - detune) * t);
                }
                air = pink_next(&pn[ch], 0.18);
                v = ((1.0 - config->noise_mix) * tone + config->noise_mix * 2.2 * air) * swell;
                break;
            }

            case HBME_WAVE_BREATH_PAD: {
                double detune = 0.5 * config->beat_hz * side;
                double phase_off = (ch == 0u) ? 0.0 : 1.1;
                double pad_env = (config->breath_rate_hz > 0.0) ? (0.45 + 0.55 * breath_env) : 1.0;
                double bloom = (config->breath_rate_hz > 0.0) ? (0.20 + 0.80 * breath_env) : 1.0;
                double tone = 0.42 * sin(2.0 * HBME_PI * (0.5 * f0) * t) +
                              0.70 * sin(2.0 * HBME_PI * (f0 + detune) * t + phase_off);
                if (use_h15) {
                    tone += 0.24 * bloom * sin(2.0 * HBME_PI * (1.5 * f0 - 0.5 * detune) * t);
                }
                if (use_h20) {
                    tone += 0.10 * bloom * sin(2.0 * HBME_PI * (2.0 * f0) * t + phase_off * 0.3);
                }
                air = pink_next(&pn[ch], 0.10 + 0.15 * bloom);
                v = ((1.0 - config->noise_mix) * tone * pad_env) +
                    (config->noise_mix * 2.0 * air * (0.6 + 0.4 * breath_env));
                break;
            }

            case HBME_WAVE_PINK_RAIN: {
                double swell = (config->breath_rate_hz > 0.0) ? (0.68 + 0.32 * breath_env) : 1.0;
                double drone = 0.55 * sin(2.0 * HBME_PI * (0.5 * f0) * t) +
                               0.45 * sin(2.0 * HBME_PI * f0 * t + ((ch == 0u) ? 0.0 : 0.9));
                air = pink_next(&pn[ch], 0.16);
                v = (config->noise_mix * 2.5 * air + (1.0 - config->noise_mix) * drone) * swell;
                break;
            }

            case HBME_WAVE_BINAURAL: {
                double f_ch = f0 + 0.5 * config->beat_hz * side;
                double tone = 0.25 * sin(2.0 * HBME_PI * (0.5 * f0) * t) +
                              0.85 * sin(2.0 * HBME_PI * f_ch * t);
                air = pink_next(&pn[ch], 0.14);
                v = (1.0 - config->noise_mix) * tone + config->noise_mix * 2.0 * air;
                break;
            }

            case HBME_WAVE_TANPURA: {
                double cyc = (config->breath_rate_hz > 0.0 ? config->breath_rate_hz : 0.15) * 2.0 * HBME_PI * t;
                double detune = 0.5 * config->beat_hz * side;
                double phase_off = (ch == 0u) ? 0.0 : 0.65;
                /* Four rolling raised-cosine string swells spaced 90 deg apart. */
                double s0 = 0.5 * (1.0 + cos(cyc));
                double s1 = 0.5 * (1.0 + cos(cyc - 0.5 * HBME_PI));
                double s2 = 0.5 * (1.0 + cos(cyc - HBME_PI));
                double s3 = 0.5 * (1.0 + cos(cyc - 1.5 * HBME_PI));
                double tone = 0.30 * sin(2.0 * HBME_PI * (0.5 * f0) * t) +
                              0.55 * sin(2.0 * HBME_PI * f0 * t) +
                              (0.28 + 0.22 * s2) * sin(2.0 * HBME_PI * (f0 + detune) * t + phase_off);
                if (use_h15) {
                    tone += (0.12 + 0.22 * s0) * sin(2.0 * HBME_PI * (1.5 * f0 + 0.4 * detune) * t + phase_off);
                }
                if (use_h20) {
                    tone += (0.08 + 0.18 * s1) * sin(2.0 * HBME_PI * (2.0 * f0 - 0.6 * detune) * t);
                }
                if (use_h30) {
                    tone += (0.04 + 0.09 * s3) * sin(2.0 * HBME_PI * (3.0 * f0) * t + phase_off * 0.5);
                }
                if (use_h40) {
                    tone += (0.02 + 0.05 * s3) * sin(2.0 * HBME_PI * (4.0 * f0 + detune) * t);
                }
                air = pink_next(&pn[ch], 0.14);
                v = (1.0 - config->noise_mix) * tone + config->noise_mix * 2.0 * air;
                break;
            }

            default:
                v = 0.0;
                break;
            }

            samples[i * (size_t)channels + (size_t)ch] = v;
            if (fabs(v) > raw_peak) {
                raw_peak = fabs(v);
            }
        }
    }

    norm = (raw_peak > 1e-12) ? (1.0 / raw_peak) : 1.0;
    fade_samples = (size_t)round(config->fade_ms * 1e-3 * fs);
    if (fade_samples > sample_count / 2u) {
        fade_samples = sample_count / 2u;
    }

    /* Second pass: normalize, apply optional AM pulse + mandatory fade ramps, stats. */
    for (i = 0u; i < sample_count; ++i) {
        double env = 1.0;
        if (config->pulse_rate_hz > 0.0) {
            double t = (double)i / fs;
            env *= 0.5 * (1.0 - cos(2.0 * HBME_PI * config->pulse_rate_hz * t));
        }
        if (fade_samples > 0u) {
            if (i < fade_samples) {
                env *= 0.5 * (1.0 - cos(HBME_PI * (double)i / (double)fade_samples));
            } else if (i >= sample_count - fade_samples) {
                size_t rem = (sample_count - 1u) - i;
                env *= 0.5 * (1.0 - cos(HBME_PI * (double)rem / (double)fade_samples));
            }
        }

        for (ch = 0u; ch < channels; ++ch) {
            size_t idx = i * (size_t)channels + (size_t)ch;
            double v = samples[idx] * norm * env * config->amplitude;
            double av = fabs(v);
            samples[idx] = v;
            if (av > peak) {
                peak = av;
            }
            sum_sq += v * v;
        }
    }

    out_result->samples = samples;
    out_result->sample_count = sample_count;
    out_result->channel_count = channels;
    out_result->sample_rate_hz = fs;
    out_result->frequency_hz = f0;
    out_result->rms_amplitude = sqrt(sum_sq / (double)total_values);
    out_result->peak_amplitude = peak;
    out_result->mode = config->mode;
    return HBME_OK;
}
