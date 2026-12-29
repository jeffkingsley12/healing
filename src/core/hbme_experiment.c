#include "core/core_internal.h"
#include "hbme/hbme_experiment.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Returns the power-of-two exponent e such that max|v[i]| * 2^-e lies in
 * [0.5, 1), or 0 when every value is zero. Multiplying by 2^-e is exact for
 * normal doubles, so working in the scaled domain gives bit-identical results
 * for ordinary data while keeping sums, squares and cross-products far from
 * both overflow and underflow regardless of the caller's unit or scale.
 */
static int pow2_scale_exponent(const double *v, size_t n)
{
    double max_abs = 0.0;
    int e = 0;
    size_t i;

    for (i = 0u; i < n; ++i) {
        double a = fabs(v[i]);
        if (a > max_abs) {
            max_abs = a;
        }
    }
    if (max_abs == 0.0) {
        return 0;
    }
    (void)frexp(max_abs, &e);
    return e;
}

/* Copies a label already verified to fit (len < cap) into a fixed-size field. */
static int copy_label(char *dst, size_t cap, const char *src)
{
    size_t len = strlen(src);
    if (len >= cap) {
        return 0;
    }
    memcpy(dst, src, len + 1u);
    return 1;
}

static int cmp_double_asc(const void *a, const void *b)
{
    double da = *(const double *)a;
    double db = *(const double *)b;
    return (da > db) - (da < db);
}

static double quantile_sorted(const double *sorted, size_t n, double p)
{
    double pos;
    size_t lo;
    size_t hi;
    double frac;

    if (n == 0u) {
        return 0.0;
    }
    if (n == 1u) {
        return sorted[0];
    }
    pos = p * (double)(n - 1u);
    lo = (size_t)floor(pos);
    hi = lo + 1u;
    if (hi >= n) {
        return sorted[n - 1u];
    }
    frac = pos - (double)lo;
    return sorted[lo] * (1.0 - frac) + sorted[hi] * frac;
}

typedef struct indexed_value {
    double value;
    size_t index;
} indexed_value_t;

static int cmp_indexed_asc(const void *a, const void *b)
{
    const indexed_value_t *ia = (const indexed_value_t *)a;
    const indexed_value_t *ib = (const indexed_value_t *)b;
    if (ia->value < ib->value) {
        return -1;
    }
    if (ia->value > ib->value) {
        return 1;
    }
    return (ia->index > ib->index) - (ia->index < ib->index);
}

static int compute_midranks(const double *vals, size_t n, double *out_ranks)
{
    indexed_value_t *arr;
    size_t i = 0u;
    size_t bytes;

    if (!hbme_checked_mul_size(n, sizeof(*arr), &bytes)) {
        return 0;
    }
    arr = (indexed_value_t *)malloc(bytes);
    if (arr == NULL) {
        return 0;
    }
    for (i = 0u; i < n; ++i) {
        arr[i].value = vals[i];
        arr[i].index = i;
    }
    qsort(arr, n, sizeof(*arr), cmp_indexed_asc);

    i = 0u;
    while (i < n) {
        size_t j = i + 1u;
        double avg_rank;
        size_t k;
        while (j < n && arr[j].value == arr[i].value) {
            j += 1u;
        }
        /* Average 1-based rank over [i, j). */
        avg_rank = 0.5 * ((double)(i + 1u) + (double)j);
        for (k = i; k < j; ++k) {
            out_ranks[arr[k].index] = avg_rank;
        }
        i = j;
    }

    free(arr);
    return 1;
}

typedef enum pearson_status {
    PEARSON_OK = 0,
    PEARSON_CONSTANT_SERIES,  /* A series is exactly constant. */
    PEARSON_NOT_REPRESENTABLE /* Result or summary overflows double range. */
} pearson_status_t;

/*
 * Each series is scaled by an exact power of two (Pearson r is invariant under
 * positive scaling), so neither huge (1e200) nor tiny (1e-200) inputs overflow
 * or underflow while forming squared deviations and cross-products.
 */
