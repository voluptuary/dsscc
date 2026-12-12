#include "dsscc/hash.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- CRC32 (IEEE) ---- */

static uint32_t crc_table[256];
static int crc_table_ready = 0;

static void crc_init(void) {
    if (crc_table_ready) return;
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        crc_table[i] = c;
    }
    crc_table_ready = 1;
}

uint32_t dsscc_crc32(const uint8_t *data, size_t len, uint32_t crc) {
    crc_init();
    uint32_t c = crc ^ 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) c = crc_table[(c ^ data[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

/* ---- MD5 (RFC 1321) ---- */

typedef struct {
    uint32_t a, b, c, d;
    uint64_t total;
    uint8_t block[64];
    size_t block_len;
} Md5Ctx;

static uint32_t md5_K(int i) {
    /* K[i] = floor(abs(sin(i + 1)) * 2^32), computed to avoid a typed table. */
    double s = sin((double)(i + 1));
    if (s < 0) s = -s;
    return (uint32_t)(s * 4294967296.0);
}

static const int MD5_S[64] = {
    7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
    5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
    4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
    6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21,
};

static uint32_t rotl32(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }

static void md5_block(Md5Ctx *ctx, const uint8_t *block) {
    uint32_t m[16];
    for (int i = 0; i < 16; i++) {
        m[i] = (uint32_t)block[i * 4] | ((uint32_t)block[i * 4 + 1] << 8) |
               ((uint32_t)block[i * 4 + 2] << 16) | ((uint32_t)block[i * 4 + 3] << 24);
    }
    uint32_t a = ctx->a, b = ctx->b, c = ctx->c, d = ctx->d;
    for (int i = 0; i < 64; i++) {
        uint32_t f;
        int g;
        if (i < 16) { f = (b & c) | (~b & d); g = i; }
        else if (i < 32) { f = (d & b) | (~d & c); g = (5 * i + 1) % 16; }
        else if (i < 48) { f = b ^ c ^ d; g = (3 * i + 5) % 16; }
        else { f = c ^ (b | ~d); g = (7 * i) % 16; }
        f += a + md5_K(i) + m[g];
        a = d; d = c; c = b;
        b += rotl32(f, MD5_S[i]);
    }
    ctx->a += a; ctx->b += b; ctx->c += c; ctx->d += d;
}

static void md5_update(Md5Ctx *ctx, const uint8_t *data, size_t len) {
    ctx->total += len;
    while (len > 0) {
        size_t take = 64 - ctx->block_len;
        if (take > len) take = len;
        memcpy(ctx->block + ctx->block_len, data, take);
        ctx->block_len += take;
        data += take;
        len -= take;
        if (ctx->block_len == 64) {
            md5_block(ctx, ctx->block);
            ctx->block_len = 0;
        }
    }
}

static void md5_final(Md5Ctx *ctx, uint8_t out[16]) {
    uint64_t bits = ctx->total * 8;
    uint8_t pad = 0x80;
    md5_update(ctx, &pad, 1);
    /* md5_update advanced total; padding loop must ignore the counter. */
    uint8_t zero = 0;
    while (ctx->block_len != 56) md5_update(ctx, &zero, 1);
    uint8_t len_bytes[8];
    for (int i = 0; i < 8; i++) len_bytes[i] = (uint8_t)(bits >> (8 * i));
    /* Feed the length without disturbing the (already final) total. */
    memcpy(ctx->block + ctx->block_len, len_bytes, 8);
    md5_block(ctx, ctx->block);
    uint32_t words[4] = {ctx->a, ctx->b, ctx->c, ctx->d};
    for (int i = 0; i < 4; i++) {
        out[i * 4] = (uint8_t)(words[i] & 0xFF);
        out[i * 4 + 1] = (uint8_t)((words[i] >> 8) & 0xFF);
        out[i * 4 + 2] = (uint8_t)((words[i] >> 16) & 0xFF);
        out[i * 4 + 3] = (uint8_t)((words[i] >> 24) & 0xFF);
    }
}

/* ---- SHA-1 (FIPS 180-1) ---- */

typedef struct {
    uint32_t h[5];
    uint64_t total;
    uint8_t block[64];
    size_t block_len;
} Sha1Ctx;

static void sha1_block(Sha1Ctx *ctx, const uint8_t *block) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[i * 4] << 24) | ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) | (uint32_t)block[i * 4 + 3];
    }
    for (int i = 16; i < 80; i++) {
        w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }
    uint32_t a = ctx->h[0], b = ctx->h[1], c = ctx->h[2], d = ctx->h[3], e = ctx->h[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
        else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
        else { f = b ^ c ^ d; k = 0xCA62C1D6; }
        uint32_t tmp = rotl32(a, 5) + f + e + k + w[i];
        e = d; d = c; c = rotl32(b, 30); b = a; a = tmp;
    }
    ctx->h[0] += a; ctx->h[1] += b; ctx->h[2] += c; ctx->h[3] += d; ctx->h[4] += e;
}

