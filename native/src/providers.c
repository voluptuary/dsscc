#include "dsscc/providers.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <windows.h>
#endif

#include "dsscc/json.h"

/* CRT rename may refuse to replace an existing destination on Windows. */
static int replace_file_atomic(const char *from, const char *to) {
#ifdef _WIN32
    return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ? 0 : -1;
#else
    return rename(from, to);
#endif
}

/* ------------------------------------------------------------------ */
/* Small utilities                                                     */
/* ------------------------------------------------------------------ */

static char *xstrdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char *copy = malloc(n);
    if (copy) memcpy(copy, s, n);
    return copy;
}

typedef struct {
    char *buf;
    size_t len;
    size_t cap;
} StrBuf;

static int sb_putc(StrBuf *sb, char c) {
    if (sb->len + 1 >= sb->cap) {
        size_t new_cap = sb->cap ? sb->cap * 2 : 128;
        char *grown = realloc(sb->buf, new_cap);
        if (!grown) return -1;
        sb->buf = grown;
        sb->cap = new_cap;
    }
    sb->buf[sb->len++] = c;
    sb->buf[sb->len] = '\0';
    return 0;
}

static int sb_puts(StrBuf *sb, const char *s) {
    for (; *s; s++) {
        if (sb_putc(sb, *s) != 0) return -1;
    }
    return 0;
}

static void sb_free(StrBuf *sb) {
    free(sb->buf);
    sb->buf = NULL;
    sb->len = sb->cap = 0;
}

static void set_error(DssccProviders *providers, const char *message) {
    if (providers && message) {
        snprintf(providers->last_error, sizeof(providers->last_error), "%s", message);
    }
}

/* Each provider search starts with a clean error slot; otherwise a stale
 * message from an earlier search leaks into later fallback reports. */
static void clear_error(DssccProviders *providers) {
    if (providers) providers->last_error[0] = '\0';
}

static int is_retryable_status(int status) {
    return status == 429 || status == 500 || status == 502 || status == 503 || status == 504;
}

typedef struct {
    uint8_t *data;
    size_t len;
    int status;
} FetchResult;

/* Transport fetch with bounded retries on 429/5xx/network errors. */
static int http_fetch(DssccProviders *providers, int is_post, const char *url,
                      const char *body, const char *content_type,
                      const char *const *headers, size_t header_count,
                      FetchResult *out) {
    out->data = NULL;
    out->len = 0;
    out->status = 0;
    if (!providers->transport.get && !is_post) { set_error(providers, "No HTTP transport configured"); return -1; }
    if (!providers->transport.post && is_post) { set_error(providers, "No HTTP transport configured"); return -1; }
    for (int attempt = 0; attempt < 3; attempt++) {
        uint8_t *data = NULL;
        size_t len = 0;
        int status = 0;
        int rc = is_post
            ? providers->transport.post(providers->transport.ctx, url, body, content_type,
                                         headers, header_count, &data, &len, &status)
            : providers->transport.get(providers->transport.ctx, url, headers, header_count,
                                        &data, &len, &status);
        if (rc == 0 && status < 400) {
            out->data = data;
            out->len = len;
            out->status = status;
            return 0;
        }
        int retryable = rc != 0 || is_retryable_status(status);
        free(data);
        if (!retryable || attempt == 2) {
            out->status = status;
            if (status == 403) set_error(providers, "The provider refused the request (403 Forbidden). Check the account/API key, and try again later if the service is rate-limiting.");
            else if (status != 0) {
                char msg[128];
                snprintf(msg, sizeof(msg), "HTTP %d from provider", status);
                set_error(providers, msg);
            } else {
                set_error(providers, "Network request failed");
            }
            return -1;
        }
        if (providers->transport.sleep) {
            providers->transport.sleep(providers->transport.ctx, 0.5 * (double)(attempt + 1));
        }
    }
    return -1;
}

static int fetch_json(DssccProviders *providers, int is_post, const char *url,
                      const char *body, const char *content_type,
                      const char *const *headers, size_t header_count,
                      DssccJson **out) {
    FetchResult result;
    if (http_fetch(providers, is_post, url, body, content_type, headers, header_count, &result) != 0) {
        return -1;
    }
    if (result.len > 10 * 1024 * 1024) {
        free(result.data);
        set_error(providers, "The provider JSON response exceeds the 10 MiB limit.");
        return -1;
    }
    char err[128];
    int rc = dsscc_json_parse((const char *)result.data, result.len, out, err, sizeof(err));
    free(result.data);
    if (rc != 0) {
        set_error(providers, err[0] ? err : "Invalid provider JSON response");
        return -1;
    }
    return 0;
}

static int core_image_magic_valid(const uint8_t *data, size_t len);

int dsscc_image_bytes_valid_core(const uint8_t *data, size_t len) {
    return core_image_magic_valid(data, len);
}

static int core_image_magic_valid(const uint8_t *data, size_t len) {
    if (!data || len < 12) return 0;
    /* PNG */
    static const uint8_t png_sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (len >= 24 && memcmp(data, png_sig, 8) == 0) {
        uint32_t w = ((uint32_t)data[16] << 24) | ((uint32_t)data[17] << 16) |
                     ((uint32_t)data[18] << 8) | data[19];
        uint32_t h = ((uint32_t)data[20] << 24) | ((uint32_t)data[21] << 16) |
                     ((uint32_t)data[22] << 8) | data[23];
        return w > 0 && h > 0 && (uint64_t)w * h <= 16000000ull;
    }
    /* JPEG */
    if (data[0] == 0xFF && data[1] == 0xD8) {
        return len >= 4 && data[len - 2] == 0xFF && data[len - 1] == 0xD9;
    }
    /* GIF */
    if (len >= 10 && (memcmp(data, "GIF87a", 6) == 0 || memcmp(data, "GIF89a", 6) == 0)) {
        uint32_t w = data[6] | (data[7] << 8);
        uint32_t h = data[8] | (data[9] << 8);
        return w > 0 && h > 0 && (uint64_t)w * h <= 16000000ull;
    }
    /* BMP */
    if (data[0] == 'B' && data[1] == 'M') {
        uint32_t declared = (uint32_t)data[2] | ((uint32_t)data[3] << 8) |
                            ((uint32_t)data[4] << 16) | ((uint32_t)data[5] << 24);
        return declared == len && len >= 54;
    }
    /* WebP */
    if (memcmp(data, "RIFF", 4) == 0 && memcmp(data + 8, "WEBP", 4) == 0) return 1;
    return 0;
}

static int image_bytes_valid(DssccProviders *providers, const uint8_t *data, size_t len) {
    if (providers->transport.validate_image) {
        return providers->transport.validate_image(providers->transport.ctx, data, len);
    }
    return core_image_magic_valid(data, len);
}

static int fetch_image_validated(DssccProviders *providers, const char *url,
                                 const char *const *headers, size_t header_count,
                                 FetchResult *out) {
    if (http_fetch(providers, 0, url, NULL, NULL, headers, header_count, out) != 0) return -1;
    if (out->len > 25 * 1024 * 1024) {
        free(out->data);
        out->data = NULL;
        set_error(providers, "The image response exceeds the 25 MiB download limit.");
        return -1;
    }
    if (!image_bytes_valid(providers, out->data, out->len)) {
        free(out->data);
        out->data = NULL;
        set_error(providers, "Provider returned invalid or incomplete image data");
        return -1;
    }
    return 0;
}

static int write_file_atomic(const char *path, const char *text) {
    char temp_path[1024];
    int written = snprintf(temp_path, sizeof(temp_path), "%s.tmp%lu", path,
                           (unsigned long)time(NULL));
    if (written < 0 || (size_t)written >= sizeof(temp_path)) return -1;
    FILE *file = fopen(temp_path, "wb");
    if (!file) return -1;
    size_t len = strlen(text);
    int ok = fwrite(text, 1, len, file) == len;
    if (fclose(file) != 0) ok = 0;
    if (!ok) { remove(temp_path); return -1; }
    if (replace_file_atomic(temp_path, path) != 0) { remove(temp_path); return -1; }
    return 0;
}

static char *read_entire_file(const char *path, size_t *len_out) {
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    StrBuf sb = {0};
    char chunk[8192];
    size_t read;
    while ((read = fread(chunk, 1, sizeof(chunk), file)) > 0) {
        for (size_t i = 0; i < read; i++) {
            if (sb_putc(&sb, chunk[i]) != 0) {
                fclose(file);
                sb_free(&sb);
                return NULL;
            }
        }
    }
    fclose(file);
    if (!sb.buf) {
        sb.buf = malloc(1);
        if (sb.buf) sb.buf[0] = '\0';
    }
    if (len_out) *len_out = sb.len;
    return sb.buf;
}

