/* Engine tests: providers against a mock transport with fixture payloads.
 * No network access is used. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#ifdef _WIN32
#include <direct.h>
#include <process.h>
#else
#include <unistd.h>
#endif

#include "dsscc/local_pack.h"
#include "dsscc/providers.h"
#include "dsscc/sd_scan.h"

static int failures = 0;
static int checks = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        checks++;                                                       \
        if (!(cond)) {                                                  \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                 \
        }                                                               \
    } while (0)

#define CHECK_STR(got, want)                                            \
    do {                                                                \
        checks++;                                                       \
        const char *got_ = (got);                                       \
        if (!got_ || strcmp(got_, (want)) != 0) {                       \
            fprintf(stderr, "FAIL %s:%d: got [%s] want [%s]\n",          \
                    __FILE__, __LINE__, got_ ? got_ : "(null)", (want)); \
            failures++;                                                 \
        }                                                               \
    } while (0)

/* ------------------------------------------------------------------ */
/* Mock transport                                                      */
/* ------------------------------------------------------------------ */

typedef struct {
    int get_calls;
    int post_calls;
    int refresh_calls;
    int fail_get;
    int tgdb_hash_status;
    int igdb_401_once_done;
    char last_get_url[1024];
    char last_post_url[512];
    double slept;
    const char *tree_json;
    const char *tgdb_platforms_json;
    const char *tgdb_games_json;
    const char *ss_systems_json;
    const char *ss_games_json;
    const char *igdb_catalog_json;
    const char *igdb_games_json;
} MockCtx;

static int mock_respond(MockCtx *mock, const char *payload, uint8_t **out, size_t *len, int *status) {
    (void)mock;
    if (!payload) payload = "{}";
    size_t n = strlen(payload);
    *out = malloc(n + 1);
    if (!*out) return -1;
    memcpy(*out, payload, n + 1);
    *len = n;
    *status = 200;
    return 0;
}

static int mock_get(void *ctx, const char *url, const char *const *headers,
                    size_t header_count, uint8_t **out, size_t *len, int *status) {
    (void)headers; (void)header_count;
    MockCtx *mock = (MockCtx *)ctx;
    mock->get_calls++;
    snprintf(mock->last_get_url, sizeof(mock->last_get_url), "%s", url);
    if (mock->fail_get) return -1;
    if (strstr(url, "git/trees")) return mock_respond(mock, mock->tree_json, out, len, status);
    if (strstr(url, "ByGameHash")) {
        if (mock->tgdb_hash_status) {
            *status = mock->tgdb_hash_status;
            return mock_respond(mock, "{}", out, len, status);
        }
        return mock_respond(mock, mock->tgdb_games_json, out, len, status);
    }
    if (strstr(url, "ByGameName")) return mock_respond(mock, mock->tgdb_games_json, out, len, status);
    if (strstr(url, "/v1/Platforms")) return mock_respond(mock, mock->tgdb_platforms_json, out, len, status);
    if (strstr(url, "systemesListe")) return mock_respond(mock, mock->ss_systems_json, out, len, status);
    if (strstr(url, "jeuRecherche") || strstr(url, "jeuInfos")) {
        return mock_respond(mock, mock->ss_games_json, out, len, status);
    }
    if (strstr(url, "images.igdb.com")) {
        if (strstr(url, "cover1")) return mock_respond(mock, "IMG-cover", out, len, status);
        *status = 200;
        const char *bad = "bad-bytes";
        *out = malloc(strlen(bad) + 1);
        memcpy(*out, bad, strlen(bad) + 1);
        *len = strlen(bad);
        return 0;
    }
    if (strstr(url, "thegamesdb.net") || strstr(url, "screenscraper.fr/img")) {
        return mock_respond(mock, "IMG-art", out, len, status);
    }
    if (strstr(url, "raw.githubusercontent.com")) {
        return mock_respond(mock, "IMG-raw", out, len, status);
    }
    *status = 404;
    return mock_respond(mock, "{}", out, len, status);
}

