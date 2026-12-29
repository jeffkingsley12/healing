#include "core/core_internal.h"
#include "hbme/hbme_quality.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

const char *hbme_quality_grade_string(hbme_quality_grade_t grade)
{
    switch (grade) {
    case HBME_QUALITY_PASS:
        return "PASS";
    case HBME_QUALITY_WARN:
        return "WARN";
    case HBME_QUALITY_REJECT:
        return "REJECT";
    default:
        return "UNKNOWN";
    }
}

static double clamp_01(double v)
{
    if (v < 0.0) {
        return 0.0;
    }
    if (v > 1.0) {
        return 1.0;
    }
    return v;
}

static int cmp_double_asc(const void *a, const void *b)
{
    double da = *(const double *)a;
    double db = *(const double *)b;
    return (da > db) - (da < db);
}

static double percentile_from_hist(const uint64_t hist[256], uint64_t total, double frac)
{
    uint64_t target = (uint64_t)ceil(frac * (double)total);
    uint64_t acc = 0u;
    size_t i;

    if (target == 0u) {
        target = 1u;
    }
    for (i = 0u; i < 256u; ++i) {
        acc += hist[i];
        if (acc >= target) {
            return (double)i;
        }
    }
    return 255.0;
}

static double median_sorted(const double *sorted, size_t count)
{
    if (count == 0u) {
        return 0.0;
    }
    if ((count % 2u) == 1u) {
        return sorted[count / 2u];
    }
    return 0.5 * (sorted[count / 2u - 1u] + sorted[count / 2u]);
}

