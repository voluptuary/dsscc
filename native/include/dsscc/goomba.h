#ifndef DSSCC_GOOMBA_H
#define DSSCC_GOOMBA_H

#include <stddef.h>
#include <stdint.h>

#define DSSCC_MAX_SAVE_SIZE 0x8000
#define DSSCC_MAX_ARCHIVE_INPUT_SIZE 0x100000
#define DSSCC_ARCHIVE_SIZE 0x10000
#define DSSCC_FLASHGBX_MBC3_RTC_SIZE 0x30
#define DSSCC_GB_MODE_GB 0
#define DSSCC_GB_MODE_GBC_SGB 3
#define DSSCC_CONFIG_GB_MODE_MASK 0x0C

typedef struct {
    char *title; /* owned */
    uint8_t *data;
    size_t len;
    uint32_t checksum;
} DssccGoombaSave;

typedef struct {
    DssccGoombaSave *items;
    size_t len;
    size_t cap;
} DssccGoombaSaves;

void dsscc_goomba_saves_free(DssccGoombaSaves *saves);

typedef struct {
    char *title; /* owned */
    uint32_t checksum;
    int mapper_type;
    long ram_size; /* valid when has_ram_size */
    int has_ram_size;
    int cgb_compatible;
} DssccGbRomInfo;

typedef struct {
    DssccGbRomInfo *records;
    size_t records_len;
    size_t records_cap;
    struct {
        char *key;
        size_t record_index;
    } *keys;
    size_t keys_len;
    size_t keys_cap;
} DssccGbRomIndex;

void dsscc_gb_rom_index_free(DssccGbRomIndex *index);

/* LZO1X codec. Outputs are malloc'd. Errors reported via errbuf. */
int dsscc_lzo1x_decompress(const uint8_t *data, size_t len, size_t max_output,
                           uint8_t **out, size_t *out_len, char *errbuf, size_t errbuf_size);
int dsscc_lzo1x_compress(const uint8_t *data, size_t len,
                         uint8_t **out, size_t *out_len, char *errbuf, size_t errbuf_size);
int dsscc_lzo1x_literal_compress(const uint8_t *data, size_t len,
                                 uint8_t **out, size_t *out_len, char *errbuf, size_t errbuf_size);

/* Archive operations. */
int dsscc_extract_goomba_saves(const uint8_t *data, size_t len,
                               DssccGoombaSaves *out, char *errbuf, size_t errbuf_size);
int dsscc_build_goomba_archive(const DssccGoombaSave *saves, size_t count,
                               int gameboy_mode, uint8_t **out, size_t *out_len,
                               char *errbuf, size_t errbuf_size);
int dsscc_merge_goomba_archive(const uint8_t *data, size_t len,
                               const DssccGoombaSave *incoming, size_t incoming_count,
                               int gameboy_mode /* -1 = preserve */,
                               uint8_t **out, size_t *out_len,
                               char *errbuf, size_t errbuf_size);

/* ROM header helpers. */
int dsscc_rom_checksum(const uint8_t *rom, size_t len, uint32_t *out,
                       char *errbuf, size_t errbuf_size);
int dsscc_rom_title(const uint8_t *rom, size_t len, char **out,
                    char *errbuf, size_t errbuf_size);

/* Scans root recursively for .gb/.gbc ROMs (reads only the first 16 KiB). */
int dsscc_scan_gb_rom_index(const char *root,
                            void (*progress)(void *ctx, size_t current, size_t total,
                                             const char *path),
                            void *progress_ctx, DssccGbRomIndex *out,
                            char *errbuf, size_t errbuf_size);

/* Finds the unique ROM matching a .sav filename (borrowed info pointer). */
int dsscc_match_save_to_rom_info(const DssccGbRomIndex *index, const char *save_path,
                                 const DssccGbRomInfo **out, char *errbuf, size_t errbuf_size);

/* Strips the 48-byte MBC3 RTC trailer when present/recognized. */
int dsscc_strip_mbc3_rtc_trailer(const uint8_t *data, size_t len,
                                 const DssccGbRomInfo *info,
                                 uint8_t **out, size_t *out_len, int *stripped);

char *dsscc_save_filename(const char *title);

/* Bounded read (fails when file exceeds maximum) and atomic write. */
int dsscc_read_bounded_file(const char *path, size_t maximum, const char *description,
                            uint8_t **out, size_t *out_len, char *errbuf, size_t errbuf_size);
int dsscc_write_bytes_atomic(const char *path, const uint8_t *data, size_t len);

#endif
