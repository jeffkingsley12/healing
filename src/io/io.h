#ifndef HBME_IO_H
#define HBME_IO_H

#include "hbme/hbme.h"
#include "hbme/hbme_experiment.h"
#include "hbme/hbme_metadata.h"
#include "hbme/hbme_quality.h"
#include "hbme/hbme_synth.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define HBME_SHA256_HEX_SIZE 65u

typedef struct hbme_loaded_image {
    uint8_t *pixels;
    uint32_t width;
    uint32_t height;
    size_t stride_bytes;
    double embedded_ppi_x; /* 0 if absent/unknown */
    double embedded_ppi_y; /* 0 if absent/unknown */
    char format_name[16];  /* "PNG", "PGM-P5", or "PGM-P2" */
} hbme_loaded_image_t;

typedef struct hbme_loaded_signal {
    double *samples_m_s2; /* Interleaved sample-major, calibrated to m/s^2. */
    size_t frame_count;
    uint32_t channel_count;
    double sample_rate_hz;
    double conversion_factor_to_m_s2;
    char source_units[16];
    char channel_names[HBME_MAX_VIBRATION_CHANNELS][64];
} hbme_loaded_signal_t;

typedef struct hbme_fp_report_meta {
    const char *input_path;
    const char *input_format;
    const char *input_sha256;
    const char *scale_source; /* "cli", "png_pHYs", or "unknown" */
    double ppi_x;
    double ppi_y;
    const hbme_fp_options_t *options;
    const hbme_measurement_metadata_t *metadata; /* Optional Phase 2 metadata. */
    const hbme_fp_quality_t *quality;            /* Optional Phase 2 quality. */
} hbme_fp_report_meta_t;

typedef struct hbme_vib_report_meta {
    const char *input_path;
    const char *input_sha256;
    const char *source_units;
    double conversion_factor_to_m_s2;
    double sample_rate_hz;
    const char *const *channel_names;
    const hbme_vib_options_t *options;
    const hbme_measurement_metadata_t *metadata; /* Optional Phase 2 metadata. */
    const hbme_vib_quality_t *quality;           /* Optional Phase 2 quality. */
} hbme_vib_report_meta_t;

const char *hbme_io_libpng_version(void);
const char *hbme_io_libpng_security_status(void);
const char *hbme_io_fft_backend_name(void);

hbme_status_t hbme_io_sha256_file(
    const char *path,
    char out_hex[HBME_SHA256_HEX_SIZE],
    hbme_error_t *error);

void hbme_loaded_image_destroy(hbme_loaded_image_t *img);

hbme_status_t hbme_io_read_pgm(
    const char *path,
    uint64_t max_image_pixels,
    hbme_loaded_image_t *out_image,
    hbme_error_t *error);

hbme_status_t hbme_io_read_png(
    const char *path,
    uint64_t max_image_pixels,
    hbme_loaded_image_t *out_image,
    hbme_error_t *error);

hbme_status_t hbme_io_read_image_auto(
    const char *path,
    uint64_t max_image_pixels,
    hbme_loaded_image_t *out_image,
    hbme_error_t *error);

void hbme_loaded_signal_destroy(hbme_loaded_signal_t *sig);

hbme_status_t hbme_io_read_vibration_csv(
    const char *path,
    double sample_rate_hz,
    const char *units,
    const char *time_column,
    const char *const *requested_channels,
    uint32_t requested_channel_count,
    uint64_t max_signal_frames,
    hbme_loaded_signal_t *out_signal,
    hbme_error_t *error);

hbme_status_t hbme_io_read_manifest_json(
    const char *path,
    hbme_measurement_metadata_t *out_meta,
    hbme_error_t *error);

hbme_status_t hbme_io_write_manifest_json(
    FILE *stream,
    const hbme_measurement_metadata_t *meta,
    hbme_error_t *error);

hbme_status_t hbme_io_extract_report_metric(
    const char *json_path,
    const char *metric_name,
    double *out_value,
    char out_unit[32],
    hbme_error_t *error);

hbme_status_t hbme_io_write_fp_json(
    FILE *stream,
    const hbme_fp_result_t *result,
    const hbme_fp_report_meta_t *meta,
    hbme_error_t *error);

hbme_status_t hbme_io_write_fp_csv(
    FILE *stream,
    const hbme_fp_result_t *result,
    hbme_error_t *error);

hbme_status_t hbme_io_write_vib_json(
    FILE *stream,
    const hbme_vib_result_t *result,
    const hbme_vib_report_meta_t *meta,
    hbme_error_t *error);

hbme_status_t hbme_io_write_vib_csv(
    FILE *stream,
    const hbme_vib_result_t *result,
    const char *const *channel_names,
    hbme_error_t *error);

hbme_status_t hbme_io_write_accel_cal_json(
    FILE *stream,
    const hbme_accel_cal_check_t *check,
    const char *input_path,
    const char *input_sha256,
    hbme_error_t *error);

hbme_status_t hbme_io_write_repeatability_json(
    FILE *stream,
    const hbme_repeatability_result_t *rep,
    const char *metric_name,
    hbme_error_t *error);

hbme_status_t hbme_io_write_crossmodal_json(
    FILE *stream,
    const hbme_crossmodal_result_t *cmp,
    hbme_error_t *error);

typedef struct hbme_synth_report_meta {
    const char *source_type;        /* "direct_hz", "vibration_report", or "fingerprint_report" */
    const char *source_report_path; /* NULL for direct_hz */
    double spatial_cycles_per_mm;   /* > 0 only for fingerprint_report */
    double scan_velocity_mm_s;      /* > 0 only for fingerprint_report */
    const char *wav_path;
    const char *csv_path;
    const hbme_synth_config_t *config;
} hbme_synth_report_meta_t;

hbme_status_t hbme_io_write_wav_pcm16(
    const char *path,
    const hbme_synth_result_t *result,
    hbme_error_t *error);

hbme_status_t hbme_io_write_synth_csv(
    FILE *stream,
    const hbme_synth_result_t *result,
    hbme_error_t *error);

hbme_status_t hbme_io_write_synth_json(
    FILE *stream,
    const hbme_synth_result_t *result,
    const hbme_synth_report_meta_t *meta,
    hbme_error_t *error);

#endif /* HBME_IO_H */