/* Percent-encode for query components (form encoding: space -> +). */
static void append_form_encoded(StrBuf *sb, const char *value) {
    static const char hex[] = "0123456789ABCDEF";
    for (const unsigned char *p = (const unsigned char *)(value ? value : ""); *p; p++) {
        unsigned char c = *p;
        int unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                         (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~';
        if (unreserved) sb_putc(sb, (char)c);
        else if (c == ' ') sb_putc(sb, '+');
        else {
            sb_putc(sb, '%');
            sb_putc(sb, hex[c >> 4]);
            sb_putc(sb, hex[c & 0xF]);
        }
    }
}

/* Percent-encode for URL path segments (mirrors Python quote(safe='/')). */
static void append_path_encoded(StrBuf *sb, const char *value) {
    static const char hex[] = "0123456789ABCDEF";
    for (const unsigned char *p = (const unsigned char *)(value ? value : ""); *p; p++) {
        unsigned char c = *p;
        int unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                         (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~' || c == '/';
        if (unreserved) sb_putc(sb, (char)c);
        else {
            sb_putc(sb, '%');
            sb_putc(sb, hex[c >> 4]);
            sb_putc(sb, hex[c & 0xF]);
        }
    }
}

static int ends_with_ci(const char *text, const char *suffix) {
    size_t tl = strlen(text), sl = strlen(suffix);
    if (tl < sl) return 0;
    for (size_t i = 0; i < sl; i++) {
        if (tolower((unsigned char)text[tl - sl + i]) != tolower((unsigned char)suffix[i])) return 0;
    }
    return 1;
}

static int cmp_str(const void *a, const void *b) {
    const char *const *sa = (const char *const *)a;
    const char *const *sb = (const char *const *)b;
    return strcmp(*sa, *sb);
}

/* ------------------------------------------------------------------ */
/* Systems table                                                       */
/* ------------------------------------------------------------------ */

static const DssccSystemInfo SYSTEMS[] = {
    {"Game Boy Advance", "Nintendo_-_Game_Boy_Advance", {".gba", ".agb", ".bin", ".mb", NULL}},
    {"Game Boy", "Nintendo_-_Game_Boy", {".gb", NULL}},
    {"Game Boy Color", "Nintendo_-_Game_Boy_Color", {".gbc", NULL}},
    {"Nintendo Entertainment System", "Nintendo_-_Nintendo_Entertainment_System", {".nes", NULL}},
    {"Master System", "Sega_-_Master_System_-_Mark_III", {".sms", NULL}},
    {"Game Gear", "Sega_-_Game_Gear", {".gg", NULL}},
    {"SG-1000", "Sega_-_SG-1000", {".sg", NULL}},
    {"SC-3000", "Sega_-_SG-1000", {".sc", NULL}},
    {"PC Engine", "NEC_-_PC_Engine_-_TurboGrafx_16", {".pce", NULL}},
    {"Neo Geo Pocket", "SNK_-_Neo_Geo_Pocket", {".ngp", ".ngc", NULL}},
    {"Neo Geo Pocket Color", "SNK_-_Neo_Geo_Pocket_Color", {".ngpc", NULL}},
    {"WonderSwan", "Bandai_-_WonderSwan", {".ws", NULL}},
    {"WonderSwan Color", "Bandai_-_WonderSwan_Color", {".wsc", NULL}},
    {"MSX", "Microsoft_-_MSX", {".rom", NULL}},
    {"Watara Supervision", "Watara_-_Supervision", {".sv", NULL}},
    {"ZX Spectrum", "Sinclair_-_ZX_Spectrum", {".z80", NULL}},
    {"ColecoVision", "Coleco_-_ColecoVision", {".col", NULL}},
    {"Arcadia 2001", "Emerson_-_Arcadia_2001", {".arc", NULL}},
    {"Super Cassette Vision", "Epoch_-_Super_Cassette_Vision", {".scv", NULL}},
    {"Atari 2600", "Atari_-_2600", {".a26", NULL}},
};
static const size_t SYSTEMS_COUNT = sizeof(SYSTEMS) / sizeof(SYSTEMS[0]);
static const char *DEFAULT_SYSTEM_NAME = "Game Boy Advance";

const DssccSystemInfo *dsscc_systems(size_t *count_out) {
    if (count_out) *count_out = SYSTEMS_COUNT;
    return SYSTEMS;
}

const DssccSystemInfo *dsscc_system_by_name(const char *name) {
    if (!name) return NULL;
    for (size_t i = 0; i < SYSTEMS_COUNT; i++) {
        if (strcmp(SYSTEMS[i].name, name) == 0) return &SYSTEMS[i];
    }
    return NULL;
}

const char *dsscc_system_for_extension(const char *extension) {
    if (!extension) return NULL;
    for (size_t i = 0; i < SYSTEMS_COUNT; i++) {
        for (int e = 0; SYSTEMS[i].extensions[e]; e++) {
            if (strcmp(SYSTEMS[i].extensions[e], extension) == 0) return SYSTEMS[i].name;
        }
    }
    return NULL;
}

const char *dsscc_libretro_repo(const char *system) {
    const DssccSystemInfo *info = dsscc_system_by_name(system);
    if (!info) info = dsscc_system_by_name(DEFAULT_SYSTEM_NAME);
    return info ? info->repo : "";
}

/* ------------------------------------------------------------------ */
/* Provider context                                                    */
/* ------------------------------------------------------------------ */

void dsscc_providers_init(DssccProviders *providers, const DssccTransport *transport,
                          const DssccCredentials *credentials, const char *cache_dir) {
    memset(providers, 0, sizeof(*providers));
    if (transport) providers->transport = *transport;
    if (credentials) providers->credentials = *credentials;
    providers->cache_dir = xstrdup(cache_dir ? cache_dir : "");
}

static void free_platforms(PlatformEntry *entries, size_t count) {
    if (!entries) return;
    for (size_t i = 0; i < count; i++) {
        free(entries[i].name);
        free(entries[i].slug);
    }
    free(entries);
}

void dsscc_providers_free(DssccProviders *providers) {
    if (!providers) return;
    free(providers->cache_dir);
    free(providers->libretro_fail_system);
    free(providers->libretro_fail_folder);
    free(providers->libretro_tree_repo);
    dsscc_json_free((DssccJson *)providers->libretro_tree_json);
    free(providers->entries_cache.key_system);
    free(providers->entries_cache.key_folder);
    dsscc_free_name_index(providers->entries_cache.entries, providers->entries_cache.count);
    dsscc_free_string_list(providers->entries_cache.names, providers->entries_cache.count);
    free_platforms(providers->tgdb_platforms, providers->tgdb_platforms_len);
    for (size_t i = 0; i < providers->ss_systems_len; i++) {
        free(providers->ss_system_names ? providers->ss_system_names[i] : NULL);
        free(providers->ss_system_ids ? providers->ss_system_ids[i] : NULL);
    }
    free(providers->ss_system_names);
    free(providers->ss_system_ids);
    free_platforms(providers->igdb_platforms, providers->igdb_platforms_len);
    memset(providers, 0, sizeof(*providers));
}

void dsscc_provider_results_free(DssccProviderResults *results) {
    if (!results) return;
    for (size_t i = 0; i < results->len; i++) {
        free(results->items[i].provider);
        free(results->items[i].label);
        free(results->items[i].system);
        free(results->items[i].source_path);
        free(results->items[i].image_data);
    }
    free(results->items);
    results->items = NULL;
    results->len = results->cap = 0;
}

int dsscc_results_push(DssccProviderResults *out, const char *provider,
                        const char *label, const char *system,
                        uint8_t *data, size_t len) {
    if (out->len == out->cap) {
        size_t new_cap = out->cap ? out->cap * 2 : 8;
        DssccProviderResult *grown = realloc(out->items, new_cap * sizeof(DssccProviderResult));
        if (!grown) return -1;
        out->items = grown;
        out->cap = new_cap;
    }
    DssccProviderResult *item = &out->items[out->len++];
    item->provider = xstrdup(provider);
    item->label = xstrdup(label);
    item->system = xstrdup(system);
    item->source_path = NULL;
    item->image_data = data;
    item->image_len = len;
    return item->provider && item->label && item->system ? 0 : -1;
}

static int result_limit(int max_results) {
    return max_results < 0 ? 20 : (max_results < 1 ? 1 : max_results);
}

/* UA/Accept headers sent with provider JSON and image requests. */
static const char *const JSON_HEADERS[] = {
    "User-Agent", "Mozilla/5.0 (Windows NT 10.0; Win64; x64) DS Style Card Companion/2.0.10",
    "Accept", "application/json,text/plain,*/*",
};
#define HEADER_COUNT(arr) (sizeof(arr) / sizeof((arr)[0]) / 2)

/* ------------------------------------------------------------------ */
/* Libretro                                                            */
/* ------------------------------------------------------------------ */

char *dsscc_libretro_tree_url(const char *system) {
    StrBuf sb = {0};
    sb_puts(&sb, "https://api.github.com/repos/libretro-thumbnails/");
    sb_puts(&sb, dsscc_libretro_repo(system));
    sb_puts(&sb, "/git/trees/master?recursive=1");
    return sb.buf;
}

char *dsscc_libretro_raw_url(const char *system, const char *folder, const char *name) {
    StrBuf sb = {0};
    sb_puts(&sb, "https://raw.githubusercontent.com/libretro-thumbnails/");
    sb_puts(&sb, dsscc_libretro_repo(system));
    sb_puts(&sb, "/master/");
    sb_puts(&sb, folder);
    sb_putc(&sb, '/');
    append_path_encoded(&sb, name);
    return sb.buf;
}

static char *slugify(const char *value) {
    /* Python: re.sub(r"[^a-z0-9]+", "_", value.lower()).strip("_") */
    char *out = xstrdup(value ? value : "");
    if (!out) return NULL;
    int last_was_sep = 1; /* also strips leading separators */
    size_t write = 0;
    for (size_t i = 0; out[i]; i++) {
        unsigned char c = (unsigned char)out[i];
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            out[write++] = (char)c;
            last_was_sep = 0;
        } else if (c >= 'A' && c <= 'Z') {
            out[write++] = (char)tolower(c);
            last_was_sep = 0;
        } else if (!last_was_sep) {
            out[write++] = '_';
            last_was_sep = 1;
        }
    }
    while (write > 0 && out[write - 1] == '_') write--;
    out[write] = '\0';
    return out;
}

static char *libretro_cache_file_path(const char *cache_dir, const char *folder, const char *system) {
    StrBuf sb = {0};
    sb_puts(&sb, cache_dir);
    sb_putc(&sb, '/');
    if (system && strcmp(system, DEFAULT_SYSTEM_NAME) == 0) {
        const char *gba_file = NULL;
        if (strcmp(folder, "Named_Boxarts") == 0) gba_file = "libretro_gba_boxarts.json";
        else if (strcmp(folder, "Named_Snaps") == 0) gba_file = "libretro_gba_snaps.json";
        else if (strcmp(folder, "Named_Titles") == 0) gba_file = "libretro_gba_titles.json";
        if (gba_file) {
            sb_puts(&sb, gba_file);
            return sb.buf;
        }
    }
    char *repo_slug = slugify(dsscc_libretro_repo(system));
    char *folder_slug = slugify(folder);
    sb_puts(&sb, "libretro_");
    sb_puts(&sb, repo_slug ? repo_slug : "");
    sb_putc(&sb, '_');
    sb_puts(&sb, folder_slug ? folder_slug : "");
    sb_puts(&sb, ".json");
    free(repo_slug);
    free(folder_slug);
    return sb.buf;
}

static int read_cached_names(const char *path, char ***names_out, size_t *count_out) {
    size_t len = 0;
    char *text = read_entire_file(path, &len);
    if (!text) return -1;
    DssccJson *root = NULL;
    if (dsscc_json_parse(text, len, &root, NULL, 0) != 0) {
        free(text);
        return -1;
    }
    free(text);
    if (!root || root->type != DSSCC_JSON_ARRAY || root->len == 0) {
        dsscc_json_free(root);
        return -1;
    }
    for (size_t i = 0; i < root->len; i++) {
        const char *s = dsscc_json_string(root->items[i]);
        if (!s || !ends_with_ci(s, ".png")) {
            dsscc_json_free(root);
            return -1;
        }
    }
    char **names = malloc(root->len * sizeof(char *));
    if (!names) { dsscc_json_free(root); return -1; }
    for (size_t i = 0; i < root->len; i++) names[i] = xstrdup(root->items[i]->string);
    *names_out = names;
    *count_out = root->len;
    dsscc_json_free(root);
    return 0;
}

static int write_names_cache(const char *path, char *const *names, size_t count) {
    StrBuf sb = {0};
    sb_puts(&sb, "[\n");
    for (size_t i = 0; i < count; i++) {
        sb_puts(&sb, "  ");
        /* Reuse the JSON string escaper by building on the same buffer. */
        char *buf = sb.buf;
        size_t len = sb.len, cap = sb.cap;
        if (dsscc_json_escape_append(&buf, &len, &cap, names[i]) != 0) {
            sb.buf = buf; sb.len = len; sb.cap = cap;
            sb_free(&sb);
            return -1;
        }
        sb.buf = buf; sb.len = len; sb.cap = cap;
        if (i + 1 < count) sb_putc(&sb, ',');
        sb_putc(&sb, '\n');
    }
    sb_puts(&sb, "]\n");
    int rc = write_file_atomic(path, sb.buf ? sb.buf : "[]");
    sb_free(&sb);
    return rc;
}

#define LIBRETRO_INDEX_MAX_AGE_SECONDS (30 * 24 * 60 * 60)

int dsscc_libretro_load_index(DssccProviders *providers, const char *system,
                              const char *folder, char ***names_out, size_t *count_out) {
    *names_out = NULL;
    *count_out = 0;
    /* Negative cache: don't re-attempt a failing fetch for every ROM. */
    if (providers->libretro_fail_system && providers->libretro_fail_folder &&
        strcmp(providers->libretro_fail_system, system) == 0 &&
        strcmp(providers->libretro_fail_folder, folder) == 0 &&
        time(NULL) < providers->libretro_fail_until) {
        return -1;
    }
    char *cache_path = libretro_cache_file_path(providers->cache_dir, folder, system);
    if (!cache_path) return -1;
    char **cached = NULL;
    size_t cached_count = 0;
    int have_cache = read_cached_names(cache_path, &cached, &cached_count) == 0;
    int stale = 0;
    if (have_cache) {
        struct stat st;
        time_t mtime = 0;
        if (stat(cache_path, &st) == 0) mtime = st.st_mtime;
        double age = difftime(time(NULL), mtime);
        if (age >= 0 && age < LIBRETRO_INDEX_MAX_AGE_SECONDS) {
            *names_out = cached;
            *count_out = cached_count;
            free(cache_path);
            return 0;
        }
        stale = 1;
    }
    /* Fetch the repository tree (shared across folders via the ctx cache). */
    const char *repo = dsscc_libretro_repo(system);
    DssccJson *tree_root = (DssccJson *)providers->libretro_tree_json;
    int tree_matches = providers->libretro_tree_repo &&
                       strcmp(providers->libretro_tree_repo, repo) == 0 && tree_root;
    if (!tree_matches) {
        char *url = dsscc_libretro_tree_url(system);
        DssccJson *fresh = NULL;
        const char *const *headers = JSON_HEADERS;
        int rc = url ? fetch_json(providers, 0, url, NULL, NULL, headers, HEADER_COUNT(JSON_HEADERS), &fresh) : -1;
        free(url);
        if (rc != 0 || !fresh || fresh->type != DSSCC_JSON_OBJECT) {
            dsscc_json_free(fresh);
            goto fail_or_stale;
        }
        {
            const DssccJson *truncated = dsscc_json_get(fresh, "truncated");
            const DssccJson *tree = dsscc_json_get(fresh, "tree");
            if ((truncated && truncated->type == DSSCC_JSON_BOOL && truncated->boolean) ||
                !tree || tree->type != DSSCC_JSON_ARRAY) {
                set_error(providers, truncated && truncated->boolean
                                         ? "Libretro returned a truncated thumbnail index"
                                         : "Libretro returned an invalid thumbnail index");
                dsscc_json_free(fresh);
                goto fail_or_stale;
            }
        }
        dsscc_json_free(tree_root);
        providers->libretro_tree_json = fresh;
        tree_root = fresh;
        free(providers->libretro_tree_repo);
        providers->libretro_tree_repo = xstrdup(repo);
    }
    {
        const DssccJson *tree = dsscc_json_get(tree_root, "tree");
        if (!tree || tree->type != DSSCC_JSON_ARRAY) goto fail_or_stale;
        size_t prefix_len = strlen(folder) + 1;
        char **names = NULL;
        size_t count = 0, cap = 0;
        for (size_t i = 0; i < tree->len; i++) {
            const DssccJson *item = tree->items[i];
            if (!item || item->type != DSSCC_JSON_OBJECT) continue;
            const char *path = dsscc_json_string(dsscc_json_get(item, "path"));
            if (!path) continue;
            if (strncmp(path, folder, strlen(folder)) != 0 || path[strlen(folder)] != '/') continue;
            if (!ends_with_ci(path, ".png")) continue;
            const char *base = strrchr(path, '/');
            base = base ? base + 1 : path;
            if (count == cap) {
                size_t new_cap = cap ? cap * 2 : 64;
                char **grown = realloc(names, new_cap * sizeof(char *));
                if (!grown) break;
                names = grown;
                cap = new_cap;
            }
            names[count++] = xstrdup(base);
        }
        (void)prefix_len;
        if (count == 0) {
            for (size_t i = 0; i < count; i++) free(names[i]);
            free(names);
            char msg[256];
            snprintf(msg, sizeof(msg), "Libretro returned no artwork entries for %s/%s", system, folder);
            set_error(providers, msg);
            goto fail_or_stale;
        }
        qsort(names, count, sizeof(char *), cmp_str);
        write_names_cache(cache_path, names, count);
        if (have_cache) {
            for (size_t i = 0; i < cached_count; i++) free(cached[i]);
            free(cached);
        }
        free(cache_path);
        *names_out = names;
        *count_out = count;
        return 0;
    }
fail_or_stale:
    if (have_cache && stale) {
        *names_out = cached;
        *count_out = cached_count;
        free(cache_path);
        return 0;
    }
    for (size_t i = 0; have_cache && i < cached_count; i++) free(cached[i]);
    free(cached);
    free(providers->libretro_fail_system);
    free(providers->libretro_fail_folder);
    providers->libretro_fail_system = xstrdup(system);
    providers->libretro_fail_folder = xstrdup(folder);
    providers->libretro_fail_until = time(NULL) + 60;
    free(cache_path);
    return -1;
}

void dsscc_free_string_list(char **names, size_t count) {
    if (!names) return;
    for (size_t i = 0; i < count; i++) free(names[i]);
    free(names);
}

/* Decorated sort for the SD exact index: (variant_rank, casefolded name). */
typedef struct {
    char *name;
    int rank;
    char *folded;
} RankedName;

static int cmp_ranked(const void *a, const void *b) {
    const RankedName *ra = (const RankedName *)a;
    const RankedName *rb = (const RankedName *)b;
    if (ra->rank != rb->rank) return ra->rank - rb->rank;
    return strcmp(ra->folded, rb->folded);
}

static char *ascii_casefold_dup(const char *value) {
    char *copy = xstrdup(value ? value : "");
    if (!copy) return NULL;
    for (char *p = copy; *p; p++) *p = (char)tolower((unsigned char)*p);
    return copy;
}

const char *dsscc_libretro_find_name(DssccProviders *providers, const char *query,
                                     const char *system, const char *folder) {
    LibretroEntriesCache *cache = &providers->entries_cache;
    int cache_hit = cache->key_system && cache->key_folder &&
                    strcmp(cache->key_system, system) == 0 &&
                    strcmp(cache->key_folder, folder) == 0 && cache->entries;
    if (!cache_hit) {
        char **names = NULL;
        size_t count = 0;
        if (dsscc_libretro_load_index(providers, system, folder, &names, &count) != 0) return NULL;
        RankedName *ranked = calloc(count ? count : 1, sizeof(RankedName));
        if (!ranked) { dsscc_free_string_list(names, count); return NULL; }
        for (size_t i = 0; i < count; i++) {
            ranked[i].name = names[i];
            ranked[i].rank = dsscc_variant_rank(names[i]);
            ranked[i].folded = ascii_casefold_dup(names[i]);
        }
        qsort(ranked, count, sizeof(RankedName), cmp_ranked);
        char **sorted_names = malloc((count ? count : 1) * sizeof(char *));
        const char **name_ptrs = malloc((count ? count : 1) * sizeof(char *));
        if (!sorted_names || !name_ptrs) {
            for (size_t i = 0; i < count; i++) { free(ranked[i].folded); }
            free(ranked); free(sorted_names); free(name_ptrs);
            dsscc_free_string_list(names, count);
            return NULL;
        }
        for (size_t i = 0; i < count; i++) {
            sorted_names[i] = ranked[i].name;
            name_ptrs[i] = ranked[i].name;
            free(ranked[i].folded);
        }
        free(ranked);
        /* Strings transferred to sorted_names; free only the container. */
        free(names);
        DssccNameEntry *entries = dsscc_precompute_name_index(name_ptrs, count);
        free(name_ptrs);
        if (!entries) {
            dsscc_free_string_list(sorted_names, count);
            return NULL;
        }
        free(cache->key_system);
        free(cache->key_folder);
        dsscc_free_name_index(cache->entries, cache->count);
        dsscc_free_string_list(cache->names, cache->count);
        cache->key_system = xstrdup(system);
        cache->key_folder = xstrdup(folder);
        cache->names = sorted_names;
        cache->entries = entries;
        cache->count = count;
    }
    /* Exact literal filename (retail preferred), then exact-normalized
     * group choice, then fuzzy boxart search — mirroring the Python path. */
    char *query_named = dsscc_title_filename(query);
    char *query_folded = query_named ? ascii_casefold_dup(query_named) : NULL;
    free(query_named);
    const char *exact_literal = NULL;
    for (size_t i = 0; i < cache->count; i++) {
        char *named = dsscc_title_filename(cache->names[i]);
        char *folded = named ? ascii_casefold_dup(named) : NULL;
        free(named);
        int equal = folded && query_folded && strcmp(folded, query_folded) == 0;
        free(folded);
        if (equal) { exact_literal = cache->names[i]; break; }
    }
    free(query_folded);
    if (exact_literal && dsscc_variant_rank(exact_literal) == 0) return exact_literal;

    char *query_key = dsscc_exact_index_key(query);
    const char *best_group_name = NULL;
    int best_penalty = 100;
    {
        DssccStrSet query_regions;
        dsscc_strset_init(&query_regions);
        dsscc_explicit_title_regions(query, &query_regions);
        for (size_t i = 0; i < cache->count; i++) {
            const DssccNameEntry *entry = &cache->entries[i];
            const char *key = entry->normalized && entry->normalized[0]
                                  ? entry->normalized : NULL;
            char *fallback_key = NULL;
            if (!key) {
                fallback_key = dsscc_exact_index_key(entry->name);
                key = fallback_key;
            }
            int equal = query_key && key && strcmp(key, query_key) == 0;
            free(fallback_key);
            if (!equal) continue;
            int penalty = 0;
            if (query_regions.len > 0 && entry->regions.len > 0) {
                penalty = dsscc_strset_intersects(&query_regions, &entry->regions) ? 0 : 2;
            } else if (query_regions.len > 0) {
                penalty = 1;
            }
            int rank = dsscc_variant_rank(entry->name);
            int combined = rank * 10 + penalty;
            if (combined < best_penalty) {
                best_penalty = combined;
                best_group_name = entry->name;
            }
        }
        dsscc_strset_free(&query_regions);
    }
    free(query_key);
    if (best_group_name) return best_group_name;
    if (exact_literal) return exact_literal;

    const DssccSystemInfo *info = dsscc_system_by_name(system);
    const char *ext = ".bin";
    if (info && info->extensions[0]) ext = info->extensions[0];
    StrBuf path_buf = {0};
    sb_puts(&path_buf, query);
    sb_puts(&path_buf, ext);
    const char *found = dsscc_find_boxart_name(path_buf.buf ? path_buf.buf : query, query,
                                               cache->entries, cache->count);
    sb_free(&path_buf);
    return found;
}

/* ------------------------------------------------------------------ */
/* TheGamesDB                                                          */
/* ------------------------------------------------------------------ */

static const char *const TGDB_ALIASES_GBA[] = {"Nintendo Game Boy Advance", "Game Boy Advance"};
static const struct { const char *system; const char *const *aliases; size_t count; } TGDB_ALIASES[] = {
    {"Game Boy Advance", TGDB_ALIASES_GBA, 2},
    {"Game Boy", (const char *const[]){"Nintendo Game Boy", "Game Boy"}, 2},
    {"Game Boy Color", (const char *const[]){"Nintendo Game Boy Color", "Game Boy Color"}, 2},
    {"Nintendo Entertainment System", (const char *const[]){"Nintendo Entertainment System (NES)", "Nintendo Entertainment System", "NES"}, 3},
    {"Master System", (const char *const[]){"Sega Master System", "Master System"}, 2},
    {"Game Gear", (const char *const[]){"Sega Game Gear", "Game Gear"}, 2},
    {"SG-1000", (const char *const[]){"SEGA SG-1000", "SG-1000"}, 2},
    {"SC-3000", (const char *const[]){"SEGA SG-1000", "SG-1000"}, 2},
    {"PC Engine", (const char *const[]){"TurboGrafx 16", "TurboGrafx-16", "NEC PC Engine", "PC Engine"}, 4},
    {"Neo Geo Pocket", (const char *const[]){"Neo Geo Pocket"}, 1},
    {"Neo Geo Pocket Color", (const char *const[]){"Neo Geo Pocket Color"}, 1},
    {"WonderSwan", (const char *const[]){"WonderSwan"}, 1},
    {"WonderSwan Color", (const char *const[]){"WonderSwan Color"}, 1},
    {"MSX", (const char *const[]){"MSX"}, 1},
    {"Watara Supervision", (const char *const[]){"Watara Supervision"}, 1},
    {"ZX Spectrum", (const char *const[]){"Sinclair ZX Spectrum", "ZX Spectrum"}, 2},
    {"ColecoVision", (const char *const[]){"Colecovision", "ColecoVision"}, 2},
    {"Arcadia 2001", (const char *const[]){"Emerson Arcadia 2001", "Arcadia 2001"}, 2},
    {"Super Cassette Vision", (const char *const[]){"Epoch Super Cassette Vision", "Super Cassette Vision"}, 2},
    {"Atari 2600", (const char *const[]){"Atari 2600", "Atari 2600 VCS", "Atari Video Computer System"}, 3},
};

static char *platform_key_dup(const char *value) {
    /* Python: re.sub(r"[^a-z0-9]+", "", name.casefold()) */
    char *out = xstrdup(value ? value : "");
    if (!out) return NULL;
    size_t write = 0;
    for (size_t i = 0; out[i]; i++) {
        unsigned char c = (unsigned char)out[i];
        if (c >= 'A' && c <= 'Z') c = (unsigned char)tolower(c);
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out[write++] = (char)c;
    }
    out[write] = '\0';
    return out;
}

static int tgdb_load_platforms(DssccProviders *providers) {
    if (!providers->credentials.tgdb_key || !providers->credentials.tgdb_key[0]) {
        set_error(providers, "Automatic TheGamesDB fallback requires an API key. Add it under Settings → Provider Credentials.");
        return -1;
    }
    if (providers->tgdb_platforms_loaded) return 0;
    if (providers->tgdb_platforms_fail_until && time(NULL) < providers->tgdb_platforms_fail_until) {
        set_error(providers, providers->tgdb_platforms_fail_msg);
        return -1;
    }
    char cache_path[1024];
    snprintf(cache_path, sizeof(cache_path), "%s/thegamesdb_platforms.json", providers->cache_dir);
    /* Disk cache (30 days). */
    {
        size_t len = 0;
        char *text = read_entire_file(cache_path, &len);
        if (text) {
            DssccJson *root = NULL;
            if (dsscc_json_parse(text, len, &root, NULL, 0) == 0 && root &&
                root->type == DSSCC_JSON_OBJECT) {
                const DssccJson *fetched = dsscc_json_get(root, "fetched_at");
                const DssccJson *raw = dsscc_json_get(root, "platforms");
                double fetched_at = fetched ? dsscc_json_number(fetched) : 0;
                double age = difftime(time(NULL), (time_t)fetched_at);
                if (age >= 0 && age < 30.0 * 24 * 60 * 60 && raw &&
                    raw->type == DSSCC_JSON_OBJECT && raw->len > 0) {
                    PlatformEntry *entries = calloc(raw->len, sizeof(PlatformEntry));
                    if (entries) {
                        size_t count = 0;
                        int ok = 1;
                        for (size_t i = 0; i < raw->len; i++) {
                            const DssccJson *v = raw->items[i];
                            if (v->type == DSSCC_JSON_NUMBER) {
                                entries[count].name = xstrdup(raw->keys[i]);
                                entries[count].id = (int)v->number;
                                count++;
                            } else if (v->type == DSSCC_JSON_STRING) {
                                char *end = NULL;
                                long parsed = strtol(v->string, &end, 10);
                                if (end && *end == '\0') {
                                    entries[count].name = xstrdup(raw->keys[i]);
                                    entries[count].id = (int)parsed;
                                    count++;
                                } else ok = 0;
                            } else ok = 0;
                        }
                        if (ok && count > 0) {
                            providers->tgdb_platforms = entries;
                            providers->tgdb_platforms_len = count;
                            providers->tgdb_platforms_loaded = 1;
                            dsscc_json_free(root);
                            free(text);
                            return 0;
                        }
                        free_platforms(entries, count);
                    }
                }
            }
            if (root) dsscc_json_free(root);
            free(text);
        }
    }
    StrBuf url = {0};
    sb_puts(&url, "https://api.thegamesdb.net/v1/Platforms?apikey=");
    append_form_encoded(&url, providers->credentials.tgdb_key);
    DssccJson *response = NULL;
    int rc = url.buf ? fetch_json(providers, 0, url.buf, NULL, NULL, JSON_HEADERS,
                                  HEADER_COUNT(JSON_HEADERS), &response) : -1;
    sb_free(&url);
    if (rc != 0) {
        providers->tgdb_platforms_fail_until = time(NULL) + 60;
        snprintf(providers->tgdb_platforms_fail_msg,
                 sizeof(providers->tgdb_platforms_fail_msg), "%s", providers->last_error);
        dsscc_json_free(response);
        return -1;
    }
    const DssccJson *data = dsscc_json_get(response, "data");
    const DssccJson *platform_data = data ? dsscc_json_get(data, "platforms") : NULL;
    PlatformEntry *entries = NULL;
    size_t count = 0, cap = 0;
    if (platform_data && platform_data->type == DSSCC_JSON_OBJECT) {
        for (size_t i = 0; i < platform_data->len; i++) {
            const DssccJson *item = platform_data->items[i];
            if (!item || item->type != DSSCC_JSON_OBJECT) continue;
            const char *name = dsscc_json_string(dsscc_json_get(item, "name"));
            if (!name) name = dsscc_json_string(dsscc_json_get(item, "platform_name"));
            const DssccJson *id_value = dsscc_json_get(item, "id");
            if (!name || !id_value) continue;
            int id = id_value->type == DSSCC_JSON_NUMBER ? (int)id_value->number : atoi(id_value->string ? id_value->string : "0");
            if (count == cap) {
                size_t new_cap = cap ? cap * 2 : 64;
                PlatformEntry *grown = realloc(entries, new_cap * sizeof(PlatformEntry));
                if (!grown) break;
                entries = grown; cap = new_cap;
            }
            entries[count].name = xstrdup(name);
            entries[count].slug = NULL;
            entries[count].id = id;
            count++;
        }
    } else if (platform_data && platform_data->type == DSSCC_JSON_ARRAY) {
        for (size_t i = 0; i < platform_data->len; i++) {
            const DssccJson *item = platform_data->items[i];
            if (!item || item->type != DSSCC_JSON_OBJECT) continue;
            const char *name = dsscc_json_string(dsscc_json_get(item, "name"));
            if (!name) name = dsscc_json_string(dsscc_json_get(item, "platform_name"));
            const DssccJson *id_value = dsscc_json_get(item, "id");
            if (!name || !id_value) continue;
            int id = id_value->type == DSSCC_JSON_NUMBER ? (int)id_value->number : atoi(id_value->string ? id_value->string : "0");
            if (count == cap) {
                size_t new_cap = cap ? cap * 2 : 64;
                PlatformEntry *grown = realloc(entries, new_cap * sizeof(PlatformEntry));
                if (!grown) break;
                entries = grown; cap = new_cap;
            }
            entries[count].name = xstrdup(name);
            entries[count].slug = NULL;
            entries[count].id = id;
            count++;
        }
    }
    dsscc_json_free(response);
    if (count == 0) {
        free(entries);
        set_error(providers, "TheGamesDB returned no usable platform list.");
        providers->tgdb_platforms_fail_until = time(NULL) + 60;
        snprintf(providers->tgdb_platforms_fail_msg,
                 sizeof(providers->tgdb_platforms_fail_msg), "%s", providers->last_error);
        return -1;
    }
    /* Persist cache. */
    {
        StrBuf out = {0};
        char stamp[64];
        snprintf(stamp, sizeof(stamp), "%lld", (long long)time(NULL));
        sb_puts(&out, "{\"fetched_at\": ");
        sb_puts(&out, stamp);
        sb_puts(&out, ", \"platforms\": {");
        for (size_t i = 0; i < count; i++) {
            if (i) sb_puts(&out, ", ");
            char *buf = out.buf; size_t len = out.len, cap2 = out.cap;
            if (dsscc_json_escape_append(&buf, &len, &cap2, entries[i].name) == 0) {
                out.buf = buf; out.len = len; out.cap = cap2;
            }
            char num[32];
            snprintf(num, sizeof(num), ": %d", entries[i].id);
            sb_puts(&out, num);
        }
        sb_puts(&out, "}}");
        write_file_atomic(cache_path, out.buf ? out.buf : "{}");
        sb_free(&out);
    }
    providers->tgdb_platforms = entries;
    providers->tgdb_platforms_len = count;
    providers->tgdb_platforms_loaded = 1;
    providers->tgdb_platforms_fail_until = 0;
    return 0;
}

static int tgdb_platform_id(DssccProviders *providers, const char *system) {
    if (tgdb_load_platforms(providers) != 0) return -1;
    const char *const *aliases = &system;
    size_t alias_count = 1;
    static const char *const fallback_alias = NULL;
    (void)fallback_alias;
    for (size_t i = 0; i < sizeof(TGDB_ALIASES) / sizeof(TGDB_ALIASES[0]); i++) {
        if (strcmp(TGDB_ALIASES[i].system, system) == 0) {
            aliases = TGDB_ALIASES[i].aliases;
            alias_count = TGDB_ALIASES[i].count;
            break;
        }
    }
    for (size_t a = 0; a < alias_count; a++) {
        char *want = platform_key_dup(aliases[a]);
        for (size_t i = 0; i < providers->tgdb_platforms_len; i++) {
            char *key = platform_key_dup(providers->tgdb_platforms[i].name);
            int equal = key && want && strcmp(key, want) == 0;
            free(key);
            if (equal) {
                int id = providers->tgdb_platforms[i].id;
                free(want);
                return id;
            }
        }
        free(want);
    }
    char msg[256];
    snprintf(msg, sizeof(msg), "TheGamesDB does not list a known platform mapping for %s", system);
    set_error(providers, msg);
    return -1;
}

/* Shared TGDB response walking for name/hash searches. */
typedef struct {
    const DssccJson *games; /* array */
    const DssccJson *boxart;
} TgdbPayload;

static int tgdb_parse_payload(const DssccJson *root, TgdbPayload *out) {
    if (!root || root->type != DSSCC_JSON_OBJECT) return -1;
    const DssccJson *data = dsscc_json_get(root, "data");
    if (!data || data->type != DSSCC_JSON_OBJECT) return -1;
    const DssccJson *games = dsscc_json_get(data, "games");
    if (games && games->type == DSSCC_JSON_OBJECT) {
        /* Object-shaped games payloads are not walked item-by-item here. */
        out->games = NULL;
    } else {
        out->games = games;
    }
    const DssccJson *include = dsscc_json_get(root, "include");
    const DssccJson *boxart = include ? dsscc_json_get(include, "boxart") : NULL;
    out->boxart = (boxart && boxart->type == DSSCC_JSON_OBJECT) ? boxart : NULL;
    return 0;
}

static const char *tgdb_game_title(const DssccJson *game, const char *fallback) {
    const char *title = dsscc_json_string(dsscc_json_get(game, "game_title"));
    if (!title) title = dsscc_json_string(dsscc_json_get(game, "name"));
    return title ? title : fallback;
}

static int ascii_ieq(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++; b++;
    }
    return *a == *b;
}

