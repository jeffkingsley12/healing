#include "core/core_internal.h"
#include "hbme/hbme_metadata.h"

#include <ctype.h>
#include <math.h>
#include <string.h>

const char *hbme_modality_string(hbme_modality_t modality)
{
    switch (modality) {
    case HBME_MODALITY_FINGERPRINT:
        return "fingerprint";
    case HBME_MODALITY_VIBRATION:
        return "vibration";
    case HBME_MODALITY_UNKNOWN:
    default:
        return "unknown";
    }
}

void hbme_metadata_init(hbme_measurement_metadata_t *meta)
{
    if (meta == NULL) {
        return;
    }
    memset(meta, 0, sizeof(*meta));
    meta->struct_size = (uint32_t)sizeof(*meta);
    meta->modality = HBME_MODALITY_UNKNOWN;
    meta->calibration_scale = 1.0;
    meta->calibration_offset = 0.0;
}

static int parse_fixed_digits(const char *s, size_t len, int *out)
{
    size_t i;
    int val = 0;

    for (i = 0u; i < len; ++i) {
        if (!isdigit((unsigned char)s[i])) {
            return 0;
        }
        val = val * 10 + (s[i] - '0');
    }
    *out = val;
    return 1;
}

static int is_valid_date_ymd(const char *s)
{
    int year = 0;
    int month = 0;
    int day = 0;

    if (s[4] != '-' || s[7] != '-') {
        return 0;
    }
    if (!parse_fixed_digits(s, 4u, &year) ||
        !parse_fixed_digits(s + 5, 2u, &month) ||
        !parse_fixed_digits(s + 8, 2u, &day)) {
        return 0;
    }
    if (year < 1900 || year > 2200) {
        return 0;
    }
    if (month < 1 || month > 12) {
        return 0;
    }
    {
        static const int dim[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        int leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
        if (day < 1 || day > dim[month - 1] + (month == 2 && leap)) {
            return 0;
        }
    }
    return 1;
}

static int is_valid_iso8601_utc(const char *s)
{
    int hour = 0;
    int minute = 0;
    int second = 0;

    if (strlen(s) != 20u) {
        return 0;
    }
    if (!is_valid_date_ymd(s)) {
        return 0;
    }
    if (s[10] != 'T' || s[13] != ':' || s[16] != ':' || s[19] != 'Z') {
        return 0;
    }
    if (!parse_fixed_digits(s + 11, 2u, &hour) ||
        !parse_fixed_digits(s + 14, 2u, &minute) ||
        !parse_fixed_digits(s + 17, 2u, &second)) {
        return 0;
    }
    if (hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 60) {
        return 0;
    }
    return 1;
}

static int is_valid_sha256_hex(const char *s)
{
    size_t i;

    if (strlen(s) != 64u) {
        return 0;
    }
    for (i = 0u; i < 64u; ++i) {
        if (!isxdigit((unsigned char)s[i])) {
            return 0;
        }
    }
    return 1;
}

/* Every fixed-size char[] member must hold a NUL within its bounds so that
 * downstream consumers (%s, strlen, JSON serialization) never over-read. */
static int hbme_fixed_strings_terminated(const hbme_measurement_metadata_t *m)
{
#define HBME_TERMINATED(field) (memchr(m->field, '\0', sizeof(m->field)) != NULL)
    return HBME_TERMINATED(subject_id) &&
           HBME_TERMINATED(session_id) &&
           HBME_TERMINATED(protocol_id) &&
           HBME_TERMINATED(consent_ref) &&
           HBME_TERMINATED(acquired_utc) &&
           HBME_TERMINATED(device_model) &&
           HBME_TERMINATED(device_id_token) &&
           HBME_TERMINATED(calibration_ref) &&
           HBME_TERMINATED(calibration_date) &&
           HBME_TERMINATED(body_site_code) &&
           HBME_TERMINATED(mounting_method) &&
           HBME_TERMINATED(orientation_note) &&
           HBME_TERMINATED(processing_config) &&
           HBME_TERMINATED(input_sha256);
#undef HBME_TERMINATED
}

hbme_status_t hbme_metadata_validate(
    const hbme_measurement_metadata_t *meta,
    hbme_error_t *error)
{
    hbme_error_clear(error);
    if (meta == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "metadata pointer must not be NULL");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (meta->struct_size != (uint32_t)sizeof(*meta)) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Unsupported hbme_measurement_metadata_t struct_size: %u (expected %zu)",
                       meta->struct_size, sizeof(*meta));
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (!hbme_fixed_strings_terminated(meta)) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "metadata string fields must be NUL-terminated");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (meta->modality != HBME_MODALITY_FINGERPRINT &&
        meta->modality != HBME_MODALITY_VIBRATION) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "metadata->modality must be fingerprint or vibration");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (meta->subject_id[0] == '\0') {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "metadata->subject_id (pseudonymous) is required");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    {
        const char *p;
        for (p = meta->subject_id; *p != '\0'; ++p) {
            /* Explicit ASCII ranges: isalnum() is locale-dependent. */
            char c = *p;
            int ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                     (c >= '0' && c <= '9') || c == '_' || c == '-';
            if (!ok) {
                hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                               "metadata->subject_id must use only [A-Za-z0-9_-]");
                return HBME_ERR_INVALID_ARGUMENT;
            }
        }
    }
    if (!is_valid_iso8601_utc(meta->acquired_utc)) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "metadata->acquired_utc must be ISO-8601 UTC (YYYY-MM-DDTHH:MM:SSZ)");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (meta->calibration_date[0] != '\0') {
        if (strlen(meta->calibration_date) != 10u || !is_valid_date_ymd(meta->calibration_date)) {
            hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                           "metadata->calibration_date must be YYYY-MM-DD");
            return HBME_ERR_INVALID_ARGUMENT;
        }
    }
    if (!isfinite(meta->calibration_scale) || meta->calibration_scale <= 0.0) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "metadata->calibration_scale must be finite and > 0");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (!isfinite(meta->calibration_offset)) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "metadata->calibration_offset must be finite");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (meta->input_sha256[0] != '\0' && !is_valid_sha256_hex(meta->input_sha256)) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "metadata->input_sha256 must be 64 hexadecimal characters");
        return HBME_ERR_INVALID_ARGUMENT;
    }

    if (meta->modality == HBME_MODALITY_FINGERPRINT) {
        int has_x = 0;
        int has_y = 0;

        if (!isfinite(meta->sample_rate_hz) || meta->sample_rate_hz != 0.0) {
            hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                           "Fingerprint metadata must have sample_rate_hz == 0");
            return HBME_ERR_INVALID_ARGUMENT;
        }
        if (!isfinite(meta->ppi_x) || !isfinite(meta->ppi_y) ||
            meta->ppi_x < 0.0 || meta->ppi_y < 0.0) {
            hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                           "Fingerprint metadata PPI values must be finite and >= 0");
            return HBME_ERR_INVALID_ARGUMENT;
        }
        has_x = (meta->ppi_x > 0.0);
        has_y = (meta->ppi_y > 0.0);
        if (has_x != has_y) {
            hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                           "Fingerprint metadata ppi_x and ppi_y must both be > 0 or both 0");
            return HBME_ERR_INVALID_ARGUMENT;
        }
    } else if (meta->modality == HBME_MODALITY_VIBRATION) {
        double nyquist;

        if (!isfinite(meta->sample_rate_hz) || meta->sample_rate_hz <= 0.0) {
            hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                           "Vibration metadata requires finite sample_rate_hz > 0");
            return HBME_ERR_INVALID_ARGUMENT;
        }
        if (meta->ppi_x != 0.0 || meta->ppi_y != 0.0) {
            hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                           "Vibration metadata must have ppi_x == 0 and ppi_y == 0");
            return HBME_ERR_INVALID_ARGUMENT;
        }
        if (meta->mounting_method[0] == '\0') {
            hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                           "Vibration metadata requires mounting_method (ISO 5348:2021)");
            return HBME_ERR_INVALID_ARGUMENT;
        }
        if (meta->calibration_ref[0] == '\0') {
            hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                           "Vibration metadata requires calibration_ref");
            return HBME_ERR_INVALID_ARGUMENT;
        }
        if (!isfinite(meta->sensor_bandwidth_hz) || meta->sensor_bandwidth_hz < 0.0) {
            hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                           "Vibration metadata sensor_bandwidth_hz must be finite and >= 0");
            return HBME_ERR_INVALID_ARGUMENT;
        }
        if (!isfinite(meta->antialias_cutoff_hz) || meta->antialias_cutoff_hz < 0.0) {
            hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                           "Vibration metadata antialias_cutoff_hz must be finite and >= 0");
            return HBME_ERR_INVALID_ARGUMENT;
        }
        nyquist = 0.5 * meta->sample_rate_hz;
        if (meta->antialias_cutoff_hz > nyquist) {
            hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                           "Vibration antialias_cutoff_hz (%.6g Hz) exceeds Nyquist (%.6g Hz)",
                           meta->antialias_cutoff_hz, nyquist);
            return HBME_ERR_INVALID_ARGUMENT;
        }
    }

    return HBME_OK;
}
