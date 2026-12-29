#include "core/core_internal.h"
#include "io/io.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HBME_CSV_MAX_COLS 32u

void hbme_loaded_signal_destroy(hbme_loaded_signal_t *sig)
{
    if (sig == NULL) {
        return;
    }
    free(sig->samples_m_s2);
    memset(sig, 0, sizeof(*sig));
}

static char *trim_whitespace(char *s)
{
    size_t len;

    while (*s != '\0' && isspace((unsigned char)*s)) {
        ++s;
    }
    len = strlen(s);
    while (len > 0u && isspace((unsigned char)s[len - 1u])) {
        s[--len] = '\0';
    }
    return s;
}

static int read_dynamic_line(FILE *fp, char **out_buf, size_t *out_cap)
{
    size_t len = 0u;
    int ch;

    if (*out_buf == NULL || *out_cap == 0u) {
        *out_cap = 256u;
        *out_buf = (char *)malloc(*out_cap);
        if (*out_buf == NULL) {
            return -2;
        }
    }

    while ((ch = fgetc(fp)) != EOF) {
        if (len + 2u > *out_cap) {
            size_t new_cap;
            char *tmp;
            if (!hbme_checked_mul_size(*out_cap, 2u, &new_cap) || new_cap > 1048576u) {
                return -3;
            }
            tmp = (char *)realloc(*out_buf, new_cap);
            if (tmp == NULL) {
                return -2;
            }
            *out_buf = tmp;
            *out_cap = new_cap;
        }
        if (ch == '\n') {
            break;
        }
        if (ch != '\r') {
            (*out_buf)[len++] = (char)ch;
        }
    }

    if (ch == EOF && len == 0u) {
        return 0;
    }
    (*out_buf)[len] = '\0';
    return 1;
}

static int split_csv_line(
    char *line,
    char *cols[HBME_CSV_MAX_COLS],
    size_t *out_count,
    hbme_error_t *error)
{
    size_t count = 0u;
    char *p = line;

    for (;;) {
        char *comma;
        if (count >= HBME_CSV_MAX_COLS) {
            hbme_error_set(error, HBME_ERR_LIMIT_EXCEEDED,
                           "CSV line exceeds maximum column count (%u)",
                           HBME_CSV_MAX_COLS);
            return -1;
        }
        comma = strchr(p, ',');
        if (comma != NULL) {
            *comma = '\0';
        }
        if (strchr(p, '"') != NULL) {
            hbme_error_set(error, HBME_ERR_UNSUPPORTED_FORMAT,
                           "Quoted CSV fields are not supported in Phase 1");
            return -2;
        }
        cols[count++] = trim_whitespace(p);
        if (comma == NULL) {
            break;
        }
        p = comma + 1;
    }

    *out_count = count;
    return 0;
}

static int parse_strict_double(const char *s, double *out)
{
    char *endptr = NULL;
    double val;

    if (s == NULL || s[0] == '\0') {
        return 0;
    }
    errno = 0;
    val = strtod(s, &endptr);
    if (errno == ERANGE || endptr == s || *endptr != '\0' || !isfinite(val)) {
        return 0;
    }
    *out = val;
    return 1;
}

static int header_matches_channel(const char *header, const char *req)
{
    size_t rlen;

    if (strcmp(header, req) == 0) {
        return 1;
    }
    rlen = strlen(req);
    if (strncmp(header, req, rlen) == 0) {
        const char *suffix = header + rlen;
        if (strcmp(suffix, "_m_s2") == 0 || strcmp(suffix, "_g") == 0) {
            return 1;
        }
    }
    return 0;
}

static void copy_label(char dst[64], const char *src)
{
    (void)snprintf(dst, 64u, "%s", (src != NULL) ? src : "");
}

