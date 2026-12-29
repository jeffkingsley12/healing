#include "core/core_internal.h"
#include "io/io.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static void write_json_escaped(FILE *stream, const char *s)
{
    const unsigned char *p = (const unsigned char *)((s != NULL) ? s : "");

    fputc('"', stream);
    while (*p != '\0') {
        unsigned char c = *p++;
        switch (c) {
        case '"':  fputs("\\\"", stream); break;
        case '\\': fputs("\\\\", stream); break;
        case '\b': fputs("\\b", stream); break;
        case '\f': fputs("\\f", stream); break;
        case '\n': fputs("\\n", stream); break;
        case '\r': fputs("\\r", stream); break;
        case '\t': fputs("\\t", stream); break;
        default:
            if (c < 0x20u) {
                fprintf(stream, "\\u%04x", (unsigned int)c);
            } else {
                fputc((int)c, stream);
            }
            break;
        }
    }
    fputc('"', stream);
}

static int cmp_double_asc(const void *a, const void *b)
{
    double da = *(const double *)a;
    double db = *(const double *)b;
    return (da > db) - (da < db);
}

static double compute_mad(const double *values, size_t count, double median)
{
    double *dev;
    double mad;
    size_t i;

    if (values == NULL || count == 0u) {
        return 0.0;
    }
    dev = (double *)malloc(count * sizeof(*dev));
    if (dev == NULL) {
        return 0.0;
    }
    for (i = 0u; i < count; ++i) {
        dev[i] = fabs(values[i] - median);
    }
    qsort(dev, count, sizeof(*dev), cmp_double_asc);
    if ((count % 2u) == 1u) {
        mad = dev[count / 2u];
    } else {
        mad = 0.5 * (dev[count / 2u - 1u] + dev[count / 2u]);
    }
    free(dev);
    return mad;
}

static const char *window_name(hbme_window_type_t w)
{
    switch (w) {
    case HBME_WINDOW_HANN:        return "hann";
    case HBME_WINDOW_HAMMING:     return "hamming";
    case HBME_WINDOW_RECTANGULAR: return "rectangular";
    default:                      return "unknown";
    }
}

static const char *detrend_name(hbme_detrend_type_t d)
{
    switch (d) {
    case HBME_DETREND_NONE:   return "none";
    case HBME_DETREND_MEAN:   return "mean";
    case HBME_DETREND_LINEAR: return "linear";
    default:                  return "unknown";
    }
}

