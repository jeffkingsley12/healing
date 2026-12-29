#ifndef HBME_METADATA_H
#define HBME_METADATA_H

/*
 * HBME Phase 2 additive public API: Measurement metadata & provenance.
 * Leaves the frozen v0.1.0 ABI in hbme/hbme.h unchanged.
 */

#include "hbme/hbme.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum hbme_modality {
    HBME_MODALITY_UNKNOWN = 0,
    HBME_MODALITY_FINGERPRINT = 1,
    HBME_MODALITY_VIBRATION = 2
} hbme_modality_t;

typedef struct hbme_measurement_metadata {
    uint32_t struct_size;
    hbme_modality_t modality;
    char subject_id[64];        /* Pseudonymous participant identifier (no email/PII). */
    char session_id[64];
    char protocol_id[64];
    char consent_ref[64];
    char acquired_utc[32];      /* Strict ISO-8601 UTC: YYYY-MM-DDTHH:MM:SSZ. */
    char device_model[128];
    char device_id_token[64];
    char calibration_ref[128];
    char calibration_date[16];  /* Optional YYYY-MM-DD. */
    double calibration_scale;   /* Default: 1.0 (> 0). */
    double calibration_offset;  /* Default: 0.0. */
    char body_site_code[64];
    char mounting_method[64];   /* Required for vibration modality (ISO 5348:2021). */
    char orientation_note[128];
    double sample_rate_hz;      /* Required > 0 for vibration; must be 0 for fingerprint. */
    double sensor_bandwidth_hz; /* Optional >= 0. */
    double antialias_cutoff_hz; /* Optional >= 0; if > 0 must be <= Nyquist. */
    double ppi_x;               /* Fingerprint only; 0 means unknown. */
    double ppi_y;               /* Fingerprint only; 0 means unknown. */
    char processing_config[256];
    char input_sha256[65];      /* Optional 64 lowercase/uppercase hex characters. */
} hbme_measurement_metadata_t;

void hbme_metadata_init(hbme_measurement_metadata_t *meta);

hbme_status_t hbme_metadata_validate(
    const hbme_measurement_metadata_t *meta,
    hbme_error_t *error);

const char *hbme_modality_string(hbme_modality_t modality);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* HBME_METADATA_H */
