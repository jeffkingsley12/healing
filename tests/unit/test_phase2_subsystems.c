#include "core/core_internal.h"
#include "hbme/hbme.h"
#include "hbme/hbme_experiment.h"
#include "hbme/hbme_metadata.h"
#include "hbme/hbme_quality.h"
#include "io/io.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            return 1;                                                        \
        }                                                                    \
    } while (0)

static double angular_diff_deg(double a, double b)
{
    double d = fabs(a - b);
    while (d >= 180.0) d -= 180.0;
    if (d > 90.0) d = 180.0 - d;
    return d;
}

static int test_metadata(void)
{
    hbme_measurement_metadata_t m;
    hbme_error_t err;

    /* Valid fingerprint metadata. */
    hbme_metadata_init(&m);
    m.modality = HBME_MODALITY_FINGERPRINT;
    (void)snprintf(m.subject_id, sizeof(m.subject_id), "SUBJ-0001");
    (void)snprintf(m.acquired_utc, sizeof(m.acquired_utc), "2026-12-20T17:00:00Z");
    m.ppi_x = 500.0;
    m.ppi_y = 500.0;
    CHECK(hbme_metadata_validate(&m, &err) == HBME_OK);
    CHECK(strcmp(hbme_modality_string(m.modality), "fingerprint") == 0);

    /* Reject non-pseudonymous subject_id (emails, spaces, punctuation). */
    (void)snprintf(m.subject_id, sizeof(m.subject_id), "alice@example.com");
    CHECK(hbme_metadata_validate(&m, &err) == HBME_ERR_INVALID_ARGUMENT);
    (void)snprintf(m.subject_id, sizeof(m.subject_id), "John Doe");
    CHECK(hbme_metadata_validate(&m, &err) == HBME_ERR_INVALID_ARGUMENT);
    (void)snprintf(m.subject_id, sizeof(m.subject_id), "SUBJ-0001");

    /* Reject malformed ISO-8601 UTC and impossible calendar dates. */
    (void)snprintf(m.acquired_utc, sizeof(m.acquired_utc), "2026-12-20 17:00:00");
    CHECK(hbme_metadata_validate(&m, &err) == HBME_ERR_INVALID_ARGUMENT);
    (void)snprintf(m.acquired_utc, sizeof(m.acquired_utc), "2026-02-31T17:00:00Z");
    CHECK(hbme_metadata_validate(&m, &err) == HBME_ERR_INVALID_ARGUMENT);
    (void)snprintf(m.acquired_utc, sizeof(m.acquired_utc), "2025-02-29T17:00:00Z");
    CHECK(hbme_metadata_validate(&m, &err) == HBME_ERR_INVALID_ARGUMENT);
    (void)snprintf(m.acquired_utc, sizeof(m.acquired_utc), "2026-04-31T17:00:00Z");
    CHECK(hbme_metadata_validate(&m, &err) == HBME_ERR_INVALID_ARGUMENT);
    (void)snprintf(m.acquired_utc, sizeof(m.acquired_utc), "2024-02-29T17:00:00Z");
    CHECK(hbme_metadata_validate(&m, &err) == HBME_OK);
    (void)snprintf(m.acquired_utc, sizeof(m.acquired_utc), "2026-12-20T17:00:00Z");

    /* Reject unterminated string buffers without over-reading. */
    memset(m.acquired_utc, '2', sizeof(m.acquired_utc));
    CHECK(hbme_metadata_validate(&m, &err) == HBME_ERR_INVALID_ARGUMENT);
    (void)snprintf(m.acquired_utc, sizeof(m.acquired_utc), "2026-12-20T17:00:00Z");
    memset(m.subject_id, 'S', sizeof(m.subject_id));
    CHECK(hbme_metadata_validate(&m, &err) == HBME_ERR_INVALID_ARGUMENT);
    (void)snprintf(m.subject_id, sizeof(m.subject_id), "SUBJ-0001");

    /* Reject inconsistent PPI. */
    m.ppi_y = 0.0;
    CHECK(hbme_metadata_validate(&m, &err) == HBME_ERR_INVALID_ARGUMENT);

    /* Valid vibration metadata. */
    hbme_metadata_init(&m);
    m.modality = HBME_MODALITY_VIBRATION;
    (void)snprintf(m.subject_id, sizeof(m.subject_id), "SUBJ-0002");
    (void)snprintf(m.acquired_utc, sizeof(m.acquired_utc), "2026-12-20T17:05:00Z");
    (void)snprintf(m.calibration_ref, sizeof(m.calibration_ref), "CAL-CERT-2026-01");
    (void)snprintf(m.mounting_method, sizeof(m.mounting_method), "stud_mount_iso5348");
    m.sample_rate_hz = 1000.0;
    m.antialias_cutoff_hz = 400.0;
    CHECK(hbme_metadata_validate(&m, &err) == HBME_OK);

    /* Reject anti-alias cutoff > Nyquist. */
    m.antialias_cutoff_hz = 600.0;
    CHECK(hbme_metadata_validate(&m, &err) == HBME_ERR_INVALID_ARGUMENT);
    m.antialias_cutoff_hz = 400.0;

    /* Every fixed-size string field must be NUL-terminated (no over-read). */
    memset(m.mounting_method, 'M', sizeof(m.mounting_method));
    CHECK(hbme_metadata_validate(&m, &err) == HBME_ERR_INVALID_ARGUMENT);
    (void)snprintf(m.mounting_method, sizeof(m.mounting_method), "stud_mount_iso5348");
    memset(m.calibration_ref, 'C', sizeof(m.calibration_ref));
    CHECK(hbme_metadata_validate(&m, &err) == HBME_ERR_INVALID_ARGUMENT);
    (void)snprintf(m.calibration_ref, sizeof(m.calibration_ref), "CAL-CERT-2026-01");
    memset(m.processing_config, 'P', sizeof(m.processing_config));
    CHECK(hbme_metadata_validate(&m, &err) == HBME_ERR_INVALID_ARGUMENT);
    m.processing_config[0] = '\0';
    CHECK(hbme_metadata_validate(&m, &err) == HBME_OK);

    /* subject_id is strict ASCII: reject high-bit bytes. */
    (void)snprintf(m.subject_id, sizeof(m.subject_id), "SUBJ-\xE9");
    CHECK(hbme_metadata_validate(&m, &err) == HBME_ERR_INVALID_ARGUMENT);

    return 0;
}

