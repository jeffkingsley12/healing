#include "core/core_internal.h"
#include "io/io.h"

#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>

static void write_le16(uint8_t dst[2], uint16_t v)
{
    dst[0] = (uint8_t)(v & 0xffu);
    dst[1] = (uint8_t)((v >> 8) & 0xffu);
}

static void write_le32(uint8_t dst[4], uint32_t v)
{
    dst[0] = (uint8_t)(v & 0xffu);
    dst[1] = (uint8_t)((v >> 8) & 0xffu);
    dst[2] = (uint8_t)((v >> 16) & 0xffu);
    dst[3] = (uint8_t)((v >> 24) & 0xffu);
}

hbme_status_t hbme_io_write_wav_pcm16(
    const char *path,
    const hbme_synth_result_t *result,
    hbme_error_t *error)
{
    FILE *fp;
    uint8_t hdr[44];
    uint32_t channels;
    uint32_t block_align;
    uint64_t data_bytes_u64 = 0u;
    uint32_t data_bytes;
    uint32_t riff_size;
    uint32_t sample_rate;
    uint32_t byte_rate;
    size_t total_values = 0u;
    size_t i;

    hbme_error_clear(error);
    if (path == NULL || result == NULL || result->samples == NULL || result->sample_count == 0u) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Invalid arguments to hbme_io_write_wav_pcm16");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    channels = (result->channel_count == 0u) ? 1u : result->channel_count;
    if (channels != 1u && channels != 2u) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Unsupported WAV channel count %u (expected 1 or 2)", channels);
        return HBME_ERR_INVALID_ARGUMENT;
    }
    block_align = channels * 2u;

    if (!hbme_checked_mul_size(result->sample_count, (size_t)channels, &total_values) ||
        !hbme_checked_mul_u64((uint64_t)result->sample_count, (uint64_t)block_align, &data_bytes_u64) ||
        data_bytes_u64 > (uint64_t)(UINT32_MAX - 36u)) {
        hbme_error_set(error, HBME_ERR_LIMIT_EXCEEDED,
                       "WAV data size exceeds 32-bit RIFF limit");
        return HBME_ERR_LIMIT_EXCEEDED;
    }
    if (!isfinite(result->sample_rate_hz) || result->sample_rate_hz < 1.0 ||
        result->sample_rate_hz > (double)UINT32_MAX) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Invalid sample rate for WAV export");
        return HBME_ERR_INVALID_ARGUMENT;
    }

    data_bytes = (uint32_t)data_bytes_u64;
    riff_size = 36u + data_bytes;
    sample_rate = (uint32_t)lround(result->sample_rate_hz);
    if (sample_rate > UINT32_MAX / block_align) {
        hbme_error_set(error, HBME_ERR_LIMIT_EXCEEDED, "WAV byte rate overflow");
        return HBME_ERR_LIMIT_EXCEEDED;
    }
    byte_rate = sample_rate * block_align;

    /* 44-byte RIFF/WAVE PCM 16-bit mono or stereo header. */
    hdr[0] = 'R'; hdr[1] = 'I'; hdr[2] = 'F'; hdr[3] = 'F';
    write_le32(hdr + 4, riff_size);
    hdr[8] = 'W'; hdr[9] = 'A'; hdr[10] = 'V'; hdr[11] = 'E';
    hdr[12] = 'f'; hdr[13] = 'm'; hdr[14] = 't'; hdr[15] = ' ';
    write_le32(hdr + 16, 16u);                  /* Subchunk1Size (PCM) */
    write_le16(hdr + 20, 1u);                   /* AudioFormat (PCM) */
    write_le16(hdr + 22, (uint16_t)channels);   /* NumChannels */
    write_le32(hdr + 24, sample_rate);          /* SampleRate */
    write_le32(hdr + 28, byte_rate);            /* ByteRate */
    write_le16(hdr + 32, (uint16_t)block_align);/* BlockAlign */
    write_le16(hdr + 34, 16u);                  /* BitsPerSample */
    hdr[36] = 'd'; hdr[37] = 'a'; hdr[38] = 't'; hdr[39] = 'a';
    write_le32(hdr + 40, data_bytes);

    fp = fopen(path, "wb");
    if (fp == NULL) {
        hbme_error_set(error, HBME_ERR_IO, "Failed to open WAV output '%s'", path);
        return HBME_ERR_IO;
    }
    if (fwrite(hdr, 1u, sizeof(hdr), fp) != sizeof(hdr)) {
        fclose(fp);
        hbme_error_set(error, HBME_ERR_IO, "Failed to write WAV header to '%s'", path);
        return HBME_ERR_IO;
    }

    for (i = 0u; i < total_values; ++i) {
        double s = result->samples[i];
        long q;
        uint16_t u;
        uint8_t le[2];
        if (!isfinite(s)) {
            fclose(fp);
            hbme_error_set(error, HBME_ERR_NUMERIC_FAILURE,
                           "Non-finite synthesis sample at index %zu", i);
            return HBME_ERR_NUMERIC_FAILURE;
        }
        if (s > 1.0) {
            s = 1.0;
        } else if (s < -1.0) {
            s = -1.0;
        }
        q = lround(s * 32767.0);
        if (q > 32767) {
            q = 32767;
        } else if (q < -32768) {
            q = -32768;
        }
        u = (uint16_t)(int16_t)q;
        write_le16(le, u);
        if (fwrite(le, 1u, 2u, fp) != 2u) {
            fclose(fp);
            hbme_error_set(error, HBME_ERR_IO, "Failed to write WAV sample to '%s'", path);
            return HBME_ERR_IO;
        }
    }

    if (fclose(fp) != 0) {
        hbme_error_set(error, HBME_ERR_IO, "Failed to close WAV output '%s'", path);
        return HBME_ERR_IO;
    }
    return HBME_OK;
}

hbme_status_t hbme_io_write_synth_csv(
    FILE *stream,
    const hbme_synth_result_t *result,
    hbme_error_t *error)
{
    uint32_t channels;
    size_t i;

    hbme_error_clear(error);
    if (stream == NULL || result == NULL || result->samples == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "Invalid arguments to hbme_io_write_synth_csv");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    channels = (result->channel_count == 0u) ? 1u : result->channel_count;

    if (channels == 2u) {
        fputs("time_s,left_normalized,right_normalized\n", stream);
        for (i = 0u; i < result->sample_count; ++i) {
            double t = (double)i / result->sample_rate_hz;
            fprintf(stream, "%.10f,%.10g,%.10g\n",
                    t, result->samples[i * 2u], result->samples[i * 2u + 1u]);
        }
    } else {
        fputs("time_s,drive_normalized\n", stream);
        for (i = 0u; i < result->sample_count; ++i) {
            double t = (double)i / result->sample_rate_hz;
            fprintf(stream, "%.10f,%.10g\n", t, result->samples[i]);
        }
    }

    if (ferror(stream)) {
        hbme_error_set(error, HBME_ERR_IO, "Write error emitting synthesis CSV");
        return HBME_ERR_IO;
    }
    return HBME_OK;
}
