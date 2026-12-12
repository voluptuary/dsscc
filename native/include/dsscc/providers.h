#ifndef DSSCC_PROVIDERS_H
#define DSSCC_PROVIDERS_H

#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "dsscc/matching.h"

/* ------------------------------------------------------------------ */
/* Transport abstraction (WinHTTP in the GUI, mocks in tests)          */
/* ------------------------------------------------------------------ */

typedef struct {
    void *ctx;
    /* Returns 0 on transport success (HTTP status in *http_status when
     * non-NULL; may be an HTTP error status with a body), -1 on network
     * failure. *out is malloc'd. Headers are alternating name/value pairs. */
    int (*get)(void *ctx, const char *url, const char *const *headers,
               size_t header_count, uint8_t **out, size_t *out_len, int *http_status);
    int (*post)(void *ctx, const char *url, const char *body, const char *content_type,
                const char *const *headers, size_t header_count,
                uint8_t **out, size_t *out_len, int *http_status);
    /* Optional image validation (decoded-image check); NULL = core magic check. */
    int (*validate_image)(void *ctx, const uint8_t *data, size_t len);
    /* Optional sleep hook for retry backoff (seconds); NULL = no sleep. */
    void (*sleep)(void *ctx, double seconds);
} DssccTransport;

typedef struct {
    void *ctx;
    int (*region_allowed)(void *ctx, const char *title);
    int (*region_priority)(void *ctx, const char *title);
} DssccRegionFilter;

typedef struct {
    const char *tgdb_key;
    const char *ss_dev_id;
    const char *ss_dev_pass;
    const char *ss_user;
    const char *ss_pass;
    const char *igdb_client_id;
    const char *igdb_secret;
    /* IGDB access token + refresher (GUI-owned OAuth). The refresher is
     * called on 401 and must update *token (malloc'd copy stored by caller
     * contract: refresher returns a malloc'd token or NULL). */
    const char *igdb_token;
    char *(*igdb_refresh_token)(void *ctx);
    void *igdb_ctx;
} DssccCredentials;

/* One artwork hit. image_data is owned; label/provider are owned strings. */
typedef struct {
    char *provider;
    char *label;
    char *system; /* borrowed from caller-owned string table duplicates */
    char *source_path; /* owned, Local Pack only (else NULL) */
    uint8_t *image_data;
    size_t image_len;
} DssccProviderResult;

typedef struct {
    DssccProviderResult *items;
    size_t len;
    size_t cap;
} DssccProviderResults;

void dsscc_provider_results_free(DssccProviderResults *results);
/* Appends a result taking ownership of image_data. 0 on success. */
int dsscc_results_push(DssccProviderResults *out, const char *provider,
                       const char *label, const char *system,
                       uint8_t *image_data, size_t image_len);

/* ------------------------------------------------------------------ */
/* Systems table                                                       */
/* ------------------------------------------------------------------ */

typedef struct {
    const char *name;
    const char *repo;
    const char *extensions[5]; /* NULL-terminated, at least one entry */
} DssccSystemInfo;

const DssccSystemInfo *dsscc_systems(size_t *count_out);
const DssccSystemInfo *dsscc_system_by_name(const char *name);
const char *dsscc_system_for_extension(const char *extension); /* borrowed or NULL */
const char *dsscc_libretro_repo(const char *system);           /* borrowed */

/* Platform-name alias tables. kind: 0=TheGamesDB, 1=ScreenScraper, 2=IGDB.
 * Returns a borrowed static array (count via out param) or NULL. */
const char *const *dsscc_platform_aliases(int kind, const char *system, size_t *count_out);

/* Structural image validity check used when no transport validator is set. */
int dsscc_image_bytes_valid_core(const uint8_t *data, size_t len);

/* ------------------------------------------------------------------ */
/* Provider context (caches)                                           */
/* ------------------------------------------------------------------ */

typedef struct {
    char *key_system;
    char *key_folder;
    DssccNameEntry *entries;
    char **names; /* sorted allowed names (borrowed pointers into entries owner) */
    size_t count;
} LibretroEntriesCache;

typedef struct {
    char *name;
    char *slug; /* IGDB only, may be NULL */
    int id;
} PlatformEntry;

