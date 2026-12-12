#include "dsscc/image_ops.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

void dsscc_pixels_free(DssccPixels *image) {
    if (!image) return;
    free(image->rgba);
    image->rgba = NULL;
    image->width = 0;
    image->height = 0;
}

static int pixels_alloc(DssccPixels *out, uint32_t width, uint32_t height, int has_alpha) {
    out->width = width;
    out->height = height;
    out->has_alpha = has_alpha;
    out->rgba = calloc((size_t)width * height, 4);
    return out->rgba ? 0 : -1;
}

static double clampd(double v, double lo, double hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static long round_half_up(double v) {
    return (long)floor(v + 0.5);
}

int dsscc_resize_bilinear(const DssccPixels *src, uint32_t dst_w, uint32_t dst_h,
                          DssccPixels *out) {
    if (!src || !src->rgba || dst_w == 0 || dst_h == 0) return -1;
    if (pixels_alloc(out, dst_w, dst_h, src->has_alpha) != 0) return -1;
    if (dst_w == src->width && dst_h == src->height) {
        memcpy(out->rgba, src->rgba, (size_t)dst_w * dst_h * 4);
        return 0;
    }
    double scale_x = (double)dst_w / (double)src->width;
    double scale_y = (double)dst_h / (double)src->height;
    for (uint32_t y = 0; y < dst_h; y++) {
        double src_y = ((double)y + 0.5) / scale_y - 0.5;
        if (src_y < 0) src_y = 0;
        if (src_y > (double)(src->height - 1)) src_y = (double)(src->height - 1);
        uint32_t y0 = (uint32_t)floor(src_y);
        uint32_t y1 = y0 + 1 < src->height ? y0 + 1 : y0;
        double fy = src_y - (double)y0;
        for (uint32_t x = 0; x < dst_w; x++) {
            double src_x = ((double)x + 0.5) / scale_x - 0.5;
            if (src_x < 0) src_x = 0;
            if (src_x > (double)(src->width - 1)) src_x = (double)(src->width - 1);
            uint32_t x0 = (uint32_t)floor(src_x);
            uint32_t x1 = x0 + 1 < src->width ? x0 + 1 : x0;
            double fx = src_x - (double)x0;
            const uint8_t *p00 = src->rgba + ((size_t)y0 * src->width + x0) * 4;
            const uint8_t *p10 = src->rgba + ((size_t)y0 * src->width + x1) * 4;
            const uint8_t *p01 = src->rgba + ((size_t)y1 * src->width + x0) * 4;
            const uint8_t *p11 = src->rgba + ((size_t)y1 * src->width + x1) * 4;
            uint8_t *dst = out->rgba + ((size_t)y * dst_w + x) * 4;
            double w00 = (1 - fx) * (1 - fy), w10 = fx * (1 - fy);
            double w01 = (1 - fx) * fy, w11 = fx * fy;
            for (int c = 0; c < 4; c++) {
                double v = p00[c] * w00 + p10[c] * w10 + p01[c] * w01 + p11[c] * w11;
                long iv = round_half_up(v);
                if (iv < 0) iv = 0;
                if (iv > 255) iv = 255;
                dst[c] = (uint8_t)iv;
            }
        }
    }
    return 0;
}

/* Opaque near-black pixels (all channels < 8, alpha >= 128) become (8,8,8). */
static void avoid_transparent_black(DssccPixels *image) {
    size_t total = (size_t)image->width * image->height;
    for (size_t i = 0; i < total; i++) {
        uint8_t *px = image->rgba + i * 4;
        if (px[3] >= 128 && px[0] < 8 && px[1] < 8 && px[2] < 8) {
            px[0] = 8; px[1] = 8; px[2] = 8;
        }
    }
}

int dsscc_fit_to_canvas(const DssccPixels *src, uint32_t target_w, uint32_t target_h,
                        double zoom, double crop_x, double crop_y, DssccPixels *out) {
    if (!src || !src->rgba || target_w == 0 || target_h == 0) return -1;
    zoom = clampd(zoom, 0.1, 5.0);
    crop_x = clampd(crop_x, -100.0, 100.0);
    crop_y = clampd(crop_y, -100.0, 100.0);
    double scale = fmin((double)target_w / (double)src->width,
                        (double)target_h / (double)src->height) * zoom;
    uint32_t scaled_w = (uint32_t)((long)llround((double)src->width * scale) < 1
                                       ? 1 : llround((double)src->width * scale));
    uint32_t scaled_h = (uint32_t)((long)llround((double)src->height * scale) < 1
                                       ? 1 : llround((double)src->height * scale));
    DssccPixels scaled;
    if (dsscc_resize_bilinear(src, scaled_w, scaled_h, &scaled) != 0) return -1;
    scaled.has_alpha = 1;
    avoid_transparent_black(&scaled);

    long dest_x, crop_left;
    if (scaled_w <= target_w) {
        dest_x = round_half_up(((double)target_w - (double)scaled_w) / 2.0 +
                               (crop_x / 100.0) * (((double)target_w - (double)scaled_w) / 2.0));
        crop_left = 0;
    } else {
        crop_left = round_half_up(((double)scaled_w - (double)target_w) / 2.0 +
                                  (crop_x / 100.0) * (((double)scaled_w - (double)target_w) / 2.0));
        if (crop_left < 0) crop_left = 0;
        if (crop_left > (long)(scaled_w - target_w)) crop_left = (long)(scaled_w - target_w);
        dest_x = 0;
    }
    long dest_y, crop_top;
    if (scaled_h <= target_h) {
        dest_y = round_half_up(((double)target_h - (double)scaled_h) / 2.0 +
                               (crop_y / 100.0) * (((double)target_h - (double)scaled_h) / 2.0));
        crop_top = 0;
    } else {
        crop_top = round_half_up(((double)scaled_h - (double)target_h) / 2.0 +
                                 (crop_y / 100.0) * (((double)scaled_h - (double)target_h) / 2.0));
        if (crop_top < 0) crop_top = 0;
        if (crop_top > (long)(scaled_h - target_h)) crop_top = (long)(scaled_h - target_h);
        dest_y = 0;
    }

    if (pixels_alloc(out, target_w, target_h, 1) != 0) {
        dsscc_pixels_free(&scaled);
        return -1;
    }
    uint32_t visible_w = scaled_w < target_w ? scaled_w : target_w;
    uint32_t visible_h = scaled_h < target_h ? scaled_h : target_h;
    long base_x = dest_x < 0 ? 0 : dest_x;
    long base_y = dest_y < 0 ? 0 : dest_y;
    for (uint32_t y = 0; y < visible_h; y++) {
        long dy = base_y + (long)y;
        if (dy < 0 || dy >= (long)target_h) continue;
        const uint8_t *src_row = scaled.rgba + ((size_t)(crop_top + (long)y) * scaled_w + (size_t)crop_left) * 4;
        uint8_t *dst_row = out->rgba + ((size_t)dy * target_w + (size_t)base_x) * 4;
        memcpy(dst_row, src_row, (size_t)visible_w * 4);
    }
    dsscc_pixels_free(&scaled);
    return 0;
}

int dsscc_crop_cover(const DssccPixels *src, uint32_t target_w, uint32_t target_h,
                     double zoom, double crop_x, double crop_y, DssccPixels *out) {
    if (!src || !src->rgba || target_w == 0 || target_h == 0) return -1;
    double min_scale = fmax((double)target_w / (double)src->width,
                            (double)target_h / (double)src->height);
    double scale = fmax(min_scale, min_scale * zoom);
    long scaled_w_l = llround((double)src->width * scale);
    long scaled_h_l = llround((double)src->height * scale);
    uint32_t scaled_w = (uint32_t)(scaled_w_l < (long)target_w ? target_w : scaled_w_l);
    uint32_t scaled_h = (uint32_t)(scaled_h_l < (long)target_h ? target_h : scaled_h_l);
    DssccPixels scaled;
    if (dsscc_resize_bilinear(src, scaled_w, scaled_h, &scaled) != 0) return -1;
    long max_x = (long)scaled_w - (long)target_w;
    long max_y = (long)scaled_h - (long)target_h;
    long x = round_half_up((double)max_x / 2.0 + (crop_x / 100.0) * ((double)max_x / 2.0));
    long y = round_half_up((double)max_y / 2.0 + (crop_y / 100.0) * ((double)max_y / 2.0));
    if (x < 0) x = 0;
    if (x > max_x) x = max_x;
    if (y < 0) y = 0;
    if (y > max_y) y = max_y;
    if (pixels_alloc(out, target_w, target_h, src->has_alpha) != 0) {
        dsscc_pixels_free(&scaled);
        return -1;
    }
    for (uint32_t row = 0; row < target_h; row++) {
        const uint8_t *src_row = scaled.rgba + ((size_t)(y + (long)row) * scaled_w + (size_t)x) * 4;
        memcpy(out->rgba + (size_t)row * target_w * 4, src_row, (size_t)target_w * 4);
    }
    dsscc_pixels_free(&scaled);
    return 0;
}

int dsscc_should_fit_art(uint32_t src_w, uint32_t src_h, uint32_t target_w, uint32_t target_h) {
    if (!(target_w == 80 && target_h == 80) || src_w == 0 || src_h == 0) return 0;
    double aspect = (double)src_w / (double)src_h;
    return fabs(aspect - 1.0) > 0.12;
}

int dsscc_crop_image(const DssccPixels *src, uint32_t target_w, uint32_t target_h,
                     double zoom, double crop_x, double crop_y, DssccPixels *out) {
    if (dsscc_should_fit_art(src ? src->width : 0, src ? src->height : 0, target_w, target_h)) {
        return dsscc_fit_to_canvas(src, target_w, target_h, zoom, crop_x, crop_y, out);
    }
    return dsscc_crop_cover(src, target_w, target_h, zoom, crop_x, crop_y, out);
}

int dsscc_prepare_image(const DssccPixels *src, uint32_t width, uint32_t height,
                        int contain, double centering_x, double centering_y,
                        DssccPixels *out) {
    if (!src || !src->rgba || height == 0) return -1;
    if (width == 0) {
        double ratio = (double)height / (double)src->height;
        long scaled_w = llround((double)src->width * ratio);
        if (scaled_w < 1) scaled_w = 1;
        if (scaled_w > 4096) return -1;
        return dsscc_resize_bilinear(src, (uint32_t)scaled_w, height, out);
    }
    if (contain) {
        double scale = fmin((double)width / (double)src->width,
                            (double)height / (double)src->height);
        uint32_t resized_w = (uint32_t)(llround((double)src->width * scale) < 1
                                            ? 1 : llround((double)src->width * scale));
        uint32_t resized_h = (uint32_t)(llround((double)src->height * scale) < 1
                                            ? 1 : llround((double)src->height * scale));
        DssccPixels resized;
        if (dsscc_resize_bilinear(src, resized_w, resized_h, &resized) != 0) return -1;
        if (pixels_alloc(out, width, height, src->has_alpha) != 0) {
            dsscc_pixels_free(&resized);
            return -1;
        }
        if (!src->has_alpha) {
            /* Opaque black padding (legacy unmarked BMP behaviour). */
            for (size_t i = 0; i < (size_t)width * height; i++) out->rgba[i * 4 + 3] = 255;
        }
        long offset_x = round_half_up(((double)width - (double)resized_w) * centering_x);
        long offset_y = round_half_up(((double)height - (double)resized_h) * centering_y);
        for (uint32_t y = 0; y < resized_h; y++) {
            long dy = offset_y + (long)y;
            if (dy < 0 || dy >= (long)height) continue;
            memcpy(out->rgba + ((size_t)dy * width + (size_t)offset_x) * 4,
                   resized.rgba + (size_t)y * resized_w * 4,
                   (size_t)resized_w * 4);
        }
        dsscc_pixels_free(&resized);
        return 0;
    }
    /* Cover via crop_cover with centering converted to crop offsets:
     * Python ImageOps.fit centers at (cx, cy) of the overflow. */
    double scale = fmax((double)width / (double)src->width,
                        (double)height / (double)src->height);
    uint32_t scaled_w = (uint32_t)llround((double)src->width * scale);
    uint32_t scaled_h = (uint32_t)llround((double)src->height * scale);
    DssccPixels scaled;
    if (dsscc_resize_bilinear(src, scaled_w, scaled_h, &scaled) != 0) return -1;
    if (pixels_alloc(out, width, height, src->has_alpha) != 0) {
        dsscc_pixels_free(&scaled);
        return -1;
    }
    long offset_x = round_half_up(((double)scaled_w - (double)width) * centering_x);
    long offset_y = round_half_up(((double)scaled_h - (double)height) * centering_y);
    for (uint32_t y = 0; y < height; y++) {
        memcpy(out->rgba + (size_t)y * width * 4,
               scaled.rgba + ((size_t)(offset_y + (long)y) * scaled_w + (size_t)offset_x) * 4,
               (size_t)width * 4);
    }
    dsscc_pixels_free(&scaled);
    return 0;
}
