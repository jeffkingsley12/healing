#include "cli/cli_internal.h"
#include "hbme/hbme.h"
#include "io/io.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void print_exp_usage(FILE *stream)
{
    fputs(
        "Usage:\n"
        "  hbme experiment repeatability --metric <name> --inputs <r1.json,r2.json,...> [--json <out.json>]\n"
        "  hbme experiment compare --x-reports <f1.json,...> --x-metric <fp_freq_mm|fp_freq_px>\n"
        "                          --y-reports <v1.json,...> --y-metric <vib_peak_hz|vib_rms>\n"
        "                          [--json <out.json>]\n"
        "\n"
        "Supported metrics: fp_freq_mm, fp_freq_px, vib_peak_hz, vib_rms\n",
        stream);
}

static char **split_path_list(const char *csv, size_t *out_count)
{
    size_t count = 1u;
    const char *p = csv;
    char **list;
    size_t idx = 0u;

    if (csv == NULL || csv[0] == '\0') {
        return NULL;
    }
    while (*p != '\0') {
        if (*p == ',') {
            count += 1u;
        }
        ++p;
    }
    list = (char **)calloc(count, sizeof(*list));
    if (list == NULL) {
        return NULL;
    }
    p = csv;
    for (;;) {
        const char *comma = strchr(p, ',');
        size_t len = (comma != NULL) ? (size_t)(comma - p) : strlen(p);
        if (len == 0u) {
            size_t j;
            for (j = 0u; j < idx; ++j) free(list[j]);
            free(list);
            return NULL;
        }
        list[idx] = (char *)malloc(len + 1u);
        if (list[idx] == NULL) {
            size_t j;
            for (j = 0u; j < idx; ++j) free(list[j]);
            free(list);
            return NULL;
        }
        memcpy(list[idx], p, len);
        list[idx][len] = '\0';
        idx += 1u;
        if (comma == NULL) {
            break;
        }
        p = comma + 1;
    }
    *out_count = idx;
    return list;
}

static void free_path_list(char **list, size_t count)
{
    size_t i;
    if (list == NULL) {
        return;
    }
    for (i = 0u; i < count; ++i) {
        free(list[i]);
    }
    free(list);
}

static int cmd_repeatability(int argc, char **argv)
{
    const char *metric = NULL;
    const char *inputs_arg = NULL;
    const char *json_path = NULL;
    char **paths = NULL;
    size_t count = 0u;
    double *values = NULL;
    char unit[32];
    hbme_repeatability_result_t rep;
    hbme_error_t err;
    hbme_status_t st;
    size_t i;
    int exit_code = 1;

    memset(unit, 0, sizeof(unit));
    for (i = 0u; i < (size_t)argc; ++i) {
        const char *arg = argv[i];
        if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            print_exp_usage(stdout);
            return 0;
        } else if (strcmp(arg, "--metric") == 0 && i + 1u < (size_t)argc) {
            metric = argv[++i];
        } else if (strcmp(arg, "--inputs") == 0 && i + 1u < (size_t)argc) {
            inputs_arg = argv[++i];
        } else if (strcmp(arg, "--json") == 0 && i + 1u < (size_t)argc) {
            json_path = argv[++i];
        } else {
            fprintf(stderr, "Error: unknown or incomplete option '%s'\n", arg);
            return 2;
        }
    }
    if (metric == NULL || inputs_arg == NULL) {
        fprintf(stderr, "Error: --metric and --inputs are required\n");
        return 2;
    }
    paths = split_path_list(inputs_arg, &count);
    if (paths == NULL || count < 2u) {
        fprintf(stderr, "Error: --inputs requires at least 2 comma-separated report JSON files\n");
        free_path_list(paths, count);
        return 2;
    }
    values = (double *)calloc(count, sizeof(*values));
    if (values == NULL) {
        fprintf(stderr, "Error: out of memory\n");
        goto cleanup;
    }
    for (i = 0u; i < count; ++i) {
        char cur_unit[32];
        st = hbme_io_extract_report_metric(paths[i], metric, &values[i], cur_unit, &err);
        if (st != HBME_OK) {
            fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
            goto cleanup;
        }
        if (i == 0u) {
            (void)snprintf(unit, sizeof(unit), "%s", cur_unit);
        }
    }

    st = hbme_experiment_repeatability(values, count, unit, &rep, &err);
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
        st = hbme_io_write_repeatability_json(fp, &rep, metric, &err);
        if (fclose(fp) != 0 && st == HBME_OK) {
            fprintf(stderr, "Error: failed to close JSON output '%s'\n", json_path);
            goto cleanup;
        }
    } else {
        st = hbme_io_write_repeatability_json(stdout, &rep, metric, &err);
    }
    if (st != HBME_OK) {
        fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
        goto cleanup;
    }
    exit_code = 0;

cleanup:
    free(values);
    free_path_list(paths, count);
    return exit_code;
}