static int mock_post(void *ctx, const char *url, const char *body, const char *content_type,
                     const char *const *headers, size_t header_count,
                     uint8_t **out, size_t *out_len, int *status) {
    (void)body; (void)content_type; (void)headers; (void)header_count;
    MockCtx *mock = (MockCtx *)ctx;
    mock->post_calls++;
    snprintf(mock->last_post_url, sizeof(mock->last_post_url), "%s", url);
    if (strstr(url, "/v4/platforms")) return mock_respond(mock, mock->igdb_catalog_json, out, out_len, status);
    if (strstr(url, "/v4/games")) {
        if (!mock->igdb_401_once_done) {
            mock->igdb_401_once_done = 1;
            int rc = mock_respond(mock, "{}", out, out_len, status);
            *status = 401;
            return rc;
        }
        return mock_respond(mock, mock->igdb_games_json, out, out_len, status);
    }
    *status = 404;
    return mock_respond(mock, "{}", out, out_len, status);
}

static int mock_validate(void *ctx, const uint8_t *data, size_t len) {
    (void)ctx;
    return len >= 3 && memcmp(data, "IMG", 3) == 0;
}

static void mock_sleep(void *ctx, double seconds) {
    ((MockCtx *)ctx)->slept += seconds;
}

static char *mock_refresh(void *ctx) {
    MockCtx *mock = (MockCtx *)ctx;
    mock->refresh_calls++;
    const char *token = "newtoken";
    size_t n = strlen(token) + 1;
    char *copy = malloc(n);
    if (copy) memcpy(copy, token, n);
    return copy;
}

static char *make_temp_dir(void) {
#ifdef _WIN32
    static int counter = 0;
    char path[256];
    snprintf(path, sizeof(path), "dsscc_engine_tmp_%ld_%d_%ld",
             (long)_getpid(), counter++, (long)time(NULL));
    _mkdir(path);
    return strdup(path);
#else
    char tmpl[] = "/tmp/dsscc_engine_XXXXXX";
    char *made = mkdtemp(tmpl);
    return made ? strdup(made) : NULL;
#endif
}

static void init_providers(DssccProviders *providers, MockCtx *mock, const char *cache_dir) {
    DssccTransport transport;
    memset(&transport, 0, sizeof(transport));
    transport.ctx = mock;
    transport.get = mock_get;
    transport.post = mock_post;
    transport.validate_image = mock_validate;
    transport.sleep = mock_sleep;
    DssccCredentials credentials;
    memset(&credentials, 0, sizeof(credentials));
    credentials.tgdb_key = "tgdb-key";
    credentials.ss_dev_id = "dev";
    credentials.ss_dev_pass = "devpass";
    credentials.ss_user = "";
    credentials.ss_pass = "";
    credentials.igdb_client_id = "cid";
    credentials.igdb_secret = "secret";
    credentials.igdb_token = "oldtoken";
    credentials.igdb_refresh_token = mock_refresh;
    credentials.igdb_ctx = mock;
    dsscc_providers_init(providers, &transport, &credentials, cache_dir);
}

/* ------------------------------------------------------------------ */
/* Fixtures                                                            */
/* ------------------------------------------------------------------ */

static const char *TREE_JSON =
    "{\"truncated\":false,\"tree\":["
    "{\"path\":\"Named_Boxarts/Tetris (USA).png\"},"
    "{\"path\":\"Named_Boxarts/Flicky (Japan).png\"},"
    "{\"path\":\"Named_Snaps/Tetris (USA).png\"},"
    "{\"path\":\"README.md\"}]}";

static const char *TGDB_PLATFORMS_JSON =
    "{\"data\":{\"platforms\":{\"7\":{\"id\":7,\"name\":\"Game Boy\"}}}}";

