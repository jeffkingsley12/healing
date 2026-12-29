#include "cli/cli_internal.h"
#include "hbme/hbme.h"
#include "io/io.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void print_vib_usage(FILE *stream)
{
    fputs(
        "Usage:\n"
        "  hbme vibration analyze --input <file.csv> --sample-rate <Hz> --units <m/s2|g> [options]\n"
        "  hbme vibration calibrate-check --input <file.csv> --sample-rate <Hz> --units <m/s2|g> [options]\n"
        "\n"
        "Analyze options:\n"
        "  --input <path>             Input calibrated CSV time series (required)\n"
        "  --sample-rate <Hz>         Uniform sampling rate in Hz (required)\n"
        "  --units <m/s2|g>           Source acceleration units (required; no silent default)\n"
        "  --channels <a,b,c>         Comma-separated channel names (1..3 channels)\n"
        "  --time-column <name>       Timestamp column name (default: time_s)\n"
        "  --segment-length <N>       Welch segment length in samples (default: 256, min: 16)\n"
        "  --overlap <0..1>           Segment overlap fraction (default: 0.5)\n"
        "  --hop-length <samples>     Explicit hop length in samples (overrides --overlap)\n"
        "  --window <type>            hann | hamming | rectangular (default: hann)\n"
        "  --detrend <type>           none | mean | linear (default: mean)\n"
        "  --min-freq <Hz>            Minimum band frequency in Hz (default: 0 = DC)\n"
        "  --max-freq <Hz>            Maximum band frequency in Hz (default: 0 = Nyquist)\n"
        "  --full-scale <m/s^2>       Sensor full-scale range for clipping check (0 = auto)\n"
        "  --manifest <path>          Sidecar JSON measurement metadata manifest\n"
        "  --json <path>              Write JSON report to file\n"
        "  --csv <path>               Write PSD CSV report to file\n"
        "\n"
        "Calibrate-check options:\n"
        "  --expected-g <m/s^2>       Expected local gravity magnitude (default: 9.80665)\n",
        stream);
}

static int parse_channels_list(
    const char *spec,
    char names[HBME_MAX_VIBRATION_CHANNELS][64],
    uint32_t *out_count)
{
    const char *p = spec;
    uint32_t count = 0u;

    if (spec == NULL || spec[0] == '\0') {
        return 0;
    }

    for (;;) {
        const char *comma = strchr(p, ',');
        size_t len = (comma != NULL) ? (size_t)(comma - p) : strlen(p);
        if (len == 0u || len >= 64u || count >= HBME_MAX_VIBRATION_CHANNELS) {
            return 0;
        }
        memcpy(names[count], p, len);
        names[count][len] = '\0';
        count += 1u;
        if (comma == NULL) {
            break;
        }
        p = comma + 1;
    }

    *out_count = count;
    return 1;
}