static int tgdb_image_priority_cmp(const void *a, const void *b) {
    const DssccJson *ia = *(const DssccJson *const *)a;
    const DssccJson *ib = *(const DssccJson *const *)b;
    /* Front images first, then others, then back. */
    const char *sa = dsscc_json_string(dsscc_json_get(ia, "side"));
    if (!sa) sa = dsscc_json_string(dsscc_json_get(ia, "type"));
    const char *sb = dsscc_json_string(dsscc_json_get(ib, "side"));
    if (!sb) sb = dsscc_json_string(dsscc_json_get(ib, "type"));
    const char *fa = dsscc_json_string(dsscc_json_get(ia, "filename"));
    if (!fa) fa = dsscc_json_string(dsscc_json_get(ia, "url"));
    const char *fb = dsscc_json_string(dsscc_json_get(ib, "filename"));
    if (!fb) fb = dsscc_json_string(dsscc_json_get(ib, "url"));
    fa = fa ? fa : "";
    fb = fb ? fb : "";
    int pa = (sa && ascii_ieq(sa, "front")) || strstr(fa, "/front/") || strncmp(fa, "front/", 6) == 0 ? 0
             : ((sa && ascii_ieq(sa, "back")) || strstr(fa, "/back/") || strncmp(fa, "back/", 5) == 0 ? 2 : 1);
    int pb = (sb && ascii_ieq(sb, "front")) || strstr(fb, "/front/") || strncmp(fb, "front/", 6) == 0 ? 0
             : ((sb && ascii_ieq(sb, "back")) || strstr(fb, "/back/") || strncmp(fb, "back/", 5) == 0 ? 2 : 1);
    if (pa != pb) return pa - pb;
    return strcmp(fa, fb);
}

