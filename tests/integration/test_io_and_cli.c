#include "core/core_internal.h"
#include "hbme/hbme.h"
#include "io/io.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            return 1;                                                        \
        }                                                                    \
    } while (0)

static int write_text_file(const char *path, const char *content)
{
    FILE *fp = fopen(path, "w");
    if (fp == NULL) return 0;
    fputs(content, fp);
    return fclose(fp) == 0;
}

int main(void)
{
    const char *pgm_p5 = "/tmp/hbme_test_p5.pgm";
    const char *pgm_p2 = "/tmp/hbme_test_p2.pgm";
    const char *pgm_trunc = "/tmp/hbme_test_trunc.pgm";
    const char *csv_ok = "/tmp/hbme_test_ok.csv";
    const char *csv_g = "/tmp/hbme_test_g.csv";
    const char *csv_quoted = "/tmp/hbme_test_quoted.csv";
    const char *csv_jitter = "/tmp/hbme_test_jitter.csv";
    const char *csv_nonmono = "/tmp/hbme_test_nonmono.csv";
    const char *csv_nan = "/tmp/hbme_test_nan.csv";
    const char *json_out = "/tmp/hbme_test_fp_noppi.json";
    hbme_loaded_image_t img;
    hbme_loaded_signal_t sig;
    hbme_error_t err;
    FILE *fp;
    uint32_t i;

    /* P5 PGM roundtrip with comment. */
    fp = fopen(pgm_p5, "wb");
    CHECK(fp != NULL);
    fputs("P5\n# synthetic test\n4 4\n255\n", fp);
    for (i = 0u; i < 16u; ++i) fputc((int)(i * 10u), fp);
    CHECK(fclose(fp) == 0);
    CHECK(hbme_io_read_pgm(pgm_p5, 1024u, &img, &err) == HBME_OK);
    CHECK(img.width == 4u && img.height == 4u && img.pixels[15] == 150u);
    CHECK(strcmp(img.format_name, "PGM-P5") == 0);
    hbme_loaded_image_destroy(&img);
    CHECK(hbme_io_read_image_auto(pgm_p5, 10u, &img, &err) == HBME_ERR_LIMIT_EXCEEDED);
    hbme_loaded_image_destroy(&img);

    /* P2 PGM roundtrip. */
    CHECK(write_text_file(pgm_p2, "P2\n2 2\n100\n0 50 100 25\n"));
    CHECK(hbme_io_read_pgm(pgm_p2, 1024u, &img, &err) == HBME_OK);
    CHECK(img.pixels[0] == 0u && img.pixels[2] == 255u);
    CHECK(strcmp(img.format_name, "PGM-P2") == 0);
    hbme_loaded_image_destroy(&img);

    /* Truncated P5 fails cleanly. */
    CHECK(write_text_file(pgm_trunc, "P5\n4 4\n255\nabcd"));
    CHECK(hbme_io_read_pgm(pgm_trunc, 1024u, &img, &err) == HBME_ERR_INVALID_DATA);

    /* Valid CSV in m/s2 and g. */
    CHECK(write_text_file(csv_ok,
        "time_s,ax_m_s2,ay_m_s2,az_m_s2\n"
        "0.000,1.0,2.0,3.0\n"
        "0.001,1.5,2.5,3.5\n"
        "0.002,2.0,3.0,4.0\n"));
    {
        const char *req[2] = { "ax", "az" };
        CHECK(hbme_io_read_vibration_csv(csv_ok, 1000.0, "m/s2", "time_s", req, 2u, 100u, &sig, &err) == HBME_OK);
        CHECK(sig.frame_count == 3u && sig.channel_count == 2u);
        CHECK(fabs(sig.samples_m_s2[0] - 1.0) < 1e-12);
        CHECK(fabs(sig.samples_m_s2[1] - 3.0) < 1e-12);
        hbme_loaded_signal_destroy(&sig);
    }

    CHECK(write_text_file(csv_g,
        "time_s,ax_g\n"
        "0.000,1.0\n"
        "0.001,-1.0\n"));
    CHECK(hbme_io_read_vibration_csv(csv_g, 1000.0, "g", "time_s", NULL, 0u, 100u, &sig, &err) == HBME_OK);
    CHECK(fabs(sig.samples_m_s2[0] - HBME_STANDARD_GRAVITY_M_S2) < 1e-12);
    CHECK(fabs(sig.samples_m_s2[1] + HBME_STANDARD_GRAVITY_M_S2) < 1e-12);
    hbme_loaded_signal_destroy(&sig);

    /* Reject missing/bad units. */
    CHECK(hbme_io_read_vibration_csv(csv_ok, 1000.0, "unknown", "time_s", NULL, 0u, 100u, &sig, &err) == HBME_ERR_UNSUPPORTED_FORMAT);
    CHECK(hbme_io_read_vibration_csv(csv_ok, 1000.0, "", "time_s", NULL, 0u, 100u, &sig, &err) == HBME_ERR_INVALID_ARGUMENT);

    /* Reject quoted CSV, jitter, non-monotonic timestamps, NaN. */
    CHECK(write_text_file(csv_quoted, "time_s,\"ax\"\n0.0,1.0\n0.001,2.0\n"));
    CHECK(hbme_io_read_vibration_csv(csv_quoted, 1000.0, "m/s2", "time_s", NULL, 0u, 100u, &sig, &err) == HBME_ERR_UNSUPPORTED_FORMAT);

    CHECK(write_text_file(csv_jitter, "time_s,ax\n0.000,1.0\n0.001,2.0\n0.003,3.0\n"));
    CHECK(hbme_io_read_vibration_csv(csv_jitter, 1000.0, "m/s2", "time_s", NULL, 0u, 100u, &sig, &err) == HBME_ERR_INVALID_DATA);

    CHECK(write_text_file(csv_nonmono, "time_s,ax\n0.000,1.0\n0.002,2.0\n0.001,3.0\n"));
    CHECK(hbme_io_read_vibration_csv(csv_nonmono, 1000.0, "m/s2", "time_s", NULL, 0u, 100u, &sig, &err) == HBME_ERR_INVALID_DATA);

    CHECK(write_text_file(csv_nan, "time_s,ax\n0.000,1.0\n0.001,NaN\n"));
    CHECK(hbme_io_read_vibration_csv(csv_nan, 1000.0, "m/s2", "time_s", NULL, 0u, 100u, &sig, &err) == HBME_ERR_INVALID_DATA);

    /* Verify SHA-256 of known content ("abc" -> ba7816bf...). */
    {
        const char *abc_path = "/tmp/hbme_test_abc.txt";
        char hex[HBME_SHA256_HEX_SIZE];
        CHECK(write_text_file(abc_path, "abc"));
        CHECK(hbme_io_sha256_file(abc_path, hex, &err) == HBME_OK);
        CHECK(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0);
        remove(abc_path);
    }

    /* Verify JSON omits cycles_per_mm when physical scale is unknown. */
    {
        hbme_context_t *ctx = NULL;
        hbme_fp_options_t opt;
        hbme_fp_result_t res;
        hbme_gray8_image_t gimg;
        hbme_fp_report_meta_t meta;
        uint8_t buf[64 * 64];
        char json_buf[8192];
        size_t nr;
        uint32_t y, x;

        for (y = 0u; y < 64u; ++y) {
            for (x = 0u; x < 64u; ++x) {
                buf[y * 64u + x] = (uint8_t)(128.0 + 80.0 * cos(2.0 * HBME_PI * 0.125 * (double)y));
            }
        }
        CHECK(hbme_context_create(NULL, &ctx, &err) == HBME_OK);
        hbme_fp_options_init(&opt);
        memset(&gimg, 0, sizeof(gimg));
        gimg.struct_size = (uint32_t)sizeof(gimg);
        gimg.pixels = buf;
        gimg.width = 64u;
        gimg.height = 64u;
        gimg.stride_bytes = 64u;
        CHECK(hbme_fp_analyze(ctx, &gimg, &opt, &res, &err) == HBME_OK);

        memset(&meta, 0, sizeof(meta));
        meta.input_path = "synthetic";
        meta.input_format = "PGM-P5";
        meta.input_sha256 = "0000";
        meta.scale_source = "unknown";
        meta.options = &opt;

        fp = fopen(json_out, "w");
        CHECK(fp != NULL);
        CHECK(hbme_io_write_fp_json(fp, &res, &meta, &err) == HBME_OK);
        CHECK(fclose(fp) == 0);

        fp = fopen(json_out, "r");
        CHECK(fp != NULL);
        nr = fread(json_buf, 1u, sizeof(json_buf) - 1u, fp);
        fclose(fp);
        json_buf[nr] = '\0';
        CHECK(strstr(json_buf, "cycles_per_mm") == NULL);

        hbme_fp_result_destroy(&res);
        hbme_context_destroy(ctx);
    }

    /* Truncated IDAT PNG triggers libpng longjmp after pixel/row_ptrs allocation; verify clean failure & no leak. */
    {
        static const uint8_t trunc_png[] = {
            /* PNG signature */
            0x89u, 0x50u, 0x4eu, 0x47u, 0x0du, 0x0au, 0x1au, 0x0au,
            /* Valid 4x4 8-bit grayscale IHDR chunk (with CRC32) */
            0x00u, 0x00u, 0x00u, 0x0du, 0x49u, 0x48u, 0x44u, 0x52u,
            0x00u, 0x00u, 0x00u, 0x04u, 0x00u, 0x00u, 0x00u, 0x04u,
            0x08u, 0x00u, 0x00u, 0x00u, 0x00u, 0x8cu, 0x9au, 0xc1u, 0xa2u,
            /* Truncated IDAT chunk (declares 10 bytes, provides 2) */
            0x00u, 0x00u, 0x00u, 0x0au, 0x49u, 0x44u, 0x41u, 0x54u, 0x78u, 0x9cu
        };
        const char *png_trunc = "/tmp/hbme_test_trunc.png";
        fp = fopen(png_trunc, "wb");
        CHECK(fp != NULL);
        CHECK(fwrite(trunc_png, 1u, sizeof(trunc_png), fp) == sizeof(trunc_png));
        CHECK(fclose(fp) == 0);
        CHECK(hbme_io_read_png(png_trunc, 1024u, &img, &err) == HBME_ERR_INVALID_DATA);
        CHECK(img.pixels == NULL);
        remove(png_trunc);
    }

    remove(pgm_p5);
    remove(pgm_p2);
    remove(pgm_trunc);
    remove(csv_ok);
    remove(csv_g);
    remove(csv_quoted);
    remove(csv_jitter);
    remove(csv_nonmono);
    remove(csv_nan);
    remove(json_out);

    puts("test_io_and_cli: PASS");
    return 0;
}