static int test_quality_and_curved_ridges(void)
{
    hbme_context_t *ctx = NULL;
    hbme_error_t err;
    hbme_gray8_image_t img;
    hbme_fp_quality_t fq;
    hbme_fp_options_t fp_opt;
    hbme_fp_result_t fp_res;
    uint32_t w = 320u;
    uint32_t h = 320u;
    uint8_t *px = (uint8_t *)calloc((size_t)w * (size_t)h, 1u);
    double f0 = 0.115;
    uint32_t y, x;
    size_t i;

    CHECK(px != NULL);
    CHECK(hbme_context_create(NULL, &ctx, &err) == HBME_OK);

    /* 1. Clean straight grating -> PASS. */
    for (y = 0u; y < 128u; ++y) {
        for (x = 0u; x < 128u; ++x) {
            px[y * 128u + x] = (uint8_t)lround(128.0 + 75.0 * cos(2.0 * HBME_PI * 0.125 * (double)y));
        }
    }
    memset(&img, 0, sizeof(img));
    img.struct_size = (uint32_t)sizeof(img);
    img.pixels = px;
    img.width = 128u;
    img.height = 128u;
    img.stride_bytes = 128u;
    CHECK(hbme_fp_assess_quality(ctx, &img, &fq, &err) == HBME_OK);
    CHECK(fq.grade == HBME_QUALITY_PASS);
    CHECK(fq.mean_gradient_coherence > 0.8);
    CHECK(fq.orientation_continuity > 0.95);

    /* 2. Severely clipped image -> REJECT + EXCESSIVE_CLIPPING. */
    for (i = 0u; i < 128u * 128u; ++i) {
        px[i] = (px[i] >= 128u) ? 255u : 0u;
    }
    CHECK(hbme_fp_assess_quality(ctx, &img, &fq, &err) == HBME_OK);
    CHECK((fq.flags & HBME_FP_QUAL_EXCESSIVE_CLIPPING) != 0u);
    CHECK(fq.grade == HBME_QUALITY_REJECT);

    /* 2b. Uniform blank image and tiny (<16 px) image -> NaN orientation_continuity, finite score. */
    memset(px, 128, 128u * 128u);
    CHECK(hbme_fp_assess_quality(ctx, &img, &fq, &err) == HBME_OK);
    CHECK(isnan(fq.orientation_continuity));
    CHECK(isfinite(fq.overall_score));
    CHECK(fq.grade == HBME_QUALITY_REJECT);

    img.width = 8u;
    img.height = 8u;
    img.stride_bytes = 8u;
    CHECK(hbme_fp_assess_quality(ctx, &img, &fq, &err) == HBME_OK);
    CHECK(isnan(fq.orientation_continuity));
    CHECK(isfinite(fq.overall_score));

    /* 3. Analytical concentric whorl (320x320, f0 = 0.115 cyc/px). */
    for (y = 0u; y < h; ++y) {
        for (x = 0u; x < w; ++x) {
            double r = hypot((double)x - 160.0, (double)y - 160.0);
            px[(size_t)y * (size_t)w + (size_t)x] =
                (uint8_t)lround(128.0 + 80.0 * cos(2.0 * HBME_PI * f0 * r));
        }
    }
    img.width = w;
    img.height = h;
    img.stride_bytes = w;
    img.ppi_x = 500.0;
    img.ppi_y = 500.0;

    CHECK(hbme_fp_assess_quality(ctx, &img, &fq, &err) == HBME_OK);
    CHECK(fq.mean_gradient_coherence > 0.5);
    CHECK(fq.orientation_continuity < 0.98);

    hbme_fp_options_init(&fp_opt);
    fp_opt.patch_size_px = 64u;
    fp_opt.patch_step_px = 32u;
    CHECK(hbme_fp_analyze(ctx, &img, &fp_opt, &fp_res, &err) == HBME_OK);
    {
        size_t checked = 0u;
        size_t passed_freq = 0u;
        size_t passed_ang = 0u;
        double bin_w = 1.0 / 64.0;
        for (i = 0u; i < fp_res.patch_count; ++i) {
            const hbme_fp_patch_feature_t *p = &fp_res.patches[i];
            double cx = (double)p->x_px + 0.5 * (double)p->width_px - 160.0;
            double cy = (double)p->y_px + 0.5 * (double)p->height_px - 160.0;
            double dist = hypot(cx, cy);
            if (dist < 72.0 || (p->flags & HBME_FP_FEATURE_VALID) == 0u) {
                continue;
            }
            checked += 1u;
            if (fabs(p->ridge_frequency_cycles_per_px - f0) <= bin_w) {
                passed_freq += 1u;
            }
            /* Tangent perpendicular to radial wave vector (cx, cy). */
            {
                double exp_ang = atan2(cx, -cy) * 180.0 / HBME_PI;
                while (exp_ang < 0.0) exp_ang += 180.0;
                while (exp_ang >= 180.0) exp_ang -= 180.0;
                if (angular_diff_deg(p->ridge_orientation_deg, exp_ang) <= 3.0) {
                    passed_ang += 1u;
                }
            }
        }
        CHECK(checked > 20u);
        CHECK((double)passed_freq / (double)checked >= 0.90);
        CHECK((double)passed_ang / (double)checked >= 0.90);
    }
    hbme_fp_result_destroy(&fp_res);
    free(px);

    /* 4. Vibration quality checks. */
    {
        double sig_buf[2048];
        hbme_vib_signal_t sig;
        hbme_vib_quality_t vq;
        memset(&sig, 0, sizeof(sig));
        sig.struct_size = (uint32_t)sizeof(sig);
        sig.samples_m_s2 = sig_buf;
        sig.frame_count = 2048u;
        sig.channel_count = 1u;
        sig.sample_rate_hz = 1000.0;

        /* Clean sine -> PASS. */
        for (i = 0u; i < 2048u; ++i) {
            sig_buf[i] = 1.5 * sin(2.0 * HBME_PI * 25.0 * (double)i / 1000.0);
        }
        CHECK(hbme_vib_assess_quality(ctx, &sig, 10.0, &vq, &err) == HBME_OK);
        CHECK(vq.worst_grade == HBME_QUALITY_PASS);

        /* Clipped + dropout -> REJECT. */
        for (i = 0u; i < 300u; ++i) {
            sig_buf[i] = 10.0;
        }
        for (i = 1000u; i < 1400u; ++i) {
            sig_buf[i] = 0.0;
        }
        CHECK(hbme_vib_assess_quality(ctx, &sig, 10.0, &vq, &err) == HBME_OK);
        CHECK((vq.channels[0].flags & HBME_VIB_QUAL_CLIPPING) != 0u);
        CHECK((vq.channels[0].flags & HBME_VIB_QUAL_DROPOUT) != 0u);
        CHECK(vq.worst_grade == HBME_QUALITY_REJECT);

        /* Constant DC-offset signals (9.81 and 3.3333333333) -> LOW_SIGNAL, NaN SNR, JSON null. */
        {
            const double dc_vals[2] = { 9.81, 3.3333333333 };
            size_t d;
            for (d = 0u; d < 2u; ++d) {
                for (i = 0u; i < 2048u; ++i) {
                    sig_buf[i] = dc_vals[d];
                }
                CHECK(hbme_vib_assess_quality(ctx, &sig, 20.0, &vq, &err) == HBME_OK);
                CHECK((vq.channels[0].flags & HBME_VIB_QUAL_LOW_SIGNAL) != 0u);
                CHECK(vq.worst_grade == HBME_QUALITY_REJECT);
                CHECK(isnan(vq.channels[0].estimated_snr_db));
            }
            /* Verify vib JSON emits null for estimated_snr_db when NaN. */
            {
                hbme_vib_options_t vopt;
                hbme_vib_result_t vres;
                hbme_vib_report_meta_t vmeta;
                const char *vib_json = "/tmp/hbme_test_vib_snr_null.json";
                const char *ch_names[1] = { "ax" };
                char buf[4096];
                size_t nr;
                FILE *fp;

                for (i = 0u; i < 2048u; ++i) {
                    sig_buf[i] = 9.81;
                }
                CHECK(hbme_vib_assess_quality(ctx, &sig, 20.0, &vq, &err) == HBME_OK);
                hbme_vib_options_init(&vopt);
                vopt.segment_length = 256u;
                CHECK(hbme_vib_analyze(ctx, &sig, &vopt, &vres, &err) == HBME_OK);
                memset(&vmeta, 0, sizeof(vmeta));
                vmeta.input_path = "dc_9_81.csv";
                vmeta.input_sha256 = "0";
                vmeta.source_units = "m/s2";
                vmeta.conversion_factor_to_m_s2 = 1.0;
                vmeta.sample_rate_hz = 1000.0;
                vmeta.channel_names = ch_names;
                vmeta.options = &vopt;
                vmeta.quality = &vq;
                fp = fopen(vib_json, "w");
                CHECK(fp != NULL);
                CHECK(hbme_io_write_vib_json(fp, &vres, &vmeta, &err) == HBME_OK);
                CHECK(fclose(fp) == 0);
                hbme_vib_result_destroy(&vres);

                fp = fopen(vib_json, "r");
                CHECK(fp != NULL);
                nr = fread(buf, 1u, sizeof(buf) - 1u, fp);
                fclose(fp);
                buf[nr] = '\0';
                CHECK(strstr(buf, "\"estimated_snr_db\": null") != NULL);
                remove(vib_json);
            }
        }

        /* Sine + 9.81 DC offset with 400-sample block stuck at 9.81 -> DROPOUT + REJECT. */
        for (i = 0u; i < 2048u; ++i) {
            sig_buf[i] = 9.81 + 1.5 * sin(2.0 * HBME_PI * 25.0 * (double)i / 1000.0);
        }
        for (i = 1000u; i < 1400u; ++i) {
            sig_buf[i] = 9.81;
        }
        CHECK(hbme_vib_assess_quality(ctx, &sig, 20.0, &vq, &err) == HBME_OK);
        CHECK((vq.channels[0].flags & HBME_VIB_QUAL_DROPOUT) != 0u);
        CHECK(vq.channels[0].dropout_fraction > 0.10);
        CHECK(vq.worst_grade == HBME_QUALITY_REJECT);
    }

    /* 5. Static 3-axis gravity calibration check. */
    {
        double cal_buf[300 * 3];
        hbme_vib_signal_t sig;
        hbme_accel_cal_check_t cc;
        double gx = 0.3 * HBME_STANDARD_GRAVITY_M_S2;
        double gy = 0.4 * HBME_STANDARD_GRAVITY_M_S2;
        double gz = sqrt(1.0 - 0.09 - 0.16) * HBME_STANDARD_GRAVITY_M_S2;

        for (i = 0u; i < 300u; ++i) {
            cal_buf[i * 3u + 0u] = gx;
            cal_buf[i * 3u + 1u] = gy;
            cal_buf[i * 3u + 2u] = gz;
        }
        memset(&sig, 0, sizeof(sig));
        sig.struct_size = (uint32_t)sizeof(sig);
        sig.samples_m_s2 = cal_buf;
        sig.frame_count = 300u;
        sig.channel_count = 3u;
        sig.sample_rate_hz = 100.0;

        CHECK(hbme_vib_check_static_gravity(ctx, &sig, 0.0, &cc, &err) == HBME_OK);
        CHECK(cc.grade == HBME_QUALITY_PASS);
        CHECK(cc.relative_error_percent < 0.01);

        /* +12% scale error -> REJECT. */
        for (i = 0u; i < 300u * 3u; ++i) {
            cal_buf[i] *= 1.12;
        }
        CHECK(hbme_vib_check_static_gravity(ctx, &sig, 0.0, &cc, &err) == HBME_OK);
        CHECK(cc.grade == HBME_QUALITY_REJECT);
    }

    hbme_context_destroy(ctx);
    return 0;
}

