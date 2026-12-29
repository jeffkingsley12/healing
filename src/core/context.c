#include "core/core_internal.h"

#include <stdlib.h>
#include <string.h>

void hbme_context_config_init(hbme_context_config_t *config)
{
    if (config == NULL) {
        return;
    }
    memset(config, 0, sizeof(*config));
    config->struct_size = (uint32_t)sizeof(*config);
    config->max_image_pixels = HBME_DEFAULT_MAX_IMAGE_PIXELS;
    config->max_signal_frames = HBME_DEFAULT_MAX_SIGNAL_FRAMES;
    config->deterministic_mode = 1u;
}

hbme_status_t hbme_context_create(
    const hbme_context_config_t *config,
    hbme_context_t **out_context,
    hbme_error_t *error)
{
    hbme_context_config_t effective;
    hbme_context_t *ctx;

    hbme_error_clear(error);
    if (out_context == NULL) {
        hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                       "out_context must not be NULL");
        return HBME_ERR_INVALID_ARGUMENT;
    }
    *out_context = NULL;

    if (config == NULL) {
        hbme_context_config_init(&effective);
    } else {
        if (config->struct_size != (uint32_t)sizeof(*config)) {
            hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                           "Unsupported hbme_context_config_t struct_size: %u (expected %zu)",
                           config->struct_size, sizeof(*config));
            return HBME_ERR_INVALID_ARGUMENT;
        }
        if (config->max_image_pixels == 0u) {
            hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                           "max_image_pixels must be greater than zero");
            return HBME_ERR_INVALID_ARGUMENT;
        }
        if (config->max_signal_frames == 0u) {
            hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                           "max_signal_frames must be greater than zero");
            return HBME_ERR_INVALID_ARGUMENT;
        }
        if (config->deterministic_mode > 1u) {
            hbme_error_set(error, HBME_ERR_INVALID_ARGUMENT,
                           "deterministic_mode must be 0 or 1");
            return HBME_ERR_INVALID_ARGUMENT;
        }
        effective = *config;
    }

    ctx = (hbme_context_t *)calloc(1u, sizeof(*ctx));
    if (ctx == NULL) {
        hbme_error_set(error, HBME_ERR_OUT_OF_MEMORY,
                       "Failed to allocate hbme_context_t");
        return HBME_ERR_OUT_OF_MEMORY;
    }

    ctx->config = effective;
    *out_context = ctx;
    return HBME_OK;
}

void hbme_context_destroy(hbme_context_t *context)
{
    free(context);
}
