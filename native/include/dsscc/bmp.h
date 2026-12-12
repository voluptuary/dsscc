#ifndef DSSCC_BMP_H
#define DSSCC_BMP_H

#include <stddef.h>
#include <stdint.h>

/* In-memory RGBA pixel buffer (4 bytes per pixel, row-major, no padding). */
typedef struct {
    uint32_t width;
    uint32_t height;
    const uint8_t *rgba;
} DssccImage;

/* Encodes a top-down 16-bit BGR555 BMP (54-byte header) in the exact layout
 * the DS Style kernel expects. mark_transparency: -1 = auto (mark when any
 * alpha < 128), 0 = never, 1 = always. On success *out is malloc'd. */
int dsscc_bmp_encode(const DssccImage *image, int mark_transparency,
                     uint8_t **out, size_t *out_len);

/* Atomically writes the BMP to path (temp file + rename in same directory). */
int dsscc_write_bmp_file(const DssccImage *image, const char *path,
                         int mark_transparency);

#endif
