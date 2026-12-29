#include "core/core_internal.h"
#include "hbme/hbme.h"
#include "hbme/hbme_synth.h"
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

int main(void)
{
    const char *wav_path = "/tmp/hbme_test_synth.wav";
    const char *csv_path = "/tmp/hbme_test_synth.csv";
    hbme_context_t *ctx = NULL;
    hbme_synth_config_t cfg;
    hbme_synth_result_t res;
    hbme_error_t err;
    double mapped_hz = 0.0;
    FILE *fp;
    unsigned char hdr[12];
    long file_sz;

    CHECK(hbme_context_create(NULL, &ctx, &err) == HBME_OK);

    /* Safe destroy on NULL/zeroed result. */
    memset(&res, 0, sizeof(res));
    hbme_synth_result_destroy(NULL);
    hbme_synth_result_destroy(&res);

    /* Spatial -> temporal mapping. */
    CHECK(hbme_synth_spatial_to_temporal_hz(2.0, 50.0, &mapped_hz, &err) == HBME_OK);
    CHECK(fabs(mapped_hz - 100.0) < 1e-12);
    CHECK(hbme_synth_spatial_to_temporal_hz(2.0, 0.0, &mapped_hz, &err) == HBME_ERR_INVALID_ARGUMENT);
    CHECK(hbme_synth_spatial_to_temporal_hz(-1.0, 50.0, &mapped_hz, &err) == HBME_ERR_INVALID_ARGUMENT);

    /* Sound mode (440 Hz @ 48 kHz). */
    hbme_synth_config_init(&cfg, HBME_SYNTH_MODE_SOUND);
    cfg.frequency_hz = 440.0;
    cfg.duration_s = 0.25;
    cfg.amplitude = 0.5;
    cfg.fade_ms = 20.0;
    CHECK(hbme_synth_generate(ctx, &cfg, &res, &err) == HBME_OK);
    CHECK(res.sample_count == 12000u);
    CHECK(fabs(res.samples[0]) < 1e-12);
    CHECK(fabs(res.samples[res.sample_count - 1u]) < 1e-12);
    CHECK(res.peak_amplitude <= 0.5 + 1e-12);
    CHECK(res.rms_amplitude > 0.2);
    CHECK(strcmp(hbme_synth_mode_string(res.mode), "sound") == 0);
    hbme_synth_result_destroy(&res);

    /* Vibration mode (50 Hz @ 4 kHz) + round-trip through hbme_vib_analyze. */
    hbme_synth_config_init(&cfg, HBME_SYNTH_MODE_VIBRATION);
    cfg.frequency_hz = 50.0;
    cfg.duration_s = 1.0;
    cfg.amplitude = 0.6;
    cfg.fade_ms = 25.0;
    CHECK(hbme_synth_generate(ctx, &cfg, &res, &err) == HBME_OK);
    CHECK(res.sample_count == 4000u);
    CHECK(res.peak_amplitude <= 0.6 + 1e-12);

    {
        hbme_vib_signal_t sig;
        hbme_vib_options_t vopt;
        hbme_vib_result_t vres;
        memset(&sig, 0, sizeof(sig));
        sig.struct_size = (uint32_t)sizeof(sig);
        sig.samples_m_s2 = res.samples;
        sig.frame_count = res.sample_count;
        sig.channel_count = 1u;
        sig.sample_rate_hz = res.sample_rate_hz;
        hbme_vib_options_init(&vopt);
        vopt.segment_length = 1000u;
        CHECK(hbme_vib_analyze(ctx, &sig, &vopt, &vres, &err) == HBME_OK);
        CHECK(fabs(vres.channel_stats[0].dominant_frequency_hz - 50.0) <= vres.frequency_resolution_hz);
        hbme_vib_result_destroy(&vres);
    }

    /* WAV PCM16 & CSV export verification. */
    CHECK(hbme_io_write_wav_pcm16(wav_path, &res, &err) == HBME_OK);
    fp = fopen(wav_path, "rb");
    CHECK(fp != NULL);
    CHECK(fread(hdr, 1u, sizeof(hdr), fp) == sizeof(hdr));
    CHECK(memcmp(hdr, "RIFF", 4u) == 0);
    CHECK(memcmp(hdr + 8, "WAVE", 4u) == 0);
    CHECK(fseek(fp, 0, SEEK_END) == 0);
    file_sz = ftell(fp);
    fclose(fp);
    CHECK(file_sz == (long)(44u + 2u * res.sample_count));

    fp = fopen(csv_path, "w");
    CHECK(fp != NULL);
    CHECK(hbme_io_write_synth_csv(fp, &res, &err) == HBME_OK);
    CHECK(fclose(fp) == 0);
    hbme_synth_result_destroy(&res);

    /* Smooth pulse + AM envelope. */
    hbme_synth_config_init(&cfg, HBME_SYNTH_MODE_VIBRATION);
    cfg.frequency_hz = 80.0;
    cfg.waveform = HBME_WAVE_SMOOTH_PULSE;
    cfg.pulse_rate_hz = 2.0;
    cfg.duration_s = 1.0;
    cfg.amplitude = 0.5;
    CHECK(hbme_synth_generate(ctx, &cfg, &res, &err) == HBME_OK);
    CHECK(res.peak_amplitude <= 0.5 + 1e-12);
    CHECK(strcmp(hbme_waveform_type_string(cfg.waveform), "smooth-pulse") == 0);
    hbme_synth_result_destroy(&res);

    /* Safety rejections. */
    hbme_synth_config_init(&cfg, HBME_SYNTH_MODE_SOUND);
    cfg.amplitude = 0.95;
    CHECK(hbme_synth_generate(ctx, &cfg, &res, &err) == HBME_ERR_INVALID_ARGUMENT);

    /* Stereo ambient presets: warm-bowl, breath-pad, pink-rain, binaural, tanpura-drone. */
    {
        static const hbme_waveform_type_t presets[5] = {
            HBME_WAVE_WARM_BOWL,
            HBME_WAVE_BREATH_PAD,
            HBME_WAVE_PINK_RAIN,
            HBME_WAVE_BINAURAL,
            HBME_WAVE_TANPURA
        };
        const char *stereo_wav = "/tmp/hbme_test_stereo.wav";
        hbme_synth_result_t res_rep;
        size_t p;

        for (p = 0u; p < 5u; ++p) {
            unsigned char shdr[24];
            hbme_synth_config_init(&cfg, HBME_SYNTH_MODE_SOUND);
            hbme_synth_apply_preset(&cfg, presets[p]);
            cfg.frequency_hz = 432.0;
            cfg.duration_s = 0.5;
            cfg.fade_ms = 50.0;

            CHECK(hbme_synth_generate(ctx, &cfg, &res, &err) == HBME_OK);
            CHECK(res.channel_count == 2u);
            CHECK(res.peak_amplitude <= cfg.amplitude + 1e-12);
            CHECK(fabs(res.samples[0]) < 1e-12);
            CHECK(fabs(res.samples[1]) < 1e-12);
            CHECK(fabs(res.samples[(res.sample_count - 1u) * 2u]) < 1e-12);
            CHECK(fabs(res.samples[(res.sample_count - 1u) * 2u + 1u]) < 1e-12);

            /* Determinism check across repeat runs. */
            CHECK(hbme_synth_generate(ctx, &cfg, &res_rep, &err) == HBME_OK);
            CHECK(res.rms_amplitude == res_rep.rms_amplitude);
            CHECK(res.samples[1000] == res_rep.samples[1000]);
            CHECK(res.samples[1001] == res_rep.samples[1001]);
            hbme_synth_result_destroy(&res_rep);

            /* Stereo WAV header check (NumChannels == 2, exact size 44 + 4*N). */
            CHECK(hbme_io_write_wav_pcm16(stereo_wav, &res, &err) == HBME_OK);
            fp = fopen(stereo_wav, "rb");
            CHECK(fp != NULL);
            CHECK(fread(shdr, 1u, sizeof(shdr), fp) == sizeof(shdr));
            CHECK(shdr[22] == 2u && shdr[23] == 0u);
            CHECK(fseek(fp, 0, SEEK_END) == 0);
            file_sz = ftell(fp);
            fclose(fp);
            CHECK(file_sz == (long)(44u + 4u * res.sample_count));
            remove(stereo_wav);
            hbme_synth_result_destroy(&res);
        }

        /* Binaural must reject mono output. */
        hbme_synth_config_init(&cfg, HBME_SYNTH_MODE_SOUND);
        hbme_synth_apply_preset(&cfg, HBME_WAVE_BINAURAL);
        cfg.channel_count = 1u;
        CHECK(hbme_synth_generate(ctx, &cfg, &res, &err) == HBME_ERR_INVALID_ARGUMENT);
    }

    hbme_synth_config_init(&cfg, HBME_SYNTH_MODE_SOUND);
    cfg.duration_s = 120.0;
    CHECK(hbme_synth_generate(ctx, &cfg, &res, &err) == HBME_ERR_INVALID_ARGUMENT);

    hbme_synth_config_init(&cfg, HBME_SYNTH_MODE_SOUND);
    cfg.fade_ms = 1.0;
    CHECK(hbme_synth_generate(ctx, &cfg, &res, &err) == HBME_ERR_INVALID_ARGUMENT);

    hbme_synth_config_init(&cfg, HBME_SYNTH_MODE_SOUND);
    cfg.frequency_hz = 10.0;
    CHECK(hbme_synth_generate(ctx, &cfg, &res, &err) == HBME_ERR_INVALID_ARGUMENT);

    hbme_synth_config_init(&cfg, HBME_SYNTH_MODE_VIBRATION);
    cfg.frequency_hz = 1500.0;
    CHECK(hbme_synth_generate(ctx, &cfg, &res, &err) == HBME_ERR_INVALID_ARGUMENT);

    hbme_synth_config_init(&cfg, HBME_SYNTH_MODE_VIBRATION);
    cfg.sample_rate_hz = 1000.0;
    cfg.frequency_hz = 480.0; /* >= 0.45 * 1000 */
    CHECK(hbme_synth_generate(ctx, &cfg, &res, &err) == HBME_ERR_INVALID_ARGUMENT);

    remove(wav_path);
    remove(csv_path);
    hbme_context_destroy(ctx);
    puts("test_synth: PASS");
    return 0;
}