hbme_status_t hbme_fp_assess_quality(
    hbme_context_t *context,
    const hbme_gray8_image_t *image,
    hbme_fp_quality_t *out_quality,
    hbme_error_t *error)
{
    uint64_t hist[256];
    uint64_t pixel_count = 0u;
    size_t stride_total = 0u;
    uint32_t y;
    uint32_t x;
    double p10;
    double p90;
    double contrast;
    double clipping_frac;
    const uint32_t block = 16u;
    uint32_t bx_count;
    uint32_t by_count;
    size_t block_total = 0u;
    uint8_t *blk_fg = NULL;
    double *blk_theta = NULL;
    double fg_count = 0.0;
    double coh_sum = 0.0;
    double fg_frac = 0.0;
    double mean_coh = 0.0;
    double cont_sum = 0.0;
    double cont_pairs = 0.0;
    double orient_cont = NAN;
    uint32_t flags = 0u;
    double score;
    hbme_quality_grade_t grade = HBME_QUALITY_PASS;
    uint32_t by;
    uint32_t bx;

    hbme_error_clear(error);
    if (out_quality == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "out_quality must not be NULL");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    memset(out_quality, 0, sizeof(*out_quality));
    out_quality->struct_size = (uint32_t)sizeof(*out_quality);

    if (context == NULL || image == NULL || image->pixels == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "context, image, and image->pixels must not be NULL");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (image->struct_size != (uint32_t)sizeof(*image)) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Unsupported hbme_gray8_image_t struct_size: %u", image->struct_size);
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (image->width == 0u || image->height == 0u || image->stride_bytes < (size_t)image->width) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Invalid image dimensions or stride");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (!hbme_checked_mul_u64((uint64_t)image->width, (uint64_t)image->height, &pixel_count) ||
        pixel_count > context->config.max_image_pixels ||
        !hbme_checked_mul_size(image->stride_bytes, (size_t)image->height, &stride_total)) {
        hbme_error_set(error, HBME_ERR_LIMIT_EXCEEDED,
                       "Image exceeds configured pixel limit or overflows size");
        return HBME_ERR_LIMIT_EXCEEDED;
    }

    memset(hist, 0, sizeof(hist));
    for (y = 0u; y < image->height; ++y) {
        const uint8_t *row = image->pixels + (size_t)y * image->stride_bytes;
        for (x = 0u; x < image->width; ++x) {
            hist[row[x]] += 1u;
        }
    }

    p10 = percentile_from_hist(hist, pixel_count, 0.10);
    p90 = percentile_from_hist(hist, pixel_count, 0.90);
    contrast = p90 - p10;
    clipping_frac = (double)(hist[0] + hist[255]) / (double)pixel_count;

    bx_count = image->width / block;
    by_count = image->height / block;
    if (bx_count > 0u && by_count > 0u) {
        if (!hbme_checked_mul_size((size_t)bx_count, (size_t)by_count, &block_total)) {
            hbme_error_set(error, HBME_ERR_LIMIT_EXCEEDED, "Block count overflow");
            return HBME_ERR_LIMIT_EXCEEDED;
        }
        blk_fg = (uint8_t *)calloc(block_total, sizeof(*blk_fg));
        blk_theta = (double *)calloc(block_total, sizeof(*blk_theta));
        if (blk_fg == NULL || blk_theta == NULL) {
            free(blk_fg);
            free(blk_theta);
            hbme_error_set(error, HBME_ERR_OUT_OF_MEMORY, "Out of memory assessing image quality");
            return HBME_ERR_OUT_OF_MEMORY;
        }

        for (by = 0u; by < by_count; ++by) {
            for (bx = 0u; bx < bx_count; ++bx) {
                uint32_t y0 = by * block;
                uint32_t x0 = bx * block;
                uint32_t r;
                uint32_t c;
                double sum = 0.0;
                double sum_sq = 0.0;
                double n_blk = (double)(block * block);
                double mean;
                double std_dev;
                size_t bidx = (size_t)by * (size_t)bx_count + (size_t)bx;

                for (r = 0u; r < block; ++r) {
                    const uint8_t *row = image->pixels + (size_t)(y0 + r) * image->stride_bytes + (size_t)x0;
                    for (c = 0u; c < block; ++c) {
                        double v = (double)row[c];
                        sum += v;
                        sum_sq += v * v;
                    }
                }
                mean = sum / n_blk;
                std_dev = sqrt((sum_sq / n_blk > mean * mean) ? (sum_sq / n_blk - mean * mean) : 0.0);

                if (std_dev >= 8.0) {
                    double jxx = 0.0;
                    double jyy = 0.0;
                    double jxy = 0.0;
                    double denom;
                    double coh;

                    for (r = 1u; r + 1u < block; ++r) {
                        const uint8_t *rp = image->pixels + (size_t)(y0 + r - 1u) * image->stride_bytes + (size_t)x0;
                        const uint8_t *rc = image->pixels + (size_t)(y0 + r) * image->stride_bytes + (size_t)x0;
                        const uint8_t *rn = image->pixels + (size_t)(y0 + r + 1u) * image->stride_bytes + (size_t)x0;
                        for (c = 1u; c + 1u < block; ++c) {
                            double gx = ((double)rp[c + 1u] + 2.0 * (double)rc[c + 1u] + (double)rn[c + 1u]) -
                                        ((double)rp[c - 1u] + 2.0 * (double)rc[c - 1u] + (double)rn[c - 1u]);
                            double gy = ((double)rn[c - 1u] + 2.0 * (double)rn[c] + (double)rn[c + 1u]) -
                                        ((double)rp[c - 1u] + 2.0 * (double)rp[c] + (double)rp[c + 1u]);
                            jxx += gx * gx;
                            jyy += gy * gy;
                            jxy += gx * gy;
                        }
                    }

                    denom = jxx + jyy + 1e-12;
                    coh = sqrt((jxx - jyy) * (jxx - jyy) + 4.0 * jxy * jxy) / denom;
                    blk_fg[bidx] = 1u;
                    /* Gradient direction modulo 180 deg (ridge normal; continuity is shift-invariant). */
                    blk_theta[bidx] = 0.5 * atan2(2.0 * jxy, jxx - jyy);
                    fg_count += 1.0;
                    coh_sum += coh;
                }
            }
        }

        fg_frac = fg_count / (double)block_total;
        mean_coh = (fg_count > 0.0) ? (coh_sum / fg_count) : 0.0;

        /* Orientation continuity across 4-adjacent foreground blocks. */
        for (by = 0u; by < by_count; ++by) {
            for (bx = 0u; bx < bx_count; ++bx) {
                size_t bidx = (size_t)by * (size_t)bx_count + (size_t)bx;
                if (!blk_fg[bidx]) {
                    continue;
                }
                if (bx + 1u < bx_count) {
                    size_t ridx = bidx + 1u;
                    if (blk_fg[ridx]) {
                        cont_sum += 0.5 * (1.0 + cos(2.0 * (blk_theta[bidx] - blk_theta[ridx])));
                        cont_pairs += 1.0;
                    }
                }
                if (by + 1u < by_count) {
                    size_t didx = bidx + (size_t)bx_count;
                    if (blk_fg[didx]) {
                        cont_sum += 0.5 * (1.0 + cos(2.0 * (blk_theta[bidx] - blk_theta[didx])));
                        cont_pairs += 1.0;
                    }
                }
            }
        }
        orient_cont = (cont_pairs > 0.0) ? (cont_sum / cont_pairs) : NAN;

        free(blk_fg);
        free(blk_theta);
    }

    if (fg_frac < 0.50) {
        flags |= HBME_FP_QUAL_LOW_FOREGROUND;
    }
    if (contrast < 40.0) {
        flags |= HBME_FP_QUAL_LOW_CONTRAST;
    }
    if (clipping_frac > 0.15) {
        flags |= HBME_FP_QUAL_EXCESSIVE_CLIPPING;
    }
    if (mean_coh < 0.40) {
        flags |= HBME_FP_QUAL_LOW_COHERENCE;
    }
    if (mean_coh >= 0.45 && cont_pairs > 0.0 && orient_cont < 0.85) {
        flags |= HBME_FP_QUAL_HIGH_CURVATURE_DISPERSION;
    }

    score = 0.25 * clamp_01(fg_frac / 0.80) +
            0.25 * clamp_01(contrast / 120.0) +
            0.25 * clamp_01(mean_coh / 0.80) +
            0.15 * clamp_01(isnan(orient_cont) ? 0.0 : orient_cont) +
            0.10 * clamp_01(1.0 - clipping_frac / 0.25);

    if (fg_frac < 0.25 || contrast < 25.0 || clipping_frac > 0.25 || mean_coh < 0.25) {
        grade = HBME_QUALITY_REJECT;
    } else if (flags != 0u) {
        grade = HBME_QUALITY_WARN;
    } else {
        grade = HBME_QUALITY_PASS;
    }

    out_quality->foreground_fraction = fg_frac;
    out_quality->contrast_p10_p90 = contrast;
    out_quality->clipping_fraction = clipping_frac;
    out_quality->mean_gradient_coherence = mean_coh;
    out_quality->orientation_continuity = orient_cont;
    out_quality->overall_score = clamp_01(score);
    out_quality->grade = grade;
    out_quality->flags = flags;
    return HBME_OK;
}