static int cmd_compare(int argc, char **argv)
{
    const char *x_arg = NULL;
    const char *y_arg = NULL;
    const char *x_metric = NULL;
    const char *y_metric = NULL;
    const char *json_path = NULL;
    char **x_paths = NULL;
    char **y_paths = NULL;
    size_t x_count = 0u;
    size_t y_count = 0u;
    double *x_vals = NULL;
    double *y_vals = NULL;
    char x_unit[32];
    char y_unit[32];
    hbme_crossmodal_result_t cmp;
    hbme_error_t err;
    hbme_status_t st;
    size_t i;
    int exit_code = 1;

    memset(x_unit, 0, sizeof(x_unit));
    memset(y_unit, 0, sizeof(y_unit));
    for (i = 0u; i < (size_t)argc; ++i) {
        const char *arg = argv[i];
        if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            print_exp_usage(stdout);
            return 0;
        } else if (strcmp(arg, "--x-reports") == 0 && i + 1u < (size_t)argc) {
            x_arg = argv[++i];
        } else if (strcmp(arg, "--y-reports") == 0 && i + 1u < (size_t)argc) {
            y_arg = argv[++i];
        } else if (strcmp(arg, "--x-metric") == 0 && i + 1u < (size_t)argc) {
            x_metric = argv[++i];
        } else if (strcmp(arg, "--y-metric") == 0 && i + 1u < (size_t)argc) {
            y_metric = argv[++i];
        } else if (strcmp(arg, "--json") == 0 && i + 1u < (size_t)argc) {
            json_path = argv[++i];
        } else {
            fprintf(stderr, "Error: unknown or incomplete option '%s'\n", arg);
            return 2;
        }
    }
    if (x_arg == NULL || y_arg == NULL || x_metric == NULL || y_metric == NULL) {
        fprintf(stderr, "Error: --x-reports, --x-metric, --y-reports, and --y-metric are required\n");
        return 2;
    }

    x_paths = split_path_list(x_arg, &x_count);
    y_paths = split_path_list(y_arg, &y_count);
    if (x_paths == NULL || y_paths == NULL || x_count != y_count || x_count < 3u) {
        fprintf(stderr, "Error: --x-reports and --y-reports must have equal length (>= 3 pairs)\n");
        free_path_list(x_paths, x_count);
        free_path_list(y_paths, y_count);
        return 2;
    }
    x_vals = (double *)calloc(x_count, sizeof(*x_vals));
    y_vals = (double *)calloc(y_count, sizeof(*y_vals));
    if (x_vals == NULL || y_vals == NULL) {
        fprintf(stderr, "Error: out of memory\n");
        goto cleanup;
    }

    for (i = 0u; i < x_count; ++i) {
        char u[32];
        st = hbme_io_extract_report_metric(x_paths[i], x_metric, &x_vals[i], u, &err);
        if (st != HBME_OK) {
            fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
            goto cleanup;
        }
        if (i == 0u) (void)snprintf(x_unit, sizeof(x_unit), "%s", u);

        st = hbme_io_extract_report_metric(y_paths[i], y_metric, &y_vals[i], u, &err);
        if (st != HBME_OK) {
            fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
            goto cleanup;
        }
        if (i == 0u) (void)snprintf(y_unit, sizeof(y_unit), "%s", u);
    }

    st = hbme_experiment_compare_modalities(
        x_vals, x_metric, x_unit,
        y_vals, y_metric, y_unit,
        x_count, &cmp, &err);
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
        st = hbme_io_write_crossmodal_json(fp, &cmp, &err);
        if (fclose(fp) != 0 && st == HBME_OK) {
            fprintf(stderr, "Error: failed to close JSON output '%s'\n", json_path);
            goto cleanup;
        }
    } else {
        st = hbme_io_write_crossmodal_json(stdout, &cmp, &err);
    }
    if (st != HBME_OK) {
        fprintf(stderr, "Error [%s]: %s\n", hbme_status_string(st), err.message);
        goto cleanup;
    }
    exit_code = 0;

cleanup:
    free(y_vals);
    free(x_vals);
    free_path_list(y_paths, y_count);
    free_path_list(x_paths, x_count);
    return exit_code;
}

int hbme_cli_cmd_exp(int argc, char **argv)
{
    if (argc < 1) {
        print_exp_usage(stderr);
        return 2;
    }
    if (strcmp(argv[0], "--help") == 0 || strcmp(argv[0], "-h") == 0) {
        print_exp_usage(stdout);
        return 0;
    }
    if (strcmp(argv[0], "repeatability") == 0) {
        return cmd_repeatability(argc - 1, argv + 1);
    }
    if (strcmp(argv[0], "compare") == 0) {
        return cmd_compare(argc - 1, argv + 1);
    }
    fprintf(stderr, "Error: unknown experiment subcommand '%s'\n", argv[0]);
    print_exp_usage(stderr);
    return 2;
}
