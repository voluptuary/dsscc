#ifndef DSSCC_IMAGE_OPS_H
#define DSSCC_IMAGE_OPS_H

#include <stdint.h>

/* Owned RGBA pixel buffer (4 bytes/pixel, row-major). */
typedef struct {
    uint32_t width;
    uint32_t height;
    uint8_t *rgba;
    int has_alpha;
} DssccPixels;

void dsscc_pixels_free(DssccPixels *image);

/* Bilinear resize (straight-alpha, per channel). Returns 0 on success. */
int dsscc_resize_bilinear(const DssccPixels *src, uint32_t dst_w, uint32_t dst_h,
                          DssccPixels *out);

/* Aspect-preserving fit onto a transparent canvas, mirroring the Python
 * fit_image_to_canvas placement math (zoom clamped to [0.1, 5],
 * offsets clamped to [-100, 100], near-black lift applied pre-crop). */
int dsscc_fit_to_canvas(const DssccPixels *src, uint32_t target_w, uint32_t target_h,
                        double zoom, double crop_x, double crop_y, DssccPixels *out);

/* Cover-crop mirroring the Python crop_image non-fit path. */
int dsscc_crop_cover(const DssccPixels *src, uint32_t target_w, uint32_t target_h,
                     double zoom, double crop_x, double crop_y, DssccPixels *out);

int dsscc_should_fit_art(uint32_t src_w, uint32_t src_h, uint32_t target_w, uint32_t target_h);

/* Fit-or-cover dispatch mirroring crop_image. */
int dsscc_crop_image(const DssccPixels *src, uint32_t target_w, uint32_t target_h,
                     double zoom, double crop_x, double crop_y, DssccPixels *out);

/* CLI prepare_image equivalent: width == 0 preserves aspect at target height;
 * contain pads with transparent black for alpha sources (DST1 semantics)
 * and opaque black otherwise; cover crops with the given centering. */
int dsscc_prepare_image(const DssccPixels *src, uint32_t width, uint32_t height,
                        int contain, double centering_x, double centering_y,
                        DssccPixels *out);

#endif
