#include "cli/cli_internal.h"
#include "hbme/hbme.h"
#include "io/io.h"

#include <stdio.h>
#include <string.h>

int hbme_cli_cmd_info(int argc, char **argv)
{
    if (argc > 0 && (strcmp(argv[0], "--help") == 0 || strcmp(argv[0], "-h") == 0)) {
        puts("Usage: hbme info");
        puts("Display HBME engine version, backends, security status, and scope.");
        return 0;
    }
    if (argc > 0) {
        fprintf(stderr, "Error: unexpected argument '%s' for 'hbme info'\n", argv[0]);
        return 2;
    }

    printf("HBME version:       %s (v0.1.0 ABI frozen)\n", hbme_version_string());
    printf("FFT backend:        %s\n", hbme_io_fft_backend_name());
    printf("libpng version:     %s\n", hbme_io_libpng_version());
    printf("libpng security:    %s\n", hbme_io_libpng_security_status());
    printf("Phase 2 modules:    metadata, quality, calibration-check, experiment, synth\n");
    printf("Image inputs:       PNG (8/16-bit gray/RGB/palette), PGM (P5, P2)\n");
    printf("Vibration inputs:   CSV (1..%u channels, units: m/s2 or g -> SI m/s^2)\n",
           HBME_MAX_VIBRATION_CHANNELS);
    printf("Report outputs:     JSON, CSV\n");
    printf("Scientific scope:   Measurement and frequency analysis only. Fingerprint spatial\n");
    printf("                    frequency (cycles/mm or cycles/pixel) and mechanical vibration\n");
    printf("                    temporal frequency (Hz) are distinct physical quantities.\n");
    printf("                    No identity matching, medical diagnosis, or cross-domain\n");
    printf("                    biological equivalence claims are made.\n");
    return 0;
}