static int cmd_vib_calibrate_check(int argc, char **argv)
{
    const char *input_path = NULL;
    const char *units = NULL;
    const char *time_col = "time_s";
    const char *json_path = NULL;
    double sample_rate_hz = 0.0;
    double expected_g = 0.0;
    int has_sample_rate = 0;
    char req_names[HBME_MAX_VIBRATION_CHANNELS][64];
    const char *req_ptrs[HBME_MAX_VIBRATION_CHANNELS] = { NULL, NULL, NULL };
    uint32_t req_count = 0u;
    hbme_context_config_t cfg;
    hbme_context_t *ctx = NULL;
    hbme_loaded_signal_t loaded;
    hbme_vib_signal_t signal;
    hbme_accel_cal_check_t check;
    hbme_error_t err;
    char sha256[HBME_SHA256_HEX_SIZE];
    hbme_status_t st;
    uint32_t c;
    int i;
    int exit_code = 1;

    memset(&loaded, 0, sizeof(loaded));
    memset(&check, 0, sizeof(check));
    memset(sha256, 0, sizeof(sha256));

    for (i = 0; i < argc; ++i) {
        const char *arg = argv[i];
        if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            print_vib_usage(stdout);
            return 0;
        } else if (strcmp(arg, "--input") == 0 && i + 1 < argc) {
            input_path = argv[++i];
        } else if (strcmp(arg, "--sample-rate") == 0 && i + 1 < argc) {
            if (!hbme_cli_parse_double(argv[++i], &sample_rate_hz) || sample_rate_hz <= 0.0) {
                fprintf(stderr, "Error: --sample-rate must be a positive number\n");
                return 2;
            }
            has_sample_rate = 1;
        } else if (strcmp(arg, "--units") == 0 && i + 1 < argc) {
            units = argv[++i];
        } else if (strcmp(arg, "--channels") == 0 && i + 1 < argc) {
            if (!parse_channels_list(argv[++i], req_names, &req_count)) {
                fprintf(stderr, "Error: invalid --channels list\n");
                return 2;
            }
            for (c = 0u; c < req_count; ++c) {
                req_ptrs[c] = req_names[c];
            }
        } else if (strcmp(arg, "--time-column") == 0 && i + 1 < argc) {
            time_col = argv[++i];
        } else if (strcmp(arg, "--expected-g") == 0 && i + 1 < argc) {
            if (!hbme_cli_parse_double(argv[++i], &expected_g) || expected_g < 0.0) {
                fprintf(stderr, "Error: --expected-g must be a non-negative number\n");
                return 2;
            }
        } else if (strcmp(arg, "--json") == 0 && i + 1 < argc) {
            json_path = argv[++i];
        } else {
            fprintf(stderr, "Error: unknown or incomplete option '%s'\n", arg);
            return 2;
        }
    }

    if (input_path == NULL || !has_sample_rate || units == NULL) {
        fprintf(stderr, "Error: --input, --sample-rate, and --units are required\n");
        return 2;
    }

    hbme_context_config_init(&cfg);
    st = hbme_context_create(&cfg, &ctx, &err);
    if (st != HBME_OK) {
        fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
        goto cleanup;
    }

    st = hbme_io_read_vibration_csv(
        input_path, sample_rate_hz, units, time_col,
        (req_count > 0u) ? req_ptrs : NULL, req_count,
        cfg.max_signal_frames, &loaded, &err);
    if (st != HBME_OK) {
        fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
        goto cleanup;
    }

    st = hbme_io_sha256_file(input_path, sha256, &err);
    if (st != HBME_OK) {
        fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
        goto cleanup;
    }

    memset(&signal, 0, sizeof(signal));
    signal.struct_size = (uint32_t)sizeof(signal);
    signal.samples_m_s2 = loaded.samples_m_s2;
    signal.frame_count = loaded.frame_count;
    signal.channel_count = loaded.channel_count;
    signal.sample_rate_hz = loaded.sample_rate_hz;

    st = hbme_vib_check_static_gravity(ctx, &signal, expected_g, &check, &err);
    if (st != HBME_OK) {
        fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
        goto cleanup;
    }

    if (json_path != NULL) {
        FILE *fp = fopen(json_path, "w");
        if (fp == NULL) {
            fprintf(stderr, "Error: failed to open JSON output '%s'\n", json_path);
            goto cleanup;
        }
        st = hbme_io_write_accel_cal_json(fp, &check, input_path, sha256, &err);
        if (fclose(fp) != 0 && st == HBME_OK) {
            fprintf(stderr, "Error: failed to close JSON output '%s'\n", json_path);
            goto cleanup;
        }
    } else {
        st = hbme_io_write_accel_cal_json(stdout, &check, input_path, sha256, &err);
    }
    if (st != HBME_OK) {
        fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
        goto cleanup;
    }
    exit_code = 0;

cleanup:
    hbme_loaded_signal_destroy(&loaded);
    hbme_context_destroy(ctx);
    return exit_code;
}

