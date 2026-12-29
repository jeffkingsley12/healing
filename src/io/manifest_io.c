#include "core/core_internal.h"
#include "io/io.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HBME_MAX_JSON_BYTES (1024u * 1024u * 16u) /* 16 MiB cap for manifests/reports */

static char *read_entire_file(const char *path, size_t *out_len, hbme_error_t *error)
{
    FILE *fp;
    long sz;
    char *buf;
    size_t nr;

    fp = fopen(path, "rb");
    if (fp == NULL) {
        hbme_error_set(error, HBME_ERR_IO, "Failed to open JSON file '%s'", path);
        return NULL;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        hbme_error_set(error, HBME_ERR_IO, "Failed to seek JSON file '%s'", path);
        return NULL;
    }
    sz = ftell(fp);
    if (sz < 0 || (size_t)sz > HBME_MAX_JSON_BYTES) {
        fclose(fp);
        hbme_error_set(error, HBME_ERR_LIMIT_EXCEEDED,
                       "JSON file '%s' exceeds maximum supported size", path);
        return NULL;
    }
    if (fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        hbme_error_set(error, HBME_ERR_IO, "Failed to rewind JSON file '%s'", path);
        return NULL;
    }

    buf = (char *)malloc((size_t)sz + 1u);
    if (buf == NULL) {
        fclose(fp);
        hbme_error_set(error, HBME_ERR_OUT_OF_MEMORY, "Out of memory reading JSON file '%s'", path);
        return NULL;
    }
    nr = fread(buf, 1u, (size_t)sz, fp);
    fclose(fp);
    if (nr != (size_t)sz) {
        free(buf);
        hbme_error_set(error, HBME_ERR_IO, "Short read on JSON file '%s'", path);
        return NULL;
    }
    buf[nr] = '\0';
    if (out_len != NULL) {
        *out_len = nr;
    }
    return buf;
}

static const char *skip_ws(const char *p)
{
    while (*p != '\0' && isspace((unsigned char)*p)) {
        ++p;
    }
    return p;
}

static int parse_json_string(const char **pp, char *dst, size_t dst_cap)
{
    const char *p = skip_ws(*pp);
    size_t len = 0u;

    if (*p != '"') {
        return 0;
    }
    ++p;
    while (*p != '\0' && *p != '"') {
        char ch = *p++;
        if (ch == '\\') {
            char esc = *p++;
            switch (esc) {
            case '"':  ch = '"'; break;
            case '\\': ch = '\\'; break;
            case '/':  ch = '/'; break;
            case 'b':  ch = '\b'; break;
            case 'f':  ch = '\f'; break;
            case 'n':  ch = '\n'; break;
            case 'r':  ch = '\r'; break;
            case 't':  ch = '\t'; break;
            default:   return 0;
            }
        }
        if (len + 1u >= dst_cap) {
            return -1;
        }
        dst[len++] = ch;
    }
    if (*p != '"') {
        return 0;
    }
    dst[len] = '\0';
    *pp = p + 1;
    return 1;
}

static int parse_json_double(const char **pp, double *out)
{
    const char *p = skip_ws(*pp);
    char *endptr = NULL;
    double val;

    errno = 0;
    val = strtod(p, &endptr);
    if (errno == ERANGE || endptr == p || !isfinite(val)) {
        return 0;
    }
    *out = val;
    *pp = endptr;
    return 1;
}

static int skip_json_value(const char **pp)
{
    const char *p = skip_ws(*pp);
    if (*p == '"') {
        ++p;
        while (*p != '\0' && *p != '"') {
            if (*p == '\\' && p[1] != '\0') {
                p += 2;
            } else {
                ++p;
            }
        }
        if (*p != '"') {
            return 0;
        }
        *pp = p + 1;
        return 1;
    }
    if (*p == '{' || *p == '[') {
        char open = *p++;
        char close = (open == '{') ? '}' : ']';
        int depth = 1;
        while (*p != '\0' && depth > 0) {
            if (*p == '"') {
                if (!skip_json_value(&p)) {
                    return 0;
                }
                continue;
            }
            if (*p == open) {
                depth += 1;
            } else if (*p == close) {
                depth -= 1;
            }
            ++p;
        }
        if (depth != 0) {
            return 0;
        }
        *pp = p;
        return 1;
    }
    while (*p != '\0' && *p != ',' && *p != '}' && *p != ']' && !isspace((unsigned char)*p)) {
        ++p;
    }
    *pp = p;
    return 1;
}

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