hbme_status_t hbme_vib_assess_quality(
    hbme_context_t *context,
    const hbme_vib_signal_t *signal,
    double full_scale_m_s2,
    hbme_vib_quality_t *out_quality,
    hbme_error_t *error)
{
    size_t total_samples = 0u;
    double *work = NULL;
    uint32_t ch;
    hbme_quality_grade_t worst = HBME_QUALITY_PASS;

    hbme_error_clear(error);
    if (out_quality == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "out_quality must not be NULL");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    memset(out_quality, 0, sizeof(*out_quality));
    out_quality->struct_size = (uint32_t)sizeof(*out_quality);

    if (context == NULL || signal == NULL || signal->samples_m_s2 == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "context, signal, and signal->samples_m_s2 must not be NULL");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (signal->struct_size != (uint32_t)sizeof(*signal)) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Unsupported hbme_vib_signal_t struct_size: %u", signal->struct_size);
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (signal->channel_count == 0u || signal->channel_count > HBME_MAX_VIBRATION_CHANNELS ||
        signal->frame_count < 16u || !isfinite(signal->sample_rate_hz) || signal->sample_rate_hz <= 0.0) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Invalid signal dimensions (need 1..%u channels, >=16 frames, fs>0)",
                       HBME_MAX_VIBRATION_CHANNELS);
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (!isfinite(full_scale_m_s2) || full_scale_m_s2 < 0.0) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "full_scale_m_s2 must be finite and >= 0");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if ((uint64_t)signal->frame_count > context->config.max_signal_frames ||
        !hbme_checked_mul_size(signal->frame_count, (size_t)signal->channel_count, &total_samples)) {
        hbme_error_set(error, HBME_ERR_LIMIT_EXCEEDED,
                       "Signal exceeds frame limit or overflows size");
        return HBME_ERR_LIMIT_EXCEEDED;
    }
    if (!hbme_is_finite_array(signal->samples_m_s2, total_samples)) {
        hbme_error_set(error, HBME_ERR_INVALID_DATA,
                       "Signal contains non-finite values");
        return HBME_ERR_INVALID_DATA;
    }

    {
        size_t work_bytes = 0u;
        if (!hbme_checked_mul_size(signal->frame_count, sizeof(*work), &work_bytes)) {
            hbme_error_set(error, HBME_ERR_LIMIT_EXCEEDED, "Signal frame_count too large");
            return HBME_ERR_LIMIT_EXCEEDED;
        }
        work = (double *)malloc(work_bytes);
    }
    if (work == NULL) {
        hbme_error_set(error, HBME_ERR_OUT_OF_MEMORY, "Out of memory assessing vibration quality");
        return HBME_ERR_OUT_OF_MEMORY;
    }

    for (ch = 0u; ch < signal->channel_count; ++ch) {
        hbme_vib_channel_quality_t *cq = &out_quality->channels[ch];
        size_t n = signal->frame_count;
        size_t i;
        double sum = 0.0;
        double peak_abs = 0.0;
        double mean;
        double var_sig;
        double clip_count = 0.0;
        double drop_windows = 0.0;
        double total_drop_windows = 0.0;
        double med;
        double mad;
        double sigma_rob;
        double outlier_count = 0.0;
        double stat_cv = 0.0;
        double snr_db = NAN;
        uint32_t flags = 0u;
        hbme_quality_grade_t grade = HBME_QUALITY_PASS;
        double score;

        for (i = 0u; i < n; ++i) {
            double v = signal->samples_m_s2[i * (size_t)signal->channel_count + (size_t)ch];
            double av = fabs(v);
            work[i] = v;
            sum += v;
            if (av > peak_abs) {
                peak_abs = av;
            }
        }
        mean = sum / (double)n;
        {
            double ssq = 0.0;
            for (i = 0u; i < n; ++i) {
                double d = work[i] - mean;
                ssq += d * d;
            }
            var_sig = ssq / (double)n;
        }

        if (peak_abs < 1e-9 || sqrt(var_sig) < 1e-9) {
            flags |= HBME_VIB_QUAL_LOW_SIGNAL;
        }

        /* Clipping detection. */
        if (full_scale_m_s2 > 0.0) {
            double thresh = 0.99 * full_scale_m_s2;
            for (i = 0u; i < n; ++i) {
                if (fabs(work[i]) >= thresh) {
                    clip_count += 1.0;
                }
            }
        } else if (peak_abs > 1e-6) {
            double thresh = 0.99 * peak_abs;
            i = 0u;
            while (i < n) {
                if (fabs(work[i]) >= thresh) {
                    size_t j = i + 1u;
                    while (j < n && fabs(work[j]) >= thresh && fabs(work[j] - work[i]) < 1e-9) {
                        j += 1u;
                    }
                    if (j - i >= 3u) {
                        clip_count += (double)(j - i);
                    }
                    i = j;
                } else {
                    i += 1u;
                }
            }
        }
        cq->clipping_fraction = clip_count / (double)n;

        /* Dropout detection on non-overlapping 16-sample blocks. */
        if ((flags & HBME_VIB_QUAL_LOW_SIGNAL) == 0u) {
            const size_t dw = 16u;
            size_t nb = n / dw;
            size_t b;
            for (b = 0u; b < nb; ++b) {
                double lo = work[b * dw];
                double hi = lo;
                size_t k;
                for (k = 1u; k < dw; ++k) {
                    double v = work[b * dw + k];
                    if (v < lo) {
                        lo = v;
                    }
                    if (v > hi) {
                        hi = v;
                    }
                }
                if (hi - lo < 1e-9) {
                    drop_windows += 1.0;
                }
                total_drop_windows += 1.0;
            }
        }
        cq->dropout_fraction = (total_drop_windows > 0.0) ? (drop_windows / total_drop_windows) : 0.0;

        /* RMS stationarity CV across up to 8 non-overlapping segments. */
        if ((flags & HBME_VIB_QUAL_LOW_SIGNAL) == 0u) {
            size_t segs = n / 16u;
            if (segs > 8u) {
                segs = 8u;
            }
            if (segs >= 2u) {
                size_t slen = n / segs;
                double seg_rms[8];
                double rsum = 0.0;
                double rmean;
                double rvar = 0.0;
                size_t s;
                for (s = 0u; s < segs; ++s) {
                    double ssq = 0.0;
                    size_t k;
                    for (k = 0u; k < slen; ++k) {
                        double v = work[s * slen + k] - mean;
                        ssq += v * v;
                    }
                    seg_rms[s] = sqrt(ssq / (double)slen);
                    rsum += seg_rms[s];
                }
                rmean = rsum / (double)segs;
                if (rmean > 1e-12) {
                    for (s = 0u; s < segs; ++s) {
                        double d = seg_rms[s] - rmean;
                        rvar += d * d;
                    }
                    stat_cv = sqrt(rvar / (double)segs) / rmean;
                }
            }
        }
        cq->rms_stationarity_cv = stat_cv;

        /* Second-difference SNR estimate (lag-1 finite difference variance / 6). */
        if (n >= 3u && var_sig > 1e-18) {
            double dsum = 0.0;
            double dssq = 0.0;
            double dcount = (double)(n - 2u);
            double dmean;
            double dvar;
            double noise_var;
            for (i = 1u; i + 1u < n; ++i) {
                double d2 = work[i + 1u] - 2.0 * work[i] + work[i - 1u];
                dsum += d2;
            }
            dmean = dsum / dcount;
            for (i = 1u; i + 1u < n; ++i) {
                double d2 = work[i + 1u] - 2.0 * work[i] + work[i - 1u];
                double d = d2 - dmean;
                dssq += d * d;
            }
            dvar = dssq / dcount;
            noise_var = dvar / 6.0;
            if (noise_var < 1e-18) {
                snr_db = 80.0;
            } else {
                snr_db = 10.0 * log10(var_sig / noise_var);
                if (snr_db > 80.0) {
                    snr_db = 80.0;
                } else if (snr_db < -40.0) {
                    snr_db = -40.0;
                }
            }
        }
        cq->estimated_snr_db = snr_db;

        /* Median + MAD robust outlier fraction (sorts work in place). */
        qsort(work, n, sizeof(*work), cmp_double_asc);
        med = median_sorted(work, n);
        for (i = 0u; i < n; ++i) {
            work[i] = fabs(work[i] - med);
        }
        qsort(work, n, sizeof(*work), cmp_double_asc);
        mad = median_sorted(work, n);
        sigma_rob = 1.4826 * mad;
        if (sigma_rob > 1e-9) {
            double thresh = 6.0 * sigma_rob;
            for (i = 0u; i < n; ++i) {
                if (work[i] > thresh) {
                    outlier_count += 1.0;
                }
            }
        }
        cq->outlier_fraction = outlier_count / (double)n;

        if (cq->clipping_fraction > 0.005) {
            flags |= HBME_VIB_QUAL_CLIPPING;
        }
        if (cq->dropout_fraction > 0.01) {
            flags |= HBME_VIB_QUAL_DROPOUT;
        }
        if (cq->outlier_fraction > 0.01) {
            flags |= HBME_VIB_QUAL_EXCESSIVE_OUTLIERS;
        }
        if (cq->rms_stationarity_cv > 0.50) {
            flags |= HBME_VIB_QUAL_NONSTATIONARY;
        }

        score = 0.30 * clamp_01(1.0 - cq->clipping_fraction / 0.05) +
                0.25 * clamp_01(1.0 - cq->dropout_fraction / 0.10) +
                0.25 * clamp_01(1.0 - cq->outlier_fraction / 0.05) +
                0.20 * clamp_01(1.0 - cq->rms_stationarity_cv / 1.0);
        if ((flags & HBME_VIB_QUAL_LOW_SIGNAL) != 0u) {
            score = 0.0;
        }

        if ((flags & HBME_VIB_QUAL_LOW_SIGNAL) != 0u ||
            cq->clipping_fraction > 0.05 ||
            cq->dropout_fraction > 0.10 ||
            cq->outlier_fraction > 0.05) {
            grade = HBME_QUALITY_REJECT;
        } else if (flags != 0u) {
            grade = HBME_QUALITY_WARN;
        } else {
            grade = HBME_QUALITY_PASS;
        }

        cq->overall_score = clamp_01(score);
        cq->grade = grade;
        cq->flags = flags;
        if (grade > worst) {
            worst = grade;
        }
    }

    free(work);
    out_quality->channel_count = signal->channel_count;
    out_quality->worst_grade = worst;
    return HBME_OK;
}

