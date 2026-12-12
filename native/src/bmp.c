#include "dsscc/bmp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <direct.h>
#include <process.h>
#include <windows.h>
#else
#include <unistd.h>
#endif
#include <sys/stat.h>

static int mkdir_one_bmp(const char *path) {
#ifdef _WIN32
    return _mkdir(path);
#else
    return mkdir(path, 0777);
#endif
}

/* Mirrors Python's path.parent.mkdir(parents=True, exist_ok=True). */
static void mkdir_parents_bmp(const char *path) {
    char parent[1024];
    snprintf(parent, sizeof(parent), "%s", path);
    char *slash = strrchr(parent, '/');
    char *bslash = strrchr(parent, '\\');
    if (bslash && (!slash || bslash > slash)) slash = bslash;
    if (!slash) return;
    *slash = '\0';
    for (char *p = parent + 1; *p; p++) {
        if (*p == '/' || *p == '\\') {
            *p = '\0';
            mkdir_one_bmp(parent);
            *p = '/';
        }
    }
    mkdir_one_bmp(parent);
}

/* CRT rename may refuse to replace an existing destination on Windows. */
static int replace_file_atomic(const char *from, const char *to) {
#ifdef _WIN32
    return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ? 0 : -1;
#else
    return rename(from, to);
#endif
}

static uint8_t lut_red5(int v) { return (uint8_t)(v >> 3); }
static uint8_t lut_green_low(int v) { return (uint8_t)(((v >> 3) & 7) << 5); }
static uint8_t lut_green_high(int v) { return (uint8_t)(v >> 6); }
static uint8_t lut_blue_high(int v) { return (uint8_t)((v >> 3) << 2); }

static void put_u16le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
}
static void put_u32le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}
static void put_s32le(uint8_t *p, int32_t v) { put_u32le(p, (uint32_t)v); }

int dsscc_bmp_encode(const DssccImage *image, int mark_transparency,
                     uint8_t **out, size_t *out_len) {
    if (!image || !image->rgba || !out || !out_len || image->width == 0 || image->height == 0) return -1;
    uint64_t width = image->width, height = image->height;
    if (width > 4096 || height > 4096 || width * height > 16000000ull) return -1;
    int mark = mark_transparency;
    if (mark < 0) {
        mark = 0;
        size_t total = (size_t)(width * height);
        for (size_t i = 0; i < total; i++) {
            if (image->rgba[i * 4 + 3] < 128) { mark = 1; break; }
        }
    }
    size_t row_bytes = (size_t)width * 2;
    size_t padding = (4 - (row_bytes % 4)) % 4;
    size_t pixel_size = (row_bytes + padding) * (size_t)height;
    size_t file_size = 54 + pixel_size;
    uint8_t *buffer = calloc(1, file_size);
    if (!buffer) return -1;
    buffer[0] = 'B';
    buffer[1] = 'M';
    put_u32le(buffer + 2, (uint32_t)file_size);
    if (mark) memcpy(buffer + 6, "DST1", 4);
    put_u32le(buffer + 10, 54);
    put_u32le(buffer + 14, 40);
    put_s32le(buffer + 18, (int32_t)width);
    put_s32le(buffer + 22, -(int32_t)height);
    put_u16le(buffer + 26, 1);
    put_u16le(buffer + 28, 16);
    put_u32le(buffer + 30, 0);
    put_u32le(buffer + 34, (uint32_t)pixel_size);
    put_s32le(buffer + 38, 2834);
    put_s32le(buffer + 42, 2834);
    uint8_t *pixels = buffer + 54;
    for (uint64_t y = 0; y < height; y++) {
        uint8_t *row = pixels + y * (row_bytes + padding);
        for (uint64_t x = 0; x < width; x++) {
            const uint8_t *px = image->rgba + ((y * width + x) * 4);
            uint16_t word;
            if (px[3] < 128) {
                word = 0;
            } else if ((px[0] >> 3) == 0 && (px[1] >> 3) == 0 && (px[2] >> 3) == 0) {
                word = 0x0421; /* lifted (1,1,1) */
            } else {
                uint16_t low = (uint16_t)(lut_red5(px[0]) | lut_green_low(px[1]));
                uint16_t high = (uint16_t)(lut_blue_high(px[2]) | lut_green_high(px[1]));
                word = (uint16_t)(low | (uint16_t)(high << 8));
            }
            put_u16le(row + x * 2, word);
        }
    }
    *out = buffer;
    *out_len = file_size;
    return 0;
}

static unsigned long temp_counter = 0;

int dsscc_write_bmp_file(const DssccImage *image, const char *path,
                         int mark_transparency) {
    uint8_t *encoded = NULL;
    size_t encoded_len = 0;
    if (dsscc_bmp_encode(image, mark_transparency, &encoded, &encoded_len) != 0) return -1;
    mkdir_parents_bmp(path);
    char temp_path[1024];
    long pid = 0;
#ifdef _WIN32
    pid = (long)_getpid();
#else
    pid = (long)getpid();
#endif
    int written = snprintf(temp_path, sizeof(temp_path), "%s.tmp%ld.%ld.%lu",
                           path, (long)time(NULL), pid, temp_counter++);
    if (written < 0 || (size_t)written >= sizeof(temp_path)) {
        free(encoded);
        return -1;
    }
    FILE *file = fopen(temp_path, "wb");
    if (!file) {
        free(encoded);
        return -1;
    }
    int ok = fwrite(encoded, 1, encoded_len, file) == encoded_len;
    if (fclose(file) != 0) ok = 0;
    free(encoded);
    if (!ok) {
        remove(temp_path);
        return -1;
    }
    if (replace_file_atomic(temp_path, path) != 0) {
        remove(temp_path);
        return -1;
    }
    return 0;
}
