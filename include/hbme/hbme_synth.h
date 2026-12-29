#ifndef HBME_SYNTH_H
#define HBME_SYNTH_H

/*
 * HBME additive public API: Safety-bounded offline sound wave and mechanical
 * vibration drive waveform synthesis (mono and stereo ambient presets).
 * Leaves the frozen v0.1.0 ABI in hbme/hbme.h unchanged.
 *
 * Scientific rule: spatial frequency (cycles/mm) is never silently treated as
 * temporal frequency (Hz). Use hbme_synth_spatial_to_temporal_hz() with an
 * explicit physical scanning velocity (mm/s) when mapping fingerprint ridge
 * spacing to a tactile/acoustic stimulus frequency.
 */

#include "hbme/hbme.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum hbme_synth_mode {
    HBME_SYNTH_MODE_SOUND = 1,
    HBME_SYNTH_MODE_VIBRATION = 2
} hbme_synth_mode_t;

typedef enum hbme_waveform_type {
    HBME_WAVE_SINE = 0,
    HBME_WAVE_SMOOTH_PULSE = 1,
    HBME_WAVE_WARM_BOWL = 2,
    HBME_WAVE_BREATH_PAD = 3,
    HBME_WAVE_PINK_RAIN = 4,
    HBME_WAVE_BINAURAL = 5,
    HBME_WAVE_TANPURA = 6
} hbme_waveform_type_t;

typedef struct hbme_synth_config {
    uint32_t struct_size;
    hbme_synth_mode_t mode;
    hbme_waveform_type_t waveform;
    double frequency_hz;    /* Sound: [20, 20000] Hz; Vibration: [1, 1000] Hz. */
    double sample_rate_hz;  /* Default: 48000 (sound), 4000 (vibration). */
    double duration_s;      /* [0.05, 60.0] s; default 3.0 s. */
    double amplitude;       /* Normalized full scale (0, 0.8]; default 0.5. */
    double fade_ms;         /* Raised-cosine fade-in/out >= 5.0 ms; default 25.0 ms. */
    double pulse_rate_hz;   /* Optional AM pulse envelope rate (0 = continuous). */
    uint32_t channel_count; /* 1 (mono) or 2 (stereo); default 1. */
    double beat_hz;         /* Shimmer or binaural detune in [0, 40] Hz. */
    double breath_rate_hz;  /* Slow breathing swell in [0, 1.0] Hz. */
    double noise_mix;       /* Warm pink-noise air bed ratio in [0, 1.0]. */
} hbme_synth_config_t;

typedef struct hbme_synth_result {
    uint32_t struct_size;
    double *samples;        /* Interleaved frames (sample_count * channel_count). */
    size_t sample_count;    /* Frames per channel. */
    uint32_t channel_count; /* 1 or 2. */
    double sample_rate_hz;
    double frequency_hz;
    double rms_amplitude;
    double peak_amplitude;
    hbme_synth_mode_t mode;
} hbme_synth_result_t;

void hbme_synth_config_init(hbme_synth_config_t *config, hbme_synth_mode_t mode);

/* Configure pleasant stereo defaults for an ambient relaxation preset. */
void hbme_synth_apply_preset(hbme_synth_config_t *config, hbme_waveform_type_t preset);

const char *hbme_synth_mode_string(hbme_synth_mode_t mode);
const char *hbme_waveform_type_string(hbme_waveform_type_t waveform);

/*
 * Convert a spatial ridge frequency (cycles/mm) to a temporal stimulus
 * frequency (Hz) under an explicit physical scanning velocity (mm/s):
 *   f_Hz = f_cycles_per_mm * scan_velocity_mm_s
 */
hbme_status_t hbme_synth_spatial_to_temporal_hz(
    double spatial_cycles_per_mm,
    double scan_velocity_mm_s,
    double *out_frequency_hz,
    hbme_error_t *error);

hbme_status_t hbme_synth_generate(
    hbme_context_t *context,
    const hbme_synth_config_t *config,
    hbme_synth_result_t *out_result,
    hbme_error_t *error);

void hbme_synth_result_destroy(hbme_synth_result_t *result);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* HBME_SYNTH_H */
