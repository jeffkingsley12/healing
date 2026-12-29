#ifndef HBME_EXPERIMENT_H
#define HBME_EXPERIMENT_H

/*
 * HBME Phase 2 additive public API: Repeatability & exploratory cross-modal
 * comparison. Never mixes physical units or implies causation.
 */

#include "hbme/hbme.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct hbme_repeatability_result {
    uint32_t struct_size;
    size_t count;
    double mean;
    double sd;                 /* Sample SD (n - 1 denominator). */
    double cv_percent;         /* 100 * sd / |mean|; NAN when the mean is zero or
                                  indistinguishable from zero at rounding level
                                  (|mean| <= n * DBL_EPSILON * max|x|). Scale-free. */
    double median;
    double iqr;                /* Q3 - Q1, linear-interpolated quantiles
                                  (Hyndman-Fan type 7, same as R/NumPy default). */
    double min_val;
    double max_val;
    double range;
    char unit[32];
} hbme_repeatability_result_t;

/*
 * Angular repeatability uses AXIAL circular statistics: angles are orientations
 * modulo 180 degrees (e.g. fingerprint ridge orientation), so 10 and 190 deg are
 * the same orientation. It is NOT suitable for directions modulo 360 degrees.
 */
typedef struct hbme_angular_repeatability {
    uint32_t struct_size;
    size_t count;
    double circular_mean_deg;  /* Axial mean in [0, 180) degrees. */
    double resultant_length;   /* Mean resultant length R in [0, 1]. */
    double circular_sd_deg;    /* Axial circular SD in degrees. */
} hbme_angular_repeatability_t;

typedef struct hbme_crossmodal_result {
    uint32_t struct_size;
    size_t pair_count;
    char x_label[64];
    char x_unit[32];
    char y_label[64];
    char y_unit[32];
    double x_mean;
    double x_sd;
    double y_mean;
    double y_sd;
    double pearson_r;
    double spearman_rho;
    uint8_t underpowered_warning; /* 1 when pair_count < 20. */
    uint8_t exploratory_only;     /* Always 1. */
    uint8_t causation_implied;    /* Always 0. */
    uint8_t reserved[5];
} hbme_crossmodal_result_t;

/*
 * Returns HBME_ERR_INVALID_ARGUMENT if unit does not fit in result->unit (no
 * silent truncation) and HBME_ERR_NUMERIC_FAILURE if any summary statistic
 * (other than the intentionally-NAN cv_percent) would overflow double range.
 */
hbme_status_t hbme_experiment_repeatability(
    const double *values,
    size_t count,
    const char *unit,
    hbme_repeatability_result_t *out_result,
    hbme_error_t *error);

/*
 * angles_deg are axial orientations (mod 180 deg). Returns
 * HBME_ERR_NUMERIC_FAILURE when the mean resultant length R < 1e-12, which
 * occurs for uniform, opposing (e.g. {0, 90}) or symmetric multimodal sets.
 */
hbme_status_t hbme_experiment_angular_repeatability(
    const double *angles_deg,
    size_t count,
    hbme_angular_repeatability_t *out_result,
    hbme_error_t *error);

/*
 * Labels must be shorter than 64 and units shorter than 32 characters;
 * longer strings are rejected with HBME_ERR_INVALID_ARGUMENT (no truncation).
 * HBME_ERR_NUMERIC_FAILURE is returned for an exactly constant series or when
 * means/SDs are not representable in double precision. Correlation itself is
 * scale-invariant and does not fail for very large or very small magnitudes.
 */
hbme_status_t hbme_experiment_compare_modalities(
    const double *x_values,
    const char *x_label,
    const char *x_unit,
    const double *y_values,
    const char *y_label,
    const char *y_unit,
    size_t pair_count,
    hbme_crossmodal_result_t *out_result,
    hbme_error_t *error);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* HBME_EXPERIMENT_H */
