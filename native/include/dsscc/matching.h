#ifndef DSSCC_MATCHING_H
#define DSSCC_MATCHING_H

#include <stddef.h>

/* String set used for title tokens / regions. Items are owned copies,
 * kept sorted and unique. */
typedef struct {
    char **items;
    size_t len;
    size_t cap;
} DssccStrSet;

void dsscc_strset_init(DssccStrSet *set);
void dsscc_strset_free(DssccStrSet *set);
int dsscc_strset_contains(const DssccStrSet *set, const char *value);
void dsscc_strset_add(DssccStrSet *set, const char *value);
size_t dsscc_strset_intersection_count(const DssccStrSet *a, const DssccStrSet *b);
int dsscc_strset_equal(const DssccStrSet *a, const DssccStrSet *b);
int dsscc_strset_is_subset(const DssccStrSet *a, const DssccStrSet *b);
int dsscc_strset_intersects(const DssccStrSet *a, const DssccStrSet *b);

/* All returned strings are malloc'd and must be freed by the caller. */
char *dsscc_strip_nointro_tags(const char *title, int preserve_regions);
char *dsscc_clean_title(const char *value);
char *dsscc_normalize_for_match(const char *value);
/* Key for exact indexes that never collapses distinct titles onto "". */
char *dsscc_exact_index_key(const char *value);

void dsscc_tokens_for_match(const char *value, DssccStrSet *out);
void dsscc_content_tokens(const char *value, DssccStrSet *out);
void dsscc_region_tokens(const char *value, DssccStrSet *out);
/* Region buckets used by the app: "USA", "Europe", "Japan", "Other". */
void dsscc_title_regions(const char *title, DssccStrSet *out);
/* Regions only when a parenthetical region tag is present (else empty). */
void dsscc_explicit_title_regions(const char *title, DssccStrSet *out);
/* Filename with a supported extension stripped (malloc'd). */
char *dsscc_title_filename(const char *value);

int dsscc_title_search_compatible(const char *query, const char *candidate);
double dsscc_title_match_score(const char *query, const char *candidate);
int dsscc_regions_conflict(const char *query, const char *candidate);
int dsscc_variant_rank(const char *title);

/* Precomputed artwork-name index for find_boxart_name. */
typedef struct {
    char *normalized;
    const char *name; /* borrowed */
    DssccStrSet tokens;
    DssccStrSet content;
    DssccStrSet regions;
} DssccNameEntry;

DssccNameEntry *dsscc_precompute_name_index(const char *const *names, size_t count);
void dsscc_free_name_index(DssccNameEntry *entries, size_t count);

/* Returns a borrowed pointer to the matching index entry name, or NULL. */
const char *dsscc_find_boxart_name(const char *path_name, const char *title,
                                   const DssccNameEntry *entries, size_t count);

/* Precomputed per-query scoring stats (see DssccNameEntry). */
typedef struct {
    char *normalized;
    DssccStrSet tokens;
    DssccStrSet content;
    DssccStrSet regions;
} DssccQueryStats;

void dsscc_query_stats_init(DssccQueryStats *stats, const char *value);
void dsscc_query_stats_free(DssccQueryStats *stats);
int dsscc_compatible_from_stats(const DssccStrSet *query_content,
                                const DssccStrSet *cand_content,
                                const char *query_normalized,
                                const char *cand_normalized);
double dsscc_score_from_stats(const DssccQueryStats *query, const DssccNameEntry *cand);

#endif