static char *tgdb_image_url(const DssccJson *boxart, const char *image_path) {
    if (strncmp(image_path, "http://", 7) == 0 || strncmp(image_path, "https://", 8) == 0) {
        return xstrdup(image_path);
    }
    const char *base = NULL;
    const DssccJson *base_obj = boxart ? dsscc_json_get(boxart, "base_url") : NULL;
    if (base_obj && base_obj->type == DSSCC_JSON_OBJECT) {
        base = dsscc_json_string(dsscc_json_get(base_obj, "original"));
        if (!base) base = dsscc_json_string(dsscc_json_get(base_obj, "large"));
    }
    if (!base || !base[0]) return xstrdup(image_path);
    StrBuf sb = {0};
    sb_puts(&sb, base);
    if (sb.len > 0 && sb.buf[sb.len - 1] != '/') sb_putc(&sb, '/');
    while (image_path[0] == '/') image_path++;
    sb_puts(&sb, image_path);
    return sb.buf;
}

static int tgdb_collect_images(DssccProviders *providers, const TgdbPayload *payload,
                               const DssccJson *game, const char *query, const char *system,
                               const char *label_suffix, int check_title,
                               int *attempts, int max_attempts, int limit,
                               DssccProviderResults *out) {
    const char *game_title = tgdb_game_title(game, query);
    if (check_title) {
        if (dsscc_title_match_score(query, game_title) < 1.6 ||
            !dsscc_title_search_compatible(query, game_title)) {
            return 0;
        }
    }
    const DssccJson *id_value = dsscc_json_get(game, "id");
    char id_text[64] = {0};
    if (id_value && id_value->type == DSSCC_JSON_NUMBER) snprintf(id_text, sizeof(id_text), "%lld", (long long)id_value->number);
    else if (id_value && id_value->type == DSSCC_JSON_STRING) snprintf(id_text, sizeof(id_text), "%s", id_value->string);
    const DssccJson *images_obj = payload->boxart ? dsscc_json_get(payload->boxart, "data") : NULL;
    if (!images_obj) images_obj = payload->boxart ? dsscc_json_get(payload->boxart, "images") : NULL;
    const DssccJson *game_images = NULL;
    if (images_obj && images_obj->type == DSSCC_JSON_OBJECT) {
        game_images = dsscc_json_get(images_obj, id_text);
    }
    if (!game_images && images_obj && images_obj->type == DSSCC_JSON_ARRAY) game_images = images_obj;
    if (!game_images) return 0;
    /* Flatten to a sorted array of image objects. */
    const DssccJson **flat = NULL;
    size_t flat_len = 0, flat_cap = 0;
    if (game_images->type == DSSCC_JSON_ARRAY) {
        for (size_t i = 0; i < game_images->len; i++) {
            const DssccJson *im = game_images->items[i];
            if (!im || im->type != DSSCC_JSON_OBJECT) continue;
            if (flat_len == flat_cap) {
                size_t new_cap = flat_cap ? flat_cap * 2 : 8;
                const DssccJson **grown = realloc(flat, new_cap * sizeof(*grown));
                if (!grown) break;
                flat = grown; flat_cap = new_cap;
            }
            flat[flat_len++] = im;
        }
    } else if (game_images->type == DSSCC_JSON_OBJECT) {
        for (size_t i = 0; i < game_images->len; i++) {
            const DssccJson *im = game_images->items[i];
            if (!im || im->type != DSSCC_JSON_OBJECT) continue;
            if (flat_len == flat_cap) {
                size_t new_cap = flat_cap ? flat_cap * 2 : 8;
                const DssccJson **grown = realloc(flat, new_cap * sizeof(*grown));
                if (!grown) break;
                flat = grown; flat_cap = new_cap;
            }
            flat[flat_len++] = im;
        }
    }
    qsort(flat, flat_len, sizeof(*flat), tgdb_image_priority_cmp);
    for (size_t i = 0; i < flat_len; i++) {
        if (*attempts >= max_attempts) break;
        const char *path = dsscc_json_string(dsscc_json_get(flat[i], "filename"));
        if (!path) path = dsscc_json_string(dsscc_json_get(flat[i], "url"));
        if (!path) path = dsscc_json_string(dsscc_json_get(flat[i], "thumb"));
        if (!path || !path[0]) continue;
        (*attempts)++;
        char *url = tgdb_image_url(payload->boxart, path);
        FetchResult fetched;
        int rc = url ? fetch_image_validated(providers, url, JSON_HEADERS, HEADER_COUNT(JSON_HEADERS), &fetched) : -1;
        free(url);
        if (rc != 0) continue;
        StrBuf label = {0};
        sb_puts(&label, game_title);
        sb_puts(&label, " - ");
        const char *base = strrchr(path, '/');
        sb_puts(&label, base ? base + 1 : path);
        if (label_suffix) sb_puts(&label, label_suffix);
        dsscc_results_push(out, "TheGamesDB", label.buf ? label.buf : game_title, system,
                     fetched.data, fetched.len);
        sb_free(&label);
        if ((int)out->len >= limit) break;
    }
    free(flat);
    return 0;
}

typedef struct {
    const DssccJson *game;
    int rank;
    double score;
    char *title_folded;
} RankedGame;

static int cmp_ranked_game(const void *a, const void *b) {
    const RankedGame *ra = (const RankedGame *)a;
    const RankedGame *rb = (const RankedGame *)b;
    if (ra->rank != rb->rank) return ra->rank - rb->rank;
    if (ra->score != rb->score) return ra->score > rb->score ? -1 : 1;
    return strcmp(ra->title_folded, rb->title_folded);
}

static RankedGame *rank_games(const DssccJson *games, const char *query, size_t *count_out) {
    *count_out = 0;
    if (!games || games->type != DSSCC_JSON_ARRAY) return NULL;
    RankedGame *ranked = calloc(games->len ? games->len : 1, sizeof(RankedGame));
    if (!ranked) return NULL;
    size_t count = 0;
    for (size_t i = 0; i < games->len; i++) {
        const DssccJson *game = games->items[i];
        if (!game || game->type != DSSCC_JSON_OBJECT) continue;
        const char *title = tgdb_game_title(game, query);
        ranked[count].game = game;
        ranked[count].rank = dsscc_variant_rank(title);
        ranked[count].score = dsscc_title_match_score(query, title);
        ranked[count].title_folded = ascii_casefold_dup(title);
        count++;
    }
    qsort(ranked, count, sizeof(RankedGame), cmp_ranked_game);
    *count_out = count;
    return ranked;
}

static void free_ranked_games(RankedGame *ranked, size_t count) {
    if (!ranked) return;
    for (size_t i = 0; i < count; i++) free(ranked[i].title_folded);
    free(ranked);
}

int dsscc_search_thegamesdb(DssccProviders *providers, const char *query,
                            const char *system, int max_results,
                            DssccProviderResults *out) {
    clear_error(providers);
    if (!providers->credentials.tgdb_key || !providers->credentials.tgdb_key[0]) {
        set_error(providers, "TheGamesDB fallback needs an API key. Add one under Settings → Provider Credentials.");
        return -1;
    }
    int platform_id = tgdb_platform_id(providers, system);
    if (platform_id < 0) return -1;
    StrBuf url = {0};
    sb_puts(&url, "https://api.thegamesdb.net/v1.1/Games/ByGameName?apikey=");
    append_form_encoded(&url, providers->credentials.tgdb_key);
    sb_puts(&url, "&name=");
    append_form_encoded(&url, query);
    char platform_text[32];
    snprintf(platform_text, sizeof(platform_text), "%d", platform_id);
    sb_puts(&url, "&filter[platform]=");
    append_form_encoded(&url, platform_text);
    sb_puts(&url, "&include=boxart%2Cplatform");
    DssccJson *root = NULL;
    int rc = url.buf ? fetch_json(providers, 0, url.buf, NULL, NULL, JSON_HEADERS,
                                  HEADER_COUNT(JSON_HEADERS), &root) : -1;
    sb_free(&url);
    if (rc != 0) { dsscc_json_free(root); return -1; }
    TgdbPayload payload;
    if (tgdb_parse_payload(root, &payload) != 0 || !payload.games ||
        payload.games->type != DSSCC_JSON_ARRAY) {
        char msg[256];
        snprintf(msg, sizeof(msg), "TheGamesDB returned an unexpected response for %s.", query);
        set_error(providers, msg);
        dsscc_json_free(root);
        return -1;
    }
    int limit = result_limit(max_results);
    int max_attempts = limit * 6 > 16 ? limit * 6 : 16;
    int attempts = 0;
    size_t game_count = 0;
    RankedGame *ranked = rank_games(payload.games, query, &game_count);
    for (size_t i = 0; i < game_count && attempts < max_attempts; i++) {
        tgdb_collect_images(providers, &payload, ranked[i].game, query, system,
                            NULL, 1, &attempts, max_attempts, limit, out);
        if ((int)out->len >= limit) break;
    }
    free_ranked_games(ranked, game_count);
    dsscc_json_free(root);
    if (out->len == 0) {
        char msg[256];
        snprintf(msg, sizeof(msg), "No TheGamesDB box art match found for %s on %s.", query, system);
        set_error(providers, msg);
        return -1;
    }
    return 0;
}

static void append_hash_error(char *accumulated, size_t cap, const char *entry) {
    size_t len = strlen(accumulated);
    if (len > 0 && len + 1 < cap) {
        strncat(accumulated, "; ", cap - len - 1);
        len = strlen(accumulated);
    }
    if (len < cap - 1) strncat(accumulated, entry, cap - len - 1);
}

