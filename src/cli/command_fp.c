#include "cli/cli_internal.h"
#include "hbme/hbme.h"
#include "io/io.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void print_fp_usage(FILE *stream)
{
    fputs(
        "Usage: hbme fingerprint analyze --input <file.png|file.pgm> [options]\n"
        "\n"
        "Options:\n"
        "  --input <path>             Input PNG or PGM grayscale image (required)\n"
        "  --ppi-x <val>              Horizontal scanner resolution in PPI (must pair with --ppi-y)\n"
        "  --ppi-y <val>              Vertical scanner resolution in PPI (must pair with --ppi-x)\n"
        "  --patch-size <px>          Square patch size in pixels (default: 64, min: 32)\n"
        "  --patch-step <px>          Patch stride in pixels (default: 32)\n"
        "  --min-freq <cyc/px>        Minimum ridge frequency in cycles/pixel (0 = auto)\n"
        "  --max-freq <cyc/px>        Maximum ridge frequency in cycles/pixel (0 = auto)\n"
        "  --no-normalize             Disable local contrast normalization\n"
        "  --no-reject-low-contrast   Do not reject low-contrast/blank patches\n"
        "  --manifest <path>          Sidecar JSON measurement metadata manifest\n"
        "  --json <path>              Write JSON report to file\n"
        "  --csv <path>               Write per-patch CSV report to file\n",
        stream);
}

