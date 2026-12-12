#ifndef DSSCC_WIN32_INTERNAL_H
#define DSSCC_WIN32_INTERNAL_H

#include <stddef.h>
#include <stdint.h>

#include "dsscc/image_ops.h"

/* WinHTTP transport callbacks (see DssccTransport in providers.h). */
int dsscc_winhttp_get(void *ctx, const char *url, const char *const *headers,
                      size_t header_count, uint8_t **out, size_t *out_len, int *http_status);
int dsscc_winhttp_post(void *ctx, const char *url, const char *body, const char *content_type,
                       const char *const *headers, size_t header_count,
                       uint8_t **out, size_t *out_len, int *http_status);
void dsscc_winhttp_sleep(void *ctx, double seconds);

/* WIC image validation + decode (see DssccTransport.validate_image). */
int dsscc_wic_validate_image(void *ctx, const uint8_t *data, size_t len);
int dsscc_wic_decode(const uint8_t *data, size_t len, DssccPixels *out);

#endif