int hbme_cli_cmd_vib(int argc, char **argv)
{
    const char *input_path = NULL;
    const char *manifest_path = NULL;
    const char *units = NULL;
    const char *time_col = "time_s";
    const char *json_path = NULL;
    const char *csv_path = NULL;
    double sample_rate_hz = 0.0;
    double full_scale_m_s2 = 0.0;
    int has_sample_rate = 0;
    double overlap = 0.5;
    int has_overlap = 0;
    int has_hop = 0;
    char req_names[HBME_MAX_VIBRATION_CHANNELS][64];
    const char *req_ptrs[HBME_MAX_VIBRATION_CHANNELS] = { NULL, NULL, NULL };
    uint32_t req_count = 0u;
    const char *out_ch_ptrs[HBME_MAX_VIBRATION_CHANNELS] = { NULL, NULL, NULL };
    hbme_vib_options_t options;
    hbme_context_config_t cfg;
    hbme_context_t *ctx = NULL;
    hbme_loaded_signal_t loaded;
    hbme_vib_signal_t signal;
    hbme_vib_result_t result;
    hbme_vib_quality_t quality;
    hbme_measurement_metadata_t metadata;
    int has_manifest = 0;
    hbme_vib_report_meta_t meta;
    hbme_error_t err;
    char sha256[HBME_SHA256_HEX_SIZE];
    hbme_status_t st;
    uint32_t c;
    int i;
    int exit_code = 1;

    memset(&loaded, 0, sizeof(loaded));
    memset(&result, 0, sizeof(result));
    memset(&quality, 0, sizeof(quality));
    memset(sha256, 0, sizeof(sha256));
    hbme_vib_options_init(&options);

    if (argc < 1) {
        print_vib_usage(stderr);
        return 2;
    }
    if (strcmp(argv[0], "--help") == 0 || strcmp(argv[0], "-h") == 0) {
        print_vib_usage(stdout);
        return 0;
    }
    if (strcmp(argv[0], "calibrate-check") == 0) {
        return cmd_vib_calibrate_check(argc - 1, argv + 1);
    }
    if (strcmp(argv[0], "analyze") != 0) {
        fprintf(stderr, "Error: unknown vibration subcommand '%s'\n", argv[0]);
        print_vib_usage(stderr);
        return 2;
    }

    for (i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            print_vib_usage(stdout);
            return 0;
        } else if (strcmp(arg, "--input") == 0 && i + 1 < argc) {
            input_path = argv[++i];
        } else if (strcmp(arg, "--manifest") == 0 && i + 1 < argc) {
            manifest_path = argv[++i];
        } else if (strcmp(arg, "--sample-rate") == 0 && i + 1 < argc) {
            if (!hbme_cli_parse_double(argv[++i], &sample_rate_hz) || sample_rate_hz <= 0.0) {
                fprintf(stderr, "Error: --sample-rate must be a positive number\n");
                return 2;
            }
            has_sample_rate = 1;
        } else if (strcmp(arg, "--units") == 0 && i + 1 < argc) {
            units = argv[++i];
        } else if (strcmp(arg, "--channels") == 0 && i + 1 < argc) {
            if (!parse_channels_list(argv[++i], req_names, &req_count)) {
                fprintf(stderr, "Error: invalid --channels list (expected 1..%u comma-separated names)\n",
                        HBME_MAX_VIBRATION_CHANNELS);
                return 2;
            }
            for (c = 0u; c < req_count; ++c) {
                req_ptrs[c] = req_names[c];
            }
        } else if (strcmp(arg, "--time-column") == 0 && i + 1 < argc) {
            time_col = argv[++i];
        } else if (strcmp(arg, "--segment-length") == 0 && i + 1 < argc) {
            if (!hbme_cli_parse_u32(argv[++i], &options.segment_length)) {
                fprintf(stderr, "Error: invalid --segment-length value\n");
                return 2;
            }
        } else if (strcmp(arg, "--overlap") == 0 && i + 1 < argc) {
            if (!hbme_cli_parse_double(argv[++i], &overlap) || overlap < 0.0 || overlap >= 1.0) {
                fprintf(stderr, "Error: --overlap must be in [0.0, 1.0)\n");
                return 2;
            }
            has_overlap = 1;
        } else if (strcmp(arg, "--hop-length") == 0 && i + 1 < argc) {
            if (!hbme_cli_parse_u32(argv[++i], &options.hop_length) || options.hop_length == 0u) {
                fprintf(stderr, "Error: --hop-length must be a positive integer\n");
                return 2;
            }
            has_hop = 1;
        } else if (strcmp(arg, "--window") == 0 && i + 1 < argc) {
            const char *w = argv[++i];
            if (strcmp(w, "hann") == 0) {
                options.window = HBME_WINDOW_HANN;
            } else if (strcmp(w, "hamming") == 0) {
                options.window = HBME_WINDOW_HAMMING;
            } else if (strcmp(w, "rectangular") == 0) {
                options.window = HBME_WINDOW_RECTANGULAR;
            } else {
                fprintf(stderr, "Error: unsupported --window '%s'\n", w);
                return 2;
            }
        } else if (strcmp(arg, "--detrend") == 0 && i + 1 < argc) {
            const char *d = argv[++i];
            if (strcmp(d, "none") == 0) {
                options.detrend = HBME_DETREND_NONE;
            } else if (strcmp(d, "mean") == 0) {
                options.detrend = HBME_DETREND_MEAN;
            } else if (strcmp(d, "linear") == 0) {
                options.detrend = HBME_DETREND_LINEAR;
            } else {
                fprintf(stderr, "Error: unsupported --detrend '%s'\n", d);
                return 2;
            }
        } else if (strcmp(arg, "--min-freq") == 0 && i + 1 < argc) {
            if (!hbme_cli_parse_double(argv[++i], &options.min_frequency_hz)) {
                fprintf(stderr, "Error: invalid --min-freq value\n");
                return 2;
            }
        } else if (strcmp(arg, "--max-freq") == 0 && i + 1 < argc) {
            if (!hbme_cli_parse_double(argv[++i], &options.max_frequency_hz)) {
                fprintf(stderr, "Error: invalid --max-freq value\n");
                return 2;
            }
        } else if (strcmp(arg, "--full-scale") == 0 && i + 1 < argc) {
            if (!hbme_cli_parse_double(argv[++i], &full_scale_m_s2) || full_scale_m_s2 < 0.0) {
                fprintf(stderr, "Error: --full-scale must be a non-negative number\n");
                return 2;
            }
        } else if (strcmp(arg, "--json") == 0 && i + 1 < argc) {
            json_path = argv[++i];
        } else if (strcmp(arg, "--csv") == 0 && i + 1 < argc) {
            csv_path = argv[++i];
        } else {
            fprintf(stderr, "Error: unknown or incomplete option '%s'\n", arg);
            print_vib_usage(stderr);
            return 2;
        }
    }

    if (input_path == NULL || !has_sample_rate || units == NULL) {
        fprintf(stderr, "Error: --input, --sample-rate, and --units are required\n");
        return 2;
    }

    if (!has_hop && has_overlap) {
        double hop_d = round((double)options.segment_length * (1.0 - overlap));
        if (hop_d < 1.0) {
            hop_d = 1.0;
        }
        if (hop_d > (double)options.segment_length) {
            hop_d = (double)options.segment_length;
        }
        options.hop_length = (uint32_t)hop_d;
    }

    hbme_context_config_init(&cfg);
    st = hbme_context_create(&cfg, &ctx, &err);
    if (st != HBME_OK) {
        fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
        goto cleanup;
    }

    st = hbme_io_read_vibration_csv(
        input_path,
        sample_rate_hz,
        units,
        time_col,
        (req_count > 0u) ? req_ptrs : NULL,
        req_count,
        cfg.max_signal_frames,
        &loaded,
        &err);
    if (st != HBME_OK) {
        fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
        goto cleanup;
    }

    st = hbme_io_sha256_file(input_path, sha256, &err);
    if (st != HBME_OK) {
        fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
        goto cleanup;
    }

    if (manifest_path != NULL) {
        st = hbme_io_read_manifest_json(manifest_path, &metadata, &err);
        if (st != HBME_OK) {
            fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
            goto cleanup;
        }
        if (metadata.modality != HBME_MODALITY_VIBRATION) {
            fprintf(stderr, "Error: manifest modality must be 'vibration'\n");
            goto cleanup;
        }
        if (metadata.sample_rate_hz > 0.0) {
            double rel = fabs(metadata.sample_rate_hz - sample_rate_hz) / sample_rate_hz;
            if (rel > 1e-6) {
                fprintf(stderr, "Error: manifest sample_rate_hz (%.6g) disagrees with --sample-rate (%.6g)\n",
                        metadata.sample_rate_hz, sample_rate_hz);
                goto cleanup;
            }
        } else {
            metadata.sample_rate_hz = sample_rate_hz;
        }
        (void)snprintf(metadata.input_sha256, sizeof(metadata.input_sha256), "%s", sha256);
        (void)snprintf(metadata.processing_config, sizeof(metadata.processing_config),
                       "seg=%u;hop=%u;win=%d;detrend=%d",
                       options.segment_length, options.hop_length,
                       (int)options.window, (int)options.detrend);
        st = hbme_metadata_validate(&metadata, &err);
        if (st != HBME_OK) {
            fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
            goto cleanup;
        }
        has_manifest = 1;
    }

    memset(&signal, 0, sizeof(signal));
    signal.struct_size = (uint32_t)sizeof(signal);
    signal.samples_m_s2 = loaded.samples_m_s2;
    signal.frame_count = loaded.frame_count;
    signal.channel_count = loaded.channel_count;
    signal.sample_rate_hz = loaded.sample_rate_hz;
    for (c = 0u; c < loaded.channel_count; ++c) {
        signal.channel_names[c] = loaded.channel_names[c];
        out_ch_ptrs[c] = loaded.channel_names[c];
    }

    st = hbme_vib_assess_quality(ctx, &signal, full_scale_m_s2, &quality, &err);
    if (st != HBME_OK) {
        fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
        goto cleanup;
    }

    st = hbme_vib_analyze(ctx, &signal, &options, &result, &err);
    if (st != HBME_OK) {
        fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
        goto cleanup;
    }

    memset(&meta, 0, sizeof(meta));
    meta.input_path = input_path;
    meta.input_sha256 = sha256;
    meta.source_units = loaded.source_units;
    meta.conversion_factor_to_m_s2 = loaded.conversion_factor_to_m_s2;
    meta.sample_rate_hz = loaded.sample_rate_hz;
    meta.channel_names = out_ch_ptrs;
    meta.options = &options;
    meta.metadata = has_manifest ? &metadata : NULL;
    meta.quality = &quality;

    if (json_path != NULL) {
        FILE *fp = fopen(json_path, "w");
        if (fp == NULL) {
            fprintf(stderr, "Error: failed to open JSON output '%s'\n", json_path);
            goto cleanup;
        }
        st = hbme_io_write_vib_json(fp, &result, &meta, &err);
        if (fclose(fp) != 0 && st == HBME_OK) {
            fprintf(stderr, "Error: failed to close JSON output '%s'\n", json_path);
            goto cleanup;
        }
        if (st != HBME_OK) {
            fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
            goto cleanup;
        }
    }

    if (csv_path != NULL) {
        FILE *fp = fopen(csv_path, "w");
        if (fp == NULL) {
            fprintf(stderr, "Error: failed to open CSV output '%s'\n", csv_path);
            goto cleanup;
        }
        st = hbme_io_write_vib_csv(fp, &result, out_ch_ptrs, &err);
        if (fclose(fp) != 0 && st == HBME_OK) {
            fprintf(stderr, "Error: failed to close CSV output '%s'\n", csv_path);
            goto cleanup;
        }
        if (st != HBME_OK) {
            fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
            goto cleanup;
        }
    }

    if (json_path == NULL && csv_path == NULL) {
        st = hbme_io_write_vib_json(stdout, &result, &meta, &err);
        if (st != HBME_OK) {
            fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
            goto cleanup;
        }
    }

    exit_code = 0;

cleanup:
    hbme_vib_result_destroy(&result);
    hbme_loaded_signal_destroy(&loaded);
    hbme_context_destroy(ctx);
    return exit_code;
}