hbme_status_t hbme_io_write_fp_json(
    FILE *stream,
    const hbme_fp_result_t *result,
    const hbme_fp_report_meta_t *meta,
    hbme_error_t *error)
{
    size_t i;
    double mad_px = 0.0;
    double mad_mm = 0.0;
    double *vals_px = NULL;
    double *vals_mm = NULL;
    size_t k = 0u;

    hbme_error_clear(error);
    if (stream == NULL || result == NULL || meta == NULL || meta->options == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Invalid arguments to hbme_io_write_fp_json");
        return HBME_ERR_INVALID_ARGUMENT;
    }

    if (result->valid_patch_count > 0u) {
        vals_px = (double *)malloc(result->valid_patch_count * sizeof(*vals_px));
        if (result->physical_scale_available) {
            vals_mm = (double *)malloc(result->valid_patch_count * sizeof(*vals_mm));
        }
        if (vals_px != NULL) {
            for (i = 0u; i < result->patch_count; ++i) {
                if ((result->patches[i].flags & HBME_FP_FEATURE_VALID) != 0u) {
                    vals_px[k] = result->patches[i].ridge_frequency_cycles_per_px;
                    if (vals_mm != NULL) {
                        vals_mm[k] = result->patches[i].ridge_frequency_cycles_per_mm;
                    }
                    k += 1u;
                }
            }
            mad_px = compute_mad(vals_px, k, result->median_ridge_frequency_cycles_per_px);
            if (vals_mm != NULL) {
                mad_mm = compute_mad(vals_mm, k, result->median_ridge_frequency_cycles_per_mm);
            }
        }
        free(vals_mm);
        free(vals_px);
    }

    fputs("{\n", stream);
    fputs("  \"schema\": \"hbme.fingerprint.report.v0.1\",\n", stream);
    fputs("  \"software_version\": ", stream);
    write_json_escaped(stream, hbme_version_string());
    fputs(",\n", stream);
    fputs("  \"fft_backend\": ", stream);
    write_json_escaped(stream, hbme_io_fft_backend_name());
    fputs(",\n", stream);
    fputs("  \"scientific_scope\": \"Spatial ridge-pattern analysis only. Units are cycles/pixel (and cycles/mm when PPI is explicitly known). Not equivalent to temporal frequency (Hz), brainwaves, medical diagnosis, or biometric identity matching.\",\n", stream);

    fputs("  \"input\": {\n", stream);
    fputs("    \"path\": ", stream);
    write_json_escaped(stream, meta->input_path);
    fputs(",\n    \"format\": ", stream);
    write_json_escaped(stream, meta->input_format);
    fputs(",\n    \"sha256\": ", stream);
    write_json_escaped(stream, meta->input_sha256);
    fputs(",\n    \"scale_source\": ", stream);
    write_json_escaped(stream, meta->scale_source);
    fprintf(stream, ",\n    \"physical_scale_available\": %s",
            result->physical_scale_available ? "true" : "false");
    if (result->physical_scale_available) {
        fprintf(stream, ",\n    \"ppi_x\": %.10g", meta->ppi_x);
        fprintf(stream, ",\n    \"ppi_y\": %.10g", meta->ppi_y);
    }
    fputs("\n  },\n", stream);

    if (meta->metadata != NULL) {
        hbme_status_t mst;
        fputs("  \"metadata\": ", stream);
        mst = hbme_io_write_manifest_json(stream, meta->metadata, error);
        if (mst != HBME_OK) {
            return mst;
        }
        fputs(",\n", stream);
    }

    if (meta->quality != NULL) {
        const hbme_fp_quality_t *q = meta->quality;
        fputs("  \"quality\": {\n", stream);
        fprintf(stream, "    \"grade\": \"%s\",\n", hbme_quality_grade_string(q->grade));
        fprintf(stream, "    \"overall_score\": %.10g,\n", q->overall_score);
        fprintf(stream, "    \"foreground_fraction\": %.10g,\n", q->foreground_fraction);
        fprintf(stream, "    \"contrast_p10_p90\": %.10g,\n", q->contrast_p10_p90);
        fprintf(stream, "    \"clipping_fraction\": %.10g,\n", q->clipping_fraction);
        fprintf(stream, "    \"mean_gradient_coherence\": %.10g,\n", q->mean_gradient_coherence);
        if (isfinite(q->orientation_continuity)) {
            fprintf(stream, "    \"orientation_continuity\": %.10g,\n", q->orientation_continuity);
        } else {
            fputs("    \"orientation_continuity\": null,\n", stream);
        }
        fprintf(stream, "    \"flags\": %u\n", q->flags);
        fputs("  },\n", stream);
    }

    fputs("  \"options\": {\n", stream);
    fprintf(stream, "    \"patch_size_px\": %u,\n", meta->options->patch_size_px);
    fprintf(stream, "    \"patch_step_px\": %u,\n", meta->options->patch_step_px);
    fprintf(stream, "    \"min_ridge_cycles_per_px\": %.10g,\n", meta->options->min_ridge_cycles_per_px);
    fprintf(stream, "    \"max_ridge_cycles_per_px\": %.10g,\n", meta->options->max_ridge_cycles_per_px);
    fprintf(stream, "    \"local_contrast_normalization\": %s,\n",
            meta->options->local_contrast_normalization ? "true" : "false");
    fprintf(stream, "    \"reject_low_contrast_patches\": %s,\n",
            meta->options->reject_low_contrast_patches ? "true" : "false");
    fputs("    \"orientation_convention\": \"ridge tangent clockwise from +x in image coords (+y down), [0, 180) deg\"\n", stream);
    fputs("  },\n", stream);

    fputs("  \"summary\": {\n", stream);
    fprintf(stream, "    \"patch_count\": %zu,\n", result->patch_count);
    fprintf(stream, "    \"valid_patch_count\": %zu,\n", result->valid_patch_count);
    fprintf(stream, "    \"valid_area_fraction\": %.10g,\n", result->valid_area_fraction);
    fprintf(stream, "    \"valid_area_percent\": %.10g,\n", result->valid_area_fraction * 100.0);
    fprintf(stream, "    \"physical_scale_available\": %s,\n",
            result->physical_scale_available ? "true" : "false");
    fprintf(stream, "    \"mean_ridge_frequency_cycles_per_px\": %.10g,\n",
            result->mean_ridge_frequency_cycles_per_px);
    fprintf(stream, "    \"median_ridge_frequency_cycles_per_px\": %.10g,\n",
            result->median_ridge_frequency_cycles_per_px);
    fprintf(stream, "    \"mad_ridge_frequency_cycles_per_px\": %.10g", mad_px);
    if (result->physical_scale_available) {
        fprintf(stream, ",\n    \"mean_ridge_frequency_cycles_per_mm\": %.10g",
                result->mean_ridge_frequency_cycles_per_mm);
        fprintf(stream, ",\n    \"median_ridge_frequency_cycles_per_mm\": %.10g",
                result->median_ridge_frequency_cycles_per_mm);
        fprintf(stream, ",\n    \"mad_ridge_frequency_cycles_per_mm\": %.10g", mad_mm);
    }
    fputs("\n  },\n", stream);

    fputs("  \"patches\": [\n", stream);
    for (i = 0u; i < result->patch_count; ++i) {
        const hbme_fp_patch_feature_t *p = &result->patches[i];
        int valid = ((p->flags & HBME_FP_FEATURE_VALID) != 0u);
        int has_mm = (result->physical_scale_available &&
                      ((p->flags & HBME_FP_FEATURE_HAS_CYCLES_PER_MM) != 0u));

        fprintf(stream, "    {\"x_px\": %u, \"y_px\": %u, \"width_px\": %u, \"height_px\": %u, "
                        "\"valid\": %s, \"flags\": %u, "
                        "\"ridge_frequency_cycles_per_px\": %.10g",
                p->x_px, p->y_px, p->width_px, p->height_px,
                valid ? "true" : "false", p->flags,
                p->ridge_frequency_cycles_per_px);
        if (has_mm) {
            fprintf(stream, ", \"ridge_frequency_cycles_per_mm\": %.10g",
                    p->ridge_frequency_cycles_per_mm);
        }
        fprintf(stream, ", \"ridge_orientation_deg\": %.10g, "
                        "\"peak_contrast_db\": %.10g, \"confidence\": %.10g}%s\n",
                p->ridge_orientation_deg, p->peak_contrast_db, p->confidence,
                (i + 1u < result->patch_count) ? "," : "");
    }
    fputs("  ]\n", stream);
    fputs("}\n", stream);

    if (ferror(stream)) {
        hbme_error_set(error, HBME_ERR_IO, "Write error while emitting fingerprint JSON report");
        return HBME_ERR_IO;
    }
    return HBME_OK;
}