static void sha1_update(Sha1Ctx *ctx, const uint8_t *data, size_t len) {
    ctx->total += len;
    while (len > 0) {
        size_t take = 64 - ctx->block_len;
        if (take > len) take = len;
        memcpy(ctx->block + ctx->block_len, data, take);
        ctx->block_len += take;
        data += take;
        len -= take;
        if (ctx->block_len == 64) {
            sha1_block(ctx, ctx->block);
            ctx->block_len = 0;
        }
    }
}

static void sha1_final(Sha1Ctx *ctx, uint8_t out[20]) {
    uint64_t bits = ctx->total * 8;
    uint8_t pad = 0x80;
    sha1_update(ctx, &pad, 1);
    uint8_t zero = 0;
    while (ctx->block_len != 56) sha1_update(ctx, &zero, 1);
    uint8_t len_bytes[8];
    for (int i = 0; i < 8; i++) len_bytes[i] = (uint8_t)(bits >> (56 - 8 * i));
    memcpy(ctx->block + ctx->block_len, len_bytes, 8);
    sha1_block(ctx, ctx->block);
    for (int i = 0; i < 5; i++) {
        out[i * 4] = (uint8_t)(ctx->h[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(ctx->h[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(ctx->h[i] >> 8);
        out[i * 4 + 3] = (uint8_t)(ctx->h[i] & 0xFF);
    }
}

static void hex_encode(const uint8_t *data, size_t len, char *out) {
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < len; i++) {
        out[i * 2] = hex[data[i] >> 4];
        out[i * 2 + 1] = hex[data[i] & 0xF];
    }
    out[len * 2] = '\0';
}

void dsscc_md5_hex(const uint8_t *data, size_t len, char out[33]) {
    Md5Ctx ctx = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0, {0}, 0};
    uint8_t digest[16];
    md5_update(&ctx, data, len);
    md5_final(&ctx, digest);
    hex_encode(digest, 16, out);
}

void dsscc_sha1_hex(const uint8_t *data, size_t len, char out[41]) {
    Sha1Ctx ctx;
    uint8_t digest[20];
    ctx.h[0] = 0x67452301u; ctx.h[1] = 0xEFCDAB89u; ctx.h[2] = 0x98BADCFEu;
    ctx.h[3] = 0x10325476u; ctx.h[4] = 0xC3D2E1F0u;
    ctx.total = 0;
    ctx.block_len = 0;
    sha1_update(&ctx, data, len);
    sha1_final(&ctx, digest);
    hex_encode(digest, 20, out);
}

int dsscc_compute_rom_hashes(const char *path, DssccRomHashes *out) {
    FILE *file = fopen(path, "rb");
    if (!file) return -1;
    Md5Ctx md5 = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0, {0}, 0};
    Sha1Ctx sha1;
    sha1.h[0] = 0x67452301u; sha1.h[1] = 0xEFCDAB89u; sha1.h[2] = 0x98BADCFEu;
    sha1.h[3] = 0x10325476u; sha1.h[4] = 0xC3D2E1F0u;
    sha1.total = 0;
    sha1.block_len = 0;
    uint8_t buffer[65536];
    uint32_t crc = 0;
    uint64_t size = 0;
    size_t read;
    /* Feed the incremental CRC through the one-shot helper by keeping the
     * raw (pre-inversion) state in `crc`: dsscc_crc32 inverts on entry/exit,
     * so chaining works when passing the previous return value back in. */
    while ((read = fread(buffer, 1, sizeof(buffer), file)) > 0) {
        crc = dsscc_crc32(buffer, read, crc);
        md5_update(&md5, buffer, read);
        sha1_update(&sha1, buffer, read);
        size += read;
    }
    int had_error = ferror(file);
    fclose(file);
    if (had_error || size == 0) return -1;
    uint8_t digest[20];
    md5_final(&md5, digest);
    hex_encode(digest, 16, out->md5);
    sha1_final(&sha1, digest);
    hex_encode(digest, 20, out->sha1);
    snprintf(out->crc, sizeof(out->crc), "%08X", crc);
    out->size = size;
    return 0;
}

/* ---- SHA-256 (FIPS 180-4) ---- */

typedef struct {
    uint32_t h[8];
    uint64_t total;
    uint8_t block[64];
    size_t block_len;
} Sha256Ctx;

static const uint32_t SHA256_K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

static uint32_t rotr32(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static void sha256_block(Sha256Ctx *ctx, const uint8_t *block) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[i * 4] << 24) | ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) | (uint32_t)block[i * 4 + 3];
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = ctx->h[0], b = ctx->h[1], c = ctx->h[2], d = ctx->h[3];
    uint32_t e = ctx->h[4], f = ctx->h[5], g = ctx->h[6], h = ctx->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + s1 + ch + SHA256_K[i] + w[i];
        uint32_t s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = s0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    ctx->h[0] += a; ctx->h[1] += b; ctx->h[2] += c; ctx->h[3] += d;
    ctx->h[4] += e; ctx->h[5] += f; ctx->h[6] += g; ctx->h[7] += h;
}

