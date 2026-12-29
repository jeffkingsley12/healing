#include "cli/cli_internal.h"
#include "hbme/hbme.h"
#include "hbme/hbme_synth.h"
#include "io/io.h"

#include <stdio.h>
#include <string.h>

static void print_synth_usage(FILE *stream)
{
    fputs(
        "Usage:\n"
        "  hbme synth sound     <source> [options]\n"
        "  hbme synth vibration <source> [options]\n"
        "\n"
        "Frequency source (choose exactly one):\n"
        "  --freq-hz <Hz>                 Direct temporal frequency in Hz\n"
        "  --from-vib-report <vib.json>   Use dominant_frequency_hz from vibration JSON report\n"
        "  --from-fp-report <fp.json>     Map median cycles/mm from fingerprint JSON report\n"
        "    --scan-velocity-mm-s <v>     REQUIRED with --from-fp-report (f_Hz = f_cyc_mm * v)\n"
        "\n"
        "Relaxation / ambient presets (stereo WAV, gentle fades, warm harmonics):\n"
        "  --preset <name>                warm-bowl | breath-pad | pink-rain | binaural | tanpura-drone\n"
        "\n"
        "Options:\n"
        "  --wav <path>                   Write 16-bit mono/stereo PCM WAV file\n"
        "  --csv <path>                   Write normalized drive CSV\n"
        "  --json <path>                  Write synthesis provenance JSON report\n"
        "  --duration <s>                 Duration in [0.05, 60.0] s (default: 3.0; 10.0 w/ preset)\n"
        "  --sample-rate <Hz>             Sample rate (default: 48000 sound, 4000 vibration)\n"
        "  --channels <1|2>               1 = mono, 2 = stereo\n"
        "  --amplitude <0..0.8>           Normalized peak amplitude (default: 0.5, max: 0.8)\n"
        "  --fade-ms <ms>                 Raised-cosine fade in/out >= 5.0 ms\n"
        "  --waveform <type>              sine | smooth-pulse | warm-bowl | breath-pad | pink-rain | binaural | tanpura-drone\n"
        "  --pulse-rate <Hz>              Optional AM pulse envelope rate (default: 0)\n"
        "  --beat-hz <Hz>                 Stereo shimmer / binaural beat Hz in [0, 40]\n"
        "  --breath-rate <Hz>             Slow breathing swell rate Hz in [0, 1.0]\n"
        "  --noise-mix <0..1>             Warm pink-noise air bed ratio in [0, 1]\n",
        stream);
}

static int parse_waveform_name(const char *w, hbme_waveform_type_t *out)
{
    if (strcmp(w, "sine") == 0) {
        *out = HBME_WAVE_SINE;
    } else if (strcmp(w, "smooth-pulse") == 0) {
        *out = HBME_WAVE_SMOOTH_PULSE;
    } else if (strcmp(w, "warm-bowl") == 0) {
        *out = HBME_WAVE_WARM_BOWL;
    } else if (strcmp(w, "breath-pad") == 0) {
        *out = HBME_WAVE_BREATH_PAD;
    } else if (strcmp(w, "pink-rain") == 0) {
        *out = HBME_WAVE_PINK_RAIN;
    } else if (strcmp(w, "binaural") == 0) {
        *out = HBME_WAVE_BINAURAL;
    } else if (strcmp(w, "tanpura-drone") == 0) {
        *out = HBME_WAVE_TANPURA;
    } else {
        return 0;
    }
    return 1;
}