static pearson_status_t compute_pearson(
    const double *x,
    const double *y,
    size_t n,
    double *out_x_mean,
    double *out_x_sd,
    double *out_y_mean,
    double *out_y_sd,
    double *out_r)
{
    size_t i;
    int ex;
    int ey;
    double sx = 0.0;
    double sy = 0.0;
    double mx;
    double my;
    double sxx = 0.0;
    double syy = 0.0;
    double sxy = 0.0;
    double denom;
    double r;
    double x_mean;
    double x_sd;
    double y_mean;
    double y_sd;

    for (i = 1u; i < n && x[i] == x[0]; ++i) {}
    if (i == n) {
        return PEARSON_CONSTANT_SERIES;
    }
    for (i = 1u; i < n && y[i] == y[0]; ++i) {}
    if (i == n) {
        return PEARSON_CONSTANT_SERIES;
    }

    ex = pow2_scale_exponent(x, n);
    ey = pow2_scale_exponent(y, n);

    for (i = 0u; i < n; ++i) {
        sx += ldexp(x[i], -ex);
        sy += ldexp(y[i], -ey);
    }
    mx = sx / (double)n;
    my = sy / (double)n;

    for (i = 0u; i < n; ++i) {
        double dx = ldexp(x[i], -ex) - mx;
        double dy = ldexp(y[i], -ey) - my;
        sxx += dx * dx;
        syy += dy * dy;
        sxy += dx * dy;
    }

    denom = sqrt(sxx) * sqrt(syy);
    if (!(denom > 0.0) || !isfinite(denom)) {
        return PEARSON_NOT_REPRESENTABLE;
    }
    r = sxy / denom;
    if (r > 1.0) {
        r = 1.0;
    } else if (r < -1.0) {
        r = -1.0;
    }

    x_mean = ldexp(mx, ex);
    x_sd = ldexp(sqrt(sxx / (double)(n - 1u)), ex);
    y_mean = ldexp(my, ey);
    y_sd = ldexp(sqrt(syy / (double)(n - 1u)), ey);
    if (!isfinite(r) || !isfinite(x_mean) || !isfinite(x_sd) ||
        !isfinite(y_mean) || !isfinite(y_sd)) {
        return PEARSON_NOT_REPRESENTABLE;
    }

    if (out_x_mean != NULL) *out_x_mean = x_mean;
    if (out_x_sd != NULL) *out_x_sd = x_sd;
    if (out_y_mean != NULL) *out_y_mean = y_mean;
    if (out_y_sd != NULL) *out_y_sd = y_sd;
    *out_r = r;
    return PEARSON_OK;
}

hbme_status_t hbme_experiment_repeatability(
    const double *values,
    size_t count,
    const char *unit,
    hbme_repeatability_result_t *out_result,
    hbme_error_t *error)
{
    double *sorted = NULL;
    double sum = 0.0;
    double max_abs = 0.0;
    double mean_s;
    double ssq = 0.0;
    double sd_s;
    double q1_s;
    double q3_s;
    double mean;
    double sd;
    double cv;
    double median;
    double iqr;
    double min_val;
    double max_val;
    double range;
    int e;
    size_t i;
    size_t bytes;
    size_t unit_len;

    hbme_error_clear(error);
    if (out_result == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT, "out_result must not be NULL");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    memset(out_result, 0, sizeof(*out_result));
    out_result->struct_size = (uint32_t)sizeof(*out_result);

    if (values == NULL || count < 2u || unit == NULL || unit[0] == '\0') {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Repeatability requires >= 2 values and a non-empty unit");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    unit_len = strlen(unit);
    if (unit_len >= sizeof(out_result->unit)) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Repeatability unit exceeds %zu characters",
                       sizeof(out_result->unit) - 1u);
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (!hbme_is_finite_array(values, count)) {
        hbme_error_set(error, HBME_ERR_INVALID_DATA,
                       "Repeatability values contain NaN or Inf");
        return HBME_ERR_INVALID_DATA;
    }

    if (!hbme_checked_mul_size(count, sizeof(*sorted), &bytes)) {
        hbme_error_set(error, HBME_ERR_LIMIT_EXCEEDED, "Repeatability count too large");
        return HBME_ERR_LIMIT_EXCEEDED;
    }
    sorted = (double *)malloc(bytes);
    if (sorted == NULL) {
        hbme_error_set(error, HBME_ERR_OUT_OF_MEMORY, "Out of memory computing repeatability");
        return HBME_ERR_OUT_OF_MEMORY;
    }
    /* All statistics are computed on values scaled by an exact power of two
     * (max |value| in [0.5, 1)), so sums, squared deviations and differences
     * cannot overflow or underflow; results are scaled back and checked. */
    e = pow2_scale_exponent(values, count);
    for (i = 0u; i < count; ++i) {
        double s = ldexp(values[i], -e);
        sorted[i] = s;
        sum += s;
        if (fabs(s) > max_abs) {
            max_abs = fabs(s);
        }
    }
    mean_s = sum / (double)count;
    for (i = 0u; i < count; ++i) {
        double d = sorted[i] - mean_s;
        ssq += d * d;
    }
    sd_s = sqrt(ssq / (double)(count - 1u));

    qsort(sorted, count, sizeof(*sorted), cmp_double_asc);
    q1_s = quantile_sorted(sorted, count, 0.25);
    q3_s = quantile_sorted(sorted, count, 0.75);

    /* CV is undefined when the mean is zero or indistinguishable from zero at
     * the rounding-error level of the summation (n * eps * max|x|). This
     * criterion is relative, so it does not depend on the measurement unit. */
    if (mean_s == 0.0 || fabs(mean_s) <= (double)count * DBL_EPSILON * max_abs) {
        cv = NAN;
    } else {
        cv = 100.0 * sd_s / fabs(mean_s);
    }

    mean = ldexp(mean_s, e);
    sd = ldexp(sd_s, e);
    median = ldexp(quantile_sorted(sorted, count, 0.50), e);
    iqr = ldexp(q3_s - q1_s, e);
    min_val = ldexp(sorted[0], e);
    max_val = ldexp(sorted[count - 1u], e);
    range = ldexp(sorted[count - 1u] - sorted[0], e);
    free(sorted);

    if (!isfinite(mean) || !isfinite(sd) || !isfinite(median) || !isfinite(iqr) ||
        !isfinite(min_val) || !isfinite(max_val) || !isfinite(range) ||
        (!isnan(cv) && !isfinite(cv))) {
        hbme_error_set(error, HBME_ERR_NUMERIC_FAILURE,
                       "Repeatability statistics overflow double precision range");
        return HBME_ERR_NUMERIC_FAILURE;
    }

    out_result->count = count;
    out_result->mean = mean;
    out_result->sd = sd;
    out_result->cv_percent = cv;
    out_result->median = median;
    out_result->iqr = iqr;
    out_result->min_val = min_val;
    out_result->max_val = max_val;
    out_result->range = range;
    memcpy(out_result->unit, unit, unit_len + 1u);
    return HBME_OK;
}