hbme_status_t hbme_io_write_vib_json(
    FILE *stream,
    const hbme_vib_result_t *result,
    const hbme_vib_report_meta_t *meta,
    hbme_error_t *error)
{
    uint32_t ch;
    size_t b;
    uint32_t eff_hop;

    hbme_error_clear(error);
    if (stream == NULL || result == NULL || meta == NULL || meta->options == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Invalid arguments to hbme_io_write_vib_json");
        return HBME_ERR_INVALID_ARGUMENT;
    }

    eff_hop = (meta->options->hop_length == 0u)
                  ? (meta->options->segment_length / 2u)
                  : meta->options->hop_length;

    fputs("{\n", stream);
    fputs("  \"schema\": \"hbme.vibration.report.v0.1\",\n", stream);
    fputs("  \"software_version\": ", stream);
    write_json_escaped(stream, hbme_version_string());
    fputs(",\n", stream);
    fputs("  \"fft_backend\": ", stream);
    write_json_escaped(stream, hbme_io_fft_backend_name());
    fputs(",\n", stream);
    fputs("  \"scientific_scope\": \"Calibrated mechanical acceleration and Welch PSD analysis only. Units are Hz, m/s^2, and (m/s^2)^2/Hz. Not equivalent to spatial ridge frequency (cycles/mm), brainwaves, or medical diagnosis.\",\n", stream);

    fputs("  \"input\": {\n", stream);
    fputs("    \"path\": ", stream);
    write_json_escaped(stream, meta->input_path);
    fputs(",\n    \"sha256\": ", stream);
    write_json_escaped(stream, meta->input_sha256);
    fputs(",\n    \"source_units\": ", stream);
    write_json_escaped(stream, meta->source_units);
    fprintf(stream, ",\n    \"conversion_factor_to_m_s2\": %.10g,\n", meta->conversion_factor_to_m_s2);
    fputs("    \"analysis_units\": \"m/s^2\",\n", stream);
    fprintf(stream, "    \"sample_rate_hz\": %.10g,\n", meta->sample_rate_hz);
    fprintf(stream, "    \"channel_count\": %u\n", result->channel_count);
    fputs("  },\n", stream);

    if (meta->metadata != NULL) {
        hbme_status_t mst;
        fputs("  \"metadata\": ", stream);
        mst = hbme_io_write_manifest_json(stream, meta->metadata, error);
        if (mst != HBME_OK) {
            return mst;
        }
        fputs(",\n", stream);
    }

    if (meta->quality != NULL) {
        uint32_t qc;
        fputs("  \"quality\": {\n", stream);
        fprintf(stream, "    \"worst_grade\": \"%s\",\n", hbme_quality_grade_string(meta->quality->worst_grade));
        fputs("    \"channels\": [\n", stream);
        for (qc = 0u; qc < meta->quality->channel_count; ++qc) {
            const hbme_vib_channel_quality_t *cq = &meta->quality->channels[qc];
            fprintf(stream, "      {\"grade\": \"%s\", \"overall_score\": %.10g, "
                            "\"clipping_fraction\": %.10g, \"dropout_fraction\": %.10g, "
                            "\"outlier_fraction\": %.10g, \"rms_stationarity_cv\": %.10g, "
                            "\"estimated_snr_db\": ",
                    hbme_quality_grade_string(cq->grade), cq->overall_score,
                    cq->clipping_fraction, cq->dropout_fraction,
                    cq->outlier_fraction, cq->rms_stationarity_cv);
            if (isfinite(cq->estimated_snr_db)) {
                fprintf(stream, "%.10g", cq->estimated_snr_db);
            } else {
                fputs("null", stream);
            }
            fprintf(stream, ", \"flags\": %u}%s\n",
                    cq->flags,
                    (qc + 1u < meta->quality->channel_count) ? "," : "");
        }
        fputs("    ]\n  },\n", stream);
    }

    fputs("  \"options\": {\n", stream);
    fprintf(stream, "    \"segment_length\": %u,\n", meta->options->segment_length);
    fprintf(stream, "    \"hop_length\": %u,\n", eff_hop);
    fputs("    \"window\": ", stream);
    write_json_escaped(stream, window_name(meta->options->window));
    fputs(",\n    \"detrend\": ", stream);
    write_json_escaped(stream, detrend_name(meta->options->detrend));
    fprintf(stream, ",\n    \"min_frequency_hz\": %.10g,\n", meta->options->min_frequency_hz);
    fprintf(stream, "    \"max_frequency_hz\": %.10g\n",
            (meta->options->max_frequency_hz == 0.0)
                ? result->nyquist_frequency_hz
                : meta->options->max_frequency_hz);
    fputs("  },\n", stream);

    fputs("  \"summary\": {\n", stream);
    fprintf(stream, "    \"bin_count\": %zu,\n", result->bin_count);
    fprintf(stream, "    \"segment_count\": %u,\n", result->segment_count);
    fprintf(stream, "    \"frequency_resolution_hz\": %.12g,\n", result->frequency_resolution_hz);
    fprintf(stream, "    \"nyquist_frequency_hz\": %.12g,\n", result->nyquist_frequency_hz);
    fputs("    \"psd_units\": \"(m/s^2)^2/Hz\"\n", stream);
    fputs("  },\n", stream);

    fputs("  \"channels\": [\n", stream);
    for (ch = 0u; ch < result->channel_count; ++ch) {
        const hbme_vib_channel_stats_t *st = &result->channel_stats[ch];
        const char *cname = (meta->channel_names != NULL && meta->channel_names[ch] != NULL)
                                ? meta->channel_names[ch]
                                : "ch";
        const double *psd_ch = result->psd_m_s4_per_hz + (size_t)ch * result->bin_count;

        fputs("    {\n", stream);
        fputs("      \"name\": ", stream);
        write_json_escaped(stream, cname);
        fprintf(stream, ",\n      \"rms_acceleration_m_s2\": %.12g,\n", st->rms_acceleration_m_s2);
        fprintf(stream, "      \"peak_absolute_acceleration_m_s2\": %.12g,\n", st->peak_absolute_acceleration_m_s2);
        fprintf(stream, "      \"crest_factor\": %.12g,\n", st->crest_factor);
        fprintf(stream, "      \"dominant_frequency_hz\": %.12g,\n", st->dominant_frequency_hz);
        fprintf(stream, "      \"dominant_psd_m_s4_per_hz\": %.12g,\n", st->dominant_psd_m_s4_per_hz);
        fputs("      \"psd_m_s4_per_hz\": [", stream);
        for (b = 0u; b < result->bin_count; ++b) {
            fprintf(stream, "%s%.12g", (b > 0u) ? ", " : "", psd_ch[b]);
        }
        fprintf(stream, "]\n    }%s\n", (ch + 1u < result->channel_count) ? "," : "");
    }
    fputs("  ],\n", stream);

    fputs("  \"frequency_hz\": [", stream);
    for (b = 0u; b < result->bin_count; ++b) {
        fprintf(stream, "%s%.12g", (b > 0u) ? ", " : "", result->frequency_hz[b]);
    }
    fputs("]\n", stream);
    fputs("}\n", stream);

    if (ferror(stream)) {
        hbme_error_set(error, HBME_ERR_IO, "Write error while emitting vibration JSON report");
        return HBME_ERR_IO;
    }
    return HBME_OK;
}