hbme_status_t hbme_io_read_vibration_csv(
    const char *path,
    double sample_rate_hz,
    const char *units,
    const char *time_column,
    const char *const *requested_channels,
    uint32_t requested_channel_count,
    uint64_t max_signal_frames,
    hbme_loaded_signal_t *out_signal,
    hbme_error_t *error)
{
    FILE *fp = NULL;
    char *line = NULL;
    size_t line_cap = 0u;
    char *cols[HBME_CSV_MAX_COLS];
    size_t header_count = 0u;
    int time_idx = -1;
    int ch_idx[HBME_MAX_VIBRATION_CHANNELS] = { -1, -1, -1 };
    uint32_t ch_count = 0u;
    double scale = 0.0;
    const char *effective_time_col;
    double *samples = NULL;
    size_t frames = 0u;
    size_t cap_frames = 0u;
    int has_prev_t = 0;
    double prev_t = 0.0;
    double expected_dt;
    size_t row_num = 1u;
    size_t i;
    int rc;
    hbme_status_t st = HBME_OK;

    hbme_error_clear(error);
    if (path == NULL || out_signal == NULL || max_signal_frames == 0u) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Invalid arguments to hbme_io_read_vibration_csv");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    memset(out_signal, 0, sizeof(*out_signal));

    if (!isfinite(sample_rate_hz) || sample_rate_hz <= 0.0) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "sample_rate_hz must be finite and > 0");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (units == NULL || units[0] == '\0') {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Explicit source units are required ('m/s2' or 'g')");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    if (strcmp(units, "m/s2") == 0) {
        scale = 1.0;
    } else if (strcmp(units, "g") == 0) {
        scale = HBME_STANDARD_GRAVITY_M_S2;
    } else {
        hbme_error_set(error, HBME_ERR_UNSUPPORTED_FORMAT,
                       "Unsupported vibration units '%s' (expected 'm/s2' or 'g')", units);
        return HBME_ERR_UNSUPPORTED_FORMAT;
    }
    if (requested_channel_count > HBME_MAX_VIBRATION_CHANNELS) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Requested channel count (%u) exceeds max (%u)",
                       requested_channel_count, HBME_MAX_VIBRATION_CHANNELS);
        return HBME_ERR_INVALID_ARGUMENT;
    }

    effective_time_col = (time_column != NULL && time_column[0] != '\0')
                             ? time_column
                             : "time_s";
    expected_dt = 1.0 / sample_rate_hz;

    fp = fopen(path, "r");
    if (fp == NULL) {
        hbme_error_set(error, HBME_ERR_IO, "Failed to open CSV file '%s'", path);
        return HBME_ERR_IO;
    }

    rc = read_dynamic_line(fp, &line, &line_cap);
    if (rc <= 0) {
        hbme_error_set(error, (rc == -2) ? HBME_ERR_OUT_OF_MEMORY : HBME_ERR_INVALID_DATA,
                       "CSV file '%s' has no readable header line", path);
        st = (rc == -2) ? HBME_ERR_OUT_OF_MEMORY : HBME_ERR_INVALID_DATA;
        goto cleanup;
    }

    rc = split_csv_line(line, cols, &header_count, error);
    if (rc != 0) {
        st = (rc == -1) ? HBME_ERR_LIMIT_EXCEEDED : HBME_ERR_UNSUPPORTED_FORMAT;
        goto cleanup;
    }

    for (i = 0u; i < header_count; ++i) {
        if (strcmp(cols[i], effective_time_col) == 0) {
            if (time_idx >= 0) {
                hbme_error_set(error, HBME_ERR_INVALID_DATA,
                               "Duplicate time column '%s' in CSV header", effective_time_col);
                st = HBME_ERR_INVALID_DATA;
                goto cleanup;
            }
            time_idx = (int)i;
        }
    }
    if (time_idx < 0) {
        hbme_error_set(error, HBME_ERR_INVALID_DATA,
                       "Time column '%s' not found in CSV header", effective_time_col);
        st = HBME_ERR_INVALID_DATA;
        goto cleanup;
    }

    if (requested_channel_count > 0u) {
        uint32_t r;
        for (r = 0u; r < requested_channel_count; ++r) {
            int found = -1;
            for (i = 0u; i < header_count; ++i) {
                if ((int)i == time_idx) {
                    continue;
                }
                if (header_matches_channel(cols[i], requested_channels[r])) {
                    found = (int)i;
                    break;
                }
            }
            if (found < 0) {
                hbme_error_set(error, HBME_ERR_INVALID_DATA,
                               "Requested channel '%s' not found in CSV header",
                               requested_channels[r]);
                st = HBME_ERR_INVALID_DATA;
                goto cleanup;
            }
            ch_idx[r] = found;
            copy_label(out_signal->channel_names[r], requested_channels[r]);
        }
        ch_count = requested_channel_count;
    } else {
        for (i = 0u; i < header_count; ++i) {
            if ((int)i == time_idx) {
                continue;
            }
            if (ch_count >= HBME_MAX_VIBRATION_CHANNELS) {
                hbme_error_set(error, HBME_ERR_LIMIT_EXCEEDED,
                               "CSV has more than %u data columns; specify --channels explicitly",
                               HBME_MAX_VIBRATION_CHANNELS);
                st = HBME_ERR_LIMIT_EXCEEDED;
                goto cleanup;
            }
            ch_idx[ch_count] = (int)i;
            copy_label(out_signal->channel_names[ch_count], cols[i]);
            ch_count += 1u;
        }
        if (ch_count == 0u) {
            hbme_error_set(error, HBME_ERR_INVALID_DATA,
                           "CSV header contains no acceleration channel columns");
            st = HBME_ERR_INVALID_DATA;
            goto cleanup;
        }
    }

    for (;;) {
        size_t col_count = 0u;
        double t_val = 0.0;
        uint32_t c;

        rc = read_dynamic_line(fp, &line, &line_cap);
        if (rc == 0) {
            break;
        }
        if (rc < 0) {
            hbme_error_set(error, (rc == -2) ? HBME_ERR_OUT_OF_MEMORY : HBME_ERR_LIMIT_EXCEEDED,
                           "Failed to read CSV row %zu", row_num + 1u);
            st = (rc == -2) ? HBME_ERR_OUT_OF_MEMORY : HBME_ERR_LIMIT_EXCEEDED;
            goto cleanup;
        }
        row_num += 1u;

        /* Skip trailing blank lines. */
        if (trim_whitespace(line)[0] == '\0') {
            continue;
        }

        rc = split_csv_line(line, cols, &col_count, error);
        if (rc != 0) {
            st = (rc == -1) ? HBME_ERR_LIMIT_EXCEEDED : HBME_ERR_UNSUPPORTED_FORMAT;
            goto cleanup;
        }
        if (col_count != header_count) {
            hbme_error_set(error, HBME_ERR_INVALID_DATA,
                           "CSV row %zu has %zu columns (expected %zu)",
                           row_num, col_count, header_count);
            st = HBME_ERR_INVALID_DATA;
            goto cleanup;
        }

        if ((uint64_t)frames >= max_signal_frames) {
            hbme_error_set(error, HBME_ERR_LIMIT_EXCEEDED,
                           "CSV frame count exceeds limit (%llu)",
                           (unsigned long long)max_signal_frames);
            st = HBME_ERR_LIMIT_EXCEEDED;
            goto cleanup;
        }

        if (!parse_strict_double(cols[time_idx], &t_val)) {
            hbme_error_set(error, HBME_ERR_INVALID_DATA,
                           "Invalid or non-finite timestamp '%s' at row %zu",
                           cols[time_idx], row_num);
            st = HBME_ERR_INVALID_DATA;
            goto cleanup;
        }

        if (has_prev_t) {
            double dt = t_val - prev_t;
            double rel_err;
            if (dt <= 0.0) {
                hbme_error_set(error, HBME_ERR_INVALID_DATA,
                               "Non-monotonic timestamp at row %zu (%.12g <= %.12g)",
                               row_num, t_val, prev_t);
                st = HBME_ERR_INVALID_DATA;
                goto cleanup;
            }
            rel_err = fabs(dt - expected_dt) / expected_dt;
            if (rel_err > 0.01) {
                hbme_error_set(error, HBME_ERR_INVALID_DATA,
                               "Non-uniform sampling interval at row %zu "
                               "(dt=%.12g s vs expected %.12g s, rel_err=%.2f%%)",
                               row_num, dt, expected_dt, rel_err * 100.0);
                st = HBME_ERR_INVALID_DATA;
                goto cleanup;
            }
        }
        prev_t = t_val;
        has_prev_t = 1;

        if (frames == cap_frames) {
            size_t new_cap = (cap_frames == 0u) ? 1024u : (cap_frames * 2u);
            size_t alloc_elems = 0u;
            double *tmp;
            if (new_cap < cap_frames ||
                !hbme_checked_mul_size(new_cap, (size_t)ch_count, &alloc_elems)) {
                hbme_error_set(error, HBME_ERR_LIMIT_EXCEEDED, "CSV buffer size overflow");
                st = HBME_ERR_LIMIT_EXCEEDED;
                goto cleanup;
            }
            tmp = (double *)realloc(samples, alloc_elems * sizeof(*samples));
            if (tmp == NULL) {
                hbme_error_set(error, HBME_ERR_OUT_OF_MEMORY, "Out of memory reading CSV");
                st = HBME_ERR_OUT_OF_MEMORY;
                goto cleanup;
            }
            samples = tmp;
            cap_frames = new_cap;
        }

        for (c = 0u; c < ch_count; ++c) {
            double v = 0.0;
            if (!parse_strict_double(cols[ch_idx[c]], &v)) {
                hbme_error_set(error, HBME_ERR_INVALID_DATA,
                               "Invalid or non-finite sample '%s' at row %zu col %d",
                               cols[ch_idx[c]], row_num, ch_idx[c]);
                st = HBME_ERR_INVALID_DATA;
                goto cleanup;
            }
            samples[frames * (size_t)ch_count + (size_t)c] = v * scale;
        }
        frames += 1u;
    }

    if (frames == 0u) {
        hbme_error_set(error, HBME_ERR_INVALID_DATA,
                       "CSV file '%s' contains no data rows", path);
        st = HBME_ERR_INVALID_DATA;
        goto cleanup;
    }

    out_signal->samples_m_s2 = samples;
    out_signal->frame_count = frames;
    out_signal->channel_count = ch_count;
    out_signal->sample_rate_hz = sample_rate_hz;
    out_signal->conversion_factor_to_m_s2 = scale;
    (void)snprintf(out_signal->source_units, sizeof(out_signal->source_units), "%s", units);
    samples = NULL;

cleanup:
    free(samples);
    free(line);
    fclose(fp);
    return st;
}