hbme_status_t hbme_io_read_manifest_json(
    const char *path,
    hbme_measurement_metadata_t *out_meta,
    hbme_error_t *error)
{
    char *text;
    const char *p;
    hbme_status_t st = HBME_OK;

    hbme_error_clear(error);
    if (path == NULL || out_meta == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Invalid arguments to hbme_io_read_manifest_json");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    hbme_metadata_init(out_meta);

    text = read_entire_file(path, NULL, error);
    if (text == NULL) {
        return (error != NULL && error->code != HBME_OK) ? error->code : HBME_ERR_IO;
    }

    p = skip_ws(text);
    if (*p != '{') {
        hbme_error_set(error, HBME_ERR_INVALID_DATA, "Manifest '%s' is not a JSON object", path);
        free(text);
        return HBME_ERR_INVALID_DATA;
    }
    ++p;

    for (;;) {
        char key[64];
        int rc;

        p = skip_ws(p);
        if (*p == '}') {
            break;
        }
        rc = parse_json_string(&p, key, sizeof(key));
        if (rc <= 0) {
            hbme_error_set(error, HBME_ERR_INVALID_DATA, "Malformed key in manifest '%s'", path);
            st = HBME_ERR_INVALID_DATA;
            break;
        }
        p = skip_ws(p);
        if (*p != ':') {
            hbme_error_set(error, HBME_ERR_INVALID_DATA, "Expected ':' in manifest '%s'", path);
            st = HBME_ERR_INVALID_DATA;
            break;
        }
        ++p;
        p = skip_ws(p);

        if (strcmp(key, "modality") == 0) {
            char val[32];
            if (parse_json_string(&p, val, sizeof(val)) <= 0) { st = HBME_ERR_INVALID_DATA; break; }
            if (strcmp(val, "fingerprint") == 0) {
                out_meta->modality = HBME_MODALITY_FINGERPRINT;
            } else if (strcmp(val, "vibration") == 0) {
                out_meta->modality = HBME_MODALITY_VIBRATION;
            } else {
                hbme_error_set(error, HBME_ERR_INVALID_DATA, "Unknown manifest modality '%s'", val);
                st = HBME_ERR_INVALID_DATA;
                break;
            }
        } else if (strcmp(key, "subject_id") == 0) {
            if (parse_json_string(&p, out_meta->subject_id, sizeof(out_meta->subject_id)) <= 0) { st = HBME_ERR_INVALID_DATA; break; }
        } else if (strcmp(key, "session_id") == 0) {
            if (parse_json_string(&p, out_meta->session_id, sizeof(out_meta->session_id)) <= 0) { st = HBME_ERR_INVALID_DATA; break; }
        } else if (strcmp(key, "protocol_id") == 0) {
            if (parse_json_string(&p, out_meta->protocol_id, sizeof(out_meta->protocol_id)) <= 0) { st = HBME_ERR_INVALID_DATA; break; }
        } else if (strcmp(key, "consent_ref") == 0) {
            if (parse_json_string(&p, out_meta->consent_ref, sizeof(out_meta->consent_ref)) <= 0) { st = HBME_ERR_INVALID_DATA; break; }
        } else if (strcmp(key, "acquired_utc") == 0) {
            if (parse_json_string(&p, out_meta->acquired_utc, sizeof(out_meta->acquired_utc)) <= 0) { st = HBME_ERR_INVALID_DATA; break; }
        } else if (strcmp(key, "device_model") == 0) {
            if (parse_json_string(&p, out_meta->device_model, sizeof(out_meta->device_model)) <= 0) { st = HBME_ERR_INVALID_DATA; break; }
        } else if (strcmp(key, "device_id_token") == 0) {
            if (parse_json_string(&p, out_meta->device_id_token, sizeof(out_meta->device_id_token)) <= 0) { st = HBME_ERR_INVALID_DATA; break; }
        } else if (strcmp(key, "calibration_ref") == 0) {
            if (parse_json_string(&p, out_meta->calibration_ref, sizeof(out_meta->calibration_ref)) <= 0) { st = HBME_ERR_INVALID_DATA; break; }
        } else if (strcmp(key, "calibration_date") == 0) {
            if (parse_json_string(&p, out_meta->calibration_date, sizeof(out_meta->calibration_date)) <= 0) { st = HBME_ERR_INVALID_DATA; break; }
        } else if (strcmp(key, "calibration_scale") == 0) {
            if (!parse_json_double(&p, &out_meta->calibration_scale)) { st = HBME_ERR_INVALID_DATA; break; }
        } else if (strcmp(key, "calibration_offset") == 0) {
            if (!parse_json_double(&p, &out_meta->calibration_offset)) { st = HBME_ERR_INVALID_DATA; break; }
        } else if (strcmp(key, "body_site_code") == 0) {
            if (parse_json_string(&p, out_meta->body_site_code, sizeof(out_meta->body_site_code)) <= 0) { st = HBME_ERR_INVALID_DATA; break; }
        } else if (strcmp(key, "mounting_method") == 0) {
            if (parse_json_string(&p, out_meta->mounting_method, sizeof(out_meta->mounting_method)) <= 0) { st = HBME_ERR_INVALID_DATA; break; }
        } else if (strcmp(key, "orientation_note") == 0) {
            if (parse_json_string(&p, out_meta->orientation_note, sizeof(out_meta->orientation_note)) <= 0) { st = HBME_ERR_INVALID_DATA; break; }
        } else if (strcmp(key, "sample_rate_hz") == 0) {
            if (!parse_json_double(&p, &out_meta->sample_rate_hz)) { st = HBME_ERR_INVALID_DATA; break; }
        } else if (strcmp(key, "sensor_bandwidth_hz") == 0) {
            if (!parse_json_double(&p, &out_meta->sensor_bandwidth_hz)) { st = HBME_ERR_INVALID_DATA; break; }
        } else if (strcmp(key, "antialias_cutoff_hz") == 0) {
            if (!parse_json_double(&p, &out_meta->antialias_cutoff_hz)) { st = HBME_ERR_INVALID_DATA; break; }
        } else if (strcmp(key, "ppi_x") == 0) {
            if (!parse_json_double(&p, &out_meta->ppi_x)) { st = HBME_ERR_INVALID_DATA; break; }
        } else if (strcmp(key, "ppi_y") == 0) {
            if (!parse_json_double(&p, &out_meta->ppi_y)) { st = HBME_ERR_INVALID_DATA; break; }
        } else if (strcmp(key, "processing_config") == 0) {
            if (parse_json_string(&p, out_meta->processing_config, sizeof(out_meta->processing_config)) <= 0) { st = HBME_ERR_INVALID_DATA; break; }
        } else if (strcmp(key, "input_sha256") == 0) {
            if (parse_json_string(&p, out_meta->input_sha256, sizeof(out_meta->input_sha256)) <= 0) { st = HBME_ERR_INVALID_DATA; break; }
        } else {
            if (!skip_json_value(&p)) {
                st = HBME_ERR_INVALID_DATA;
                break;
            }
        }

        p = skip_ws(p);
        if (*p == ',') {
            ++p;
            continue;
        }
        if (*p == '}') {
            break;
        }
        hbme_error_set(error, HBME_ERR_INVALID_DATA, "Expected ',' or '}' in manifest '%s'", path);
        st = HBME_ERR_INVALID_DATA;
        break;
    }

    free(text);
    if (st != HBME_OK && error != NULL && error->code == HBME_OK) {
        hbme_error_set(error, st, "Malformed value in manifest '%s'", path);
    }
    return st;
}

hbme_status_t hbme_io_write_manifest_json(
    FILE *stream,
    const hbme_measurement_metadata_t *meta,
    hbme_error_t *error)
{
    hbme_error_clear(error);
    if (stream == NULL || meta == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Invalid arguments to hbme_io_write_manifest_json");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    fputs("{\n", stream);
    fputs("    \"modality\": ", stream); write_json_escaped(stream, hbme_modality_string(meta->modality)); fputs(",\n", stream);
    fputs("    \"subject_id\": ", stream); write_json_escaped(stream, meta->subject_id); fputs(",\n", stream);
    fputs("    \"session_id\": ", stream); write_json_escaped(stream, meta->session_id); fputs(",\n", stream);
    fputs("    \"protocol_id\": ", stream); write_json_escaped(stream, meta->protocol_id); fputs(",\n", stream);
    fputs("    \"consent_ref\": ", stream); write_json_escaped(stream, meta->consent_ref); fputs(",\n", stream);
    fputs("    \"acquired_utc\": ", stream); write_json_escaped(stream, meta->acquired_utc); fputs(",\n", stream);
    fputs("    \"device_model\": ", stream); write_json_escaped(stream, meta->device_model); fputs(",\n", stream);
    fputs("    \"device_id_token\": ", stream); write_json_escaped(stream, meta->device_id_token); fputs(",\n", stream);
    fputs("    \"calibration_ref\": ", stream); write_json_escaped(stream, meta->calibration_ref); fputs(",\n", stream);
    fputs("    \"calibration_date\": ", stream); write_json_escaped(stream, meta->calibration_date); fputs(",\n", stream);
    fprintf(stream, "    \"calibration_scale\": %.10g,\n", meta->calibration_scale);
    fprintf(stream, "    \"calibration_offset\": %.10g,\n", meta->calibration_offset);
    fputs("    \"body_site_code\": ", stream); write_json_escaped(stream, meta->body_site_code); fputs(",\n", stream);
    fputs("    \"mounting_method\": ", stream); write_json_escaped(stream, meta->mounting_method); fputs(",\n", stream);
    fputs("    \"orientation_note\": ", stream); write_json_escaped(stream, meta->orientation_note); fputs(",\n", stream);
    fprintf(stream, "    \"sample_rate_hz\": %.10g,\n", meta->sample_rate_hz);
    fprintf(stream, "    \"sensor_bandwidth_hz\": %.10g,\n", meta->sensor_bandwidth_hz);
    fprintf(stream, "    \"antialias_cutoff_hz\": %.10g,\n", meta->antialias_cutoff_hz);
    fprintf(stream, "    \"ppi_x\": %.10g,\n", meta->ppi_x);
    fprintf(stream, "    \"ppi_y\": %.10g,\n", meta->ppi_y);
    fputs("    \"processing_config\": ", stream); write_json_escaped(stream, meta->processing_config); fputs(",\n", stream);
    fputs("    \"input_sha256\": ", stream); write_json_escaped(stream, meta->input_sha256); fputs("\n", stream);
    fputs("  }", stream);

    if (ferror(stream)) {
        hbme_error_set(error, HBME_ERR_IO, "Write error emitting metadata JSON");
        return HBME_ERR_IO;
    }
    return HBME_OK;
}

static int find_key_double(const char *obj_text, const char *key, double *out_val)
{
    char needle[96];
    const char *pos;

    (void)snprintf(needle, sizeof(needle), "\"%s\"", key);
    pos = obj_text;
    while ((pos = strstr(pos, needle)) != NULL) {
        const char *after = skip_ws(pos + strlen(needle));
        if (*after == ':') {
            after += 1;
            if (parse_json_double(&after, out_val)) {
                return 1;
            }
        }
        pos += strlen(needle);
    }
    return 0;
}

hbme_status_t hbme_io_extract_report_metric(
    const char *json_path,
    const char *metric_name,
    double *out_value,
    char out_unit[32],
    hbme_error_t *error)
{
    char *text;
    const char *search_start;
    const char *key = NULL;
    const char *unit = NULL;
    double val = 0.0;

    hbme_error_clear(error);
    if (json_path == NULL || metric_name == NULL || out_value == NULL || out_unit == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Invalid arguments to hbme_io_extract_report_metric");
        return HBME_ERR_INVALID_ARGUMENT;
    }

    text = read_entire_file(json_path, NULL, error);
    if (text == NULL) {
        return (error != NULL && error->code != HBME_OK) ? error->code : HBME_ERR_IO;
    }

    if (strcmp(metric_name, "fp_freq_mm") == 0) {
        search_start = strstr(text, "\"summary\"");
        key = "median_ridge_frequency_cycles_per_mm";
        unit = "cycles/mm";
    } else if (strcmp(metric_name, "fp_freq_px") == 0) {
        search_start = strstr(text, "\"summary\"");
        key = "median_ridge_frequency_cycles_per_px";
        unit = "cycles/pixel";
    } else if (strcmp(metric_name, "vib_peak_hz") == 0) {
        search_start = strstr(text, "\"channels\"");
        key = "dominant_frequency_hz";
        unit = "Hz";
    } else if (strcmp(metric_name, "vib_rms") == 0) {
        search_start = strstr(text, "\"channels\"");
        key = "rms_acceleration_m_s2";
        unit = "m/s^2";
    } else {
        free(text);
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Unsupported metric '%s' (expected fp_freq_mm, fp_freq_px, vib_peak_hz, or vib_rms)",
                       metric_name);
        return HBME_ERR_INVALID_ARGUMENT;
    }

    if (search_start == NULL || !find_key_double(search_start, key, &val)) {
        free(text);
        hbme_error_set(error, HBME_ERR_INVALID_DATA,
                       "Metric '%s' (%s) not found in report '%s'",
                       metric_name, key, json_path);
        return HBME_ERR_INVALID_DATA;
    }

    free(text);
    *out_value = val;
    (void)snprintf(out_unit, 32u, "%s", unit);
    return HBME_OK;
}