hbme_status_t hbme_io_write_accel_cal_json(
    FILE *stream,
    const hbme_accel_cal_check_t *check,
    const char *input_path,
    const char *input_sha256,
    hbme_error_t *error)
{
    hbme_error_clear(error);
    if (stream == NULL || check == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Invalid arguments to hbme_io_write_accel_cal_json");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    fputs("{\n", stream);
    fputs("  \"schema\": \"hbme.accel_calibration_check.v0.2\",\n", stream);
    fputs("  \"software_version\": ", stream);
    write_json_escaped(stream, hbme_version_string());
    fputs(",\n  \"input_path\": ", stream);
    write_json_escaped(stream, input_path);
    fputs(",\n  \"input_sha256\": ", stream);
    write_json_escaped(stream, input_sha256);
    fprintf(stream, ",\n  \"mean_m_s2\": [%.10g, %.10g, %.10g],\n",
            check->mean_m_s2[0], check->mean_m_s2[1], check->mean_m_s2[2]);
    fprintf(stream, "  \"noise_std_m_s2\": [%.10g, %.10g, %.10g],\n",
            check->noise_std_m_s2[0], check->noise_std_m_s2[1], check->noise_std_m_s2[2]);
    fprintf(stream, "  \"magnitude_m_s2\": %.10g,\n", check->magnitude_m_s2);
    fprintf(stream, "  \"expected_gravity_m_s2\": %.10g,\n", check->expected_gravity_m_s2);
    fprintf(stream, "  \"relative_error_percent\": %.10g,\n", check->relative_error_percent);
    fprintf(stream, "  \"grade\": \"%s\"\n", hbme_quality_grade_string(check->grade));
    fputs("}\n", stream);
    if (ferror(stream)) {
        hbme_error_set(error, HBME_ERR_IO, "Write error emitting calibration check JSON");
        return HBME_ERR_IO;
    }
    return HBME_OK;
}

hbme_status_t hbme_io_write_repeatability_json(
    FILE *stream,
    const hbme_repeatability_result_t *rep,
    const char *metric_name,
    hbme_error_t *error)
{
    hbme_error_clear(error);
    if (stream == NULL || rep == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Invalid arguments to hbme_io_write_repeatability_json");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    fputs("{\n", stream);
    fputs("  \"schema\": \"hbme.repeatability.v0.2\",\n", stream);
    fputs("  \"software_version\": ", stream);
    write_json_escaped(stream, hbme_version_string());
    fputs(",\n  \"metric\": ", stream);
    write_json_escaped(stream, metric_name);
    fputs(",\n  \"unit\": ", stream);
    write_json_escaped(stream, rep->unit);
    fprintf(stream, ",\n  \"count\": %zu,\n", rep->count);
    fprintf(stream, "  \"mean\": %.10g,\n", rep->mean);
    fprintf(stream, "  \"sd\": %.10g,\n", rep->sd);
    if (isfinite(rep->cv_percent)) {
        fprintf(stream, "  \"cv_percent\": %.10g,\n", rep->cv_percent);
    } else {
        fputs("  \"cv_percent\": null,\n", stream);
    }
    fprintf(stream, "  \"median\": %.10g,\n", rep->median);
    fprintf(stream, "  \"iqr\": %.10g,\n", rep->iqr);
    fprintf(stream, "  \"min\": %.10g,\n", rep->min_val);
    fprintf(stream, "  \"max\": %.10g,\n", rep->max_val);
    fprintf(stream, "  \"range\": %.10g\n", rep->range);
    fputs("}\n", stream);
    if (ferror(stream)) {
        hbme_error_set(error, HBME_ERR_IO, "Write error emitting repeatability JSON");
        return HBME_ERR_IO;
    }
    return HBME_OK;
}

hbme_status_t hbme_io_write_crossmodal_json(
    FILE *stream,
    const hbme_crossmodal_result_t *cmp,
    hbme_error_t *error)
{
    hbme_error_clear(error);
    if (stream == NULL || cmp == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Invalid arguments to hbme_io_write_crossmodal_json");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    fputs("{\n", stream);
    fputs("  \"schema\": \"hbme.crossmodal_comparison.v0.2\",\n", stream);
    fputs("  \"software_version\": ", stream);
    write_json_escaped(stream, hbme_version_string());
    fprintf(stream, ",\n  \"pair_count\": %zu,\n", cmp->pair_count);
    fputs("  \"x\": {\"label\": ", stream);
    write_json_escaped(stream, cmp->x_label);
    fputs(", \"unit\": ", stream);
    write_json_escaped(stream, cmp->x_unit);
    fprintf(stream, ", \"mean\": %.10g, \"sd\": %.10g},\n", cmp->x_mean, cmp->x_sd);
    fputs("  \"y\": {\"label\": ", stream);
    write_json_escaped(stream, cmp->y_label);
    fputs(", \"unit\": ", stream);
    write_json_escaped(stream, cmp->y_unit);
    fprintf(stream, ", \"mean\": %.10g, \"sd\": %.10g},\n", cmp->y_mean, cmp->y_sd);
    fprintf(stream, "  \"pearson_r\": %.10g,\n", cmp->pearson_r);
    fprintf(stream, "  \"spearman_rho\": %.10g,\n", cmp->spearman_rho);
    fprintf(stream, "  \"underpowered_warning\": %s,\n", cmp->underpowered_warning ? "true" : "false");
    fprintf(stream, "  \"exploratory_only\": %s,\n", cmp->exploratory_only ? "true" : "false");
    fprintf(stream, "  \"causation_implied\": %s,\n", cmp->causation_implied ? "true" : "false");
    fputs("  \"scientific_note\": \"Exploratory statistical association between separate physical modalities. Units are preserved separately and no causation or biological equivalence is implied.\"\n", stream);
    fputs("}\n", stream);
    if (ferror(stream)) {
        hbme_error_set(error, HBME_ERR_IO, "Write error emitting cross-modal JSON");
        return HBME_ERR_IO;
    }
    return HBME_OK;
}

hbme_status_t hbme_io_write_synth_json(
    FILE *stream,
    const hbme_synth_result_t *result,
    const hbme_synth_report_meta_t *meta,
    hbme_error_t *error)
{
    hbme_error_clear(error);
    if (stream == NULL || result == NULL || meta == NULL || meta->config == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Invalid arguments to hbme_io_write_synth_json");
        return HBME_ERR_INVALID_ARGUMENT;
    }

    fputs("{\n", stream);
    fputs("  \"schema\": \"hbme.synthesis.report.v0.2\",\n", stream);
    fputs("  \"software_version\": ", stream);
    write_json_escaped(stream, hbme_version_string());
    fputs(",\n  \"mode\": ", stream);
    write_json_escaped(stream, hbme_synth_mode_string(result->mode));
    fputs(",\n  \"waveform\": ", stream);
    write_json_escaped(stream, hbme_waveform_type_string(meta->config->waveform));
    fputs(",\n  \"scientific_scope\": \"Experimental acoustic/tactile stimulus waveform only. Not a medical or therapeutic device. Fingerprint spatial frequency (cycles/mm) is mapped to Hz only via an explicit scanning velocity (mm/s).\",\n", stream);

    fputs("  \"source\": {\n", stream);
    fputs("    \"type\": ", stream);
    write_json_escaped(stream, meta->source_type);
    if (meta->source_report_path != NULL) {
        fputs(",\n    \"report_path\": ", stream);
        write_json_escaped(stream, meta->source_report_path);
    }
    if (meta->spatial_cycles_per_mm > 0.0 && meta->scan_velocity_mm_s > 0.0) {
        fprintf(stream, ",\n    \"spatial_cycles_per_mm\": %.10g", meta->spatial_cycles_per_mm);
        fprintf(stream, ",\n    \"scan_velocity_mm_s\": %.10g", meta->scan_velocity_mm_s);
        fputs(",\n    \"mapping_formula\": \"frequency_hz = spatial_cycles_per_mm * scan_velocity_mm_s\"", stream);
    }
    fputs("\n  },\n", stream);

    fputs("  \"parameters\": {\n", stream);
    fprintf(stream, "    \"frequency_hz\": %.10g,\n", result->frequency_hz);
    fprintf(stream, "    \"sample_rate_hz\": %.10g,\n", result->sample_rate_hz);
    fprintf(stream, "    \"channel_count\": %u,\n", result->channel_count);
    fprintf(stream, "    \"duration_s\": %.10g,\n", meta->config->duration_s);
    fprintf(stream, "    \"amplitude_normalized\": %.10g,\n", meta->config->amplitude);
    fprintf(stream, "    \"fade_ms\": %.10g,\n", meta->config->fade_ms);
    fprintf(stream, "    \"pulse_rate_hz\": %.10g,\n", meta->config->pulse_rate_hz);
    fprintf(stream, "    \"beat_hz\": %.10g,\n", meta->config->beat_hz);
    fprintf(stream, "    \"breath_rate_hz\": %.10g,\n", meta->config->breath_rate_hz);
    fprintf(stream, "    \"noise_mix\": %.10g,\n", meta->config->noise_mix);
    fprintf(stream, "    \"sample_count\": %zu,\n", result->sample_count);
    fprintf(stream, "    \"rms_amplitude\": %.10g,\n", result->rms_amplitude);
    fprintf(stream, "    \"peak_amplitude\": %.10g\n", result->peak_amplitude);
    fputs("  },\n", stream);

    fputs("  \"outputs\": {\n", stream);
    fputs("    \"wav_path\": ", stream);
    if (meta->wav_path != NULL) {
        write_json_escaped(stream, meta->wav_path);
    } else {
        fputs("null", stream);
    }
    fputs(",\n    \"csv_path\": ", stream);
    if (meta->csv_path != NULL) {
        write_json_escaped(stream, meta->csv_path);
    } else {
        fputs("null", stream);
    }
    fputs("\n  }\n", stream);
    fputs("}\n", stream);

    if (ferror(stream)) {
        hbme_error_set(error, HBME_ERR_IO, "Write error emitting synthesis JSON");
        return HBME_ERR_IO;
    }
    return HBME_OK;
}