int dsscc_search_thegamesdb_hash(DssccProviders *providers, const char *const *hash_values,
                                 const char *query, const char *system,
                                 DssccProviderResults *out) {
    clear_error(providers);
    if (!providers->credentials.tgdb_key || !providers->credentials.tgdb_key[0]) {
        set_error(providers, "TheGamesDB hash matching needs an API key in Settings → Provider Credentials.");
        return -1;
    }
    int platform_id = tgdb_platform_id(providers, system);
    if (platform_id < 0) return -1;
    static const char *const hash_types[] = {"crc", "md5", "sha1"};
    static const char *const hash_labels[] = {"CRC", "MD5", "SHA1"};
    int attempts = 0;
    int max_attempts = 16;
    char accumulated[1024] = {0};
    for (int h = 0; h < 3; h++) {
        const char *value = hash_values ? hash_values[h] : NULL;
        if (!value || !value[0]) continue;
        StrBuf url = {0};
        sb_puts(&url, "https://api.thegamesdb.net/v1/Games/ByGameHash?apikey=");
        append_form_encoded(&url, providers->credentials.tgdb_key);
        sb_puts(&url, "&hash=");
        append_form_encoded(&url, value);
        sb_puts(&url, "&filter[type]=");
        append_form_encoded(&url, hash_types[h]);
        char platform_text[32];
        snprintf(platform_text, sizeof(platform_text), "%d", platform_id);
        sb_puts(&url, "&filter[platform]=");
        append_form_encoded(&url, platform_text);
        sb_puts(&url, "&include=boxart%2Cplatform");
        DssccJson *root = NULL;
        FetchResult fetched;
        int rc = url.buf ? http_fetch(providers, 0, url.buf, NULL, NULL, JSON_HEADERS,
                                      HEADER_COUNT(JSON_HEADERS), &fetched) : -1;
        sb_free(&url);
        if (rc != 0) {
            char entry[320];
            snprintf(entry, sizeof(entry), "TheGamesDB %s: %s", hash_labels[h],
                     providers->last_error);
            append_hash_error(accumulated, sizeof(accumulated), entry);
            if (fetched.status == 401 || fetched.status == 403 || fetched.status == 429) break;
            continue;
        }
        if (fetched.len > 10 * 1024 * 1024) {
            free(fetched.data);
            continue;
        }
        char err[128];
        if (dsscc_json_parse((const char *)fetched.data, fetched.len, &root, err, sizeof(err)) != 0 ||
            !root) {
            free(fetched.data);
            dsscc_json_free(root);
            continue;
        }
        free(fetched.data);
        TgdbPayload payload;
        if (tgdb_parse_payload(root, &payload) != 0 || !payload.games) {
            char entry[128];
            snprintf(entry, sizeof(entry), "TheGamesDB %s: no game match", hash_labels[h]);
            append_hash_error(accumulated, sizeof(accumulated), entry);
            dsscc_json_free(root);
            continue;
        }
        const DssccJson *games = payload.games;
        if (games->type == DSSCC_JSON_OBJECT) {
            /* Flatten object values into a synthetic array walk below by
             * treating items directly. */
            size_t before = out->len;
            char suffix[64];
            snprintf(suffix, sizeof(suffix), " [ROM %s match]", hash_labels[h]);
            for (size_t i = 0; i < games->len && attempts < max_attempts; i++) {
                const DssccJson *game = games->items[i];
                if (game && game->type == DSSCC_JSON_OBJECT) {
                    tgdb_collect_images(providers, &payload, game, query, system,
                                        suffix, 0, &attempts, max_attempts, 1, out);
                }
            }
            dsscc_json_free(root);
            if (out->len > before) return 0;
            continue;
        }
        if (games->type != DSSCC_JSON_ARRAY || games->len == 0) {
            char entry[128];
            snprintf(entry, sizeof(entry), "TheGamesDB %s: no game match", hash_labels[h]);
            append_hash_error(accumulated, sizeof(accumulated), entry);
            dsscc_json_free(root);
            continue;
        }
        {
            char suffix[64];
            snprintf(suffix, sizeof(suffix), " [ROM %s match]", hash_labels[h]);
            size_t before = out->len;
            for (size_t i = 0; i < games->len && attempts < max_attempts; i++) {
                const DssccJson *game = games->items[i];
                if (!game || game->type != DSSCC_JSON_OBJECT) continue;
                tgdb_collect_images(providers, &payload, game, query, system,
                                    suffix, 0, &attempts, max_attempts, 1, out);
                if (out->len > before) break;
            }
            dsscc_json_free(root);
            if (out->len > before) return 0;
            char entry[128];
            snprintf(entry, sizeof(entry), "TheGamesDB %s: matching game had no usable box art",
                     hash_labels[h]);
            append_hash_error(accumulated, sizeof(accumulated), entry);
        }
    }
    set_error(providers, accumulated[0] ? accumulated : "No usable TheGamesDB ROM-hash result.");
    return -1;
}

/* ------------------------------------------------------------------ */
/* ScreenScraper                                                       */
/* ------------------------------------------------------------------ */

static const struct { const char *system; const char *const *aliases; size_t count; } SS_ALIASES[] = {
    {"Game Boy Advance", (const char *const[]){"Game Boy Advance", "Nintendo Game Boy Advance", "GBA"}, 3},
    {"Game Boy", (const char *const[]){"Game Boy", "Nintendo Game Boy", "GB"}, 3},
    {"Game Boy Color", (const char *const[]){"Game Boy Color", "Nintendo Game Boy Color", "GBC"}, 3},
    {"Nintendo Entertainment System", (const char *const[]){"Nintendo Entertainment System", "Nintendo Entertainment System (NES)", "NES", "Famicom"}, 4},
    {"Master System", (const char *const[]){"Master System", "Sega Master System", "Mark III"}, 3},
    {"Game Gear", (const char *const[]){"Game Gear", "Sega Game Gear"}, 2},
    {"SG-1000", (const char *const[]){"SG-1000", "Sega SG-1000", "SEGA SG-1000"}, 3},
    {"SC-3000", (const char *const[]){"SG-1000", "Sega SG-1000", "SEGA SG-1000"}, 3},
    {"PC Engine", (const char *const[]){"PC Engine", "NEC PC Engine", "TurboGrafx-16", "TurboGrafx 16"}, 4},
    {"Neo Geo Pocket", (const char *const[]){"Neo Geo Pocket", "SNK Neo Geo Pocket"}, 2},
    {"Neo Geo Pocket Color", (const char *const[]){"Neo Geo Pocket Color", "SNK Neo Geo Pocket Color"}, 2},
    {"WonderSwan", (const char *const[]){"WonderSwan", "Bandai WonderSwan"}, 2},
    {"WonderSwan Color", (const char *const[]){"WonderSwan Color", "Bandai WonderSwan Color"}, 2},
    {"MSX", (const char *const[]){"MSX", "MSX 1", "Microsoft MSX"}, 3},
    {"Watara Supervision", (const char *const[]){"Watara Supervision", "Supervision"}, 2},
    {"ZX Spectrum", (const char *const[]){"ZX Spectrum", "Sinclair ZX Spectrum"}, 2},
    {"ColecoVision", (const char *const[]){"ColecoVision", "Colecovision"}, 2},
    {"Arcadia 2001", (const char *const[]){"Arcadia 2001", "Emerson Arcadia 2001"}, 2},
    {"Super Cassette Vision", (const char *const[]){"Super Cassette Vision", "Epoch Super Cassette Vision"}, 2},
    {"Atari 2600", (const char *const[]){"Atari 2600", "Atari 2600 VCS", "Atari Video Computer System"}, 3},
};

static int ss_credentials_ok(DssccProviders *providers) {
    if (!providers->credentials.ss_dev_id || !providers->credentials.ss_dev_id[0] ||
        !providers->credentials.ss_dev_pass || !providers->credentials.ss_dev_pass[0]) {
        set_error(providers, "ScreenScraper fallback needs a developer ID and developer password in Settings → Provider Credentials.");
        return 0;
    }
    int has_user = providers->credentials.ss_user && providers->credentials.ss_user[0];
    int has_pass = providers->credentials.ss_pass && providers->credentials.ss_pass[0];
    if (has_user != has_pass) {
        set_error(providers, "ScreenScraper username and password must either both be filled in or both be blank.");
        return 0;
    }
    return 1;
}

static void ss_append_credentials(StrBuf *url, DssccProviders *providers, int first) {
    const char *sep = first ? "?" : "&";
    sb_puts(url, sep); sb_puts(url, "devid="); append_form_encoded(url, providers->credentials.ss_dev_id);
    sb_puts(url, "&devpassword="); append_form_encoded(url, providers->credentials.ss_dev_pass);
    sb_puts(url, "&softname=DS%20Style%20Card%20Companion");
    sb_puts(url, "&output=json");
    if (providers->credentials.ss_user && providers->credentials.ss_user[0]) {
        sb_puts(url, "&ssid="); append_form_encoded(url, providers->credentials.ss_user);
        sb_puts(url, "&sspassword="); append_form_encoded(url, providers->credentials.ss_pass);
    }
}

static int ss_key_is_name_key(const char *key) {
    static const char *const exact[] = {
        "nom", "name", "nomcourt", "nom_court", "nomlong", "nom_long",
        "nom_eu", "nom_us", "nom_jp", "nom_fr", "nom_en", "alias", "aliases",
    };
    char lowered[64];
    size_t n = strlen(key);
    if (n >= sizeof(lowered)) return 0;
    for (size_t i = 0; i < n; i++) lowered[i] = (char)tolower((unsigned char)key[i]);
    lowered[n] = '\0';
    for (size_t i = 0; i < sizeof(exact) / sizeof(exact[0]); i++) {
        if (strcmp(lowered, exact[i]) == 0) return 1;
    }
    return strstr(lowered, "nom") != NULL || strstr(lowered, "name") != NULL ||
           strstr(lowered, "alias") != NULL;
}

static void ss_collect_names(const DssccJson *value, int key_matches, DssccStrSet *out) {
    if (!value) return;
    if (value->type == DSSCC_JSON_STRING) {
        if (key_matches && value->string && value->string[0]) {
            /* Trim surrounding whitespace like the Python collector. */
            const char *s = value->string;
            while (*s == ' ' || *s == '\t') s++;
            size_t len = strlen(s);
            while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t')) len--;
            char *copy = malloc(len + 1);
            if (copy) {
                memcpy(copy, s, len);
                copy[len] = '\0';
                /* Dedupe is handled by the set only if not present. */
                int exists = dsscc_strset_contains(out, copy);
                if (!exists) dsscc_strset_add(out, copy);
                free(copy);
            }
        }
        return;
    }
    if (value->type == DSSCC_JSON_OBJECT) {
        for (size_t i = 0; i < value->len; i++) {
            int matches = key_matches || ss_key_is_name_key(value->keys[i]);
            ss_collect_names(value->items[i], matches, out);
        }
    } else if (value->type == DSSCC_JSON_ARRAY) {
        for (size_t i = 0; i < value->len; i++) ss_collect_names(value->items[i], key_matches, out);
    }
}

static int ss_load_systems(DssccProviders *providers, int force_refresh) {
    if (providers->ss_systems_loaded && !force_refresh) return 0;
    if (!force_refresh && providers->ss_systems_fail_until &&
        time(NULL) < providers->ss_systems_fail_until) {
        set_error(providers, providers->ss_systems_fail_msg);
        return -1;
    }
    if (!ss_credentials_ok(providers)) return -1;
    StrBuf url = {0};
    sb_puts(&url, "https://www.screenscraper.fr/api2/systemesListe.php");
    ss_append_credentials(&url, providers, 1);
    DssccJson *root = NULL;
    int rc = url.buf ? fetch_json(providers, 0, url.buf, NULL, NULL, JSON_HEADERS,
                                  HEADER_COUNT(JSON_HEADERS), &root) : -1;
    sb_free(&url);
    if (rc != 0) {
        providers->ss_systems_fail_until = time(NULL) + 60;
        snprintf(providers->ss_systems_fail_msg, sizeof(providers->ss_systems_fail_msg),
                 "%s", providers->last_error);
        dsscc_json_free(root);
        return -1;
    }
    const DssccJson *response = dsscc_json_get(root, "response");
    const DssccJson *systems_block = response ? dsscc_json_get(response, "systemes") : NULL;
    const DssccJson *systems = NULL;
    if (systems_block && systems_block->type == DSSCC_JSON_OBJECT) {
        systems = dsscc_json_get(systems_block, "systeme");
    } else {
        systems = systems_block;
    }
    char **ids = NULL;
    char **names_flat = NULL;
    size_t records = 0, cap = 0;
    int failed = 0;
    if (systems && systems->type == DSSCC_JSON_ARRAY) {
        for (size_t i = 0; i < systems->len; i++) {
            const DssccJson *item = systems->items[i];
            if (!item || item->type != DSSCC_JSON_OBJECT) continue;
            const DssccJson *id_value = dsscc_json_get(item, "id");
            if (!id_value) id_value = dsscc_json_get(item, "systemeid");
            if (!id_value) continue;
            char id_text[64];
            if (id_value->type == DSSCC_JSON_NUMBER) snprintf(id_text, sizeof(id_text), "%lld", (long long)id_value->number);
            else if (id_value->type == DSSCC_JSON_STRING) snprintf(id_text, sizeof(id_text), "%s", id_value->string);
            else continue;
            DssccStrSet names;
            dsscc_strset_init(&names);
            ss_collect_names(item, 0, &names);
            if (names.len == 0) { dsscc_strset_free(&names); continue; }
            if (records == cap) {
                size_t new_cap = cap ? cap * 2 : 16;
                char **grown_ids = realloc(ids, new_cap * sizeof(char *));
                char **grown_names = realloc(names_flat, new_cap * sizeof(char *));
                if (!grown_ids || !grown_names) {
                    free(grown_ids); free(grown_names);
                    dsscc_strset_free(&names);
                    failed = 1;
                    break;
                }
                ids = grown_ids; names_flat = grown_names; cap = new_cap;
            }
            ids[records] = xstrdup(id_text);
            /* Flatten: store names joined with \x1f separator. */
            StrBuf joined = {0};
            for (size_t k = 0; k < names.len; k++) {
                if (k) sb_putc(&joined, '\x1f');
                sb_puts(&joined, names.items[k]);
            }
            names_flat[records] = joined.buf;
            records++;
            dsscc_strset_free(&names);
        }
    }
    const char *detail = NULL;
    if (!failed) {
        if (response && response->type == DSSCC_JSON_OBJECT) {
            detail = dsscc_json_string(dsscc_json_get(response, "message"));
            if (!detail) detail = dsscc_json_string(dsscc_json_get(response, "erreur"));
        }
    }
    dsscc_json_free(root);
    if (failed || records == 0) {
        for (size_t i = 0; i < records; i++) { free(ids[i]); free(names_flat[i]); }
        free(ids); free(names_flat);
        char msg[320];
        snprintf(msg, sizeof(msg), "ScreenScraper did not return a usable system list (%s). Check developer credentials.",
                 detail ? detail : "no systems were returned");
        set_error(providers, msg);
        providers->ss_systems_fail_until = time(NULL) + 60;
        snprintf(providers->ss_systems_fail_msg, sizeof(providers->ss_systems_fail_msg), "%.255s", msg);
        return -1;
    }
    for (size_t i = 0; i < providers->ss_systems_len; i++) {
        free(providers->ss_system_ids ? providers->ss_system_ids[i] : NULL);
        free(providers->ss_system_names ? providers->ss_system_names[i] : NULL);
    }
    free(providers->ss_system_ids);
    free(providers->ss_system_names);
    providers->ss_system_ids = ids;
    providers->ss_system_names = names_flat;
    providers->ss_systems_len = records;
    providers->ss_systems_loaded = 1;
    providers->ss_systems_fail_until = 0;
    return 0;
}

static int ss_system_id(DssccProviders *providers, const char *system, char *out, size_t out_size) {
    if (ss_load_systems(providers, 0) != 0) return -1;
    const char *const *aliases = &system;
    size_t alias_count = 1;
    for (size_t i = 0; i < sizeof(SS_ALIASES) / sizeof(SS_ALIASES[0]); i++) {
        if (strcmp(SS_ALIASES[i].system, system) == 0) {
            aliases = SS_ALIASES[i].aliases;
            alias_count = SS_ALIASES[i].count;
            break;
        }
    }
    for (size_t r = 0; r < providers->ss_systems_len; r++) {
        const char *joined = providers->ss_system_names[r];
        /* Split on \x1f and test each alias key. */
        const char *p = joined;
        int matched = 0;
        while (p && *p && !matched) {
            const char *sep = strchr(p, '\x1f');
            size_t name_len = sep ? (size_t)(sep - p) : strlen(p);
            char *name = malloc(name_len + 1);
            if (name) {
                memcpy(name, p, name_len);
                name[name_len] = '\0';
                char *name_key = platform_key_dup(name);
                for (size_t a = 0; a < alias_count; a++) {
                    char *want = platform_key_dup(aliases[a]);
                    if (name_key && want && strcmp(name_key, want) == 0) matched = 1;
                    free(want);
                    if (matched) break;
                }
                free(name_key);
                free(name);
            }
            p = sep ? sep + 1 : NULL;
        }
        if (matched) {
            snprintf(out, out_size, "%s", providers->ss_system_ids[r]);
            return 0;
        }
    }
    char msg[256];
    snprintf(msg, sizeof(msg), "ScreenScraper has no known system mapping for %s; no cross-console search was performed.", system);
    set_error(providers, msg);
    return -1;
}

