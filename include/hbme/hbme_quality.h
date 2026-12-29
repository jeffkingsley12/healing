#ifndef HBME_QUALITY_H
#define HBME_QUALITY_H

/*
 * HBME Phase 2 additive public API: Independent measurement quality &
 * static 3-axis accelerometer calibration verification.
 *
 * Quality metrics are computed strictly in the spatial/time domain,
 * independent of FFT/Welch spectral peak extraction.
 */

#include "hbme/hbme.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum hbme_quality_grade {
    HBME_QUALITY_PASS = 0,
    HBME_QUALITY_WARN = 1,
    HBME_QUALITY_REJECT = 2
} hbme_quality_grade_t;

typedef enum hbme_fp_quality_flags {
    HBME_FP_QUAL_LOW_FOREGROUND = 1u << 0,
    HBME_FP_QUAL_LOW_CONTRAST = 1u << 1,
    HBME_FP_QUAL_EXCESSIVE_CLIPPING = 1u << 2,
    HBME_FP_QUAL_LOW_COHERENCE = 1u << 3,
    HBME_FP_QUAL_HIGH_CURVATURE_DISPERSION = 1u << 4
} hbme_fp_quality_flags_t;

typedef struct hbme_fp_quality {
    uint32_t struct_size;
    double foreground_fraction;     /* [0, 1] */
    double contrast_p10_p90;        /* [0, 255] */
    double clipping_fraction;       /* [0, 1] */
    double mean_gradient_coherence; /* [0, 1] */
    double orientation_continuity;  /* [0, 1], or NAN when undefined (no adjacent foreground pairs) */
    double overall_score;           /* [0, 1] */
    hbme_quality_grade_t grade;
    uint32_t flags;
} hbme_fp_quality_t;

typedef enum hbme_vib_quality_flags {
    HBME_VIB_QUAL_CLIPPING = 1u << 0,
    HBME_VIB_QUAL_DROPOUT = 1u << 1,
    HBME_VIB_QUAL_EXCESSIVE_OUTLIERS = 1u << 2,
    HBME_VIB_QUAL_NONSTATIONARY = 1u << 3,
    HBME_VIB_QUAL_LOW_SIGNAL = 1u << 4
} hbme_vib_quality_flags_t;

typedef struct hbme_vib_channel_quality {
    double clipping_fraction;   /* [0, 1] */
    double dropout_fraction;    /* [0, 1] */
    double outlier_fraction;    /* [0, 1] */
    double rms_stationarity_cv; /* >= 0 */
    double estimated_snr_db;    /* dB, or NAN when undefined (low-signal / constant channel) */
    double overall_score;       /* [0, 1] */
    hbme_quality_grade_t grade;
    uint32_t flags;
} hbme_vib_channel_quality_t;

typedef struct hbme_vib_quality {
    uint32_t struct_size;
    uint32_t channel_count;
    hbme_vib_channel_quality_t channels[HBME_MAX_VIBRATION_CHANNELS];
    hbme_quality_grade_t worst_grade;
} hbme_vib_quality_t;

typedef struct hbme_accel_cal_check {
    uint32_t struct_size;
    double mean_m_s2[3];
    double noise_std_m_s2[3];
    double magnitude_m_s2;
    double expected_gravity_m_s2;
    double relative_error_percent;
    hbme_quality_grade_t grade;
} hbme_accel_cal_check_t;

const char *hbme_quality_grade_string(hbme_quality_grade_t grade);

hbme_status_t hbme_fp_assess_quality(
    hbme_context_t *context,
    const hbme_gray8_image_t *image,
    hbme_fp_quality_t *out_quality,
    hbme_error_t *error);

/*
 * Pass full_scale_m_s2 == 0 to auto-detect flat-top saturation runs when the
 * sensor full-scale range is unknown.
 */
hbme_status_t hbme_vib_assess_quality(
    hbme_context_t *context,
    const hbme_vib_signal_t *signal,
    double full_scale_m_s2,
    hbme_vib_quality_t *out_quality,
    hbme_error_t *error);

/*
 * Verify a stationary 3-axis accelerometer recording against local gravity.
 * Pass expected_gravity_m_s2 == 0 to use standard gravity (9.80665 m/s^2).
 */
hbme_status_t hbme_vib_check_static_gravity(
    hbme_context_t *context,
    const hbme_vib_signal_t *signal,
    double expected_gravity_m_s2,
    hbme_accel_cal_check_t *out_check,
    hbme_error_t *error);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* HBME_QUALITY_H */
