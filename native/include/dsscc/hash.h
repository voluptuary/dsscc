#ifndef DSSCC_HASH_H
#define DSSCC_HASH_H

#include <stddef.h>
#include <stdint.h>

uint32_t dsscc_crc32(const uint8_t *data, size_t len, uint32_t crc);
/* Writes lowercase hex digests (NUL-terminated by caller-sized buffers:
 * md5 needs 33 bytes, sha1 needs 41). */
void dsscc_md5_hex(const uint8_t *data, size_t len, char out[33]);
void dsscc_sha1_hex(const uint8_t *data, size_t len, char out[41]);
/* SHA-256 hex (needs 65 bytes). */
void dsscc_sha256_hex(const uint8_t *data, size_t len, char out[65]);

/* Streaming ROM hash: returns 0 on success, -1 on IO error. */
typedef struct {
    char crc[9];
    char md5[33];
    char sha1[41];
    uint64_t size;
} DssccRomHashes;

int dsscc_compute_rom_hashes(const char *path, DssccRomHashes *out);

#endif