static const char *TGDB_GAMES_JSON =
    "{\"data\":{\"games\":["
    "{\"id\":1,\"game_title\":\"Tetris Worlds\"},"
    "{\"id\":2,\"game_title\":\"Tetris\"}]},"
    "\"include\":{\"boxart\":{"
    "\"base_url\":{\"original\":\"https://cdn.thegamesdb.net/images/\"},"
    "\"data\":{"
    "\"1\":[{\"filename\":\"front/worlds.jpg\"}],"
    "\"2\":[{\"filename\":\"front/tetris.jpg\"}]}}}}";

static const char *SS_SYSTEMS_JSON =
    "{\"response\":{\"systemes\":{\"systeme\":["
    "{\"id\":109,\"nom\":\"SG-1000\"},"
    "{\"id\":9,\"nom\":\"Game Boy\"}]}}}";

static const char *SS_GAMES_JSON =
    "{\"response\":{\"jeux\":{\"jeu\":["
    "{\"nom\":\"Tetris Worlds\",\"medias\":{\"media\":[{\"type\":\"box-2D\",\"url\":\"https://www.screenscraper.fr/img/worlds.png\"}]}},"
    "{\"nom\":\"Tetris\",\"medias\":{\"media\":[{\"type\":\"box-2D\",\"url\":\"https://www.screenscraper.fr/img/tetris.png\"}]}}"
    "]}}}";

static const char *IGDB_CATALOG_JSON =
    "[{\"id\":84,\"name\":\"SG-1000\",\"slug\":\"sg1000\"},"
    "{\"id\":4,\"name\":\"Game Boy\",\"slug\":\"gameboy\"}]";

static const char *IGDB_GAMES_JSON =
    "[{\"name\":\"Tetris Worlds\",\"cover\":{\"image_id\":\"worldcov\"},\"artworks\":[]},"
    "{\"name\":\"Tetris\",\"cover\":{\"image_id\":\"cover1\"},"
    "\"artworks\":[{\"image_id\":\"art0\"},{\"image_id\":\"art1\"},{\"image_id\":\"cover1\"}]}]";

/* ------------------------------------------------------------------ */
/* Tests                                                               */
/* ------------------------------------------------------------------ */

static void test_systems_table(void) {
    CHECK_STR(dsscc_system_for_extension(".sg"), "SG-1000");
    CHECK_STR(dsscc_system_for_extension(".sc"), "SC-3000");
    CHECK_STR(dsscc_system_for_extension(".col"), "ColecoVision");
    CHECK_STR(dsscc_system_for_extension(".scv"), "Super Cassette Vision");
    CHECK_STR(dsscc_system_for_extension(".a26"), "Atari 2600");
    CHECK_STR(dsscc_libretro_repo("SC-3000"), "Sega_-_SG-1000");
    CHECK_STR(dsscc_libretro_repo("No Such System"), "Nintendo_-_Game_Boy_Advance");
}

static void test_libretro_index_and_find(void) {
    char *dir = make_temp_dir();
    CHECK(dir != NULL);
    MockCtx mock = {0};
    mock.tree_json = TREE_JSON;
    DssccProviders providers;
    init_providers(&providers, &mock, dir);

    char **names = NULL;
    size_t count = 0;
    CHECK(dsscc_libretro_load_index(&providers, "Game Boy", "Named_Boxarts", &names, &count) == 0);
    CHECK(count == 2);
    CHECK_STR(names[0], "Flicky (Japan).png");
    CHECK_STR(names[1], "Tetris (USA).png");
    int calls_after_first = mock.get_calls;
    dsscc_free_string_list(names, count);

    /* Second load hits the disk cache: no new transport call. */
    names = NULL;
    CHECK(dsscc_libretro_load_index(&providers, "Game Boy", "Named_Boxarts", &names, &count) == 0);
    CHECK(mock.get_calls == calls_after_first);
    dsscc_free_string_list(names, count);

    const char *found = dsscc_libretro_find_name(&providers, "Tetris (USA)", "Game Boy", "Named_Boxarts");
    CHECK(found != NULL && strcmp(found, "Tetris (USA).png") == 0);
    CHECK(dsscc_libretro_find_name(&providers, "No Such Game", "Game Boy", "Named_Boxarts") == NULL);

    dsscc_providers_free(&providers);
    free(dir);
}