static const char *ss_game_title(const DssccJson *game, const char *fallback) {
    const char *title = dsscc_json_string(dsscc_json_get(game, "nom"));
    if (!title) title = dsscc_json_string(dsscc_json_get(game, "nom_eu"));
    if (!title) title = dsscc_json_string(dsscc_json_get(game, "name"));
    return title ? title : fallback;
}

static int ss_collect_from_game(DssccProviders *providers, const DssccJson *game,
                                const char *query, const char *system, int check_title,
                                const char *label_suffix, int *attempts, int max_attempts,
                                int limit, DssccProviderResults *out) {
    const char *title = ss_game_title(game, query);
    if (check_title) {
        if (dsscc_title_match_score(query, title) < 1.6 ||
            !dsscc_title_search_compatible(query, title)) {
            return 0;
        }
    }
    const DssccJson *medias_block = dsscc_json_get(game, "medias");
    const DssccJson *medias = NULL;
    if (medias_block && medias_block->type == DSSCC_JSON_OBJECT) {
        medias = dsscc_json_get(medias_block, "media");
    } else {
        medias = medias_block;
    }
    if (!medias) return 0;
    static const char *const preferred[] = {
        "box-2D", "box-3D", "wheel-hd", "wheel", "sstitle", "screenmarquee", "steamgrid",
    };
    size_t media_count = medias->type == DSSCC_JSON_ARRAY ? medias->len
                         : (medias->type == DSSCC_JSON_OBJECT ? 1 : 0);
    for (size_t t = 0; t < sizeof(preferred) / sizeof(preferred[0]); t++) {
        for (size_t mi = 0; mi < media_count; mi++) {
            const DssccJson *media = medias->type == DSSCC_JSON_ARRAY ? medias->items[mi] : medias;
            if (!media || media->type != DSSCC_JSON_OBJECT) continue;
            const char *type = dsscc_json_string(dsscc_json_get(media, "type"));
            const char *url = dsscc_json_string(dsscc_json_get(media, "url"));
            if (!type || strcmp(type, preferred[t]) != 0 || !url || !url[0]) continue;
            if (*attempts >= max_attempts) return 0;
            (*attempts)++;
            FetchResult fetched;
            if (fetch_image_validated(providers, url, JSON_HEADERS, HEADER_COUNT(JSON_HEADERS), &fetched) != 0) {
                continue;
            }
            StrBuf label = {0};
            sb_puts(&label, title);
            sb_puts(&label, " - ");
            sb_puts(&label, preferred[t]);
            if (label_suffix) sb_puts(&label, label_suffix);
            dsscc_results_push(out, "ScreenScraper", label.buf ? label.buf : title, system,
                         fetched.data, fetched.len);
            sb_free(&label);
            if ((int)out->len >= limit) return 0;
        }
    }
    return 0;
}

static RankedGame *ss_rank_games(const DssccJson *games, const char *query, size_t *count_out) {
    *count_out = 0;
    if (!games) return NULL;
    size_t total = games->type == DSSCC_JSON_ARRAY ? games->len
                   : (games->type == DSSCC_JSON_OBJECT ? 1 : 0);
    RankedGame *ranked = calloc(total ? total : 1, sizeof(RankedGame));
    if (!ranked) return NULL;
    size_t count = 0;
    for (size_t i = 0; i < total; i++) {
        const DssccJson *game = games->type == DSSCC_JSON_ARRAY ? games->items[i] : games;
        if (!game || game->type != DSSCC_JSON_OBJECT) continue;
        const char *title = ss_game_title(game, query);
        ranked[count].game = game;
        ranked[count].rank = dsscc_variant_rank(title);
        ranked[count].score = dsscc_title_match_score(query, title);
        ranked[count].title_folded = ascii_casefold_dup(title);
        count++;
    }
    qsort(ranked, count, sizeof(RankedGame), cmp_ranked_game);
    *count_out = count;
    return ranked;
}

int dsscc_search_screenscraper(DssccProviders *providers, const char *query,
                               const char *system, int max_results,
                               DssccProviderResults *out) {
    clear_error(providers);
    if (!ss_credentials_ok(providers)) return -1;
    char system_id[64];
    if (ss_system_id(providers, system, system_id, sizeof(system_id)) != 0) return -1;
    StrBuf url = {0};
    sb_puts(&url, "https://www.screenscraper.fr/api2/jeuRecherche.php");
    ss_append_credentials(&url, providers, 1);
    sb_puts(&url, "&systemeid=");
    append_form_encoded(&url, system_id);
    sb_puts(&url, "&recherche=");
    append_form_encoded(&url, query);
    DssccJson *root = NULL;
    int rc = url.buf ? fetch_json(providers, 0, url.buf, NULL, NULL, JSON_HEADERS,
                                  HEADER_COUNT(JSON_HEADERS), &root) : -1;
    sb_free(&url);
    if (rc != 0) { dsscc_json_free(root); return -1; }
    const DssccJson *response = dsscc_json_get(root, "response");
    const DssccJson *games_block = response ? dsscc_json_get(response, "jeux") : NULL;
    const DssccJson *games = NULL;
    if (games_block && games_block->type == DSSCC_JSON_OBJECT) {
        games = dsscc_json_get(games_block, "jeu");
    } else {
        games = games_block;
    }
    int limit = result_limit(max_results);
    int max_attempts = limit * 6 > 16 ? limit * 6 : 16;
    int attempts = 0;
    size_t game_count = 0;
    RankedGame *ranked = ss_rank_games(games, query, &game_count);
    for (size_t i = 0; i < game_count && attempts < max_attempts; i++) {
        ss_collect_from_game(providers, ranked[i].game, query, system, 1, NULL,
                             &attempts, max_attempts, limit, out);
        if ((int)out->len >= limit) break;
    }
    free_ranked_games(ranked, game_count);
    if (out->len == 0) {
        const char *detail = response ? dsscc_json_string(dsscc_json_get(response, "message")) : NULL;
        if (!detail && response) detail = dsscc_json_string(dsscc_json_get(response, "erreur"));
        char msg[384];
        snprintf(msg, sizeof(msg), "No valid ScreenScraper box art found for %s on %s%s.",
                 query, system, detail ? "" : "");
        if (detail) {
            char with_detail[384];
            snprintf(with_detail, sizeof(with_detail), "No valid ScreenScraper box art found for %s on %s (%s).",
                     query, system, detail);
            set_error(providers, with_detail);
        } else {
            set_error(providers, msg);
        }
        dsscc_json_free(root);
        return -1;
    }
    dsscc_json_free(root);
    return 0;
}

int dsscc_search_screenscraper_hash(DssccProviders *providers, const char *rom_path,
                                    const char *crc, const char *md5, const char *sha1,
                                    uint64_t rom_size, const char *query,
                                    const char *system, DssccProviderResults *out) {
    clear_error(providers);
    if (!ss_credentials_ok(providers)) return -1;
    char system_id[64];
    if (ss_system_id(providers, system, system_id, sizeof(system_id)) != 0) return -1;
    const char *rom_name = rom_path ? rom_path : "";
    const char *slash = strrchr(rom_name, '/');
    const char *backslash = strrchr(rom_name, '\\');
    if (backslash && (!slash || backslash > slash)) slash = backslash;
    if (slash) rom_name = slash + 1;
    StrBuf url = {0};
    sb_puts(&url, "https://www.screenscraper.fr/api2/jeuInfos.php");
    ss_append_credentials(&url, providers, 1);
    sb_puts(&url, "&systemeid=");
    append_form_encoded(&url, system_id);
    if (crc && crc[0]) { sb_puts(&url, "&crc="); append_form_encoded(&url, crc); }
    if (md5 && md5[0]) { sb_puts(&url, "&md5="); append_form_encoded(&url, md5); }
    if (sha1 && sha1[0]) { sb_puts(&url, "&sha1="); append_form_encoded(&url, sha1); }
    sb_puts(&url, "&romtype=rom&romnom=");
    append_form_encoded(&url, rom_name);
    char size_text[32];
    snprintf(size_text, sizeof(size_text), "%llu", (unsigned long long)rom_size);
    sb_puts(&url, "&romtaille=");
    sb_puts(&url, size_text);
    DssccJson *root = NULL;
    int rc = url.buf ? fetch_json(providers, 0, url.buf, NULL, NULL, JSON_HEADERS,
                                  HEADER_COUNT(JSON_HEADERS), &root) : -1;
    sb_free(&url);
    if (rc != 0) { dsscc_json_free(root); return -1; }
    const DssccJson *response = dsscc_json_get(root, "response");
    const DssccJson *game_value = NULL;
    if (response && response->type == DSSCC_JSON_OBJECT) {
        game_value = dsscc_json_get(response, "jeu");
        if (!game_value) game_value = dsscc_json_get(response, "jeux");
        if (!game_value) game_value = dsscc_json_get(response, "game");
        if (!game_value) {
            const DssccJson *medias = dsscc_json_get(response, "medias");
            if (medias && (medias->type == DSSCC_JSON_OBJECT || medias->type == DSSCC_JSON_ARRAY)) {
                game_value = response;
            }
        }
    }
    int limit = 1;
    int attempts = 0;
    int max_attempts = 16;
    if (game_value && game_value->type == DSSCC_JSON_ARRAY) {
        for (size_t i = 0; i < game_value->len && attempts < max_attempts; i++) {
            const DssccJson *game = game_value->items[i];
            if (game && game->type == DSSCC_JSON_OBJECT) {
                ss_collect_from_game(providers, game, query, system, 0, " [ROM hash match]",
                                     &attempts, max_attempts, limit, out);
                if (out->len > 0) break;
            }
        }
    } else if (game_value && game_value->type == DSSCC_JSON_OBJECT) {
        ss_collect_from_game(providers, game_value, query, system, 0, " [ROM hash match]",
                             &attempts, max_attempts, limit, out);
    }
    if (out->len == 0) {
        const char *detail = response ? dsscc_json_string(dsscc_json_get(response, "message")) : NULL;
        if (!detail && response) detail = dsscc_json_string(dsscc_json_get(response, "erreur"));
        char msg[384];
        if (detail) {
            snprintf(msg, sizeof(msg), "No valid ScreenScraper artwork found by ROM hash for %s on %s (%s).",
                     rom_name, system, detail);
        } else {
            snprintf(msg, sizeof(msg), "No valid ScreenScraper artwork found by ROM hash for %s on %s.",
                     rom_name, system);
        }
        set_error(providers, msg);
        dsscc_json_free(root);
        return -1;
    }
    dsscc_json_free(root);
    return 0;
}

/* ------------------------------------------------------------------ */
/* IGDB                                                                */
/* ------------------------------------------------------------------ */

static const struct { const char *system; const char *const *aliases; size_t count; } IGDB_ALIASES[] = {
    {"Game Boy Advance", (const char *const[]){"Game Boy Advance", "Nintendo Game Boy Advance"}, 2},
    {"Game Boy", (const char *const[]){"Game Boy", "Nintendo Game Boy"}, 2},
    {"Game Boy Color", (const char *const[]){"Game Boy Color", "Nintendo Game Boy Color"}, 2},
    {"Nintendo Entertainment System", (const char *const[]){"Nintendo Entertainment System", "Nintendo Entertainment System (NES)", "Famicom"}, 3},
    {"Master System", (const char *const[]){"Master System", "Sega Master System"}, 2},
    {"Game Gear", (const char *const[]){"Game Gear", "Sega Game Gear"}, 2},
    {"SG-1000", (const char *const[]){"SG-1000", "Sega SG-1000"}, 2},
    {"SC-3000", (const char *const[]){"SG-1000", "Sega SG-1000"}, 2},
    {"PC Engine", (const char *const[]){"PC Engine", "TurboGrafx-16", "TurboGrafx-16/PC Engine"}, 3},
    {"Neo Geo Pocket", (const char *const[]){"Neo Geo Pocket"}, 1},
    {"Neo Geo Pocket Color", (const char *const[]){"Neo Geo Pocket Color"}, 1},
    {"WonderSwan", (const char *const[]){"WonderSwan"}, 1},
    {"WonderSwan Color", (const char *const[]){"WonderSwan Color"}, 1},
    {"MSX", (const char *const[]){"MSX", "MSX 1"}, 2},
    {"Watara Supervision", (const char *const[]){"Watara Supervision", "Supervision"}, 2},
    {"ZX Spectrum", (const char *const[]){"ZX Spectrum", "Sinclair ZX Spectrum"}, 2},
    {"ColecoVision", (const char *const[]){"ColecoVision", "Colecovision"}, 2},
    {"Arcadia 2001", (const char *const[]){"Arcadia 2001"}, 1},
    {"Super Cassette Vision", (const char *const[]){"Super Cassette Vision"}, 1},
    {"Atari 2600", (const char *const[]){"Atari 2600", "Atari 2600 VCS", "Atari Video Computer System"}, 3},
};

/* Builds IGDB headers into a caller buffer pair; returns token copy or NULL. */
static int igdb_headers(DssccProviders *providers, char *client_id_buf, size_t client_buf_size,
                        char *auth_buf, size_t auth_buf_size) {
    const char *client = providers->credentials.igdb_client_id;
    if (!client || !client[0]) {
        set_error(providers, "IGDB needs a Twitch Client ID in Settings → Provider Credentials.");
        return -1;
    }
    const char *token = providers->credentials.igdb_token;
    if (!token || !token[0]) {
        set_error(providers, "IGDB needs both a Twitch Client ID and Client Secret in Settings → Provider Credentials.");
        return -1;
    }
    snprintf(client_id_buf, client_buf_size, "%s", client);
    snprintf(auth_buf, auth_buf_size, "Bearer %s", token);
    return 0;
}

