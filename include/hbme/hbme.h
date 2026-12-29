#ifndef HBME_H
#define HBME_H

/*
 * HBME — Human Biofrequency Mapping Engine
 * Public C11 API, version 0.1.0.
 */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HBME_VERSION_MAJOR 0u
#define HBME_VERSION_MINOR 1u
#define HBME_VERSION_PATCH 0u
#define HBME_ERROR_MESSAGE_CAPACITY 256u
#define HBME_MAX_VIBRATION_CHANNELS 3u

typedef enum hbme_status {
    HBME_OK = 0,
    HBME_ERR_INVALID_ARGUMENT = 1,
    HBME_ERR_OUT_OF_MEMORY = 2,
    HBME_ERR_LIMIT_EXCEEDED = 3,
    HBME_ERR_UNSUPPORTED_FORMAT = 4,
    HBME_ERR_INVALID_DATA = 5,
    HBME_ERR_NUMERIC_FAILURE = 6,
    HBME_ERR_IO = 7,
    HBME_ERR_INTERNAL = 8
} hbme_status_t;

typedef struct hbme_error {
    hbme_status_t code;
    char message[HBME_ERROR_MESSAGE_CAPACITY];
} hbme_error_t;

typedef struct hbme_context hbme_context_t;

typedef struct hbme_context_config {
    uint32_t struct_size;
    uint64_t max_image_pixels;
    uint64_t max_signal_frames;
    uint8_t deterministic_mode;
    uint8_t reserved[7];
} hbme_context_config_t;

/* Initialise configuration with conservative defaults before modifying it. */
void hbme_context_config_init(hbme_context_config_t *config);

hbme_status_t hbme_context_create(
    const hbme_context_config_t *config,
    hbme_context_t **out_context,
    hbme_error_t *error);

void hbme_context_destroy(hbme_context_t *context);

const char *hbme_version_string(void);
const char *hbme_status_string(hbme_status_t status);

/* ---------------------- Fingerprint spatial analysis --------------------- */

typedef struct hbme_gray8_image {
    uint32_t struct_size;
    const uint8_t *pixels;       /* Row-major grayscale pixels. */
    uint32_t width;
    uint32_t height;
    size_t stride_bytes;         /* Must be >= width. */
    double ppi_x;                /* 0 means unknown; never infer physical scale. */
    double ppi_y;                /* 0 means unknown; never infer physical scale. */
} hbme_gray8_image_t;

typedef struct hbme_fp_options {
    uint32_t struct_size;
    uint32_t patch_size_px;      /* Default: 64. Must be >= 32. */
    uint32_t patch_step_px;      /* Default: 32. Must be > 0. */
    double min_ridge_cycles_per_px; /* 0 with max=0 means automatic search band. */
    double max_ridge_cycles_per_px;
    uint8_t local_contrast_normalization;
    uint8_t reject_low_contrast_patches;
    uint8_t reserved[6];
} hbme_fp_options_t;

typedef enum hbme_fp_feature_flags {
    HBME_FP_FEATURE_VALID = 1u << 0,
    HBME_FP_FEATURE_HAS_CYCLES_PER_MM = 1u << 1,
    HBME_FP_FEATURE_LOW_CONFIDENCE = 1u << 2
} hbme_fp_feature_flags_t;

typedef struct hbme_fp_patch_feature {
    uint32_t x_px;
    uint32_t y_px;
    uint32_t width_px;
    uint32_t height_px;
    double ridge_frequency_cycles_per_px;
    double ridge_frequency_cycles_per_mm; /* 0 unless scale is known. */
    double ridge_orientation_deg;          /* Ridge tangent, [0, 180). */
    double peak_contrast_db;
    double confidence;                     /* Algorithmic quality, [0, 1]. */
    uint32_t flags;
} hbme_fp_patch_feature_t;

