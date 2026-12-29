#include "core/core_internal.h"
#include "fft/fft_backend.h"
#include "io/io.h"

#include <png.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef HBME_LIBPNG_SECURITY_STATUS
#define HBME_LIBPNG_SECURITY_STATUS "unverified"
#endif

const char *hbme_io_libpng_version(void)
{
    return png_get_libpng_ver(NULL);
}

const char *hbme_io_libpng_security_status(void)
{
    return HBME_LIBPNG_SECURITY_STATUS;
}

const char *hbme_io_fft_backend_name(void)
{
    return hbme_fft_backend_name();
}

static void hbme_png_error_fn(png_structp png_ptr, png_const_charp msg)
{
    hbme_error_t *err = (hbme_error_t *)png_get_error_ptr(png_ptr);
    hbme_error_set(err, HBME_ERR_INVALID_DATA, "libpng error: %s",
                   (msg != NULL) ? msg : "unknown error");
    longjmp(png_jmpbuf(png_ptr), 1);
}

static void hbme_png_warning_fn(png_structp png_ptr, png_const_charp msg)
{
    (void)png_ptr;
    (void)msg;
}

hbme_status_t hbme_io_read_png(
    const char *path,
    uint64_t max_image_pixels,
    hbme_loaded_image_t *out_image,
    hbme_error_t *error)
{
    FILE *fp = NULL;
    png_byte sig[8];
    png_structp png_ptr = NULL;
    png_infop info_ptr = NULL;
    png_uint_32 width = 0u;
    png_uint_32 height = 0u;
    int bit_depth = 0;
    int color_type = 0;
    int interlace_type = 0;
    int compression_type = 0;
    int filter_method = 0;
    uint64_t pixel_count_u64 = 0u;
    size_t rowbytes = 0u;
    size_t total_bytes = 0u;
    size_t row_ptrs_bytes = 0u;
    uint8_t * volatile pixels = NULL;
    png_bytep * volatile row_ptrs = NULL;
    png_uint_32 res_x = 0u;
    png_uint_32 res_y = 0u;
    int unit_type = PNG_RESOLUTION_UNKNOWN;
    png_uint_32 y;
    volatile hbme_status_t st = HBME_OK;

    hbme_error_clear(error);
    if (path == NULL || out_image == NULL || max_image_pixels == 0u) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Invalid arguments to hbme_io_read_png");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    memset(out_image, 0, sizeof(*out_image));

    fp = fopen(path, "rb");
    if (fp == NULL) {
        hbme_error_set(error, HBME_ERR_IO, "Failed to open PNG file '%s'", path);
        return HBME_ERR_IO;
    }

    if (fread(sig, 1u, sizeof(sig), fp) != sizeof(sig) || png_sig_cmp(sig, 0, sizeof(sig)) != 0) {
        hbme_error_set(error, HBME_ERR_INVALID_DATA, "File '%s' is not a valid PNG", path);
        fclose(fp);
        return HBME_ERR_INVALID_DATA;
    }

    png_ptr = png_create_read_struct(
        PNG_LIBPNG_VER_STRING, error, hbme_png_error_fn, hbme_png_warning_fn);
    if (png_ptr == NULL) {
        hbme_error_set(error, HBME_ERR_OUT_OF_MEMORY, "png_create_read_struct failed");
        fclose(fp);
        return HBME_ERR_OUT_OF_MEMORY;
    }

    info_ptr = png_create_info_struct(png_ptr);
    if (info_ptr == NULL) {
        png_destroy_read_struct(&png_ptr, NULL, NULL);
        hbme_error_set(error, HBME_ERR_OUT_OF_MEMORY, "png_create_info_struct failed");
        fclose(fp);
        return HBME_ERR_OUT_OF_MEMORY;
    }

    if (setjmp(png_jmpbuf(png_ptr))) {
        st = (error != NULL && error->code != HBME_OK) ? error->code : HBME_ERR_INVALID_DATA;
        goto cleanup;
    }

    png_set_user_limits(png_ptr, 65536u, 65536u);
    png_init_io(png_ptr, fp);
    png_set_sig_bytes(png_ptr, (int)sizeof(sig));
    png_read_info(png_ptr, info_ptr);

    png_get_IHDR(png_ptr, info_ptr, &width, &height, &bit_depth, &color_type,
                 &interlace_type, &compression_type, &filter_method);

    if (width == 0u || height == 0u) {
        hbme_error_set(error, HBME_ERR_INVALID_DATA, "PNG dimensions must be positive");
        st = HBME_ERR_INVALID_DATA;
        goto cleanup;
    }
    if (!hbme_checked_mul_u64((uint64_t)width, (uint64_t)height, &pixel_count_u64) ||
        pixel_count_u64 > max_image_pixels || pixel_count_u64 > (uint64_t)SIZE_MAX) {
        hbme_error_set(error, HBME_ERR_LIMIT_EXCEEDED,
                       "PNG image size %ux%u exceeds pixel limit (%llu)",
                       (unsigned)width, (unsigned)height,
                       (unsigned long long)max_image_pixels);
        st = HBME_ERR_LIMIT_EXCEEDED;
        goto cleanup;
    }

    /* Convert any supported PNG layout to canonical 8-bit grayscale. */
    if (bit_depth == 16) {
        png_set_strip_16(png_ptr);
    }
    if (color_type == PNG_COLOR_TYPE_PALETTE) {
        png_set_palette_to_rgb(png_ptr);
    }
    if (color_type == PNG_COLOR_TYPE_GRAY && bit_depth < 8) {
        png_set_expand_gray_1_2_4_to_8(png_ptr);
    }
    if (png_get_valid(png_ptr, info_ptr, PNG_INFO_tRNS) != 0) {
        png_set_tRNS_to_alpha(png_ptr);
    }
    if ((color_type & PNG_COLOR_MASK_ALPHA) != 0 ||
        png_get_valid(png_ptr, info_ptr, PNG_INFO_tRNS) != 0) {
        png_set_strip_alpha(png_ptr);
    }
    if (color_type == PNG_COLOR_TYPE_RGB ||
        color_type == PNG_COLOR_TYPE_RGB_ALPHA ||
        color_type == PNG_COLOR_TYPE_PALETTE) {
        png_set_rgb_to_gray_fixed(png_ptr, 1, -1, -1);
    }

    png_read_update_info(png_ptr, info_ptr);
    rowbytes = png_get_rowbytes(png_ptr, info_ptr);
    if (rowbytes != (size_t)width) {
        hbme_error_set(error, HBME_ERR_UNSUPPORTED_FORMAT,
                       "Unexpected PNG decoded rowbytes %zu (expected %u)",
                       rowbytes, (unsigned)width);
        st = HBME_ERR_UNSUPPORTED_FORMAT;
        goto cleanup;
    }
    if (!hbme_checked_mul_size(rowbytes, (size_t)height, &total_bytes) ||
        !hbme_checked_mul_size((size_t)height, sizeof(*row_ptrs), &row_ptrs_bytes)) {
        hbme_error_set(error, HBME_ERR_LIMIT_EXCEEDED, "PNG buffer size overflow");
        st = HBME_ERR_LIMIT_EXCEEDED;
        goto cleanup;
    }

    pixels = (uint8_t *)malloc(total_bytes);
    row_ptrs = (png_bytep *)malloc(row_ptrs_bytes);
    if (pixels == NULL || row_ptrs == NULL) {
        hbme_error_set(error, HBME_ERR_OUT_OF_MEMORY, "Failed to allocate PNG decode buffer");
        st = HBME_ERR_OUT_OF_MEMORY;
        goto cleanup;
    }
    for (y = 0u; y < height; ++y) {
        row_ptrs[y] = pixels + (size_t)y * rowbytes;
    }

    png_read_image(png_ptr, row_ptrs);
    png_read_end(png_ptr, NULL);

    /* Query optional physical resolution after all longjmp-capable reads complete. */
    if (png_get_pHYs(png_ptr, info_ptr, &res_x, &res_y, &unit_type) != 0 &&
        unit_type == PNG_RESOLUTION_METER && res_x > 0u && res_y > 0u) {
        out_image->embedded_ppi_x = (double)res_x * 0.0254;
        out_image->embedded_ppi_y = (double)res_y * 0.0254;
    }

    out_image->pixels = pixels;
    out_image->width = (uint32_t)width;
    out_image->height = (uint32_t)height;
    out_image->stride_bytes = rowbytes;
    (void)snprintf(out_image->format_name, sizeof(out_image->format_name), "PNG");
    pixels = NULL;

cleanup:
    free(row_ptrs);
    free(pixels);
    png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
    fclose(fp);
    return st;
}

