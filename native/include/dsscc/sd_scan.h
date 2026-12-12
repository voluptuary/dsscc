#ifndef DSSCC_SD_SCAN_H
#define DSSCC_SD_SCAN_H

#include <stddef.h>
#include <stdint.h>

#include "dsscc/providers.h"

typedef struct {
    const char *relative;
    const char *size;
    const char *image_path;
} DssccExistingEntry;

typedef struct {
    char *rom_path;
    char *title;
    char *system;
    char *relative;
    char *image_path;
    char *size;
} DssccSdAddition;

typedef struct {
    char *relative;
    char *size;
    char *image_path;
} DssccSdUpdate;

typedef struct {
    char *title;
    char *system;
    char *path;
    char *relative;
    char *diagnostic;
} DssccSdUnmatchedGame;

typedef struct {
    char *provider;
    char **relatives;
    size_t count;
} DssccSdProviderGroup;

typedef struct {
    int cancelled;
    size_t files;
    size_t matched_files;
    size_t skipped_existing;
    size_t cache_hits;
    DssccSdAddition *additions;
    size_t additions_len;
    DssccSdUpdate *updates;
    size_t updates_len;
    char **unmatched;
    size_t unmatched_len;
    DssccSdUnmatchedGame *unmatched_games;
    size_t unmatched_games_len;
    char **download_errors;
    size_t download_errors_len;
    DssccSdProviderGroup *provider_groups;
    size_t provider_groups_len;
} DssccSdScanResult;

typedef struct {
    DssccProviders *providers;
    const char *base_dir;        /* app dir (parent of the cache dir) */
    const char *folder;          /* Named_Boxarts / Named_Snaps / Named_Titles */
    const char *local_pack_root; /* NULL/empty when unconfigured */
    int local_priority;
    int include_gba;
    int use_hash_matching;
    int auto_fallback;
    const DssccExistingEntry *existing;
    size_t existing_len;
    /* Returns 1 to try fallback providers, 0 to skip the image. */
    int (*prompt_fallback)(void *ctx, const char *system, const char *art_name,
                           const char *error);
    void *prompt_ctx;
    /* current/total < 0 means indeterminate. */
    void (*progress)(void *ctx, const char *heading, long current, long total,
                     const char *detail);
    void *progress_ctx;
    int *cancel_flag;
} DssccSdScanOptions;

int dsscc_sd_scan(const DssccSdScanOptions *options, const char *root,
                  const char *const *size_names, size_t size_count,
                  DssccSdScanResult *out);
void dsscc_sd_scan_result_free(DssccSdScanResult *result);

/* Mirrors validate_custom_art_name: returns malloc'd cleaned name or NULL. */
char *dsscc_validate_custom_art_name(const char *value);

#endif