int hbme_cli_cmd_fp(int argc, char **argv)
{
    const char *input_path = NULL;
    const char *manifest_path = NULL;
    const char *json_path = NULL;
    const char *csv_path = NULL;
    int has_ppi_x = 0;
    int has_ppi_y = 0;
    double cli_ppi_x = 0.0;
    double cli_ppi_y = 0.0;
    hbme_fp_options_t options;
    hbme_context_config_t cfg;
    hbme_context_t *ctx = NULL;
    hbme_loaded_image_t loaded;
    hbme_gray8_image_t img;
    hbme_fp_result_t result;
    hbme_fp_quality_t quality;
    hbme_measurement_metadata_t metadata;
    int has_manifest = 0;
    hbme_error_t err;
    char sha256[HBME_SHA256_HEX_SIZE];
    const char *scale_source = "unknown";
    hbme_fp_report_meta_t meta;
    hbme_status_t st;
    int i;
    int exit_code = 1;

    memset(&loaded, 0, sizeof(loaded));
    memset(&result, 0, sizeof(result));
    memset(sha256, 0, sizeof(sha256));
    hbme_fp_options_init(&options);

    if (argc < 1) {
        print_fp_usage(stderr);
        return 2;
    }
    if (strcmp(argv[0], "--help") == 0 || strcmp(argv[0], "-h") == 0) {
        print_fp_usage(stdout);
        return 0;
    }
    if (strcmp(argv[0], "analyze") != 0) {
        fprintf(stderr, "Error: unknown fingerprint subcommand '%s'\n", argv[0]);
        print_fp_usage(stderr);
        return 2;
    }

    for (i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            print_fp_usage(stdout);
            return 0;
        } else if (strcmp(arg, "--input") == 0 && i + 1 < argc) {
            input_path = argv[++i];
        } else if (strcmp(arg, "--manifest") == 0 && i + 1 < argc) {
            manifest_path = argv[++i];
        } else if (strcmp(arg, "--json") == 0 && i + 1 < argc) {
            json_path = argv[++i];
        } else if (strcmp(arg, "--csv") == 0 && i + 1 < argc) {
            csv_path = argv[++i];
        } else if (strcmp(arg, "--ppi-x") == 0 && i + 1 < argc) {
            if (!hbme_cli_parse_double(argv[++i], &cli_ppi_x) || cli_ppi_x <= 0.0) {
                fprintf(stderr, "Error: --ppi-x must be a positive number\n");
                return 2;
            }
            has_ppi_x = 1;
        } else if (strcmp(arg, "--ppi-y") == 0 && i + 1 < argc) {
            if (!hbme_cli_parse_double(argv[++i], &cli_ppi_y) || cli_ppi_y <= 0.0) {
                fprintf(stderr, "Error: --ppi-y must be a positive number\n");
                return 2;
            }
            has_ppi_y = 1;
        } else if (strcmp(arg, "--patch-size") == 0 && i + 1 < argc) {
            if (!hbme_cli_parse_u32(argv[++i], &options.patch_size_px)) {
                fprintf(stderr, "Error: invalid --patch-size value\n");
                return 2;
            }
        } else if (strcmp(arg, "--patch-step") == 0 && i + 1 < argc) {
            if (!hbme_cli_parse_u32(argv[++i], &options.patch_step_px)) {
                fprintf(stderr, "Error: invalid --patch-step value\n");
                return 2;
            }
        } else if (strcmp(arg, "--min-freq") == 0 && i + 1 < argc) {
            if (!hbme_cli_parse_double(argv[++i], &options.min_ridge_cycles_per_px)) {
                fprintf(stderr, "Error: invalid --min-freq value\n");
                return 2;
            }
        } else if (strcmp(arg, "--max-freq") == 0 && i + 1 < argc) {
            if (!hbme_cli_parse_double(argv[++i], &options.max_ridge_cycles_per_px)) {
                fprintf(stderr, "Error: invalid --max-freq value\n");
                return 2;
            }
        } else if (strcmp(arg, "--no-normalize") == 0) {
            options.local_contrast_normalization = 0u;
        } else if (strcmp(arg, "--no-reject-low-contrast") == 0) {
            options.reject_low_contrast_patches = 0u;
        } else {
            fprintf(stderr, "Error: unknown or incomplete option '%s'\n", arg);
            print_fp_usage(stderr);
            return 2;
        }
    }

    if (input_path == NULL) {
        fprintf(stderr, "Error: --input is required\n");
        return 2;
    }
    if (has_ppi_x != has_ppi_y) {
        fprintf(stderr, "Error: specify both --ppi-x and --ppi-y together, or neither\n");
        return 2;
    }

    hbme_context_config_init(&cfg);
    st = hbme_context_create(&cfg, &ctx, &err);
    if (st != HBME_OK) {
        fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
        goto cleanup;
    }

    st = hbme_io_read_image_auto(input_path, cfg.max_image_pixels, &loaded, &err);
    if (st != HBME_OK) {
        fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
        goto cleanup;
    }

    st = hbme_io_sha256_file(input_path, sha256, &err);
    if (st != HBME_OK) {
        fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
        goto cleanup;
    }

    memset(&img, 0, sizeof(img));
    img.struct_size = (uint32_t)sizeof(img);
    img.pixels = loaded.pixels;
    img.width = loaded.width;
    img.height = loaded.height;
    img.stride_bytes = loaded.stride_bytes;

    if (has_ppi_x && has_ppi_y) {
        img.ppi_x = cli_ppi_x;
        img.ppi_y = cli_ppi_y;
        scale_source = "cli";
    } else if (loaded.embedded_ppi_x > 0.0 && loaded.embedded_ppi_y > 0.0) {
        img.ppi_x = loaded.embedded_ppi_x;
        img.ppi_y = loaded.embedded_ppi_y;
        scale_source = "png_pHYs";
    } else {
        img.ppi_x = 0.0;
        img.ppi_y = 0.0;
        scale_source = "unknown";
    }

    if (manifest_path != NULL) {
        st = hbme_io_read_manifest_json(manifest_path, &metadata, &err);
        if (st != HBME_OK) {
            fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
            goto cleanup;
        }
        if (metadata.modality != HBME_MODALITY_FINGERPRINT) {
            fprintf(stderr, "Error: manifest modality must be 'fingerprint'\n");
            goto cleanup;
        }
        (void)snprintf(metadata.input_sha256, sizeof(metadata.input_sha256), "%s", sha256);
        (void)snprintf(metadata.processing_config, sizeof(metadata.processing_config),
                       "patch_size=%u;patch_step=%u;norm=%u;reject_low=%u",
                       options.patch_size_px, options.patch_step_px,
                       options.local_contrast_normalization,
                       options.reject_low_contrast_patches);
        if (metadata.ppi_x > 0.0 && metadata.ppi_y > 0.0 &&
            img.ppi_x > 0.0 && img.ppi_y > 0.0) {
            double rx = (metadata.ppi_x - img.ppi_x) / img.ppi_x;
            double ry = (metadata.ppi_y - img.ppi_y) / img.ppi_y;
            if (rx < 0.0) rx = -rx;
            if (ry < 0.0) ry = -ry;
            if (rx > 0.01 || ry > 0.01) {
                fprintf(stderr, "Error: manifest PPI (%.2f, %.2f) disagrees with image PPI (%.2f, %.2f)\n",
                        metadata.ppi_x, metadata.ppi_y, img.ppi_x, img.ppi_y);
                goto cleanup;
            }
        } else if (metadata.ppi_x > 0.0 && metadata.ppi_y > 0.0 && img.ppi_x == 0.0) {
            img.ppi_x = metadata.ppi_x;
            img.ppi_y = metadata.ppi_y;
            scale_source = "manifest";
        } else if (img.ppi_x > 0.0 && img.ppi_y > 0.0) {
            metadata.ppi_x = img.ppi_x;
            metadata.ppi_y = img.ppi_y;
        }
        st = hbme_metadata_validate(&metadata, &err);
        if (st != HBME_OK) {
            fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
            goto cleanup;
        }
        has_manifest = 1;
    }

    st = hbme_fp_assess_quality(ctx, &img, &quality, &err);
    if (st != HBME_OK) {
        fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
        goto cleanup;
    }

    st = hbme_fp_analyze(ctx, &img, &options, &result, &err);
    if (st != HBME_OK) {
        fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
        goto cleanup;
    }

    memset(&meta, 0, sizeof(meta));
    meta.input_path = input_path;
    meta.input_format = loaded.format_name;
    meta.input_sha256 = sha256;
    meta.scale_source = scale_source;
    meta.ppi_x = img.ppi_x;
    meta.ppi_y = img.ppi_y;
    meta.options = &options;
    meta.metadata = has_manifest ? &metadata : NULL;
    meta.quality = &quality;

    if (json_path != NULL) {
        FILE *fp = fopen(json_path, "w");
        if (fp == NULL) {
            fprintf(stderr, "Error: failed to open JSON output '%s'\n", json_path);
            goto cleanup;
        }
        st = hbme_io_write_fp_json(fp, &result, &meta, &err);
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
        st = hbme_io_write_fp_csv(fp, &result, &err);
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
        st = hbme_io_write_fp_json(stdout, &result, &meta, &err);
        if (st != HBME_OK) {
            fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
            goto cleanup;
        }
    }

    exit_code = 0;

cleanup:
    hbme_fp_result_destroy(&result);
    hbme_loaded_image_destroy(&loaded);
    hbme_context_destroy(ctx);
    return exit_code;
}