static int test_experiment(void)
{
    double vals[5] = { 2.0, 2.1, 1.9, 2.0, 2.0 };
    double wrap_angles[4] = { 178.0, 179.0, 1.0, 2.0 };
    double x[5] = { 1.0, 2.0, 3.0, 4.0, 5.0 };
    double y[5] = { 2.0, 4.0, 6.0, 8.0, 10.0 };
    double const_y[5] = { 3.0, 3.0, 3.0, 3.0, 3.0 };
    hbme_repeatability_result_t rep;
    hbme_angular_repeatability_t ang;
    hbme_crossmodal_result_t cmp;
    hbme_error_t err;

    CHECK(hbme_experiment_repeatability(vals, 5u, "cycles/mm", &rep, &err) == HBME_OK);
    CHECK(fabs(rep.mean - 2.0) < 1e-12);
    CHECK(fabs(rep.median - 2.0) < 1e-12);
    CHECK(fabs(rep.range - 0.2) < 1e-12);
    CHECK(strcmp(rep.unit, "cycles/mm") == 0);

    CHECK(hbme_experiment_angular_repeatability(wrap_angles, 4u, &ang, &err) == HBME_OK);
    CHECK(angular_diff_deg(ang.circular_mean_deg, 0.0) < 0.01);
    CHECK(ang.resultant_length > 0.99);

    CHECK(hbme_experiment_compare_modalities(
              x, "fp_freq_mm", "cycles/mm",
              y, "vib_peak_hz", "Hz",
              5u, &cmp, &err) == HBME_OK);
    CHECK(fabs(cmp.pearson_r - 1.0) < 1e-12);
    CHECK(fabs(cmp.spearman_rho - 1.0) < 1e-12);
    CHECK(cmp.exploratory_only == 1u);
    CHECK(cmp.causation_implied == 0u);
    CHECK(cmp.underpowered_warning == 1u);
    CHECK(strcmp(cmp.x_unit, "cycles/mm") == 0);
    CHECK(strcmp(cmp.y_unit, "Hz") == 0);

    CHECK(hbme_experiment_compare_modalities(
              x, "fp_freq_mm", "cycles/mm",
              const_y, "vib_peak_hz", "Hz",
              5u, &cmp, &err) == HBME_ERR_NUMERIC_FAILURE);

    /* Tiny-scale physical data must NOT be rejected as zero variance. */
    {
        double tx[4] = { 1e-6, 2e-6, 3e-6, 4e-6 };
        double ty[4] = { 2e-6, 4e-6, 6e-6, 8e-6 };
        CHECK(hbme_experiment_compare_modalities(
                  tx, "ax", "m/s^2",
                  ty, "ay", "m/s^2",
                  4u, &cmp, &err) == HBME_OK);
        CHECK(fabs(cmp.pearson_r - 1.0) < 1e-12);
        CHECK(fabs(cmp.spearman_rho - 1.0) < 1e-12);
    }

    /* Zero-mean repeatability -> CV is NaN (not 0.0), JSON emits null. */
    {
        double zm[2] = { -1.0, 1.0 };
        const char *rep_json = "/tmp/hbme_test_rep_nan.json";
        char buf[1024];
        size_t nr;
        FILE *fp;
        CHECK(hbme_experiment_repeatability(zm, 2u, "m/s^2", &rep, &err) == HBME_OK);
        CHECK(isnan(rep.cv_percent));
        fp = fopen(rep_json, "w");
        CHECK(fp != NULL);
        CHECK(hbme_io_write_repeatability_json(fp, &rep, "vib_mean", &err) == HBME_OK);
        CHECK(fclose(fp) == 0);
        fp = fopen(rep_json, "r");
        CHECK(fp != NULL);
        nr = fread(buf, 1u, sizeof(buf) - 1u, fp);
        fclose(fp);
        buf[nr] = '\0';
        CHECK(strstr(buf, "\"cv_percent\": null") != NULL);
        remove(rep_json);
    }

    /* Opposing axial angles (R ~ 0) -> undefined circular mean/SD error. */
    {
        double opp[2] = { 0.0, 90.0 };
        CHECK(hbme_experiment_angular_repeatability(opp, 2u, &ang, &err) == HBME_ERR_NUMERIC_FAILURE);
    }

    /* Axial (mod 180 deg) semantics: 10 and 190 deg are the same orientation. */
    {
        double ax[2] = { 10.0, 190.0 };
        CHECK(hbme_experiment_angular_repeatability(ax, 2u, &ang, &err) == HBME_OK);
        CHECK(angular_diff_deg(ang.circular_mean_deg, 10.0) < 1e-9);
        CHECK(ang.resultant_length > 1.0 - 1e-12);
        CHECK(ang.circular_sd_deg < 1e-6);
    }

    /* Huge-magnitude repeatability: finite results or NUMERIC_FAILURE, never Inf. */
    {
        double big_same[2] = { 1e308, 1e308 };
        double big_opp[2] = { -1e308, 1e308 };
        double tiny[3] = { 1e-300, 2e-300, 3e-300 };
        CHECK(hbme_experiment_repeatability(big_same, 2u, "Hz", &rep, &err) == HBME_OK);
        CHECK(rep.mean == 1e308);
        CHECK(rep.sd == 0.0 && rep.range == 0.0 && rep.iqr == 0.0);
        CHECK(fabs(rep.cv_percent) == 0.0);
        CHECK(hbme_experiment_repeatability(big_opp, 2u, "Hz", &rep, &err) == HBME_ERR_NUMERIC_FAILURE);
        CHECK(rep.count == 0u);
        CHECK(hbme_experiment_repeatability(tiny, 3u, "Hz", &rep, &err) == HBME_OK);
        CHECK(fabs(rep.mean / 2e-300 - 1.0) < 1e-12);
        CHECK(fabs(rep.sd / 1e-300 - 1.0) < 1e-12);
        CHECK(fabs(rep.cv_percent - 50.0) < 1e-9);
    }

    /* CV threshold is scale-free: tiny means are not forced to NaN. */
    {
        double small[3] = { 1e-13, 2e-13, 3e-13 };
        CHECK(hbme_experiment_repeatability(small, 3u, "g", &rep, &err) == HBME_OK);
        CHECK(fabs(rep.cv_percent - 50.0) < 1e-9);
    }

    /* Pearson is scale-invariant: huge and tiny perfectly correlated series. */
    {
        double hx[3] = { 1e200, 2e200, 3e200 };
        double lx[3] = { 1e-200, 2e-200, 3e-200 };
        CHECK(hbme_experiment_compare_modalities(
                  hx, "a", "Hz", hx, "b", "Hz", 3u, &cmp, &err) == HBME_OK);
        CHECK(fabs(cmp.pearson_r - 1.0) < 1e-12);
        CHECK(fabs(cmp.x_sd / 1e200 - 1.0) < 1e-12);
        CHECK(hbme_experiment_compare_modalities(
                  lx, "a", "Hz", lx, "b", "Hz", 3u, &cmp, &err) == HBME_OK);
        CHECK(fabs(cmp.pearson_r - 1.0) < 1e-12);
        CHECK(fabs(cmp.y_mean / 2e-200 - 1.0) < 1e-12);
    }

    /* Overlong units/labels are rejected rather than silently truncated. */
    {
        char long_unit[40];
        char long_label[80];
        memset(long_unit, 'u', sizeof(long_unit) - 1u);
        long_unit[sizeof(long_unit) - 1u] = '\0';
        memset(long_label, 'l', sizeof(long_label) - 1u);
        long_label[sizeof(long_label) - 1u] = '\0';
        CHECK(hbme_experiment_repeatability(vals, 5u, long_unit, &rep, &err) == HBME_ERR_INVALID_ARGUMENT);
        long_unit[31] = '\0'; /* exactly 31 chars fits */
        CHECK(hbme_experiment_repeatability(vals, 5u, long_unit, &rep, &err) == HBME_OK);
        CHECK(strlen(rep.unit) == 31u);
        CHECK(hbme_experiment_compare_modalities(
                  x, long_label, "Hz", y, "b", "Hz", 5u, &cmp, &err) == HBME_ERR_INVALID_ARGUMENT);
        long_unit[31] = 'u';
        CHECK(hbme_experiment_compare_modalities(
                  x, "a", "Hz", y, "b", long_unit, 5u, &cmp, &err) == HBME_ERR_INVALID_ARGUMENT);
    }

    return 0;
}

int main(void)
{
    CHECK(test_metadata() == 0);
    CHECK(test_quality_and_curved_ridges() == 0);
    CHECK(test_experiment() == 0);
    puts("test_phase2_subsystems: PASS");
    return 0;
}