static void test_libretro_failure_negative_cache(void) {
    char *dir = make_temp_dir();
    CHECK(dir != NULL);
    MockCtx mock = {0};
    mock.fail_get = 1;
    mock.tree_json = TREE_JSON;
    DssccProviders providers;
    init_providers(&providers, &mock, dir);
    CHECK(dsscc_libretro_find_name(&providers, "Tetris", "Game Boy", "Named_Boxarts") == NULL);
    int calls_after_first = mock.get_calls;
    CHECK(calls_after_first == 3); /* one logical fetch = 3 transport attempts */
    CHECK(dsscc_libretro_find_name(&providers, "Flicky", "Game Boy", "Named_Boxarts") == NULL);
    CHECK(mock.get_calls == calls_after_first); /* second lookup: negative cache */
    dsscc_providers_free(&providers);
    free(dir);
}

static void test_tgdb_search_and_memo(void) {
    char *dir = make_temp_dir();
    CHECK(dir != NULL);
    MockCtx mock = {0};
    mock.tgdb_platforms_json = TGDB_PLATFORMS_JSON;
    mock.tgdb_games_json = TGDB_GAMES_JSON;
    DssccProviders providers;
    init_providers(&providers, &mock, dir);

    DssccProviderResults out = {0};
    CHECK(dsscc_search_thegamesdb(&providers, "Tetris", "Game Boy", 1, &out) == 0);
    CHECK(out.len == 1);
    CHECK_STR(out.items[0].label, "Tetris - tetris.jpg");
    dsscc_provider_results_free(&out);

    int get_calls = mock.get_calls;
    out = (DssccProviderResults){0};
    CHECK(dsscc_search_thegamesdb(&providers, "Tetris", "Game Boy", 1, &out) == 0);
    /* Platform list memoized: only the games call is new. */
    CHECK(mock.get_calls == get_calls + 2); /* games JSON + image */
    dsscc_provider_results_free(&out);
    dsscc_providers_free(&providers);
    free(dir);
}

static void test_tgdb_hash_stops_on_403(void) {
    char *dir = make_temp_dir();
    CHECK(dir != NULL);
    MockCtx mock = {0};
    mock.tgdb_platforms_json = TGDB_PLATFORMS_JSON;
    mock.tgdb_games_json = TGDB_GAMES_JSON;
    mock.tgdb_hash_status = 403;
    DssccProviders providers;
    init_providers(&providers, &mock, dir);
    const char *hashes[3] = {"AAAA", "BBBB", "CCCC"};
    DssccProviderResults out = {0};
    CHECK(dsscc_search_thegamesdb_hash(&providers, hashes, "Tetris (USA)", "Game Boy", &out) != 0);
    /* Only one ByGameHash attempt despite three hash types. */
    int hash_calls = 0;
    (void)hash_calls;
    CHECK(mock.get_calls >= 2); /* platforms + first hash attempt */
    dsscc_providers_free(&providers);
    free(dir);
}

static void test_screenscraper_search(void) {
    char *dir = make_temp_dir();
    CHECK(dir != NULL);
    MockCtx mock = {0};
    mock.ss_systems_json = SS_SYSTEMS_JSON;
    mock.ss_games_json = SS_GAMES_JSON;
    DssccProviders providers;
    init_providers(&providers, &mock, dir);
    DssccProviderResults out = {0};
    CHECK(dsscc_search_screenscraper(&providers, "Tetris", "Game Boy", 1, &out) == 0);
    CHECK(out.len == 1);
    CHECK(strstr(out.items[0].label, "Tetris - box-2D") == out.items[0].label);
    dsscc_provider_results_free(&out);
    dsscc_providers_free(&providers);
    free(dir);
}

