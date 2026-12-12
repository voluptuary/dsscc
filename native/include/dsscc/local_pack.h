#ifndef DSSCC_LOCAL_PACK_H
#define DSSCC_LOCAL_PACK_H

#include <stddef.h>
#include <stdint.h>

#include "dsscc/providers.h"

typedef struct DssccLocalPack DssccLocalPack;

/* Enumerates the pack under root (image files only, sorted). NULL on error. */
DssccLocalPack *dsscc_local_pack_load(const char *root);
void dsscc_local_pack_free(DssccLocalPack *pack);
const char *dsscc_local_pack_root(const DssccLocalPack *pack);
size_t dsscc_local_pack_file_count(const DssccLocalPack *pack);

/* Optional validation override (default: core structural check). */
typedef int (*DssccValidateImageFn)(void *ctx, const uint8_t *data, size_t len);
void dsscc_local_pack_set_validator(DssccLocalPack *pack, DssccValidateImageFn fn, void *ctx);

/* Search mirroring Providers.search_local_pack_many. regions may be NULL
 * (then region_allowed defaults to true, priority to 0). Returns 0 with
 * 1..max_results results (max_results < 1 means unlimited) or -1 on miss. */
int dsscc_local_pack_search(DssccLocalPack *pack, const char *query, const char *system,
                            int respect_regions, const DssccRegionFilter *regions,
                            int max_results, DssccProviderResults *out);

/* Exact-name probe without reading image bytes: 0 + malloc'd path when an
 * exactly-named file exists in the console scope, 1 when not, -1 on error. */
int dsscc_local_pack_exact_path(DssccLocalPack *pack, const char *query,
                                const char *system, char **path_out);

/* Whether a local result exactly names this ROM title (filename or a
 * release folder), ported from local_art_result_is_exact_for_title. */
int dsscc_local_pack_result_is_exact(const DssccLocalPack *pack, const char *title,
                                     const char *source_path);

#endif
