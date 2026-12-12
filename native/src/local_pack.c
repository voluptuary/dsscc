#include "dsscc/local_pack.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "fs_walk.h"

#ifndef S_IFMT
#define S_IFMT 0170000
#endif
#ifndef S_IFDIR
#define S_IFDIR 0040000
#endif

/* ------------------------------------------------------------------ */
/* Small helpers                                                       */
/* ------------------------------------------------------------------ */

static char *xstrdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char *copy = malloc(n);
    if (copy) memcpy(copy, s, n);
    return copy;
}

static int str_in_table(const char *const *table, size_t count, const char *value) {
    for (size_t i = 0; i < count; i++) {
        if (strcmp(table[i], value) == 0) return 1;
    }
    return 0;
}
#define IN_TABLE(table, value) \
    str_in_table((table), sizeof(table) / sizeof((table)[0]), (value))

static int ci_cmp(const char *a, const char *b) {
    while (*a && *b) {
        int ca = tolower((unsigned char)*a);
        int cb = tolower((unsigned char)*b);
        if (ca != cb) return ca - cb;
        a++; b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

static int ends_with_ci(const char *text, const char *suffix) {
    size_t tl = strlen(text), sl = strlen(suffix);
    if (tl < sl) return 0;
    for (size_t i = 0; i < sl; i++) {
        if (tolower((unsigned char)text[tl - sl + i]) != tolower((unsigned char)suffix[i])) return 0;
    }
    return 1;
}

static const char *file_ext(const char *path) {
    const char *base = strrchr(path, '/');
    const char *bslash = strrchr(path, '\\');
    if (bslash && (!base || bslash > base)) base = bslash;
    base = base ? base + 1 : path;
    const char *dot = strrchr(base, '.');
    return (dot && dot != base) ? dot : "";
}

/* Python _squash_folder_name: casefold, & -> and, keep [a-z0-9] only. */
static char *squash_key(const char *value) {
    const char *text = value ? value : "";
    size_t cap = strlen(text) * 3 + 1;
    char *out = malloc(cap);
    if (!out) return NULL;
    size_t write = 0;
    for (size_t i = 0; text[i]; i++) {
        unsigned char c = (unsigned char)text[i];
        if (c == '&') {
            memcpy(out + write, "and", 3);
            write += 3;
        } else if (c >= 'A' && c <= 'Z') {
            out[write++] = (char)tolower(c);
        } else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            out[write++] = (char)c;
        }
        /* All other bytes (including UTF-8 continuation) are dropped,
         * matching the Python regex on the casefolded string. */
    }
    out[write] = '\0';
    return out;
}

/* Folder lookup keys: full squashed name, then squashed name with any
 * (...) or [...] segments removed (only when properly closed). */
static void folder_keys(const char *folder, char **full_out, char **bare_out) {
    *full_out = squash_key(folder);
    /* Build bare string: drop parenthesized/bracketed segments. */
    const char *text = folder ? folder : "";
    char *bare = malloc(strlen(text) + 1);
    size_t write = 0;
    if (bare) {
        for (size_t i = 0; text[i]; i++) {
            char c = text[i];
            if (c == '(' || c == '[') {
                char close = c == '(' ? ')' : ']';
                const char *end = strchr(text + i + 1, close);
                if (end) { i = (size_t)(end - text); continue; }
            }
            bare[write++] = c;
        }
        bare[write] = '\0';
    }
    *bare_out = squash_key(bare);
    free(bare);
}

/* ------------------------------------------------------------------ */
/* Folder ownership tables                                             */
/* ------------------------------------------------------------------ */

typedef struct {
    char *key;
    DssccStrSet owners;
} OwnerEntry;

typedef struct {
    OwnerEntry *specific;
    size_t specific_len, specific_cap;
    OwnerEntry *broad;
    size_t broad_len, broad_cap;
    int built;
} OwnerTables;

static OwnerTables g_owners;

static void owner_add(OwnerEntry **table, size_t *len, size_t *cap,
                      const char *key, const char *owner) {
    if (!key || !key[0]) return;
    for (size_t i = 0; i < *len; i++) {
        if (strcmp((*table)[i].key, key) == 0) {
            dsscc_strset_add(&(*table)[i].owners, owner);
            return;
        }
    }
    if (*len == *cap) {
        size_t new_cap = *cap ? *cap * 2 : 64;
        OwnerEntry *grown = realloc(*table, new_cap * sizeof(OwnerEntry));
        if (!grown) return;
        *table = grown;
        *cap = new_cap;
    }
    OwnerEntry *entry = &(*table)[(*len)++];
    entry->key = xstrdup(key);
    dsscc_strset_init(&entry->owners);
    dsscc_strset_add(&entry->owners, owner);
}

static void owner_add_name(OwnerEntry **table, size_t *len, size_t *cap,
                           const char *folder_name, const char *owner) {
    char *key = squash_key(folder_name);
    owner_add(table, len, cap, key, owner);
    free(key);
}

typedef struct {
    const char *system;
    const char *const *aliases;
    size_t count;
} AliasRow;

static const char *const AL_GBA[] = {"Nintendo GBA"};
static const char *const AL_GB[] = {
    "Original Game Boy", "Nintendo Original Game Boy", "Game Boy Original",
    "Game Boy Classic", "Game Boy DMG", "Nintendo Game Boy DMG", "DMG",
};
static const char *const AL_GBC[] = {
    "Game Boy Colour", "Nintendo Game Boy Colour", "Game Boy Color GBC",
    "Game Boy Color CGB", "Nintendo GBC", "GB Color", "GB Colour", "CGB",
};
static const char *const AL_NES[] = {
    "Original Nintendo", "Original Nintendo Entertainment System", "Nintendo NES",
    "Nintendo 8-bit", "8-bit Nintendo", "Family Computer",
    "Nintendo Family Computer", "Nintendo Famicom", "NES Famicom",
    "Famicom NES", "Nintendo NES Famicom", "FC",
};
static const char *const AL_MS[] = {
    "Master System Mark III", "Master System Mark 3", "Sega Master System Mark 3",
    "Sega Mark III", "Sega Mark 3", "Mark 3", "SMS", "Sega SMS",
};
static const char *const AL_GG[] = {"Sega GG", "GG", "Game Gear GG", "Sega Game Gear GG"};
static const char *const AL_PCE[] = {
    "PC Engine TurboGrafx-16", "TurboGrafx-16 PC Engine",
    "TurboGrafx-16 and PC Engine", "PC Engine and TurboGrafx-16",
    "NEC TurboGrafx-16", "NEC TurboGrafx", "TurboGrafx", "TG16", "TGFX16", "PCE", "NEC PCE",
};
static const char *const AL_NGP[] = {"NGP", "SNK NGP", "Neo Geo Pocket NGP"};
static const char *const AL_NGPC[] = {
    "Neo Geo Pocket Colour", "SNK Neo Geo Pocket Colour",
    "Neo Geo Pocket Color NGPC", "SNK NGPC", "NGPC", "NGP Color", "NGP Colour",
};
static const char *const AL_SG[] = {"Sega Game 1000"};
static const char *const AL_SC[] = {"Sega SC-3000"};
static const char *const AL_COLECO[] = {"Coleco Vision"};
static const char *const AL_ATARI[] = {
    "Atari 2600 VCS", "Atari VCS", "Atari Video Computer System",
    "Atari 2600 Video Computer System", "Atari 2600 Jr", "2600",
};

static const AliasRow LOCAL_ALIASES[] = {
    {"Game Boy Advance", AL_GBA, sizeof(AL_GBA) / sizeof(AL_GBA[0])},
    {"Game Boy", AL_GB, sizeof(AL_GB) / sizeof(AL_GB[0])},
    {"Game Boy Color", AL_GBC, sizeof(AL_GBC) / sizeof(AL_GBC[0])},
    {"Nintendo Entertainment System", AL_NES, sizeof(AL_NES) / sizeof(AL_NES[0])},
    {"Master System", AL_MS, sizeof(AL_MS) / sizeof(AL_MS[0])},
    {"Game Gear", AL_GG, sizeof(AL_GG) / sizeof(AL_GG[0])},
    {"PC Engine", AL_PCE, sizeof(AL_PCE) / sizeof(AL_PCE[0])},
    {"Neo Geo Pocket", AL_NGP, sizeof(AL_NGP) / sizeof(AL_NGP[0])},
    {"Neo Geo Pocket Color", AL_NGPC, sizeof(AL_NGPC) / sizeof(AL_NGPC[0])},
    {"SG-1000", AL_SG, sizeof(AL_SG) / sizeof(AL_SG[0])},
    {"SC-3000", AL_SC, sizeof(AL_SC) / sizeof(AL_SC[0])},
    {"ColecoVision", AL_COLECO, sizeof(AL_COLECO) / sizeof(AL_COLECO[0])},
    {"Atari 2600", AL_ATARI, sizeof(AL_ATARI) / sizeof(AL_ATARI[0])},
};

static const char *const OTHER_CONSOLE_FOLDERS[] = {
    "SNES", "Super NES", "Super Nintendo", "Super Nintendo Entertainment System",
    "Nintendo Super Nintendo Entertainment System", "Super Famicom",
    "Nintendo Super Famicom", "SFC",
    "Nintendo 64", "N64", "GameCube", "Nintendo GameCube", "Wii", "Nintendo Wii",
    "Nintendo DS", "NDS", "Nintendo DSi", "Nintendo 3DS", "3DS",
    "Virtual Boy", "Nintendo Virtual Boy", "Pokemon Mini",
    "Famicom Disk System", "Nintendo Famicom Disk System", "FDS",
    "Genesis", "Sega Genesis", "Mega Drive", "Sega Mega Drive", "Genesis Mega Drive",
    "Sega Genesis Mega Drive", "Mega Drive Genesis", "Sega Mega Drive Genesis",
    "Sega CD", "Mega CD", "Sega Mega CD", "Sega 32X", "32X", "Sega Saturn", "Saturn",
    "Sega Dreamcast", "Dreamcast",
    "PC Engine CD", "TurboGrafx CD", "TurboGrafx-16 CD", "SuperGrafx", "PC Engine SuperGrafx",
    "Neo Geo", "SNK Neo Geo", "Neo Geo AES", "Neo Geo MVS", "Neo Geo CD",
    "Atari 5200", "Atari 7800", "Atari Lynx", "Lynx", "Atari Jaguar", "Jaguar",
    "PlayStation", "Sony PlayStation", "PS1", "PSX", "PlayStation 2", "PS2", "PSP",
    "PlayStation Portable",
    "3DO", "Intellivision", "Mattel Intellivision", "Arcade", "MAME", "FBNeo",
};

#define OTHER_CONSOLE_OWNER "<other console>"

static void ensure_owners(void) {
    if (g_owners.built) return;
    g_owners.built = 1;
    size_t system_count = 0;
    const DssccSystemInfo *systems = dsscc_systems(&system_count);
    for (size_t i = 0; i < system_count; i++) {
        const char *system = systems[i].name;
        owner_add_name(&g_owners.specific, &g_owners.specific_len, &g_owners.specific_cap,
                       system, system);
        owner_add_name(&g_owners.specific, &g_owners.specific_len, &g_owners.specific_cap,
                       systems[i].repo, system);
        for (int kind = 0; kind < 3; kind++) {
            size_t alias_count = 0;
            const char *const *aliases = dsscc_platform_aliases(kind, system, &alias_count);
            for (size_t a = 0; aliases && a < alias_count; a++) {
                owner_add_name(&g_owners.specific, &g_owners.specific_len,
                               &g_owners.specific_cap, aliases[a], system);
            }
        }
        for (size_t l = 0; l < sizeof(LOCAL_ALIASES) / sizeof(LOCAL_ALIASES[0]); l++) {
            if (strcmp(LOCAL_ALIASES[l].system, system) != 0) continue;
            for (size_t a = 0; a < LOCAL_ALIASES[l].count; a++) {
                owner_add_name(&g_owners.specific, &g_owners.specific_len,
                               &g_owners.specific_cap, LOCAL_ALIASES[l].aliases[a], system);
            }
            break;
        }
    }
    owner_add_name(&g_owners.broad, &g_owners.broad_len, &g_owners.broad_cap,
                   "Nintendo", "Nintendo Entertainment System");
    for (size_t i = 0; i < sizeof(OTHER_CONSOLE_FOLDERS) / sizeof(OTHER_CONSOLE_FOLDERS[0]); i++) {
        owner_add_name(&g_owners.specific, &g_owners.specific_len, &g_owners.specific_cap,
                       OTHER_CONSOLE_FOLDERS[i], OTHER_CONSOLE_OWNER);
    }
}

static const OwnerEntry *find_owner(const OwnerEntry *table, size_t len, const char *key) {
    if (!key || !key[0]) return NULL;
    for (size_t i = 0; i < len; i++) {
        if (strcmp(table[i].key, key) == 0) return &table[i];
    }
    return NULL;
}

/* Fills specific/broad sets (initialized by caller). */
static void folder_owners(const char *folder, DssccStrSet *specific, DssccStrSet *broad) {
    ensure_owners();
    char *full = NULL, *bare = NULL;
    folder_keys(folder, &full, &bare);
    const char *keys[2] = {full, bare};
    for (int k = 0; k < 2; k++) {
        if (k == 1 && bare && full && strcmp(bare, full) == 0) break;
        const OwnerEntry *entry = find_owner(g_owners.specific, g_owners.specific_len, keys[k]);
        if (entry) {
            for (size_t i = 0; i < entry->owners.len; i++) {
                dsscc_strset_add(specific, entry->owners.items[i]);
            }
            break;
        }
        entry = find_owner(g_owners.broad, g_owners.broad_len, keys[k]);
        if (entry) {
            for (size_t i = 0; i < entry->owners.len; i++) {
                dsscc_strset_add(broad, entry->owners.items[i]);
            }
            break;
        }
    }
    free(full);
    free(bare);
}

/* ------------------------------------------------------------------ */
/* Art files                                                           */
/* ------------------------------------------------------------------ */

typedef struct {
    char *path;     /* full path */
    char *relative; /* posix-style, relative to pack root */
    char *name;     /* basename */
    char *title;    /* clean_title(name) */
    char *exact_key;
    int is_europe;
    DssccStrSet tokens; /* content tokens of title + parent parts */
    char **parent_parts;
    size_t parent_count;
} ArtFile;

typedef struct {
    char *token;
    size_t *indices;
    size_t len;
    size_t cap;
} TokenBucket;

typedef struct {
    char *system_key; /* casefolded system name */
    ArtFile **files;
    size_t count;
    int has_console;
    TokenBucket *buckets;
    size_t bucket_count;
    int buckets_built;
} ScopeEntry;

typedef struct {
    char *path_key;
    uint8_t *data;
    size_t len;
} DataCacheEntry;

struct DssccLocalPack {
    char *root;
    ArtFile *files;
    size_t len;
    ScopeEntry *scopes;
    size_t scopes_len;
    size_t scopes_cap;
    DataCacheEntry *data_cache;
    size_t data_cache_len;
    size_t data_cache_cap;
    DssccValidateImageFn validate_fn;
    void *validate_ctx;
};

static const char *const IMAGE_EXTENSIONS[] = {
    ".png", ".jpg", ".jpeg", ".bmp", ".webp", ".gif", ".tif", ".tiff", ".avif",
};

static int is_image_path(const char *path) {
    const char *ext = file_ext(path);
    for (size_t i = 0; i < sizeof(IMAGE_EXTENSIONS) / sizeof(IMAGE_EXTENSIONS[0]); i++) {
        if (ends_with_ci(ext, IMAGE_EXTENSIONS[i]) && strlen(ext) == strlen(IMAGE_EXTENSIONS[i])) {
            return 1;
        }
    }
    return 0;
}

static int cmp_strp(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

typedef struct {
    char **paths;
    size_t len;
    size_t cap;
} CollectCtx;

static int collect_cb(void *ctx, const char *path, int is_dir) {
    CollectCtx *collect = (CollectCtx *)ctx;
    if (is_dir) return 0;
    if (!is_image_path(path)) return 0;
    if (collect->len == collect->cap) {
        size_t new_cap = collect->cap ? collect->cap * 2 : 128;
        char **grown = realloc(collect->paths, new_cap * sizeof(char *));
        if (!grown) return 1;
        collect->paths = grown;
        collect->cap = new_cap;
    }
    collect->paths[collect->len++] = xstrdup(path);
    return 0;
}

static char **split_parts(const char *relative, size_t *count_out) {
    /* Split on '/', returning strdup'd components (no empty components). */
    char **parts = NULL;
    size_t count = 0, cap = 0;
    const char *p = relative;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        const char *slash = strchr(p, '/');
        size_t len = slash ? (size_t)(slash - p) : strlen(p);
        if (count == cap) {
            size_t new_cap = cap ? cap * 2 : 8;
            char **grown = realloc(parts, new_cap * sizeof(char *));
            if (!grown) break;
            parts = grown; cap = new_cap;
        }
        char *part = malloc(len + 1);
        if (!part) break;
        memcpy(part, p, len);
        part[len] = '\0';
        parts[count++] = part;
        p = slash ? slash + 1 : p + len;
    }
    *count_out = count;
    return parts;
}

static void free_split(char **parts, size_t count) {
    for (size_t i = 0; i < count; i++) free(parts[i]);
    free(parts);
}

DssccLocalPack *dsscc_local_pack_load(const char *root) {
    if (!root || !root[0]) return NULL;
    struct stat st;
    if (stat(root, &st) != 0 || !((st.st_mode & S_IFMT) == S_IFDIR)) return NULL;
    CollectCtx collect = {0};
    if (dsscc_walk_tree(root, collect_cb, &collect) != 0) {
        for (size_t i = 0; i < collect.len; i++) free(collect.paths[i]);
        free(collect.paths);
        return NULL;
    }
    if (collect.len > 1) qsort(collect.paths, collect.len, sizeof(char *), cmp_strp);
    DssccLocalPack *pack = calloc(1, sizeof(DssccLocalPack));
    if (!pack) {
        for (size_t i = 0; i < collect.len; i++) free(collect.paths[i]);
        free(collect.paths);
        return NULL;
    }
    size_t root_len = strlen(root);
    /* Strip trailing slashes from root for relative computation (keep "/"). */
    while (root_len > 1 && (root[root_len - 1] == '/' || root[root_len - 1] == '\\')) root_len--;
    pack->root = malloc(root_len + 1);
    if (pack->root) {
        memcpy(pack->root, root, root_len);
        pack->root[root_len] = '\0';
    }
    pack->files = calloc(collect.len ? collect.len : 1, sizeof(ArtFile));
    if (!pack->files) {
        free(pack->root);
        free(pack);
        for (size_t i = 0; i < collect.len; i++) free(collect.paths[i]);
        free(collect.paths);
        return NULL;
    }
    pack->len = collect.len;
    for (size_t i = 0; i < collect.len; i++) {
        ArtFile *art = &pack->files[i];
        art->path = collect.paths[i];
        const char *rel = art->path + root_len;
        while (*rel == '/' || *rel == '\\') rel++;
        art->relative = xstrdup(rel);
        /* Normalize separators to '/'. */
        if (art->relative) {
            for (char *p = art->relative; *p; p++) if (*p == '\\') *p = '/';
        }
        const char *base = strrchr(art->path, '/');
        const char *bslash = strrchr(art->path, '\\');
        if (bslash && (!base || bslash > base)) base = bslash;
        art->name = xstrdup(base ? base + 1 : art->path);
        art->title = dsscc_clean_title(art->name ? art->name : "");
        art->exact_key = dsscc_exact_index_key(art->title ? art->title : "");
        /* Parent parts + europe tokens + content tokens. */
        size_t part_count = 0;
        char **parts = split_parts(art->relative ? art->relative : "", &part_count);
        art->parent_count = part_count > 0 ? part_count - 1 : 0;
        art->parent_parts = calloc(art->parent_count ? art->parent_count : 1, sizeof(char *));
        dsscc_strset_init(&art->tokens);
        {
            DssccStrSet title_tokens;
            dsscc_strset_init(&title_tokens);
            dsscc_content_tokens(art->title ? art->title : "", &title_tokens);
            for (size_t t = 0; t < title_tokens.len; t++) {
                dsscc_strset_add(&art->tokens, title_tokens.items[t]);
            }
            dsscc_strset_free(&title_tokens);
        }
        art->is_europe = 0;
        for (size_t p = 0; p < part_count; p++) {
            DssccStrSet part_tokens;
            dsscc_strset_init(&part_tokens);
            dsscc_tokens_for_match(parts[p], &part_tokens);
            for (size_t t = 0; t < part_tokens.len; t++) {
                const char *tok = part_tokens.items[t];
                if (strcmp(tok, "europe") == 0 || strcmp(tok, "eur") == 0 || strcmp(tok, "eu") == 0) {
                    art->is_europe = 1;
                }
            }
            dsscc_strset_free(&part_tokens);
            if (p + 1 < part_count) {
                /* parent folders only */
                DssccStrSet content;
                dsscc_strset_init(&content);
                dsscc_content_tokens(parts[p], &content);
                for (size_t t = 0; t < content.len; t++) dsscc_strset_add(&art->tokens, content.items[t]);
                dsscc_strset_free(&content);
                art->parent_parts[p] = xstrdup(parts[p]);
            }
        }
        free_split(parts, part_count);
    }
    free(collect.paths);
    return pack;
}

static void art_file_clear(ArtFile *art) {
    free(art->path);
    free(art->relative);
    free(art->name);
    free(art->title);
    free(art->exact_key);
    dsscc_strset_free(&art->tokens);
    for (size_t i = 0; i < art->parent_count; i++) free(art->parent_parts[i]);
    free(art->parent_parts);
}

static void scope_clear(ScopeEntry *scope) {
    free(scope->system_key);
    free(scope->files);
    for (size_t i = 0; i < scope->bucket_count; i++) {
        free(scope->buckets[i].token);
        free(scope->buckets[i].indices);
    }
    free(scope->buckets);
}

void dsscc_local_pack_free(DssccLocalPack *pack) {
    if (!pack) return;
    for (size_t i = 0; i < pack->len; i++) art_file_clear(&pack->files[i]);
    free(pack->files);
    for (size_t i = 0; i < pack->scopes_len; i++) scope_clear(&pack->scopes[i]);
    free(pack->scopes);
    for (size_t i = 0; i < pack->data_cache_len; i++) {
        free(pack->data_cache[i].path_key);
        free(pack->data_cache[i].data);
    }
    free(pack->data_cache);
    free(pack->root);
    free(pack);
}

const char *dsscc_local_pack_root(const DssccLocalPack *pack) {
    return pack ? pack->root : NULL;
}

size_t dsscc_local_pack_file_count(const DssccLocalPack *pack) {
    return pack ? pack->len : 0;
}

void dsscc_local_pack_set_validator(DssccLocalPack *pack, DssccValidateImageFn fn, void *ctx) {
    if (!pack) return;
    pack->validate_fn = fn;
    pack->validate_ctx = ctx;
}

/* ------------------------------------------------------------------ */
/* Scoping                                                             */
/* ------------------------------------------------------------------ */

static int system_accepts_owner(const char *system, const char *owner) {
    if (strcmp(system, owner) == 0) return 1;
    if (strcmp(system, "Neo Geo Pocket") == 0 && strcmp(owner, "Neo Geo Pocket Color") == 0) return 1;
    if (strcmp(system, "Neo Geo Pocket Color") == 0 && strcmp(owner, "Neo Geo Pocket") == 0) return 1;
    return 0;
}

typedef struct {
    char *token;
    size_t file_index;
} TokenPair;

static int cmp_token_pair(const void *a, const void *b) {
    const TokenPair *pa = (const TokenPair *)a;
    const TokenPair *pb = (const TokenPair *)b;
    int c = strcmp(pa->token, pb->token);
    if (c != 0) return c;
    return pa->file_index < pb->file_index ? -1 : (pa->file_index > pb->file_index ? 1 : 0);
}

static ScopeEntry *get_scope(DssccLocalPack *pack, const char *system) {
    char *system_key = NULL;
    {
        size_t n = strlen(system);
        system_key = malloc(n + 1);
        if (!system_key) return NULL;
        for (size_t i = 0; i < n; i++) system_key[i] = (char)tolower((unsigned char)system[i]);
        system_key[n] = '\0';
    }
    for (size_t i = 0; i < pack->scopes_len; i++) {
        if (strcmp(pack->scopes[i].system_key, system_key) == 0) {
            free(system_key);
            return &pack->scopes[i];
        }
    }
    if (pack->scopes_len == pack->scopes_cap) {
        size_t new_cap = pack->scopes_cap ? pack->scopes_cap * 2 : 8;
        ScopeEntry *grown = realloc(pack->scopes, new_cap * sizeof(ScopeEntry));
        if (!grown) { free(system_key); return NULL; }
        pack->scopes = grown;
        pack->scopes_cap = new_cap;
    }
    ScopeEntry *scope = &pack->scopes[pack->scopes_len];
    memset(scope, 0, sizeof(*scope));
    scope->system_key = system_key;
    pack->scopes_len++;

    ArtFile **matched = NULL, **unlabeled = NULL;
    size_t matched_len = 0, matched_cap = 0, unlabeled_len = 0, unlabeled_cap = 0;
    int recognized = 0;
    for (size_t i = 0; i < pack->len; i++) {
        ArtFile *art = &pack->files[i];
        DssccStrSet owners, broad;
        dsscc_strset_init(&owners);
        dsscc_strset_init(&broad);
        int have_owners = 0;
        /* Deepest console-specific folder wins; broad brand is fallback. */
        DssccStrSet broad_kept;
        dsscc_strset_init(&broad_kept);
        for (size_t p = art->parent_count; p-- > 0;) {
            DssccStrSet spec, brd;
            dsscc_strset_init(&spec);
            dsscc_strset_init(&brd);
            folder_owners(art->parent_parts[p], &spec, &brd);
            if (spec.len > 0) {
                for (size_t t = 0; t < spec.len; t++) dsscc_strset_add(&owners, spec.items[t]);
                have_owners = 1;
                dsscc_strset_free(&spec);
                dsscc_strset_free(&brd);
                break;
            }
            if (brd.len > 0 && broad_kept.len == 0) {
                for (size_t t = 0; t < brd.len; t++) dsscc_strset_add(&broad_kept, brd.items[t]);
            }
            dsscc_strset_free(&spec);
            dsscc_strset_free(&brd);
        }
        if (!have_owners && broad_kept.len > 0) {
            for (size_t t = 0; t < broad_kept.len; t++) dsscc_strset_add(&owners, broad_kept.items[t]);
            have_owners = owners.len > 0;
        }
        dsscc_strset_free(&broad_kept);
        dsscc_strset_free(&broad);
        if (!have_owners) {
            if (unlabeled_len == unlabeled_cap) {
                size_t nc = unlabeled_cap ? unlabeled_cap * 2 : 64;
                ArtFile **grown = realloc(unlabeled, nc * sizeof(ArtFile *));
                if (!grown) { dsscc_strset_free(&owners); break; }
                unlabeled = grown; unlabeled_cap = nc;
            }
            unlabeled[unlabeled_len++] = art;
            dsscc_strset_free(&owners);
            continue;
        }
        recognized = 1;
        int accepted = 0;
        for (size_t o = 0; o < owners.len; o++) {
            if (system_accepts_owner(system, owners.items[o])) accepted = 1;
        }
        dsscc_strset_free(&owners);
        if (accepted) {
            if (matched_len == matched_cap) {
                size_t nc = matched_cap ? matched_cap * 2 : 64;
                ArtFile **grown = realloc(matched, nc * sizeof(ArtFile *));
                if (!grown) break;
                matched = grown; matched_cap = nc;
            }
            matched[matched_len++] = art;
        }
    }
    if (matched_len > 0) {
        scope->files = matched;
        scope->count = matched_len;
        scope->has_console = 1;
        free(unlabeled);
    } else if (recognized) {
        scope->files = unlabeled;
        scope->count = unlabeled_len;
        scope->has_console = 1;
        free(matched);
    } else {
        free(matched);
        free(unlabeled);
        scope->files = malloc((pack->len ? pack->len : 1) * sizeof(ArtFile *));
        if (scope->files) {
            for (size_t i = 0; i < pack->len; i++) scope->files[i] = &pack->files[i];
            scope->count = pack->len;
        }
        scope->has_console = 0;
    }
    return scope;
}

static void scope_build_buckets(ScopeEntry *scope) {
    if (scope->buckets_built) return;
    scope->buckets_built = 1;
    size_t pair_cap = 0, pair_len = 0;
    TokenPair *pairs = NULL;
    for (size_t i = 0; i < scope->count; i++) {
        ArtFile *art = scope->files[i];
        for (size_t t = 0; t < art->tokens.len; t++) {
            if (pair_len == pair_cap) {
                size_t nc = pair_cap ? pair_cap * 2 : 1024;
                TokenPair *grown = realloc(pairs, nc * sizeof(TokenPair));
                if (!grown) break;
                pairs = grown; pair_cap = nc;
            }
            pairs[pair_len].token = art->tokens.items[t]; /* borrowed from file set */
            pairs[pair_len].file_index = i;
            pair_len++;
        }
    }
    if (pair_len > 1) qsort(pairs, pair_len, sizeof(TokenPair), cmp_token_pair);
    size_t i = 0;
    while (i < pair_len) {
        size_t j = i;
        while (j < pair_len && strcmp(pairs[j].token, pairs[i].token) == 0) j++;
        TokenBucket *grown = realloc(scope->buckets, (scope->bucket_count + 1) * sizeof(TokenBucket));
        if (!grown) break;
        scope->buckets = grown;
        TokenBucket *bucket = &scope->buckets[scope->bucket_count];
        memset(bucket, 0, sizeof(*bucket));
        bucket->token = xstrdup(pairs[i].token);
        bucket->indices = malloc((j - i) * sizeof(size_t));
        if (bucket->indices) {
            for (size_t k = i; k < j; k++) bucket->indices[bucket->len++] = pairs[k].file_index;
            bucket->cap = j - i;
        }
        scope->bucket_count++;
        i = j;
    }
    free(pairs);
}

static const TokenBucket *scope_find_bucket(const ScopeEntry *scope, const char *token) {
    size_t lo = 0, hi = scope->bucket_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int c = strcmp(scope->buckets[mid].token, token);
        if (c == 0) return &scope->buckets[mid];
        if (c < 0) lo = mid + 1;
        else hi = mid;
    }
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Variant tags / exact gate                                           */
/* ------------------------------------------------------------------ */

static const char *const RELEASE_VARIANT_TAGS[] = {
    "alpha", "beta", "proto", "prototype", "demo", "sample", "unl",
    "unlicensed", "alt", "alternate", "alternative", "hack", "mod",
    "rom hack", "bootleg", "pirate", "randomizer", "fan translation",
    "translation", "homebrew", "overdump", "bad dump", "bios",
    "not for resale", "nfr", "virtual console",
};

static void add_variant_tags_from(const char *value, DssccStrSet *out) {
    const char *base = value ? value : "";
    const char *slash = strrchr(base, '/');
    const char *bslash = strrchr(base, '\\');
    if (bslash && (!slash || bslash > slash)) slash = bslash;
    if (slash) base = slash + 1;
    for (const char *p = base; *p; p++) {
        if (*p != '(' && *p != '[') continue;
        char close = *p == '(' ? ')' : ']';
        const char *end = strchr(p + 1, close);
        if (!end) break;
        size_t len = (size_t)(end - (p + 1));
        char *content = malloc(len + 1);
        if (!content) break;
        memcpy(content, p + 1, len);
        content[len] = '\0';
        if (*p == '(') {
            /* Collapse whitespace + casefold. */
            char collapsed[256];
            size_t w = 0;
            int pending = 0;
            for (size_t i = 0; content[i] && w < sizeof(collapsed) - 1; i++) {
                unsigned char c = (unsigned char)content[i];
                if (c == ' ' || c == '\t') { if (w) pending = 1; continue; }
                if (pending) collapsed[w++] = ' ';
                pending = 0;
                collapsed[w++] = (char)tolower(c);
            }
            collapsed[w] = '\0';
            if (IN_TABLE(RELEASE_VARIANT_TAGS, collapsed)) {
                dsscc_strset_add(out, collapsed);
            } else {
                static const char *const numbered[] = {
                    "alpha", "beta", "proto", "prototype", "demo", "sample", "hack", "mod", "alt",
                };
                for (size_t n = 0; n < sizeof(numbered) / sizeof(numbered[0]); n++) {
                    size_t wl = strlen(numbered[n]);
                    if (strncmp(collapsed, numbered[n], wl) != 0) continue;
                    const char *rest = collapsed + wl;
                    while (*rest == ' ') rest++;
                    int ok = 1;
                    for (; *rest; rest++) if (*rest < '0' || *rest > '9') ok = 0;
                    if (ok) dsscc_strset_add(out, numbered[n]);
                    break;
                }
            }
        } else {
            /* Bracket: squash whitespace. */
            char squashed[128];
            size_t w = 0;
            for (size_t i = 0; content[i] && w < sizeof(squashed) - 1; i++) {
                unsigned char c = (unsigned char)content[i];
                if (c == ' ' || c == '\t') continue;
                squashed[w++] = (char)tolower(c);
            }
            squashed[w] = '\0';
            if (w > 0 && squashed[0] == 'h') {
                int ok = 1;
                for (size_t i = 1; i < w; i++) if (squashed[i] < '0' || squashed[i] > '9') ok = 0;
                if (ok) dsscc_strset_add(out, "hack");
            } else if (w > 2 && squashed[0] == 't' && (squashed[1] == '+' || squashed[1] == '-')) {
                size_t letters = 0;
                int ok = 1;
                for (size_t i = 2; i < w; i++) {
                    if (squashed[i] >= 'a' && squashed[i] <= 'z') letters++;
                    else ok = 0;
                }
                if (ok && letters >= 2 && letters <= 5) dsscc_strset_add(out, "translation");
            }
        }
        free(content);
        p = end;
    }
}

static void variant_tags_of(const char *value, DssccStrSet *out) {
    add_variant_tags_from(value, out);
}

int dsscc_local_pack_result_is_exact(const DssccLocalPack *pack, const char *title,
                                     const char *source_path) {
    if (!pack || !title || !source_path) return 0;
    char *stripped = dsscc_strip_nointro_tags(title, 1);
    char *normalized_title = stripped ? dsscc_normalize_for_match(stripped) : NULL;
    free(stripped);
    if (!normalized_title || !normalized_title[0]) {
        free(normalized_title);
        return 0;
    }
    /* Relative parts of source_path under the pack root. */
    const char *relative = source_path;
    size_t root_len = strlen(pack->root);
    if (strncmp(source_path, pack->root, root_len) == 0) {
        relative = source_path + root_len;
        while (*relative == '/' || *relative == '\\') relative++;
    }
    size_t part_count = 0;
    char **parts = split_parts(relative, &part_count);
    int named = 0;
    DssccStrSet source_tags;
    dsscc_strset_init(&source_tags);
    {
        const char *base = part_count ? parts[part_count - 1] : source_path;
        variant_tags_of(base, &source_tags);
    }
    for (size_t i = 0; i < part_count; i++) {
        char *norm = dsscc_normalize_for_match(parts[i]);
        int equal = norm && strcmp(norm, normalized_title) == 0;
        free(norm);
        if (equal) {
            named = 1;
            if (i + 1 < part_count) variant_tags_of(parts[i], &source_tags);
        }
    }
    free_split(parts, part_count);
    DssccStrSet query_tags;
    dsscc_strset_init(&query_tags);
    variant_tags_of(title, &query_tags);
    int subset = dsscc_strset_is_subset(&query_tags, &source_tags);
    dsscc_strset_free(&query_tags);
    dsscc_strset_free(&source_tags);
    free(normalized_title);
    return named && subset;
}

/* ------------------------------------------------------------------ */
/* Search                                                              */
/* ------------------------------------------------------------------ */

static int read_image_file(DssccLocalPack *pack, const char *path,
                           uint8_t **out, size_t *out_len) {
    for (size_t i = 0; i < pack->data_cache_len; i++) {
        if (strcmp(pack->data_cache[i].path_key, path) == 0) {
            size_t len = pack->data_cache[i].len;
            uint8_t *copy = malloc(len ? len : 1);
            if (!copy) return -1;
            memcpy(copy, pack->data_cache[i].data, len);
            *out = copy;
            *out_len = len;
            return 0;
        }
    }
    FILE *file = fopen(path, "rb");
    if (!file) return -1;
    uint8_t *buf = NULL;
    size_t len = 0, cap = 0;
    int too_big = 0;
    for (;;) {
        if (len == cap) {
            size_t new_cap = cap ? cap * 2 : 65536;
            uint8_t *grown = realloc(buf, new_cap);
            if (!grown) { free(buf); fclose(file); return -1; }
            buf = grown; cap = new_cap;
        }
        size_t read = fread(buf + len, 1, cap - len, file);
        len += read;
        if (len > 25 * 1024 * 1024) { too_big = 1; break; }
        if (read == 0) break;
    }
    fclose(file);
    if (too_big) { free(buf); return -1; }
    int valid = pack->validate_fn ? pack->validate_fn(pack->validate_ctx, buf, len)
                                   : dsscc_image_bytes_valid_core(buf, len);
    if (!valid) { free(buf); return -1; }
    if (pack->data_cache_len >= 512) {
        for (size_t i = 0; i < pack->data_cache_len; i++) {
            free(pack->data_cache[i].path_key);
            free(pack->data_cache[i].data);
        }
        pack->data_cache_len = 0;
    }
    if (pack->data_cache_len == pack->data_cache_cap) {
        size_t new_cap = pack->data_cache_cap ? pack->data_cache_cap * 2 : 64;
        DataCacheEntry *grown = realloc(pack->data_cache, new_cap * sizeof(DataCacheEntry));
        if (grown) { pack->data_cache = grown; pack->data_cache_cap = new_cap; }
    }
    if (pack->data_cache_len < pack->data_cache_cap) {
        DataCacheEntry *entry = &pack->data_cache[pack->data_cache_len++];
        entry->path_key = xstrdup(path);
        entry->data = buf;
        entry->len = len;
        uint8_t *copy = malloc(len ? len : 1);
        if (!copy) return -1;
        memcpy(copy, buf, len);
        *out = copy;
        *out_len = len;
        return 0;
    }
    *out = buf;
    *out_len = len;
    return 0;
}

static char *art_region_text(const ArtFile *art) {
    if (!art->is_europe) return xstrdup(art->name ? art->name : "");
    size_t n = strlen(art->name ? art->name : "") + 8;
    char *text = malloc(n);
    if (text) snprintf(text, n, "%s Europe", art->name ? art->name : "");
    return text;
}

static int region_allowed_ctx(const DssccRegionFilter *regions, const ArtFile *art) {
    if (!regions || !regions->region_allowed) return 1;
    char *text = art_region_text(art);
    int allowed = text ? regions->region_allowed(regions->ctx, text) : 1;
    free(text);
    return allowed;
}

static int region_priority_ctx(const DssccRegionFilter *regions, const ArtFile *art) {
    if (!regions || !regions->region_priority) return 0;
    char *text = art_region_text(art);
    int value = text ? regions->region_priority(regions->ctx, text) : 0;
    free(text);
    return value;
}

static int art_variant_penalty(const ArtFile *art) {
    /* Converter-style penalty: filename carries a non-retail marker word. */
    static const char *const words[] = {
        "alpha", "beta", "proto", "prototype", "demo", "sample", "unl",
        "unlicensed", "hack", "mod", "bootleg", "pirate", "translation",
        "homebrew", "trainer", "patched", "alt", "alternate", "alternative",
    };
    DssccStrSet tokens;
    dsscc_strset_init(&tokens);
    dsscc_tokens_for_match(art->name ? art->name : "", &tokens);
    int penalty = 0;
    for (size_t i = 0; i < tokens.len && !penalty; i++) {
        for (size_t w = 0; w < sizeof(words) / sizeof(words[0]); w++) {
            if (strcmp(tokens.items[i], words[w]) == 0) penalty = 1;
        }
    }
    dsscc_strset_free(&tokens);
    return penalty;
}

static ArtFile *find_best_art_local(const char *query, ArtFile **files, size_t count) {
    if (count == 0) return NULL;
    char *query_key = dsscc_exact_index_key(query);
    /* Exact group first, ranked by (region conflict, variant, alt, usa, name). */
    ArtFile *best = NULL;
    int best_conflict = 2, best_variant = 2;
    const char *best_name = NULL;
    for (size_t i = 0; i < count; i++) {
        ArtFile *art = files[i];
        if (!query_key || !art->exact_key || strcmp(art->exact_key, query_key) != 0) continue;
        int conflict = dsscc_regions_conflict(query, art->name ? art->name : "") ||
                       dsscc_regions_conflict(query, art->title ? art->title : "");
        int variant = art_variant_penalty(art);
        int better = 0;
        if (!best) better = 1;
        else if (conflict != best_conflict) better = conflict < best_conflict;
        else if (variant != best_variant) better = variant < best_variant;
        else {
            int alt_now = strstr(art->name, "(Alt)") || strstr(art->name, "(alt)") ? 1 : 0;
            (void)alt_now;
            better = strcmp(art->name, best_name) < 0;
        }
        if (better) {
            best = art;
            best_conflict = conflict;
            best_variant = variant;
            best_name = art->name;
        }
    }
    free(query_key);
    if (best) return best;
    /* Fuzzy: preferred candidate per exact-key group, converter scoring. */
    double best_score = 0.0;
    ArtFile *best_art = NULL;
    for (size_t i = 0; i < count; i++) {
        ArtFile *art = files[i];
        /* Skip non-preferred group members: an earlier file with the same
         * exact key and a better static preference wins the group. */
        int is_preferred = 1;
        for (size_t j = 0; j < count && is_preferred; j++) {
            if (j == i) continue;
            ArtFile *other = files[j];
            if (!art->exact_key || !other->exact_key ||
                strcmp(art->exact_key, other->exact_key) != 0) continue;
            int ov = art_variant_penalty(other), av = art_variant_penalty(art);
            if (ov < av) is_preferred = 0;
            else if (ov == av && strcmp(other->name, art->name) < 0) is_preferred = 0;
        }
        if (!is_preferred) continue;
        if (!dsscc_title_search_compatible(query, art->title ? art->title : "")) continue;
        if (dsscc_regions_conflict(query, art->title ? art->title : "")) continue;
        double score = dsscc_title_match_score(query, art->title ? art->title : "");
        if (art->name && strstr(art->name, "(USA)")) score += 0.35;
        else if (art->name && strstr(art->name, "(usa)")) score += 0.35;
        if (art->is_europe) score -= 0.1;
        if (art->name && (strstr(art->name, "(Alt)") || strstr(art->name, "(alt)"))) score -= 0.15;
        if (score > best_score) {
            best_score = score;
            best_art = art;
        }
    }
    return best_score >= 2.2 ? best_art : NULL;
}

typedef struct {
    double score;
    int region_penalty;
    int context_penalty;
    int variant_penalty;
    int rank;
    int priority;
    ArtFile *art;
} Candidate;

static int cmp_candidate(const void *a, const void *b) {
    const Candidate *ca = (const Candidate *)a;
    const Candidate *cb = (const Candidate *)b;
    if (ca->variant_penalty != cb->variant_penalty) return ca->variant_penalty - cb->variant_penalty;
    if (ca->region_penalty != cb->region_penalty) return ca->region_penalty - cb->region_penalty;
    if (ca->context_penalty != cb->context_penalty) return ca->context_penalty - cb->context_penalty;
    if (ca->rank != cb->rank) return ca->rank - cb->rank;
    if (ca->priority != cb->priority) return ca->priority - cb->priority;
    if (ca->score != cb->score) return ca->score > cb->score ? -1 : 1;
    return ci_cmp(ca->art->path, cb->art->path);
}

int dsscc_local_pack_search(DssccLocalPack *pack, const char *query, const char *system,
                            int respect_regions, const DssccRegionFilter *regions,
                            int max_results, DssccProviderResults *out) {
    if (!pack || !query || !system || !out) return -1;
    ScopeEntry *scope = get_scope(pack, system);
    if (!scope) return -1;
    scope_build_buckets(scope);

    char *cleaned = dsscc_clean_title(query);
    const char *match_query_src = cleaned && cleaned[0] ? cleaned : query;
    char *match_query = xstrdup(match_query_src);
    free(cleaned);
    if (!match_query) return -1;

    DssccStrSet query_tokens;
    dsscc_strset_init(&query_tokens);
    dsscc_content_tokens(match_query, &query_tokens);

    char *query_key = dsscc_exact_index_key(match_query);
    ArtFile **candidate_files = NULL;
    size_t candidate_count = 0;
    int exact_found = 0;
    for (size_t i = 0; i < scope->count; i++) {
        if (scope->files[i]->exact_key && query_key &&
            strcmp(scope->files[i]->exact_key, query_key) == 0) {
            exact_found = 1;
            break;
        }
    }
    if (exact_found) {
        candidate_files = malloc((scope->count ? scope->count : 1) * sizeof(ArtFile *));
        if (candidate_files) {
            for (size_t i = 0; i < scope->count; i++) {
                ArtFile *art = scope->files[i];
                if (art->exact_key && query_key && strcmp(art->exact_key, query_key) == 0) {
                    candidate_files[candidate_count++] = art;
                }
            }
        }
    } else if (query_tokens.len > 0) {
        const TokenBucket *rarest = NULL;
        int missing = 0;
        for (size_t t = 0; t < query_tokens.len; t++) {
            const TokenBucket *bucket = scope_find_bucket(scope, query_tokens.items[t]);
            if (!bucket) { missing = 1; break; }
            if (!rarest || bucket->len < rarest->len) rarest = bucket;
        }
        if (!missing && rarest) {
            candidate_files = malloc((rarest->len ? rarest->len : 1) * sizeof(ArtFile *));
            if (candidate_files) {
                for (size_t i = 0; i < rarest->len; i++) {
                    ArtFile *art = scope->files[rarest->indices[i]];
                    if (dsscc_strset_is_subset(&query_tokens, &art->tokens)) {
                        candidate_files[candidate_count++] = art;
                    }
                }
            }
        }
    } else {
        candidate_files = malloc((scope->count ? scope->count : 1) * sizeof(ArtFile *));
        if (candidate_files) {
            for (size_t i = 0; i < scope->count; i++) candidate_files[candidate_count++] = scope->files[i];
        }
    }
    free(query_key);

    DssccStrSet query_regions;
    dsscc_strset_init(&query_regions);
    dsscc_explicit_title_regions(query, &query_regions);
    DssccStrSet query_variant_tags;
    dsscc_strset_init(&query_variant_tags);
    variant_tags_of(query, &query_variant_tags);
    char *normalized_match_query = dsscc_normalize_for_match(match_query);

    Candidate *candidates = NULL;
    size_t candidates_len = 0, candidates_cap = 0;
    int release_context_mismatch = 0;
    for (size_t ci = 0; ci < candidate_count; ci++) {
        ArtFile *art = candidate_files[ci];
        if (respect_regions && !region_allowed_ctx(regions, art)) continue;
        DssccStrSet art_variant_tags;
        dsscc_strset_init(&art_variant_tags);
        variant_tags_of(art->name, &art_variant_tags);
        int parent_repeats = 0;
        int parent_compatible = 0;
        for (size_t p = 0; p < art->parent_count; p++) {
            DssccStrSet part_tokens;
            dsscc_strset_init(&part_tokens);
            dsscc_content_tokens(art->parent_parts[p], &part_tokens);
            int subset = dsscc_strset_is_subset(&query_tokens, &part_tokens);
            dsscc_strset_free(&part_tokens);
            if (subset) {
                parent_repeats = 1;
                DssccStrSet extra;
                dsscc_strset_init(&extra);
                variant_tags_of(art->parent_parts[p], &extra);
                for (size_t t = 0; t < extra.len; t++) dsscc_strset_add(&art_variant_tags, extra.items[t]);
                dsscc_strset_free(&extra);
            }
            if (dsscc_title_search_compatible(match_query, art->parent_parts[p])) {
                parent_compatible = 1;
            }
        }
        int variant_mismatch = 0;
        for (size_t t = 0; t < art_variant_tags.len; t++) {
            if (!dsscc_strset_contains(&query_variant_tags, art_variant_tags.items[t])) {
                variant_mismatch = 1;
            }
        }
        dsscc_strset_free(&art_variant_tags);
        if (variant_mismatch) {
            release_context_mismatch = 1;
            continue;
        }
        if (parent_repeats && !parent_compatible) {
            release_context_mismatch = 1;
            continue;
        }
        double score = 0.0;
        int compatible = dsscc_title_search_compatible(match_query, art->title ? art->title : "");
        if (compatible) {
            score = dsscc_title_match_score(match_query, art->title ? art->title : "");
        } else {
            /* Parent-folder titles can also supply the artwork (packs that
             * sort by game folder with generic leaf filenames). */
            for (size_t p = 0; p < art->parent_count && score < 2.2; p++) {
                if (dsscc_title_search_compatible(match_query, art->parent_parts[p])) {
                    double s = dsscc_title_match_score(match_query, art->parent_parts[p]);
                    if (s > score) score = s;
                }
            }
        }
        if (score < 2.2) continue;
        int context_penalty = 1;
        if (normalized_match_query) {
            for (size_t p = 0; p < art->parent_count; p++) {
                char *part_norm = dsscc_normalize_for_match(art->parent_parts[p]);
                int equal = part_norm && strcmp(part_norm, normalized_match_query) == 0;
                free(part_norm);
                if (equal) { context_penalty = 0; break; }
            }
        }
        DssccStrSet candidate_regions;
        dsscc_strset_init(&candidate_regions);
        dsscc_explicit_title_regions(art->relative ? art->relative : "", &candidate_regions);
        if (art->is_europe) dsscc_strset_add(&candidate_regions, "Europe");
        int region_penalty = 0;
        if (query_regions.len > 0 && candidate_regions.len > 0) {
            region_penalty = dsscc_strset_intersects(&query_regions, &candidate_regions) ? 0 : 2;
        } else if (query_regions.len > 0) {
            region_penalty = 1;
        }
        dsscc_strset_free(&candidate_regions);
        int variant_penalty = 0;
        if (query_variant_tags.len > 0) {
            /* Recompute art tags for the subset check (kept simple). */
            DssccStrSet art_tags;
            dsscc_strset_init(&art_tags);
            variant_tags_of(art->name, &art_tags);
            for (size_t p = 0; p < art->parent_count; p++) {
                DssccStrSet part_tokens2;
                dsscc_strset_init(&part_tokens2);
                dsscc_content_tokens(art->parent_parts[p], &part_tokens2);
                int subset = dsscc_strset_is_subset(&query_tokens, &part_tokens2);
                dsscc_strset_free(&part_tokens2);
                if (subset) {
                    DssccStrSet extra;
                    dsscc_strset_init(&extra);
                    variant_tags_of(art->parent_parts[p], &extra);
                    for (size_t t = 0; t < extra.len; t++) dsscc_strset_add(&art_tags, extra.items[t]);
                    dsscc_strset_free(&extra);
                }
            }
            if (!dsscc_strset_is_subset(&query_variant_tags, &art_tags)) variant_penalty = 1;
            dsscc_strset_free(&art_tags);
        }
        if (candidates_len == candidates_cap) {
            size_t new_cap = candidates_cap ? candidates_cap * 2 : 16;
            Candidate *grown = realloc(candidates, new_cap * sizeof(Candidate));
            if (!grown) break;
            candidates = grown;
            candidates_cap = new_cap;
        }
        Candidate *cand = &candidates[candidates_len++];
        cand->score = score;
        cand->region_penalty = region_penalty;
        cand->context_penalty = context_penalty;
        cand->variant_penalty = variant_penalty;
        cand->rank = dsscc_variant_rank(art->name ? art->name : "");
        cand->priority = region_priority_ctx(regions, art);
        cand->art = art;
    }
    dsscc_strset_free(&query_regions);
    dsscc_strset_free(&query_variant_tags);
    int had_query_tokens = query_tokens.len > 0;
    dsscc_strset_free(&query_tokens);
    free(normalized_match_query);

    if (candidates_len > 1) qsort(candidates, candidates_len, sizeof(Candidate), cmp_candidate);

    if (candidates_len == 0 && !release_context_mismatch &&
        (candidate_count > 0 || !had_query_tokens)) {
        ArtFile **fallback_files = NULL;
        size_t fallback_count = 0;
        if (had_query_tokens) {
            fallback_files = candidate_files;
            fallback_count = candidate_count;
        } else {
            fallback_files = scope->files;
            fallback_count = scope->count;
        }
        ArtFile *art = find_best_art_local(match_query, fallback_files, fallback_count);
        if (art && (!respect_regions || region_allowed_ctx(regions, art))) {
            candidates = realloc(candidates, sizeof(Candidate));
            if (candidates) {
                candidates_len = 1;
                candidates[0].score = 99;
                candidates[0].region_penalty = 0;
                candidates[0].context_penalty = 1;
                candidates[0].variant_penalty = 0;
                candidates[0].rank = dsscc_variant_rank(art->name ? art->name : "");
                candidates[0].priority = 0;
                candidates[0].art = art;
            }
        }
    }

    int limit = max_results < 0 ? (int)candidates_len : max_results;
    if (limit <= 0) {
        free(candidates);
        free(candidate_files);
        free(match_query);
        return -1;
    }
    int rc = -1;
    for (size_t i = 0; i < candidates_len && (int)out->len < limit; i++) {
        ArtFile *art = candidates[i].art;
        uint8_t *data = NULL;
        size_t data_len = 0;
        if (read_image_file(pack, art->path, &data, &data_len) != 0) continue;
        if (dsscc_results_push(out, "Local Pack", art->relative ? art->relative : art->name,
                               system, data, data_len) != 0) {
            free(data);
            break;
        }
        out->items[out->len - 1].source_path = xstrdup(art->path);
        rc = 0;
    }
    free(candidates);
    free(candidate_files);
    free(match_query);
    return rc;
}

int dsscc_local_pack_exact_path(DssccLocalPack *pack, const char *query,
                                const char *system, char **path_out) {
    if (!pack || !query || !system || !path_out) return -1;
    *path_out = NULL;
    ScopeEntry *scope = get_scope(pack, system);
    if (!scope) return -1;
    char *cleaned = dsscc_clean_title(query);
    const char *match_query_src = cleaned && cleaned[0] ? cleaned : query;
    char *query_key = dsscc_exact_index_key(match_query_src);
    free(cleaned);
    int found = 1;
    for (size_t i = 0; i < scope->count; i++) {
        ArtFile *art = scope->files[i];
        if (art->exact_key && query_key && strcmp(art->exact_key, query_key) == 0) {
            *path_out = xstrdup(art->path);
            found = 0;
            break;
        }
    }
    free(query_key);
    return found;
}