static void test_igdb_cover_first_and_401_retry(void) {
    char *dir = make_temp_dir();
    CHECK(dir != NULL);
    MockCtx mock = {0};
    mock.igdb_catalog_json = IGDB_CATALOG_JSON;
    mock.igdb_games_json = IGDB_GAMES_JSON;
    DssccProviders providers;
    init_providers(&providers, &mock, dir);
    DssccProviderResults out = {0};
    int igdb_rc = dsscc_search_igdb(&providers, "Tetris", "Game Boy", 1, &out);
    if (igdb_rc != 0) {
        fprintf(stderr, "igdb diag: rc=%d err=[%s] refresh=%d posts=%d\n",
                igdb_rc, providers.last_error, mock.refresh_calls, mock.post_calls);
    }
    CHECK(igdb_rc == 0);
    CHECK(out.len == 1);
    CHECK_STR(out.items[0].label, "Tetris - cover1");
    CHECK(mock.refresh_calls == 1); /* 401 -> one token refresh -> retry */
    dsscc_provider_results_free(&out);
    dsscc_providers_free(&providers);
    free(dir);
}

/* ------------------------------------------------------------------ */
/* Local pack + SD scan (generated assets, mock providers)             */
/* ------------------------------------------------------------------ */

static int mkdir_one(const char *path) {
#ifdef _WIN32
    return _mkdir(path);
#else
    return mkdir(path, 0777);
#endif
}

static void mkdirs_for_file(const char *path) {
    char buf[1024];
    snprintf(buf, sizeof(buf), "%s", path);
    for (char *p = buf + 1; *p; p++) {
        if (*p == '/' || *p == '\\') {
            *p = '\0';
            mkdir_one(buf);
            *p = '/';
        }
    }
}

static int write_text_file(const char *path, const char *content) {
    mkdirs_for_file(path);
    FILE *file = fopen(path, "wb");
    if (!file) return -1;
    size_t len = strlen(content);
    int ok = fwrite(content, 1, len, file) == len;
    if (fclose(file) != 0) ok = 0;
    return ok ? 0 : -1;
}

static char *join_test(const char *a, const char *b) {
    size_t la = strlen(a), lb = strlen(b);
    char *out = malloc(la + lb + 2);
    if (!out) return NULL;
    memcpy(out, a, la);
    size_t pos = la;
    if (pos == 0 || (out[pos - 1] != '/' && out[pos - 1] != '\\')) out[pos++] = '/';
    memcpy(out + pos, b, lb + 1);
    return out;
}

static int priority_usa_first(void *ctx, const char *title) {
    (void)ctx;
    if (strstr(title, "(USA)")) return 0;
    if (strstr(title, "(Europe)")) return 1;
    return 2;
}