static void sha256_update(Sha256Ctx *ctx, const uint8_t *data, size_t len) {
    ctx->total += len;
    while (len > 0) {
        size_t take = 64 - ctx->block_len;
        if (take > len) take = len;
        memcpy(ctx->block + ctx->block_len, data, take);
        ctx->block_len += take;
        data += take;
        len -= take;
        if (ctx->block_len == 64) {
            sha256_block(ctx, ctx->block);
            ctx->block_len = 0;
        }
    }
}

void dsscc_sha256_hex(const uint8_t *data, size_t len, char out[65]) {
    Sha256Ctx ctx;
    ctx.h[0] = 0x6a09e667; ctx.h[1] = 0xbb67ae85; ctx.h[2] = 0x3c6ef372; ctx.h[3] = 0xa54ff53a;
    ctx.h[4] = 0x510e527f; ctx.h[5] = 0x9b05688c; ctx.h[6] = 0x1f83d9ab; ctx.h[7] = 0x5be0cd19;
    ctx.total = 0;
    ctx.block_len = 0;
    sha256_update(&ctx, data, len);
    uint64_t bits = ctx.total * 8;
    uint8_t pad = 0x80;
    sha256_update(&ctx, &pad, 1);
    uint8_t zero = 0;
    while (ctx.block_len != 56) sha256_update(&ctx, &zero, 1);
    uint8_t len_bytes[8];
    for (int i = 0; i < 8; i++) len_bytes[i] = (uint8_t)(bits >> (56 - 8 * i));
    memcpy(ctx.block + ctx.block_len, len_bytes, 8);
    sha256_block(&ctx, ctx.block);
    uint8_t digest[32];
    for (int i = 0; i < 8; i++) {
        digest[i * 4] = (uint8_t)(ctx.h[i] >> 24);
        digest[i * 4 + 1] = (uint8_t)(ctx.h[i] >> 16);
        digest[i * 4 + 2] = (uint8_t)(ctx.h[i] >> 8);
        digest[i * 4 + 3] = (uint8_t)(ctx.h[i] & 0xFF);
    }
    hex_encode(digest, 32, out);
}