hbme_status_t hbme_io_read_image_auto(
    const char *path,
    uint64_t max_image_pixels,
    hbme_loaded_image_t *out_image,
    hbme_error_t *error)
{
    static const uint8_t png_magic[8] = { 0x89u, 'P', 'N', 'G', 0x0du, 0x0au, 0x1au, 0x0au };
    FILE *fp;
    uint8_t head[8];
    size_t nread;

    hbme_error_clear(error);
    if (path == NULL || out_image == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Invalid arguments to hbme_io_read_image_auto");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    memset(out_image, 0, sizeof(*out_image));

    fp = fopen(path, "rb");
    if (fp == NULL) {
        hbme_error_set(error, HBME_ERR_IO, "Failed to open image file '%s'", path);
        return HBME_ERR_IO;
    }
    nread = fread(head, 1u, sizeof(head), fp);
    fclose(fp);

    if (nread == 8u && memcmp(head, png_magic, 8u) == 0) {
        return hbme_io_read_png(path, max_image_pixels, out_image, error);
    }
    if (nread >= 2u && head[0] == 'P' && (head[1] == '5' || head[1] == '2')) {
        return hbme_io_read_pgm(path, max_image_pixels, out_image, error);
    }

    hbme_error_set(error, HBME_ERR_UNSUPPORTED_FORMAT,
                   "Unsupported image format in '%s' (expected PNG or PGM P5/P2)", path);
    return HBME_ERR_UNSUPPORTED_FORMAT;
}