static int igdb_post(DssccProviders *providers, const char *url, const char *body,
                     DssccJson **out, char *token_buf, size_t token_buf_size) {
    char client_id[256];
    /* token_buf holds "Bearer ..." */
    if (igdb_headers(providers, client_id, sizeof(client_id), token_buf, token_buf_size) != 0) return -1;
    const char *headers[] = {
        "Client-ID", client_id,
        "Authorization", token_buf,
        "Accept", "application/json",
    };
    FetchResult fetched;
    int rc = http_fetch(providers, 1, url, body, "text/plain", headers, HEADER_COUNT(headers), &fetched);
    if (fetched.status == 401 && providers->credentials.igdb_refresh_token) {
        char *fresh = providers->credentials.igdb_refresh_token(providers->credentials.igdb_ctx);
        if (fresh) {
            snprintf(token_buf, token_buf_size, "Bearer %s", fresh);
            free(fresh);
            headers[3] = token_buf;
            rc = http_fetch(providers, 1, url, body, "text/plain", headers, HEADER_COUNT(headers), &fetched);
        }
    }
    if (rc != 0) {
        free(fetched.data);
        return -1;
    }
    if (fetched.len > 10 * 1024 * 1024) {
        free(fetched.data);
        set_error(providers, "The provider JSON response exceeds the 10 MiB limit.");
        return -1;
    }
    char err[128];
    rc = dsscc_json_parse((const char *)fetched.data, fetched.len, out, err, sizeof(err));
    free(fetched.data);
    if (rc != 0) {
        set_error(providers, err[0] ? err : "IGDB returned an unexpected response.");
        return -1;
    }
    return 0;
}

static int igdb_load_catalog(DssccProviders *providers) {
    if (providers->igdb_platforms_loaded) return 0;
    if (providers->igdb_platforms_fail_until && time(NULL) < providers->igdb_platforms_fail_until) {
        set_error(providers, providers->igdb_platforms_fail_msg);
        return -1;
    }
    char token_buf[512];
    PlatformEntry *entries = NULL;
    size_t count = 0, cap = 0;
    for (int page = 0; page < 3; page++) {
        char body[128];
        snprintf(body, sizeof(body), "fields id,name,slug; limit 500; offset %d;", page * 500);
        DssccJson *root = NULL;
        if (igdb_post(providers, "https://api.igdb.com/v4/platforms", body, &root,
                      token_buf, sizeof(token_buf)) != 0) {
            free_platforms(entries, count);
            providers->igdb_platforms_fail_until = time(NULL) + 60;
            snprintf(providers->igdb_platforms_fail_msg, sizeof(providers->igdb_platforms_fail_msg),
                     "%s", providers->last_error);
            dsscc_json_free(root);
            return -1;
        }
        if (!root || root->type != DSSCC_JSON_ARRAY) {
            dsscc_json_free(root);
            free_platforms(entries, count);
            set_error(providers, "IGDB returned an unexpected platform list.");
            providers->igdb_platforms_fail_until = time(NULL) + 60;
            snprintf(providers->igdb_platforms_fail_msg, sizeof(providers->igdb_platforms_fail_msg),
                     "%s", providers->last_error);
            return -1;
        }
        size_t page_count = 0;
        for (size_t i = 0; i < root->len; i++) {
            const DssccJson *item = root->items[i];
            if (!item || item->type != DSSCC_JSON_OBJECT) continue;
            const DssccJson *id_value = dsscc_json_get(item, "id");
            const char *name = dsscc_json_string(dsscc_json_get(item, "name"));
            const char *slug = dsscc_json_string(dsscc_json_get(item, "slug"));
            if (!id_value || id_value->type != DSSCC_JSON_NUMBER || !name) continue;
            if (count == cap) {
                size_t new_cap = cap ? cap * 2 : 64;
                PlatformEntry *grown = realloc(entries, new_cap * sizeof(PlatformEntry));
                if (!grown) break;
                entries = grown; cap = new_cap;
            }
            entries[count].name = xstrdup(name);
            entries[count].slug = slug ? xstrdup(slug) : NULL;
            entries[count].id = (int)id_value->number;
            count++;
            page_count++;
        }
        dsscc_json_free(root);
        if (page_count < 500) break;
    }
    if (count == 0) {
        free(entries);
        set_error(providers, "IGDB returned an unexpected platform list.");
        return -1;
    }
    providers->igdb_platforms = entries;
    providers->igdb_platforms_len = count;
    providers->igdb_platforms_loaded = 1;
    providers->igdb_platforms_fail_until = 0;
    return 0;
}

static int igdb_platform_id(DssccProviders *providers, const char *system) {
    if (igdb_load_catalog(providers) != 0) return -1;
    const char *const *aliases = &system;
    size_t alias_count = 1;
    for (size_t i = 0; i < sizeof(IGDB_ALIASES) / sizeof(IGDB_ALIASES[0]); i++) {
        if (strcmp(IGDB_ALIASES[i].system, system) == 0) {
            aliases = IGDB_ALIASES[i].aliases;
            alias_count = IGDB_ALIASES[i].count;
            break;
        }
    }
    for (size_t e = 0; e < providers->igdb_platforms_len; e++) {
        PlatformEntry *entry = &providers->igdb_platforms[e];
        const char *candidates[2] = {entry->name, entry->slug};
        for (size_t c = 0; c < 2; c++) {
            if (!candidates[c]) continue;
            char *key = platform_key_dup(candidates[c]);
            for (size_t a = 0; a < alias_count; a++) {
                char *want = platform_key_dup(aliases[a]);
                int equal = key && want && strcmp(key, want) == 0;
                free(want);
                if (equal) {
                    free(key);
                    return entry->id;
                }
            }
            free(key);
        }
    }
    char msg[256];
    snprintf(msg, sizeof(msg), "IGDB did not return a known platform ID for %s; no cross-console search was performed.", system);
    set_error(providers, msg);
    return -1;
}

int dsscc_search_igdb(DssccProviders *providers, const char *query,
                      const char *system, int max_results,
                      DssccProviderResults *out) {
    clear_error(providers);
    int platform_id = igdb_platform_id(providers, system);
    if (platform_id < 0) return -1;
    StrBuf body = {0};
    sb_puts(&body, "fields name,cover.image_id,artworks.image_id; search \"");
    for (const char *p = query; *p; p++) {
        if (*p == '\\' || *p == '"') sb_putc(&body, '\\');
        sb_putc(&body, *p);
    }
    char tail[128];
    snprintf(tail, sizeof(tail), "\"; where platforms = (%d); limit 10;", platform_id);
    sb_puts(&body, tail);
    char token_buf[512];
    DssccJson *root = NULL;
    int rc = body.buf ? igdb_post(providers, "https://api.igdb.com/v4/games", body.buf,
                                  &root, token_buf, sizeof(token_buf)) : -1;
    sb_free(&body);
    if (rc != 0) { dsscc_json_free(root); return -1; }
    if (!root || root->type != DSSCC_JSON_ARRAY) {
        set_error(providers, "IGDB returned an unexpected game-search response.");
        dsscc_json_free(root);
        return -1;
    }
    int limit = result_limit(max_results);
    int max_attempts = limit * 6 > 16 ? limit * 6 : 16;
    int attempts = 0;
    size_t game_count = 0;
    RankedGame *ranked = rank_games(root, query, &game_count);
    /* rank_games uses TGDB title keys; IGDB games use "name" which
     * tgdb_game_title also checks. */
    for (size_t gi = 0; gi < game_count && attempts < max_attempts; gi++) {
        const DssccJson *game = ranked[gi].game;
        const char *game_name = ranked[gi].title_folded; /* folded copy, display may differ in case only */
        const char *display_name = dsscc_json_string(dsscc_json_get(game, "name"));
        if (!display_name) display_name = game_name;
        if (dsscc_title_match_score(query, display_name) < 1.6 ||
            !dsscc_title_search_compatible(query, display_name)) {
            continue;
        }
        /* Cover first, then artworks, deduped. */
        char *ids[64];
        size_t id_count = 0;
        const DssccJson *cover = dsscc_json_get(game, "cover");
        const char *cover_id = cover ? dsscc_json_string(dsscc_json_get(cover, "image_id")) : NULL;
        const DssccJson *artworks = dsscc_json_get(game, "artworks");
        /* Collect candidate ids in order. */
        const char *ordered[64];
        size_t ordered_count = 0;
        if (cover_id) ordered[ordered_count++] = cover_id;
        if (artworks && artworks->type == DSSCC_JSON_ARRAY) {
            for (size_t i = 0; i < artworks->len; i++) {
                const DssccJson *im = artworks->items[i];
                const char *iid = im ? dsscc_json_string(dsscc_json_get(im, "image_id")) : NULL;
                if (iid && ordered_count < 64) ordered[ordered_count++] = iid;
            }
        }
        for (size_t k = 0; k < ordered_count && id_count < 5; k++) {
            int dup = 0;
            for (size_t d = 0; d < id_count; d++) if (strcmp(ids[d], ordered[k]) == 0) dup = 1;
            if (!dup) ids[id_count++] = (char *)ordered[k];
        }
        for (size_t k = 0; k < id_count; k++) {
            if (attempts >= max_attempts) break;
            attempts++;
            StrBuf url = {0};
            sb_puts(&url, "https://images.igdb.com/igdb/image/upload/t_720p/");
            sb_puts(&url, ids[k]);
            sb_puts(&url, ".jpg");
            FetchResult fetched;
            int frc = url.buf ? fetch_image_validated(providers, url.buf, JSON_HEADERS,
                                                     HEADER_COUNT(JSON_HEADERS), &fetched) : -1;
            sb_free(&url);
            if (frc != 0) continue;
            StrBuf label = {0};
            sb_puts(&label, display_name);
            sb_puts(&label, " - ");
            sb_puts(&label, ids[k]);
            dsscc_results_push(out, "IGDB", label.buf ? label.buf : display_name, system,
                         fetched.data, fetched.len);
            sb_free(&label);
            if ((int)out->len >= limit) break;
        }
        if ((int)out->len >= limit) break;
    }
    free_ranked_games(ranked, game_count);
    dsscc_json_free(root);
    if (out->len == 0) {
        char msg[256];
        snprintf(msg, sizeof(msg), "No valid IGDB artwork found for %s on %s.", query, system);
        set_error(providers, msg);
        return -1;
    }
    return 0;
}