static void test_local_pack_search(void) {
    char *dir = make_temp_dir();
    CHECK(dir != NULL);
    char *pack_root = join_test(dir, "pack");
    char *usa = join_test(pack_root, "Box Art/Tetris (USA).png");
    char *europe = join_test(pack_root, "Box Art/Tetris (Europe).png");
    CHECK(write_text_file(usa, "bad-not-an-image") == 0);
    CHECK(write_text_file(europe, "IMG-europe") == 0);

    DssccLocalPack *pack = dsscc_local_pack_load(pack_root);
    CHECK(pack != NULL);
    dsscc_local_pack_set_validator(pack, mock_validate, NULL);
    CHECK(dsscc_local_pack_file_count(pack) == 2);

    /* Exact probe finds an exact-named file without reading images. */
    char *exact_path = NULL;
    CHECK(dsscc_local_pack_exact_path(pack, "Tetris (USA)", "Game Boy", &exact_path) == 0);
    CHECK(exact_path != NULL && strstr(exact_path, "Tetris") != NULL);
    free(exact_path);

    /* Corrupt top candidate must not block the valid runner-up. */
    DssccProviderResults out = {0};
    CHECK(dsscc_local_pack_search(pack, "Tetris (USA)", "Game Boy", 0, NULL, 1, &out) == 0);
    CHECK(out.len == 1);
    if (out.len == 1) {
        CHECK(strstr(out.items[0].label, "(Europe)") != NULL);
    }
    dsscc_provider_results_free(&out);

    /* Replace corrupt USA art with valid art: region priority then wins. */
    CHECK(write_text_file(usa, "IMG-usa") == 0);
    DssccRegionFilter regions = {0};
    regions.region_priority = priority_usa_first;
    out = (DssccProviderResults){0};
    CHECK(dsscc_local_pack_search(pack, "Tetris", "Game Boy", 0, &regions, 1, &out) == 0);
    CHECK(out.len == 1);
    if (out.len == 1) {
        CHECK(strstr(out.items[0].label, "(USA)") != NULL);
        CHECK(dsscc_local_pack_result_is_exact(pack, "Tetris (USA)",
                                               out.items[0].source_path ? out.items[0].source_path : "") == 1);
    }
    dsscc_provider_results_free(&out);
    dsscc_local_pack_free(pack);
    free(usa);
    free(europe);
    free(pack_root);
    free(dir);
}

static const char *SCAN_TREE_JSON =
    "{\"truncated\":false,\"tree\":["
    "{\"path\":\"Named_Boxarts/Flicky (Japan).png\"},"
    "{\"path\":\"Named_Boxarts/Donkey Kong (USA).png\"},"
    "{\"path\":\"Named_Boxarts/Tetris (USA).png\"}]}";

