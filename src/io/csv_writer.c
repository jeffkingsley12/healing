#include "core/core_internal.h"
#include "io/io.h"

#include <stdio.h>

hbme_status_t hbme_io_write_fp_csv(
    FILE *stream,
    const hbme_fp_result_t *result,
    hbme_error_t *error)
{
    size_t i;

    hbme_error_clear(error);
    if (stream == NULL || result == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Invalid arguments to hbme_io_write_fp_csv");
        return HBME_ERR_INVALID_ARGUMENT;
    }

    fputs("x_px,y_px,width_px,height_px,valid,flags,ridge_frequency_cycles_per_px,"
          "ridge_frequency_cycles_per_mm,ridge_orientation_deg,peak_contrast_db,confidence\n",
          stream);

    for (i = 0u; i < result->patch_count; ++i) {
        const hbme_fp_patch_feature_t *p = &result->patches[i];
        int valid = ((p->flags & HBME_FP_FEATURE_VALID) != 0u);
        int has_mm = (result->physical_scale_available &&
                      ((p->flags & HBME_FP_FEATURE_HAS_CYCLES_PER_MM) != 0u));

        fprintf(stream, "%u,%u,%u,%u,%d,%u,%.10g,",
                p->x_px, p->y_px, p->width_px, p->height_px,
                valid, p->flags, p->ridge_frequency_cycles_per_px);
        if (has_mm) {
            fprintf(stream, "%.10g", p->ridge_frequency_cycles_per_mm);
        }
        fprintf(stream, ",%.10g,%.10g,%.10g\n",
                p->ridge_orientation_deg, p->peak_contrast_db, p->confidence);
    }

    if (ferror(stream)) {
        hbme_error_set(error, HBME_ERR_IO, "Write error while emitting fingerprint CSV");
        return HBME_ERR_IO;
    }
    return HBME_OK;
}

hbme_status_t hbme_io_write_vib_csv(
    FILE *stream,
    const hbme_vib_result_t *result,
    const char *const *channel_names,
    hbme_error_t *error)
{
    uint32_t ch;
    size_t b;

    hbme_error_clear(error);
    if (stream == NULL || result == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Invalid arguments to hbme_io_write_vib_csv");
        return HBME_ERR_INVALID_ARGUMENT;
    }

    fputs("frequency_hz", stream);
    for (ch = 0u; ch < result->channel_count; ++ch) {
        const char *cname = (channel_names != NULL && channel_names[ch] != NULL)
                                ? channel_names[ch]
                                : "ch";
        fprintf(stream, ",%s_psd_m_s4_per_hz", cname);
    }
    fputc('\n', stream);

    for (b = 0u; b < result->bin_count; ++b) {
        fprintf(stream, "%.12g", result->frequency_hz[b]);
        for (ch = 0u; ch < result->channel_count; ++ch) {
            double val = result->psd_m_s4_per_hz[(size_t)ch * result->bin_count + b];
            fprintf(stream, ",%.12g", val);
        }
        fputc('\n', stream);
    }

    if (ferror(stream)) {
        hbme_error_set(error, HBME_ERR_IO, "Write error while emitting vibration PSD CSV");
        return HBME_ERR_IO;
    }
    return HBME_OK;
}