const char *const *dsscc_platform_aliases(int kind, const char *system, size_t *count_out) {
    if (count_out) *count_out = 0;
    if (!system) return NULL;
    if (kind == 0) {
        for (size_t i = 0; i < sizeof(TGDB_ALIASES) / sizeof(TGDB_ALIASES[0]); i++) {
            if (strcmp(TGDB_ALIASES[i].system, system) == 0) {
                if (count_out) *count_out = TGDB_ALIASES[i].count;
                return TGDB_ALIASES[i].aliases;
            }
        }
    } else if (kind == 1) {
        for (size_t i = 0; i < sizeof(SS_ALIASES) / sizeof(SS_ALIASES[0]); i++) {
            if (strcmp(SS_ALIASES[i].system, system) == 0) {
                if (count_out) *count_out = SS_ALIASES[i].count;
                return SS_ALIASES[i].aliases;
            }
        }
    } else if (kind == 2) {
        for (size_t i = 0; i < sizeof(IGDB_ALIASES) / sizeof(IGDB_ALIASES[0]); i++) {
            if (strcmp(IGDB_ALIASES[i].system, system) == 0) {
                if (count_out) *count_out = IGDB_ALIASES[i].count;
                return IGDB_ALIASES[i].aliases;
            }
        }
    }
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Libretro preview search + fallback chain                            */
/* ------------------------------------------------------------------ */

int dsscc_provider_is_configured(const DssccProviders *providers, const char *provider) {
    if (!provider) return 0;
    if (strcmp(provider, "Libretro") == 0 || strcmp(provider, "Local Pack") == 0) return 1;
    if (strcmp(provider, "TheGamesDB") == 0) {
        return providers->credentials.tgdb_key && providers->credentials.tgdb_key[0];
    }
    if (strcmp(provider, "ScreenScraper") == 0) {
        return providers->credentials.ss_dev_id && providers->credentials.ss_dev_id[0] &&
               providers->credentials.ss_dev_pass && providers->credentials.ss_dev_pass[0];
    }
    if (strcmp(provider, "IGDB") == 0) {
        return providers->credentials.igdb_client_id && providers->credentials.igdb_client_id[0] &&
               ((providers->credentials.igdb_secret && providers->credentials.igdb_secret[0]) ||
                (providers->credentials.igdb_token && providers->credentials.igdb_token[0]));
    }
    return 0;
}

typedef struct {
    const char *name;
    double score;
    int rank;
    int priority;
    char *folded;
} ScoredName;

static int cmp_scored_name(const void *a, const void *b) {
    const ScoredName *sa = (const ScoredName *)a;
    const ScoredName *sb = (const ScoredName *)b;
    if (sa->rank != sb->rank) return sa->rank - sb->rank;
    if (sa->score != sb->score) return sa->score > sb->score ? -1 : 1;
    if (sa->priority != sb->priority) return sa->priority - sb->priority;
    return strcmp(sa->folded, sb->folded);
}

static int region_allowed_cb(const DssccProviders *providers, const char *title) {
    if (!providers->regions.region_allowed) return 1;
    return providers->regions.region_allowed(providers->regions.ctx, title);
}

static int region_priority_cb(const DssccProviders *providers, const char *title) {
    if (!providers->regions.region_priority) return 0;
    return providers->regions.region_priority(providers->regions.ctx, title);
}

/* Alias query titles for GBA Libretro search (code-root relatives). */
static const char **libretro_alias_queries(DssccProviders *providers, const char *query,
                                           size_t *count_out) {
    *count_out = 0;
    const char **queries = malloc(4 * sizeof(char *));
    size_t len = 0, cap = 4;
    if (!queries) return NULL;
    queries[len++] = query;
    if (!providers->gba_titles || providers->gba_library_len == 0) {
        *count_out = len;
        return queries;
    }
    char *normalized_query = dsscc_normalize_for_match(query);
    if (!normalized_query || !normalized_query[0]) {
        free(normalized_query);
        *count_out = len;
        return queries;
    }
    /* Collect matched code roots. */
    char **roots = NULL;
    size_t roots_len = 0, roots_cap = 0;
    for (size_t i = 0; i < providers->gba_library_len; i++) {
        const char *code = providers->gba_codes ? providers->gba_codes[i] : NULL;
        const char *title = providers->gba_titles[i];
        if (!code || strlen(code) < 3 || !title) continue;
        if (!dsscc_title_search_compatible(query, title)) continue;
        char *norm_title = dsscc_normalize_for_match(title);
        int substring = norm_title && normalized_query[0] &&
                        (strstr(norm_title, normalized_query) ||
                         strstr(normalized_query, norm_title));
        int scored = dsscc_title_match_score(query, title) >= 2.2;
        free(norm_title);
        if (!scored && !substring) continue;
        char root[4] = {code[0], code[1], code[2], '\0'};
        int exists = 0;
        for (size_t r = 0; r < roots_len; r++) if (strcmp(roots[r], root) == 0) exists = 1;
        if (!exists) {
            if (roots_len == roots_cap) {
                size_t nc = roots_cap ? roots_cap * 2 : 8;
                char **grown = realloc(roots, nc * sizeof(char *));
                if (!grown) break;
                roots = grown; roots_cap = nc;
            }
            roots[roots_len++] = xstrdup(root);
        }
    }
    free(normalized_query);
    if (roots_len == 0) {
        free(roots);
        *count_out = len;
        return queries;
    }
    /* Sort library indices by (variant_rank, region_priority, title). */
    typedef struct { size_t index; int rank; int priority; char *folded; } LibEntrySort;
    LibEntrySort *order = calloc(providers->gba_library_len, sizeof(LibEntrySort));
    size_t order_len = 0;
    if (order) {
        for (size_t i = 0; i < providers->gba_library_len; i++) {
            order[order_len].index = i;
            order[order_len].rank = dsscc_variant_rank(providers->gba_titles[i]);
            order[order_len].priority = region_priority_cb(providers, providers->gba_titles[i]);
            order[order_len].folded = ascii_casefold_dup(providers->gba_titles[i]);
            order_len++;
        }
        /* Selection sort is O(n^2) but n is the GBA library (~4k) and this
         * runs once per preview search; use qsort with a file-scope shim
         * via a simple insertion sort on the decorated array. */
        for (size_t i = 1; i < order_len; i++) {
            LibEntrySort key = order[i];
            size_t j = i;
            while (j > 0) {
                LibEntrySort *cur = &order[j - 1];
                int cmp;
                if (cur->rank != key.rank) cmp = cur->rank > key.rank ? 1 : -1;
                else if (cur->priority != key.priority) cmp = cur->priority > key.priority ? 1 : -1;
                else cmp = strcmp(cur->folded, key.folded);
                if (cmp <= 0) break;
                order[j] = order[j - 1];
                j--;
            }
            order[j] = key;
        }
        for (size_t oi = 0; oi < order_len; oi++) {
            size_t i = order[oi].index;
            const char *code = providers->gba_codes ? providers->gba_codes[i] : NULL;
            if (!code || strlen(code) < 3) continue;
            char root[4] = {code[0], code[1], code[2], '\0'};
            int matched = 0;
            for (size_t r = 0; r < roots_len; r++) if (strcmp(roots[r], root) == 0) matched = 1;
            if (!matched) continue;
            if (!region_allowed_cb(providers, providers->gba_titles[i])) continue;
            if (len == cap) {
                size_t nc = cap * 2;
                const char **grown = realloc(queries, nc * sizeof(char *));
                if (!grown) break;
                queries = grown; cap = nc;
            }
            queries[len++] = providers->gba_titles[i];
        }
        for (size_t i = 0; i < order_len; i++) free(order[i].folded);
        free(order);
    }
    for (size_t r = 0; r < roots_len; r++) free(roots[r]);
    free(roots);
    /* Dedupe preserving order. */
    size_t write = 0;
    for (size_t i = 0; i < len; i++) {
        int dup = 0;
        for (size_t j = 0; j < write; j++) if (queries[j] == queries[i]) dup = 1;
        if (!dup) queries[write++] = queries[i];
    }
    *count_out = write;
    return queries;
}

int dsscc_search_libretro(DssccProviders *providers, const char *query,
                          const char *system, const char *folder, int max_results,
                          DssccProviderResults *out) {
    clear_error(providers);
    if (!folder || !folder[0]) folder = "Named_Boxarts";
    char **names = NULL;
    size_t count = 0;
    if (dsscc_libretro_load_index(providers, system, folder, &names, &count) != 0) return -1;
    int is_gba = strcmp(system, "Game Boy Advance") == 0;
    DssccNameEntry *entries = dsscc_precompute_name_index((const char *const *)names, count);
    if (!entries && count > 0) {
        dsscc_free_string_list(names, count);
        return -1;
    }
    size_t alias_count = 0;
    const char **aliases = NULL;
    if (is_gba) {
        aliases = libretro_alias_queries(providers, query, &alias_count);
    } else {
        aliases = malloc(sizeof(char *));
        if (aliases) { aliases[0] = query; alias_count = 1; }
    }
    DssccQueryStats *alias_stats = NULL;
    if (aliases && alias_count > 0) {
        alias_stats = calloc(alias_count, sizeof(DssccQueryStats));
        if (alias_stats) {
            for (size_t i = 0; i < alias_count; i++) dsscc_query_stats_init(&alias_stats[i], aliases[i]);
        }
    }
    ScoredName *scored = NULL;
    size_t scored_len = 0, scored_cap = 0;
    if (alias_stats && alias_count > 0) {
        for (size_t i = 0; i < count; i++) {
            const char *name = names[i];
            if (is_gba && !region_allowed_cb(providers, name)) continue;
            DssccNameEntry *entry = &entries[i];
            double score = dsscc_score_from_stats(&alias_stats[0], entry);
            int include = score >= 2.2 &&
                          dsscc_compatible_from_stats(&alias_stats[0].content, &entry->content,
                                                      alias_stats[0].normalized, entry->normalized);
            for (size_t a = 1; a < alias_count; a++) {
                DssccQueryStats *ast = &alias_stats[a];
                if (ast->content.len == 0) continue;
                if (!dsscc_compatible_from_stats(&ast->content, &entry->content,
                                                 ast->normalized, entry->normalized)) {
                    continue;
                }
                double alias_score = dsscc_score_from_stats(ast, entry);
                int strong = ast->normalized && entry->normalized &&
                             strlen(ast->normalized) >= 8 &&
                             (strstr(entry->normalized, ast->normalized) ||
                              strstr(ast->normalized, entry->normalized));
                if (alias_score >= 3.8 || strong) {
                    double boosted = alias_score + 0.2;
                    if (boosted > score) score = boosted;
                    include = 1;
                }
            }
            if (!include) continue;
            if (scored_len == scored_cap) {
                size_t nc = scored_cap ? scored_cap * 2 : 32;
                ScoredName *grown = realloc(scored, nc * sizeof(ScoredName));
                if (!grown) break;
                scored = grown; scored_cap = nc;
            }
            ScoredName *item = &scored[scored_len++];
            item->name = name;
            item->score = score;
            item->rank = dsscc_variant_rank(name);
            item->priority = is_gba ? region_priority_cb(providers, name) : 0;
            item->folded = ascii_casefold_dup(name);
        }
    }
    if (scored_len > 1) qsort(scored, scored_len, sizeof(ScoredName), cmp_scored_name);

    const char **art_names = NULL;
    size_t art_count = 0;
    int limit = result_limit(max_results);
    if (scored_len == 0) {
        /* Fall back to find_boxart_name over the region-allowed subset. */
        typedef struct { const char *name; int priority; char *folded; } AllowedSort;
        AllowedSort *allowed = NULL;
        size_t allowed_len = 0, allowed_cap = 0;
        for (size_t i = 0; i < count; i++) {
            if (is_gba && !region_allowed_cb(providers, names[i])) continue;
            if (allowed_len == allowed_cap) {
                size_t nc = allowed_cap ? allowed_cap * 2 : 64;
                AllowedSort *grown = realloc(allowed, nc * sizeof(AllowedSort));
                if (!grown) break;
                allowed = grown; allowed_cap = nc;
            }
            allowed[allowed_len].name = names[i];
            allowed[allowed_len].priority = is_gba ? region_priority_cb(providers, names[i]) : 0;
            allowed[allowed_len].folded = ascii_casefold_dup(names[i]);
            allowed_len++;
        }
        /* Insertion sort by (priority, folded name) — preview fallback only. */
        for (size_t i = 1; i < allowed_len; i++) {
            AllowedSort key = allowed[i];
            size_t j = i;
            while (j > 0) {
                int cmp = allowed[j - 1].priority != key.priority
                              ? (allowed[j - 1].priority > key.priority ? 1 : -1)
                              : strcmp(allowed[j - 1].folded, key.folded);
                if (cmp <= 0) break;
                allowed[j] = allowed[j - 1];
                j--;
            }
            allowed[j] = key;
        }
        /* Shallow-copy matching precomputed entries in allowed order. */
        DssccNameEntry *subset = malloc((allowed_len ? allowed_len : 1) * sizeof(DssccNameEntry));
        const char **allowed_names = malloc((allowed_len ? allowed_len : 1) * sizeof(char *));
        size_t subset_len = 0;
        if (subset && allowed_names) {
            for (size_t i = 0; i < allowed_len; i++) {
                allowed_names[i] = allowed[i].name;
                for (size_t e = 0; e < count; e++) {
                    if (entries[e].name == allowed[i].name) {
                        subset[subset_len++] = entries[e];
                        break;
                    }
                }
            }
        }
        const DssccSystemInfo *info = dsscc_system_by_name(system);
        const char *ext = info && info->extensions[0] ? info->extensions[0] : ".bin";
        for (size_t a = 0; a < alias_count; a++) {
            StrBuf path_buf = {0};
            sb_puts(&path_buf, aliases[a]);
            sb_puts(&path_buf, ext);
            const char *found = (subset && path_buf.buf)
                ? dsscc_find_boxart_name(path_buf.buf, aliases[a], subset, subset_len)
                : NULL;
            sb_free(&path_buf);
            if (found) {
                art_names = malloc(sizeof(char *));
                if (art_names) { art_names[0] = found; art_count = 1; }
                break;
            }
        }
        free(subset);
        free(allowed_names);
        for (size_t i = 0; i < allowed_len; i++) free(allowed[i].folded);
        free(allowed);
    } else {
        art_names = malloc((scored_len ? scored_len : 1) * sizeof(char *));
        if (art_names) {
            size_t take = scored_len < (size_t)limit ? scored_len : (size_t)limit;
            for (size_t i = 0; i < take; i++) art_names[i] = scored[i].name;
            art_count = take;
        }
    }

    static const char *const IMAGE_HEADERS[] = {
        "User-Agent", "ezflash-gba-thumbs/1.0",
        "Accept", "image/avif,image/webp,image/png,image/jpeg,*/*",
    };
    for (size_t i = 0; i < art_count; i++) {
        char *url = dsscc_libretro_raw_url(system, folder, art_names[i]);
        FetchResult fetched;
        int frc = url ? fetch_image_validated(providers, url, IMAGE_HEADERS,
                                              HEADER_COUNT(IMAGE_HEADERS), &fetched) : -1;
        free(url);
        if (frc != 0) continue;
        dsscc_results_push(out, "Libretro", art_names[i], system, fetched.data, fetched.len);
    }
    free(art_names);
    for (size_t i = 0; i < scored_len; i++) free(scored[i].folded);
    free(scored);
    if (alias_stats) {
        for (size_t i = 0; i < alias_count; i++) dsscc_query_stats_free(&alias_stats[i]);
        free(alias_stats);
    }
    free(aliases);
    dsscc_free_name_index(entries, count);
    dsscc_free_string_list(names, count);
    if (out->len == 0) {
        char msg[256];
        snprintf(msg, sizeof(msg), "No Libretro artwork match found for %s.", system);
        if (!providers->last_error[0]) set_error(providers, msg);
        else {
            char current[256];
            snprintf(current, sizeof(current), "%s", providers->last_error);
            snprintf(msg, sizeof(msg), "%s", current);
            set_error(providers, msg);
        }
        return -1;
    }
    return 0;
}

static int provider_order_index(const char *provider) {
    if (!provider) return -1;
    if (strncmp(provider, "IGDB", 4) == 0) return 3;
    if (strncmp(provider, "TheGamesDB", 10) == 0) return 1;
    if (strncmp(provider, "ScreenScraper", 13) == 0) return 2;
    if (strcmp(provider, "Libretro") == 0) return 0;
    return -1;
}

int dsscc_search_fallback(DssccProviders *providers, const char *query,
                          const char *system, const char *folder,
                          const char *after_provider, const char *prior_errors,
                          int max_results, DssccProviderResults *out) {
    static const char *const order[] = {"Libretro", "TheGamesDB", "ScreenScraper", "IGDB"};
    int start = 0;
    if (after_provider) {
        int idx = provider_order_index(after_provider);
        start = idx >= 0 ? idx + 1 : 0;
    }
    StrBuf errors = {0};
    if (prior_errors && prior_errors[0]) {
        sb_puts(&errors, prior_errors);
    }
    for (int pi = start; pi < 4; pi++) {
        const char *provider = order[pi];
        if (strcmp(provider, "Libretro") != 0 && !dsscc_provider_is_configured(providers, provider)) {
            const char *detail = strcmp(provider, "TheGamesDB") == 0
                ? "API key not configured (Settings → Provider Credentials)"
                : strcmp(provider, "ScreenScraper") == 0
                    ? "developer ID/password not configured (Settings → Provider Credentials)"
                    : "Client ID and Client Secret not configured (Settings → Provider Credentials)";
            if (errors.len) sb_puts(&errors, "\n");
            sb_puts(&errors, provider);
            sb_puts(&errors, ": ");
            sb_puts(&errors, detail);
            continue;
        }
        DssccProviderResults trial = {0};
        int rc = -1;
        if (strcmp(provider, "Libretro") == 0) {
            rc = dsscc_search_libretro(providers, query, system, folder, max_results, &trial);
        } else if (strcmp(provider, "TheGamesDB") == 0) {
            rc = dsscc_search_thegamesdb(providers, query, system, max_results, &trial);
        } else if (strcmp(provider, "ScreenScraper") == 0) {
            rc = dsscc_search_screenscraper(providers, query, system, max_results, &trial);
        } else {
            rc = dsscc_search_igdb(providers, query, system, max_results, &trial);
        }
        if (rc == 0 && trial.len > 0) {
            *out = trial;
            sb_free(&errors);
            return 0;
        }
        if (errors.len) sb_puts(&errors, "\n");
        sb_puts(&errors, provider);
        sb_puts(&errors, ": ");
        sb_puts(&errors, providers->last_error);
        dsscc_provider_results_free(&trial);
    }
    char msg[1024];
    if (errors.buf && errors.buf[0]) {
        snprintf(msg, sizeof(msg),
                 "No usable artwork found for %s on %s. The provider fallback chain was exhausted.\n\n%s",
                 query, system, errors.buf);
    } else {
        snprintf(msg, sizeof(msg), "No usable artwork found for %s on %s.", query, system);
    }
    set_error(providers, msg);
    sb_free(&errors);
    return -1;
}

int dsscc_http_get_bytes(DssccProviders *providers, const char *url,
                         uint8_t **out, size_t *out_len) {
    static const char *const headers[] = {
        "User-Agent", "ezflash-gba-thumbs/1.0",
        "Accept", "image/avif,image/webp,image/png,image/jpeg,*/*",
    };
    FetchResult fetched;
    if (fetch_image_validated(providers, url, headers, HEADER_COUNT(headers), &fetched) != 0) {
        return -1;
    }
    *out = fetched.data;
    *out_len = fetched.len;
    return 0;
}