hbme_status_t hbme_experiment_angular_repeatability(
    const double *angles_deg,
    size_t count,
    hbme_angular_repeatability_t *out_result,
    hbme_error_t *error)
{
    double sum_cos = 0.0;
    double sum_sin = 0.0;
    double c_bar;
    double s_bar;
    double r;
    double mean_deg;
    double circ_sd;
    size_t i;

    hbme_error_clear(error);
    if (out_result == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT, "out_result must not be NULL");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    memset(out_result, 0, sizeof(*out_result));
    out_result->struct_size = (uint32_t)sizeof(*out_result);

    if (angles_deg == NULL || count < 2u) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Angular repeatability requires >= 2 angles");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (!hbme_is_finite_array(angles_deg, count)) {
        hbme_error_set(error, HBME_ERR_INVALID_DATA,
                       "Angular values contain NaN or Inf");
        return HBME_ERR_INVALID_DATA;
    }

    for (i = 0u; i < count; ++i) {
        double two_theta = 2.0 * angles_deg[i] * HBME_PI / 180.0;
        sum_cos += cos(two_theta);
        sum_sin += sin(two_theta);
    }
    c_bar = sum_cos / (double)count;
    s_bar = sum_sin / (double)count;
    r = hypot(c_bar, s_bar);
    if (r > 1.0) {
        r = 1.0;
    }

    if (r < 1e-12) {
        hbme_error_set(error, HBME_ERR_NUMERIC_FAILURE,
                       "Resultant length too small: axial (mod 180 deg) circular mean is unstable or undefined");
        return HBME_ERR_NUMERIC_FAILURE;
    }

    mean_deg = 0.5 * atan2(s_bar, c_bar) * 180.0 / HBME_PI;
    while (mean_deg < 0.0) {
        mean_deg += 180.0;
    }
    while (mean_deg >= 180.0) {
        mean_deg -= 180.0;
    }
    if (mean_deg == 0.0) {
        mean_deg = 0.0;
    }

    circ_sd = 0.5 * sqrt(-2.0 * log(r)) * 180.0 / HBME_PI;

    out_result->count = count;
    out_result->circular_mean_deg = mean_deg;
    out_result->resultant_length = r;
    out_result->circular_sd_deg = circ_sd;
    return HBME_OK;
}