int hbme_cli_cmd_synth(int argc, char **argv)
{
    hbme_synth_mode_t mode;
    hbme_synth_config_t cfg;
    hbme_context_config_t ctx_cfg;
    hbme_context_t *ctx = NULL;
    hbme_synth_result_t result;
    hbme_synth_report_meta_t meta;
    hbme_error_t err;
    hbme_status_t st;
    int has_direct = 0;
    int has_vib = 0;
    int has_fp = 0;
    int has_velocity = 0;
    int has_duration = 0;
    int has_preset = 0;
    double direct_hz = 0.0;
    double scan_vel = 0.0;
    double spatial_cyc_mm = 0.0;
    const char *vib_report = NULL;
    const char *fp_report = NULL;
    const char *wav_path = NULL;
    const char *csv_path = NULL;
    const char *json_path = NULL;
    const char *source_type = "direct_hz";
    const char *source_path = NULL;
    int i;
    int exit_code = 1;

    memset(&result, 0, sizeof(result));
    memset(&meta, 0, sizeof(meta));

    if (argc < 1) {
        print_synth_usage(stderr);
        return 2;
    }
    if (strcmp(argv[0], "--help") == 0 || strcmp(argv[0], "-h") == 0) {
        print_synth_usage(stdout);
        return 0;
    }
    if (strcmp(argv[0], "sound") == 0) {
        mode = HBME_SYNTH_MODE_SOUND;
    } else if (strcmp(argv[0], "vibration") == 0) {
        mode = HBME_SYNTH_MODE_VIBRATION;
    } else {
        fprintf(stderr, "Error: unknown synth mode '%s' (expected 'sound' or 'vibration')\n", argv[0]);
        print_synth_usage(stderr);
        return 2;
    }

    hbme_synth_config_init(&cfg, mode);

    /* First pass: apply --preset before explicit overrides so flag order never matters. */
    for (i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--preset") == 0 && i + 1 < argc) {
            hbme_waveform_type_t preset;
            if (!parse_waveform_name(argv[++i], &preset)) {
                fprintf(stderr, "Error: unsupported --preset '%s'\n", argv[i]);
                return 2;
            }
            hbme_synth_apply_preset(&cfg, preset);
            has_preset = 1;
        }
    }

    for (i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            print_synth_usage(stdout);
            return 0;
        } else if (strcmp(arg, "--preset") == 0 && i + 1 < argc) {
            ++i; /* Already applied in first pass. */
        } else if (strcmp(arg, "--freq-hz") == 0 && i + 1 < argc) {
            if (!hbme_cli_parse_double(argv[++i], &direct_hz)) {
                fprintf(stderr, "Error: invalid --freq-hz value\n");
                return 2;
            }
            has_direct = 1;
        } else if (strcmp(arg, "--from-vib-report") == 0 && i + 1 < argc) {
            vib_report = argv[++i];
            has_vib = 1;
        } else if (strcmp(arg, "--from-fp-report") == 0 && i + 1 < argc) {
            fp_report = argv[++i];
            has_fp = 1;
        } else if (strcmp(arg, "--scan-velocity-mm-s") == 0 && i + 1 < argc) {
            if (!hbme_cli_parse_double(argv[++i], &scan_vel)) {
                fprintf(stderr, "Error: invalid --scan-velocity-mm-s value\n");
                return 2;
            }
            has_velocity = 1;
        } else if (strcmp(arg, "--wav") == 0 && i + 1 < argc) {
            wav_path = argv[++i];
        } else if (strcmp(arg, "--csv") == 0 && i + 1 < argc) {
            csv_path = argv[++i];
        } else if (strcmp(arg, "--json") == 0 && i + 1 < argc) {
            json_path = argv[++i];
        } else if (strcmp(arg, "--duration") == 0 && i + 1 < argc) {
            if (!hbme_cli_parse_double(argv[++i], &cfg.duration_s)) {
                fprintf(stderr, "Error: invalid --duration value\n");
                return 2;
            }
            has_duration = 1;
        } else if (strcmp(arg, "--sample-rate") == 0 && i + 1 < argc) {
            if (!hbme_cli_parse_double(argv[++i], &cfg.sample_rate_hz)) {
                fprintf(stderr, "Error: invalid --sample-rate value\n");
                return 2;
            }
        } else if (strcmp(arg, "--channels") == 0 && i + 1 < argc) {
            if (!hbme_cli_parse_u32(argv[++i], &cfg.channel_count)) {
                fprintf(stderr, "Error: invalid --channels value (expected 1 or 2)\n");
                return 2;
            }
        } else if (strcmp(arg, "--amplitude") == 0 && i + 1 < argc) {
            if (!hbme_cli_parse_double(argv[++i], &cfg.amplitude)) {
                fprintf(stderr, "Error: invalid --amplitude value\n");
                return 2;
            }
        } else if (strcmp(arg, "--fade-ms") == 0 && i + 1 < argc) {
            if (!hbme_cli_parse_double(argv[++i], &cfg.fade_ms)) {
                fprintf(stderr, "Error: invalid --fade-ms value\n");
                return 2;
            }
        } else if (strcmp(arg, "--pulse-rate") == 0 && i + 1 < argc) {
            if (!hbme_cli_parse_double(argv[++i], &cfg.pulse_rate_hz)) {
                fprintf(stderr, "Error: invalid --pulse-rate value\n");
                return 2;
            }
        } else if (strcmp(arg, "--beat-hz") == 0 && i + 1 < argc) {
            if (!hbme_cli_parse_double(argv[++i], &cfg.beat_hz)) {
                fprintf(stderr, "Error: invalid --beat-hz value\n");
                return 2;
            }
        } else if (strcmp(arg, "--breath-rate") == 0 && i + 1 < argc) {
            if (!hbme_cli_parse_double(argv[++i], &cfg.breath_rate_hz)) {
                fprintf(stderr, "Error: invalid --breath-rate value\n");
                return 2;
            }
        } else if (strcmp(arg, "--noise-mix") == 0 && i + 1 < argc) {
            if (!hbme_cli_parse_double(argv[++i], &cfg.noise_mix)) {
                fprintf(stderr, "Error: invalid --noise-mix value\n");
                return 2;
            }
        } else if (strcmp(arg, "--waveform") == 0 && i + 1 < argc) {
            if (!parse_waveform_name(argv[++i], &cfg.waveform)) {
                fprintf(stderr, "Error: unsupported --waveform '%s'\n", argv[i]);
                return 2;
            }
        } else {
            fprintf(stderr, "Error: unknown or incomplete option '%s'\n", arg);
            print_synth_usage(stderr);
            return 2;
        }
    }

    if (has_preset && !has_duration) {
        cfg.duration_s = 10.0;
    }

    if ((has_direct + has_vib + has_fp) != 1) {
        fprintf(stderr, "Error: specify exactly one of --freq-hz, --from-vib-report, or --from-fp-report\n");
        return 2;
    }

    if (has_direct) {
        cfg.frequency_hz = direct_hz;
        source_type = "direct_hz";
    } else if (has_vib) {
        char unit[32];
        st = hbme_io_extract_report_metric(vib_report, "vib_peak_hz", &cfg.frequency_hz, unit, &err);
        if (st != HBME_OK) {
            fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
            return 1;
        }
        source_type = "vibration_report";
        source_path = vib_report;
    } else {
        char unit[32];
        if (!has_velocity || scan_vel <= 0.0) {
            fprintf(stderr,
                    "Error: --from-fp-report requires positive --scan-velocity-mm-s because spatial "
                    "frequency (cycles/mm) cannot be treated directly as temporal frequency (Hz).\n");
            return 2;
        }
        st = hbme_io_extract_report_metric(fp_report, "fp_freq_mm", &spatial_cyc_mm, unit, &err);
        if (st != HBME_OK) {
            fprintf(stderr, "Error [%s]: %s (ensure the fingerprint report had known PPI scale)\n",
                    hbme_status_string(st), err.message);
            return 1;
        }
        st = hbme_synth_spatial_to_temporal_hz(spatial_cyc_mm, scan_vel, &cfg.frequency_hz, &err);
        if (st != HBME_OK) {
            fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
            return 1;
        }
        source_type = "fingerprint_report";
        source_path = fp_report;
    }

    hbme_context_config_init(&ctx_cfg);
    st = hbme_context_create(&ctx_cfg, &ctx, &err);
    if (st != HBME_OK) {
        fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
        goto cleanup;
    }

    st = hbme_synth_generate(ctx, &cfg, &result, &err);
    if (st != HBME_OK) {
        fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
        goto cleanup;
    }

    if (wav_path != NULL) {
        st = hbme_io_write_wav_pcm16(wav_path, &result, &err);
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
        st = hbme_io_write_synth_csv(fp, &result, &err);
        if (fclose(fp) != 0 && st == HBME_OK) {
            fprintf(stderr, "Error: failed to close CSV output '%s'\n", csv_path);
            goto cleanup;
        }
        if (st != HBME_OK) {
            fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
            goto cleanup;
        }
    }

    meta.source_type = source_type;
    meta.source_report_path = source_path;
    meta.spatial_cycles_per_mm = spatial_cyc_mm;
    meta.scan_velocity_mm_s = has_velocity ? scan_vel : 0.0;
    meta.wav_path = wav_path;
    meta.csv_path = csv_path;
    meta.config = &cfg;

    if (json_path != NULL) {
        FILE *fp = fopen(json_path, "w");
        if (fp == NULL) {
            fprintf(stderr, "Error: failed to open JSON output '%s'\n", json_path);
            goto cleanup;
        }
        st = hbme_io_write_synth_json(fp, &result, &meta, &err);
        if (fclose(fp) != 0 && st == HBME_OK) {
            fprintf(stderr, "Error: failed to close JSON output '%s'\n", json_path);
            goto cleanup;
        }
    } else {
        st = hbme_io_write_synth_json(stdout, &result, &meta, &err);
    }
    if (st != HBME_OK) {
        fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
        goto cleanup;
    }

    exit_code = 0;

cleanup:
    hbme_synth_result_destroy(&result);
    hbme_context_destroy(ctx);
    return exit_code;
}