typedef struct hbme_fp_result {
    uint32_t struct_size;
    size_t patch_count;
    size_t valid_patch_count;
    hbme_fp_patch_feature_t *patches; /* Owned by result; release with destroy. */
    double valid_area_fraction;
    double mean_ridge_frequency_cycles_per_px;
    double median_ridge_frequency_cycles_per_px;
    double mean_ridge_frequency_cycles_per_mm;   /* 0 if physical scale unknown. */
    double median_ridge_frequency_cycles_per_mm; /* 0 if physical scale unknown. */
    uint8_t physical_scale_available;
    uint8_t reserved[7];
} hbme_fp_result_t;

void hbme_fp_options_init(hbme_fp_options_t *options);

/*
 * Analyse spatial ridge structure only. This function does not identify a
 * person, perform fingerprint matching, infer brain activity, or estimate a
 * whole-body biological frequency.
 *
 * Pass NULL for options to use defaults. On return, out_result owns any
 * allocated patch array; call hbme_fp_result_destroy exactly once.
 */
hbme_status_t hbme_fp_analyze(
    hbme_context_t *context,
    const hbme_gray8_image_t *image,
    const hbme_fp_options_t *options,
    hbme_fp_result_t *out_result,
    hbme_error_t *error);

void hbme_fp_result_destroy(hbme_fp_result_t *result);

/* ----------------------- Mechanical vibration analysis ------------------ */

typedef enum hbme_window_type {
    HBME_WINDOW_HANN = 0,
    HBME_WINDOW_HAMMING = 1,
    HBME_WINDOW_RECTANGULAR = 2
} hbme_window_type_t;

typedef enum hbme_detrend_type {
    HBME_DETREND_NONE = 0,
    HBME_DETREND_MEAN = 1,
    HBME_DETREND_LINEAR = 2
} hbme_detrend_type_t;

typedef struct hbme_vib_signal {
    uint32_t struct_size;
    const double *samples_m_s2; /* Calibrated SI acceleration, sample-major. */
    size_t frame_count;
    uint32_t channel_count;      /* 1..HBME_MAX_VIBRATION_CHANNELS. */
    double sample_rate_hz;       /* Uniform sampling rate. */
    const char *channel_names[HBME_MAX_VIBRATION_CHANNELS];
} hbme_vib_signal_t;

typedef struct hbme_vib_options {
    uint32_t struct_size;
    uint32_t segment_length;     /* Samples per Welch segment; >= 16. */
    uint32_t hop_length;         /* 0 means 50% overlap. */
    hbme_window_type_t window;
    hbme_detrend_type_t detrend;
    double min_frequency_hz;     /* 0 means DC. */
    double max_frequency_hz;     /* 0 means Nyquist. */
} hbme_vib_options_t;

typedef struct hbme_vib_channel_stats {
    double rms_acceleration_m_s2;
    double peak_absolute_acceleration_m_s2;
    double crest_factor;
    double dominant_frequency_hz;
    double dominant_psd_m_s4_per_hz;
} hbme_vib_channel_stats_t;

typedef struct hbme_vib_result {
    uint32_t struct_size;
    size_t bin_count;
    uint32_t channel_count;
    uint32_t segment_count;
    double *frequency_hz;       /* Owned by result. */
    /*
     * PSD layout is channel-major:
     * psd_m_s4_per_hz[channel * bin_count + bin].
     * Units: (m/s^2)^2 / Hz.
     */
    double *psd_m_s4_per_hz;    /* Owned by result. */
    hbme_vib_channel_stats_t *channel_stats; /* Owned by result. */
    double frequency_resolution_hz;
    double nyquist_frequency_hz;
} hbme_vib_result_t;

void hbme_vib_options_init(hbme_vib_options_t *options);

/*
 * Compute per-channel Welch power spectral density and descriptive signal
 * statistics. Input samples must already be calibrated to m/s^2 and uniformly
 * sampled. The acquisition system must have appropriate analogue
 * anti-alias filtering; software cannot undo aliasing already present.
 *
 * Pass NULL for options to use defaults. Call hbme_vib_result_destroy once.
 */
hbme_status_t hbme_vib_analyze(
    hbme_context_t *context,
    const hbme_vib_signal_t *signal,
    const hbme_vib_options_t *options,
    hbme_vib_result_t *out_result,
    hbme_error_t *error);

void hbme_vib_result_destroy(hbme_vib_result_t *result);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* HBME_H */