typedef struct DssccProviders {
    DssccTransport transport;
    DssccCredentials credentials;
    DssccRegionFilter regions;
    char *cache_dir; /* e.g. "<base>/DS Style Thumbnail Scraper Cache" */
    /* Borrowed GBA library titles/codes for Libretro alias queries. */
    const char *const *gba_titles;
    const char *const *gba_codes;
    size_t gba_library_len;

    /* Libretro negatives + single-entry caches. */
    char *libretro_fail_system;
    char *libretro_fail_folder;
    time_t libretro_fail_until;
    char *libretro_tree_repo;
    void *libretro_tree_json; /* owned DssccJson* tree array */
    LibretroEntriesCache entries_cache;

    /* TheGamesDB platform memo + failure. */
    PlatformEntry *tgdb_platforms;
    size_t tgdb_platforms_len;
    int tgdb_platforms_loaded;
    time_t tgdb_platforms_fail_until;
    char tgdb_platforms_fail_msg[256];

    /* ScreenScraper systems memo + failure. */
    char **ss_system_names; /* flattened parallel arrays */
    char **ss_system_ids;
    size_t ss_systems_len;
    int ss_systems_loaded;
    time_t ss_systems_fail_until;
    char ss_systems_fail_msg[256];

    char last_error[256];

    /* IGDB platform catalog memo + failure. */
    PlatformEntry *igdb_platforms;
    size_t igdb_platforms_len;
    int igdb_platforms_loaded;
    time_t igdb_platforms_fail_until;
    char igdb_platforms_fail_msg[256];
} DssccProviders;

void dsscc_providers_init(DssccProviders *providers, const DssccTransport *transport,
                          const DssccCredentials *credentials, const char *cache_dir);
void dsscc_providers_free(DssccProviders *providers);

/* ------------------------------------------------------------------ */
/* Libretro                                                            */
/* ------------------------------------------------------------------ */

char *dsscc_libretro_tree_url(const char *system);
char *dsscc_libretro_raw_url(const char *system, const char *folder, const char *name);

/* Loads (or returns cached) artwork names for system/folder.
 * Returns 0 and fills *names_out (malloc'd char** + count) on success. */
int dsscc_libretro_load_index(DssccProviders *providers, const char *system,
                              const char *folder, char ***names_out, size_t *count_out);
void dsscc_free_string_list(char **names, size_t count);

/* Finds the best Libretro artwork filename for query (SD-scan semantics:
 * no region filtering). Returns borrowed name from the cached index. */
const char *dsscc_libretro_find_name(DssccProviders *providers, const char *query,
                                     const char *system, const char *folder);

/* ------------------------------------------------------------------ */
/* Provider searches (name-based). max_results < 0 means provider      */
/* defaults (TGDB/SS/IGDB cap at 20 here as in Python fallback).       */
/* ------------------------------------------------------------------ */

int dsscc_search_thegamesdb(DssccProviders *providers, const char *query,
                            const char *system, int max_results,
                            DssccProviderResults *out);
int dsscc_search_screenscraper(DssccProviders *providers, const char *query,
                               const char *system, int max_results,
                               DssccProviderResults *out);
int dsscc_search_igdb(DssccProviders *providers, const char *query,
                      const char *system, int max_results,
                      DssccProviderResults *out);

int dsscc_provider_is_configured(const DssccProviders *providers, const char *provider);
/* Validated binary fetch (size cap + image validation) for raw artwork. */
int dsscc_http_get_bytes(DssccProviders *providers, const char *url,
                         uint8_t **out, size_t *out_len);
int dsscc_search_libretro(DssccProviders *providers, const char *query,
                          const char *system, const char *folder, int max_results,
                          DssccProviderResults *out);
/* Tries providers after after_provider (NULL/"Libretro" starts at TheGamesDB)
 * in the fixed order Libretro -> TheGamesDB -> ScreenScraper -> IGDB. */
int dsscc_search_fallback(DssccProviders *providers, const char *query,
                          const char *system, const char *folder,
                          const char *after_provider, const char *prior_errors,
                          int max_results, DssccProviderResults *out);

/* Hash searches: hashes from dsscc_compute_rom_hashes (crc/md5/sha1 hex).
 * Returns 0 when a result was found. */
int dsscc_search_thegamesdb_hash(DssccProviders *providers, const char *const *hash_values,
                                 const char *query, const char *system,
                                 DssccProviderResults *out);
int dsscc_search_screenscraper_hash(DssccProviders *providers, const char *rom_path,
                                    const char *crc, const char *md5, const char *sha1,
                                    uint64_t rom_size, const char *query,
                                    const char *system, DssccProviderResults *out);

#endif