hbme_status_t hbme_experiment_compare_modalities(
    const double *x_values,
    const char *x_label,
    const char *x_unit,
    const double *y_values,
    const char *y_label,
    const char *y_unit,
    size_t pair_count,
    hbme_crossmodal_result_t *out_result,
    hbme_error_t *error)
{
    double *rx = NULL;
    double *ry = NULL;
    double x_mean = 0.0;
    double x_sd = 0.0;
    double y_mean = 0.0;
    double y_sd = 0.0;
    double pearson_r = 0.0;
    double spearman_rho = 0.0;
    size_t bytes;

    hbme_error_clear(error);
    if (out_result == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT, "out_result must not be NULL");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    memset(out_result, 0, sizeof(*out_result));
    out_result->struct_size = (uint32_t)sizeof(*out_result);

    if (x_values == NULL || y_values == NULL || pair_count < 3u ||
        x_label == NULL || x_label[0] == '\0' ||
        x_unit == NULL || x_unit[0] == '\0' ||
        y_label == NULL || y_label[0] == '\0' ||
        y_unit == NULL || y_unit[0] == '\0') {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Cross-modal comparison requires >= 3 pairs with non-empty labels and units");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (!hbme_is_finite_array(x_values, pair_count) ||
        !hbme_is_finite_array(y_values, pair_count)) {
        hbme_error_set(error, HBME_ERR_INVALID_DATA,
                       "Cross-modal input arrays contain NaN or Inf");
        return HBME_ERR_INVALID_DATA;
    }

    if (strlen(x_label) >= sizeof(out_result->x_label) ||
        strlen(y_label) >= sizeof(out_result->y_label) ||
        strlen(x_unit) >= sizeof(out_result->x_unit) ||
        strlen(y_unit) >= sizeof(out_result->y_unit)) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Cross-modal labels must be < %zu and units < %zu characters",
                       sizeof(out_result->x_label), sizeof(out_result->x_unit));
        return HBME_ERR_INVALID_ARGUMENT;
    }

    switch (compute_pearson(x_values, y_values, pair_count,
                            &x_mean, &x_sd, &y_mean, &y_sd, &pearson_r)) {
    case PEARSON_OK:
        break;
    case PEARSON_CONSTANT_SERIES:
        hbme_error_set(error, HBME_ERR_NUMERIC_FAILURE,
                       "Cannot compute correlation when a series is constant (zero variance)");
        return HBME_ERR_NUMERIC_FAILURE;
    case PEARSON_NOT_REPRESENTABLE:
    default:
        hbme_error_set(error, HBME_ERR_NUMERIC_FAILURE,
                       "Cross-modal statistics are not representable in double precision");
        return HBME_ERR_NUMERIC_FAILURE;
    }

    if (!hbme_checked_mul_size(pair_count, sizeof(*rx), &bytes)) {
        hbme_error_set(error, HBME_ERR_LIMIT_EXCEEDED, "pair_count too large");
        return HBME_ERR_LIMIT_EXCEEDED;
    }
    rx = (double *)malloc(bytes);
    ry = (double *)malloc(bytes);
    if (rx == NULL || ry == NULL) {
        free(rx);
        free(ry);
        hbme_error_set(error, HBME_ERR_OUT_OF_MEMORY, "Out of memory computing Spearman rank correlation");
        return HBME_ERR_OUT_OF_MEMORY;
    }
    if (!compute_midranks(x_values, pair_count, rx) ||
        !compute_midranks(y_values, pair_count, ry)) {
        free(rx);
        free(ry);
        hbme_error_set(error, HBME_ERR_OUT_OF_MEMORY, "Out of memory ranking values");
        return HBME_ERR_OUT_OF_MEMORY;
    }
    if (compute_pearson(rx, ry, pair_count, NULL, NULL, NULL, NULL, &spearman_rho) != PEARSON_OK) {
        free(rx);
        free(ry);
        hbme_error_set(error, HBME_ERR_NUMERIC_FAILURE,
                       "Cannot compute Spearman correlation (zero rank variance)");
        return HBME_ERR_NUMERIC_FAILURE;
    }
    free(rx);
    free(ry);

    out_result->pair_count = pair_count;
    (void)copy_label(out_result->x_label, sizeof(out_result->x_label), x_label);
    (void)copy_label(out_result->x_unit, sizeof(out_result->x_unit), x_unit);
    (void)copy_label(out_result->y_label, sizeof(out_result->y_label), y_label);
    (void)copy_label(out_result->y_unit, sizeof(out_result->y_unit), y_unit);
    out_result->x_mean = x_mean;
    out_result->x_sd = x_sd;
    out_result->y_mean = y_mean;
    out_result->y_sd = y_sd;
    out_result->pearson_r = pearson_r;
    out_result->spearman_rho = spearman_rho;
    out_result->underpowered_warning = (pair_count < 20u) ? 1u : 0u;
    out_result->exploratory_only = 1u;
    out_result->causation_implied = 0u;
    return HBME_OK;
}
