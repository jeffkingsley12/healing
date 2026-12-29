#include "core/core_internal.h"
#include "hbme/hbme.h"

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
    hbme_context_config_t cfg;
    hbme_context_t *ctx1 = NULL;
    hbme_context_t *ctx2 = NULL;
    hbme_error_t err;
    hbme_fp_result_t fp_res;
    hbme_vib_result_t vib_res;
    uint64_t out_u64 = 0u;
    size_t out_sz = 0u;
    double fin_ok[3] = { 0.0, -1.5, 42.25 };
    double fin_bad[3] = { 0.0, 0.0 / 0.0, 1.0 };

    CHECK(strcmp(hbme_version_string(), "0.1.1") == 0);
    CHECK(strcmp(hbme_status_string(HBME_OK), "HBME_OK") == 0);
    CHECK(strcmp(hbme_status_string(HBME_ERR_INVALID_ARGUMENT), "HBME_ERR_INVALID_ARGUMENT") == 0);
    CHECK(strcmp(hbme_status_string(HBME_ERR_OUT_OF_MEMORY), "HBME_ERR_OUT_OF_MEMORY") == 0);
    CHECK(strcmp(hbme_status_string(HBME_ERR_LIMIT_EXCEEDED), "HBME_ERR_LIMIT_EXCEEDED") == 0);
    CHECK(strcmp(hbme_status_string(HBME_ERR_UNSUPPORTED_FORMAT), "HBME_ERR_UNSUPPORTED_FORMAT") == 0);
    CHECK(strcmp(hbme_status_string(HBME_ERR_INVALID_DATA), "HBME_ERR_INVALID_DATA") == 0);
    CHECK(strcmp(hbme_status_string(HBME_ERR_NUMERIC_FAILURE), "HBME_ERR_NUMERIC_FAILURE") == 0);
    CHECK(strcmp(hbme_status_string(HBME_ERR_IO), "HBME_ERR_IO") == 0);
    CHECK(strcmp(hbme_status_string(HBME_ERR_INTERNAL), "HBME_ERR_INTERNAL") == 0);
    CHECK(strcmp(hbme_status_string((hbme_status_t)999), "HBME_ERR_UNKNOWN") == 0);

    /* Safe NULL destroys and zero-initialized result destroys. */
    hbme_context_destroy(NULL);
    hbme_context_config_init(NULL);
    memset(&fp_res, 0, sizeof(fp_res));
    memset(&vib_res, 0, sizeof(vib_res));
    hbme_fp_result_destroy(NULL);
    hbme_fp_result_destroy(&fp_res);
    hbme_vib_result_destroy(NULL);
    hbme_vib_result_destroy(&vib_res);

    /* Checked math. */
    CHECK(hbme_checked_mul_u64(1000u, 2000u, &out_u64) && out_u64 == 2000000u);
    CHECK(!hbme_checked_mul_u64(UINT64_MAX, 2u, &out_u64));
    CHECK(hbme_checked_mul_size(10u, 20u, &out_sz) && out_sz == 200u);
    CHECK(!hbme_checked_mul_size(SIZE_MAX, 2u, &out_sz));
    CHECK(hbme_checked_add_size(10u, 20u, &out_sz) && out_sz == 30u);
    CHECK(!hbme_checked_add_size(SIZE_MAX, 1u, &out_sz));
    CHECK(hbme_is_finite_array(fin_ok, 3u));
    CHECK(!hbme_is_finite_array(fin_bad, 3u));

    /* NULL out_context. */
    CHECK(hbme_context_create(NULL, NULL, &err) == HBME_ERR_INVALID_ARGUMENT);
    CHECK(err.code == HBME_ERR_INVALID_ARGUMENT);

    /* Invalid struct_size. */
    hbme_context_config_init(&cfg);
    cfg.struct_size = 1u;
    CHECK(hbme_context_create(&cfg, &ctx1, &err) == HBME_ERR_INVALID_ARGUMENT);
    CHECK(ctx1 == NULL);

    /* Zero limits rejected. */
    hbme_context_config_init(&cfg);
    cfg.max_image_pixels = 0u;
    CHECK(hbme_context_create(&cfg, &ctx1, &err) == HBME_ERR_INVALID_ARGUMENT);

    hbme_context_config_init(&cfg);
    cfg.max_signal_frames = 0u;
    CHECK(hbme_context_create(&cfg, &ctx1, &err) == HBME_ERR_INVALID_ARGUMENT);

    hbme_context_config_init(&cfg);
    cfg.deterministic_mode = 2u;
    CHECK(hbme_context_create(&cfg, &ctx1, &err) == HBME_ERR_INVALID_ARGUMENT);

    /* Default and custom independent contexts. */
    CHECK(hbme_context_create(NULL, &ctx1, &err) == HBME_OK);
    CHECK(ctx1 != NULL);
    hbme_context_config_init(&cfg);
    cfg.max_image_pixels = 1024u * 1024u;
    cfg.max_signal_frames = 65536u;
    CHECK(hbme_context_create(&cfg, &ctx2, &err) == HBME_OK);
    CHECK(ctx2 != NULL && ctx2 != ctx1);

    /* Limit enforcement via tiny context. */
    hbme_context_destroy(ctx2);
    hbme_context_config_init(&cfg);
    cfg.max_image_pixels = 100u;
    cfg.max_signal_frames = 10u;
    CHECK(hbme_context_create(&cfg, &ctx2, &err) == HBME_OK);

    {
        uint8_t px[16 * 16];
        hbme_gray8_image_t img;
        memset(px, 128, sizeof(px));
        memset(&img, 0, sizeof(img));
        img.struct_size = (uint32_t)sizeof(img);
        img.pixels = px;
        img.width = 16u;
        img.height = 16u;
        img.stride_bytes = 16u;
        CHECK(hbme_fp_analyze(ctx2, &img, NULL, &fp_res, &err) == HBME_ERR_LIMIT_EXCEEDED);
        hbme_fp_result_destroy(&fp_res);
    }
    {
        double samples[32];
        hbme_vib_signal_t sig;
        memset(samples, 0, sizeof(samples));
        memset(&sig, 0, sizeof(sig));
        sig.struct_size = (uint32_t)sizeof(sig);
        sig.samples_m_s2 = samples;
        sig.frame_count = 32u;
        sig.channel_count = 1u;
        sig.sample_rate_hz = 100.0;
        CHECK(hbme_vib_analyze(ctx2, &sig, NULL, &vib_res, &err) == HBME_ERR_LIMIT_EXCEEDED);
        hbme_vib_result_destroy(&vib_res);
    }

    hbme_context_destroy(ctx2);
    hbme_context_destroy(ctx1);
    puts("test_core: PASS");
    return 0;
}
