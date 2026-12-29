#include "core/core_internal.h"
#include "io/io.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void hbme_loaded_image_destroy(hbme_loaded_image_t *img)
{
    if (img == NULL) {
        return;
    }
    free(img->pixels);
    memset(img, 0, sizeof(*img));
}

static int read_next_token(FILE *fp, char *buf, size_t buf_size)
{
    int ch;
    size_t len = 0u;

    for (;;) {
        ch = fgetc(fp);
        if (ch == EOF) {
            return 0;
        }
        if (isspace(ch)) {
            continue;
        }
        if (ch == '#') {
            while ((ch = fgetc(fp)) != EOF && ch != '\n') {
                /* Skip comment line. */
            }
            continue;
        }
        break;
    }

    while (ch != EOF && !isspace(ch) && ch != '#') {
        if (len + 1u >= buf_size) {
            return -1;
        }
        buf[len++] = (char)ch;
        ch = fgetc(fp);
    }
    if (ch == '#') {
        while ((ch = fgetc(fp)) != EOF && ch != '\n') {
            /* Skip comment tail. */
        }
    }
    buf[len] = '\0';
    return 1;
}

static int parse_u32_token(FILE *fp, uint32_t *out)
{
    char tok[64];
    char *endptr = NULL;
    unsigned long val;
    int rc;

    rc = read_next_token(fp, tok, sizeof(tok));
    if (rc <= 0 || tok[0] == '-' || tok[0] == '+') {
        return 0;
    }
    errno = 0;
    val = strtoul(tok, &endptr, 10);
    if (errno != 0 || endptr == tok || *endptr != '\0' || val > (unsigned long)UINT32_MAX) {
        return 0;
    }
    *out = (uint32_t)val;
    return 1;
}

hbme_status_t hbme_io_read_pgm(
    const char *path,
    uint64_t max_image_pixels,
    hbme_loaded_image_t *out_image,
    hbme_error_t *error)
{
    FILE *fp = NULL;
    char magic[16];
    uint32_t width = 0u;
    uint32_t height = 0u;
    uint32_t maxval = 0u;
    uint64_t pixel_count_u64 = 0u;
    size_t pixel_count = 0u;
    uint8_t *pixels = NULL;
    int is_p5 = 0;
    hbme_status_t st = HBME_OK;

    hbme_error_clear(error);
    if (path == NULL || out_image == NULL || max_image_pixels == 0u) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Invalid arguments to hbme_io_read_pgm");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    memset(out_image, 0, sizeof(*out_image));

    fp = fopen(path, "rb");
    if (fp == NULL) {
        hbme_error_set(error, HBME_ERR_IO, "Failed to open PGM file '%s'", path);
        return HBME_ERR_IO;
    }

    if (read_next_token(fp, magic, sizeof(magic)) <= 0) {
        hbme_error_set(error, HBME_ERR_INVALID_DATA, "Empty or invalid PGM header in '%s'", path);
        st = HBME_ERR_INVALID_DATA;
        goto cleanup;
    }
    if (strcmp(magic, "P5") == 0) {
        is_p5 = 1;
    } else if (strcmp(magic, "P2") == 0) {
        is_p5 = 0;
    } else {
        hbme_error_set(error, HBME_ERR_UNSUPPORTED_FORMAT,
                       "Unsupported PGM magic '%s' (expected P5 or P2)", magic);
        st = HBME_ERR_UNSUPPORTED_FORMAT;
        goto cleanup;
    }

    if (!parse_u32_token(fp, &width) || !parse_u32_token(fp, &height) ||
        !parse_u32_token(fp, &maxval)) {
        hbme_error_set(error, HBME_ERR_INVALID_DATA, "Malformed PGM dimensions/maxval in '%s'", path);
        st = HBME_ERR_INVALID_DATA;
        goto cleanup;
    }
    if (width == 0u || height == 0u) {
        hbme_error_set(error, HBME_ERR_INVALID_DATA, "PGM dimensions must be positive");
        st = HBME_ERR_INVALID_DATA;
        goto cleanup;
    }
    if (maxval == 0u || maxval > 255u) {
        hbme_error_set(error, HBME_ERR_UNSUPPORTED_FORMAT,
                       "Unsupported PGM maxval %u (expected 1..255)", maxval);
        st = HBME_ERR_UNSUPPORTED_FORMAT;
        goto cleanup;
    }
    if (!hbme_checked_mul_u64((uint64_t)width, (uint64_t)height, &pixel_count_u64) ||
        pixel_count_u64 > max_image_pixels || pixel_count_u64 > (uint64_t)SIZE_MAX) {
        hbme_error_set(error, HBME_ERR_LIMIT_EXCEEDED,
                       "PGM image size %ux%u exceeds pixel limit (%llu)",
                       width, height, (unsigned long long)max_image_pixels);
        st = HBME_ERR_LIMIT_EXCEEDED;
        goto cleanup;
    }
    pixel_count = (size_t)pixel_count_u64;

    pixels = (uint8_t *)malloc(pixel_count);
    if (pixels == NULL) {
        hbme_error_set(error, HBME_ERR_OUT_OF_MEMORY, "Failed to allocate PGM pixel buffer");
        st = HBME_ERR_OUT_OF_MEMORY;
        goto cleanup;
    }

    if (is_p5) {
        size_t nread = fread(pixels, 1u, pixel_count, fp);
        if (nread != pixel_count) {
            hbme_error_set(error, HBME_ERR_INVALID_DATA,
                           "Truncated P5 PGM data in '%s' (got %zu of %zu bytes)",
                           path, nread, pixel_count);
            st = HBME_ERR_INVALID_DATA;
            goto cleanup;
        }
        if (maxval < 255u) {
            size_t i;
            for (i = 0u; i < pixel_count; ++i) {
                uint32_t scaled = ((uint32_t)pixels[i] * 255u + maxval / 2u) / maxval;
                pixels[i] = (uint8_t)((scaled > 255u) ? 255u : scaled);
            }
        }
    } else {
        size_t i;
        for (i = 0u; i < pixel_count; ++i) {
            uint32_t v = 0u;
            if (!parse_u32_token(fp, &v) || v > maxval) {
                hbme_error_set(error, HBME_ERR_INVALID_DATA,
                               "Invalid or truncated P2 PGM pixel at index %zu in '%s'",
                               i, path);
                st = HBME_ERR_INVALID_DATA;
                goto cleanup;
            }
            if (maxval < 255u) {
                uint32_t scaled = (v * 255u + maxval / 2u) / maxval;
                pixels[i] = (uint8_t)((scaled > 255u) ? 255u : scaled);
            } else {
                pixels[i] = (uint8_t)v;
            }
        }
    }

    out_image->pixels = pixels;
    out_image->width = width;
    out_image->height = height;
    out_image->stride_bytes = (size_t)width;
    out_image->embedded_ppi_x = 0.0;
    out_image->embedded_ppi_y = 0.0;
    (void)snprintf(out_image->format_name, sizeof(out_image->format_name),
                   "%s", is_p5 ? "PGM-P5" : "PGM-P2");
    pixels = NULL;

cleanup:
    free(pixels);
    fclose(fp);
    return st;
}
