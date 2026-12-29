#include "cli/cli_internal.h"
#include "hbme/hbme.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int hbme_cli_parse_double(const char *s, double *out)
{
    char *endptr = NULL;
    double val;

    if (s == NULL || s[0] == '\0' || out == NULL) {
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

int hbme_cli_parse_u32(const char *s, uint32_t *out)
{
    char *endptr = NULL;
    unsigned long val;

    if (s == NULL || s[0] == '\0' || s[0] == '-' || s[0] == '+' || out == NULL) {
        return 0;
    }
    errno = 0;
    val = strtoul(s, &endptr, 10);
    if (errno != 0 || endptr == s || *endptr != '\0' || val > (unsigned long)UINT32_MAX) {
        return 0;
    }
    *out = (uint32_t)val;
    return 1;
}

static void print_usage(FILE *stream)
{
    fprintf(stream,
        "HBME - Human Biofrequency Mapping Engine v%s\n"
        "\n"
        "Usage:\n"
        "  hbme info\n"
        "  hbme fingerprint analyze [options]\n"
        "  hbme vibration analyze [options]\n"
        "  hbme vibration calibrate-check [options]\n"
        "  hbme experiment repeatability [options]\n"
        "  hbme experiment compare [options]\n"
        "  hbme synth sound [options]\n"
        "  hbme synth vibration [options]\n"
        "  hbme --help | --version\n"
        "\n"
        "Use 'hbme <command> --help' for command-specific options.\n",
        hbme_version_string());
}

int hbme_cli_main(int argc, char **argv)
{
    if (argc < 2) {
        print_usage(stderr);
        return 2;
    }

    if (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0) {
        print_usage(stdout);
        return 0;
    }
    if (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "-v") == 0) {
        printf("hbme %s\n", hbme_version_string());
        return 0;
    }
    if (strcmp(argv[1], "info") == 0) {
        return hbme_cli_cmd_info(argc - 2, argv + 2);
    }
    if (strcmp(argv[1], "fingerprint") == 0) {
        return hbme_cli_cmd_fp(argc - 2, argv + 2);
    }
    if (strcmp(argv[1], "vibration") == 0) {
        return hbme_cli_cmd_vib(argc - 2, argv + 2);
    }
    if (strcmp(argv[1], "experiment") == 0) {
        return hbme_cli_cmd_exp(argc - 2, argv + 2);
    }
    if (strcmp(argv[1], "synth") == 0) {
        return hbme_cli_cmd_synth(argc - 2, argv + 2);
    }

    fprintf(stderr, "Error: unknown command '%s'\n\n", argv[1]);
    print_usage(stderr);
    return 2;
}