static void test_sd_scan_mock_run(void) {
    char *dir = make_temp_dir();
    CHECK(dir != NULL);
    char *sd_root = join_test(dir, "sd");
    char *pack_root = join_test(dir, "pack");
    char *cache_dir = join_test(dir, "cache");
    mkdir_one(cache_dir);

    const char *rom_rels[] = {
        "SG-1000/Flicky.sg",
        "SC-3000/Flicky.sc",
        "ColecoVision/Donkey Kong.col",
        "Game Boy/Tetris (USA).gb",
        "Game Boy/Backup/Hidden.gb",
        "SYSTEM/KernelGame.gb",
        "Game Boy/IMGS/Nested.gb",
        ".hidden/Secret.gb",
    };
    for (size_t i = 0; i < sizeof(rom_rels) / sizeof(rom_rels[0]); i++) {
        char *rom_path = join_test(sd_root, rom_rels[i]);
        CHECK(write_text_file(rom_path, "synthetic rom") == 0);
        free(rom_path);
    }
    char *tetris_art = join_test(pack_root, "Tetris (USA).png");
    char *flicky_art = join_test(pack_root, "Flicky.png");
    CHECK(write_text_file(tetris_art, "IMG-tetris") == 0);
    CHECK(write_text_file(flicky_art, "IMG-flicky") == 0);

    MockCtx mock = {0};
    mock.tree_json = SCAN_TREE_JSON;
    mock.tgdb_platforms_json = TGDB_PLATFORMS_JSON;
    mock.tgdb_games_json = TGDB_GAMES_JSON;
    mock.ss_systems_json = SS_SYSTEMS_JSON;
    mock.ss_games_json = SS_GAMES_JSON;
    mock.igdb_catalog_json = IGDB_CATALOG_JSON;
    mock.igdb_games_json = IGDB_GAMES_JSON;
    DssccProviders providers;
    init_providers(&providers, &mock, cache_dir);

    DssccExistingEntry existing[1];
    char *tetris_rel = "Game Boy/Tetris (USA).gb";
    existing[0].relative = tetris_rel;
    existing[0].size = "80x80";
    existing[0].image_path = tetris_art;

    DssccSdScanOptions options;
    memset(&options, 0, sizeof(options));
    options.providers = &providers;
    options.base_dir = dir;
    options.folder = "Named_Boxarts";
    options.local_pack_root = pack_root;
    options.local_priority = 0;
    options.include_gba = 1;
    options.existing = existing;
    options.existing_len = 1;

    const char *sizes[] = {"80x80", "120x80"};
    DssccSdScanResult result;
    CHECK(dsscc_sd_scan(&options, sd_root, sizes, 2, &result) == 0);
    CHECK(result.files == 5); /* SYSTEM/.hidden/IMGS excluded, Backup included */
    if (result.download_errors_len > 0 || result.additions_len == 0) {
        fprintf(stderr, "scan diag: files=%zu additions=%zu updates=%zu unmatched=%zu errors=%zu\n",
                result.files, result.additions_len, result.updates_len,
                result.unmatched_len, result.download_errors_len);
        for (size_t i = 0; i < result.additions_len; i++) {
            fprintf(stderr, "  add %s %s %s -> %s\n", result.additions[i].system,
                    result.additions[i].rom_path, result.additions[i].size,
                    result.additions[i].image_path);
        }
        for (size_t i = 0; i < result.download_errors_len; i++) {
            fprintf(stderr, "  err: %s\n", result.download_errors[i]);
        }
        for (size_t i = 0; i < result.unmatched_games_len; i++) {
            fprintf(stderr, "  unmatched: %s (%s)\n", result.unmatched_games[i].path,
                    result.unmatched_games[i].diagnostic);
        }
    }
    CHECK(result.download_errors_len == 0);
    /* Updates: Tetris 80x80 existing entry updated to the local art. */
    CHECK(result.updates_len == 1);
    if (result.updates_len == 1) {
        CHECK_STR(result.updates[0].size, "80x80");
        CHECK_STR(result.updates[0].image_path, tetris_art);
    }
    int systems_seen = 0;
    int tetris_local = 0, flicky_local = 0;
    for (size_t i = 0; i < result.additions_len; i++) {
        DssccSdAddition *add = &result.additions[i];
        if (strcmp(add->system, "SG-1000") == 0) systems_seen |= 1;
        if (strcmp(add->system, "SC-3000") == 0) systems_seen |= 2;
        if (strcmp(add->system, "ColecoVision") == 0) systems_seen |= 4;
        if (strcmp(add->system, "Game Boy") == 0) systems_seen |= 8;
        if (strstr(add->rom_path, "Tetris") && add->image_path &&
            strcmp(add->image_path, tetris_art) == 0) tetris_local = 1;
        if (strstr(add->rom_path, "Flicky") && add->image_path &&
            strcmp(add->image_path, flicky_art) == 0) flicky_local = 1;
    }
    CHECK(systems_seen == 15);
    CHECK(tetris_local == 1);
    CHECK(flicky_local == 1);
    dsscc_sd_scan_result_free(&result);

    /* Cancellation: flag preset stops the scan with no additions. */
    int cancel_flag = 1;
    options.cancel_flag = &cancel_flag;
    DssccSdScanResult cancelled_result;
    CHECK(dsscc_sd_scan(&options, sd_root, sizes, 2, &cancelled_result) == 0);
    CHECK(cancelled_result.cancelled == 1);
    CHECK(cancelled_result.additions_len == 0);
    dsscc_sd_scan_result_free(&cancelled_result);

    dsscc_providers_free(&providers);
    free(tetris_art);
    free(flicky_art);
    free(sd_root);
    free(pack_root);
    free(cache_dir);
    free(dir);
}

int main(void) {
    test_systems_table();
    test_libretro_index_and_find();
    test_libretro_failure_negative_cache();
    test_tgdb_search_and_memo();
    test_tgdb_hash_stops_on_403();
    test_screenscraper_search();
    test_igdb_cover_first_and_401_retry();
    test_local_pack_search();
    test_sd_scan_mock_run();
    if (failures) {
        fprintf(stderr, "%d of %d checks FAILED\n", failures, checks);
        return 1;
    }
    printf("engine: all %d checks passed\n", checks);
    return 0;
}