hbme_status_t hbme_vib_check_static_gravity(
    hbme_context_t *context,
    const hbme_vib_signal_t *signal,
    double expected_gravity_m_s2,
    hbme_accel_cal_check_t *out_check,
    hbme_error_t *error)
{
    size_t total_samples = 0u;
    double g_ref;
    uint32_t c;
    double max_std = 0.0;
    double mag;
    double rel_err_pct;

    hbme_error_clear(error);
    if (out_check == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "out_check must not be NULL");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    memset(out_check, 0, sizeof(*out_check));
    out_check->struct_size = (uint32_t)sizeof(*out_check);

    if (context == NULL || signal == NULL || signal->samples_m_s2 == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "context, signal, and samples_m_s2 must not be NULL");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (signal->struct_size != (uint32_t)sizeof(*signal)) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Unsupported hbme_vib_signal_t struct_size: %u", signal->struct_size);
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (signal->channel_count != 3u) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Static gravity calibration check requires exactly 3 axes (got %u)",
                       signal->channel_count);
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (signal->frame_count < 16u) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Static gravity check requires at least 16 frames");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (!isfinite(expected_gravity_m_s2) || expected_gravity_m_s2 < 0.0) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "expected_gravity_m_s2 must be finite and >= 0");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    g_ref = (expected_gravity_m_s2 == 0.0) ? HBME_STANDARD_GRAVITY_M_S2 : expected_gravity_m_s2;

    if ((uint64_t)signal->frame_count > context->config.max_signal_frames ||
        !hbme_checked_mul_size(signal->frame_count, 3u, &total_samples)) {
        hbme_error_set(error, HBME_ERR_LIMIT_EXCEEDED,
                       "Signal exceeds frame limit or overflows size");
        return HBME_ERR_LIMIT_EXCEEDED;
    }
    if (!hbme_is_finite_array(signal->samples_m_s2, total_samples)) {
        hbme_error_set(error, HBME_ERR_INVALID_DATA,
                       "Signal contains non-finite values");
        return HBME_ERR_INVALID_DATA;
    }

    for (c = 0u; c < 3u; ++c) {
        size_t i;
        double sum = 0.0;
        double sum_sq = 0.0;
        double mean;
        double var;
        double sd;
        for (i = 0u; i < signal->frame_count; ++i) {
            double v = signal->samples_m_s2[i * 3u + (size_t)c];
            sum += v;
        }
        mean = sum / (double)signal->frame_count;
        for (i = 0u; i < signal->frame_count; ++i) {
            double d = signal->samples_m_s2[i * 3u + (size_t)c] - mean;
            sum_sq += d * d;
        }
        var = sum_sq / (double)signal->frame_count;
        sd = (var > 0.0) ? sqrt(var) : 0.0;
        out_check->mean_m_s2[c] = mean;
        out_check->noise_std_m_s2[c] = sd;
        if (sd > max_std) {
            max_std = sd;
        }
    }

    mag = sqrt(out_check->mean_m_s2[0] * out_check->mean_m_s2[0] +
               out_check->mean_m_s2[1] * out_check->mean_m_s2[1] +
               out_check->mean_m_s2[2] * out_check->mean_m_s2[2]);
    rel_err_pct = 100.0 * fabs(mag - g_ref) / g_ref;

    out_check->magnitude_m_s2 = mag;
    out_check->expected_gravity_m_s2 = g_ref;
    out_check->relative_error_percent = rel_err_pct;

    if (rel_err_pct <= 2.0 && max_std <= 0.5) {
        out_check->grade = HBME_QUALITY_PASS;
    } else if (rel_err_pct <= 5.0 && max_std <= 1.5) {
        out_check->grade = HBME_QUALITY_WARN;
    } else {
        out_check->grade = HBME_QUALITY_REJECT;
    }

    return HBME_OK;
}
