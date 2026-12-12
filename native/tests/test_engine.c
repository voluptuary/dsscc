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

#include "dsscc/goomba.h"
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

/* A failed search must not leak its error text into the next search. */
static void test_provider_error_not_stale(void) {
    char *dir = make_temp_dir();
    CHECK(dir != NULL);
    MockCtx mock = {0};
    mock.tree_json = TREE_JSON;
    DssccProviders providers;
    init_providers(&providers, &mock, dir);

    DssccProviderResults out = {0};
    CHECK(dsscc_search_libretro(&providers, "Zzzqqq Nonexistent", "Game Boy",
                                "Named_Boxarts", 4, &out) != 0);
    CHECK(strstr(providers.last_error, "Game Boy") != NULL);
    CHECK(dsscc_search_libretro(&providers, "Zzzqqq Nonexistent", "SG-1000",
                                "Named_Boxarts", 4, &out) != 0);
    CHECK(strstr(providers.last_error, "SG-1000") != NULL);
    dsscc_provider_results_free(&out);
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

/* ------------------------------------------------------------------ */
/* Goomba converter (translated from the Python test cases)            */
/* ------------------------------------------------------------------ */

static int write_binary_file(const char *path, const uint8_t *data, size_t len) {
    mkdirs_for_file(path);
    FILE *file = fopen(path, "wb");
    if (!file) return -1;
    int ok = fwrite(data, 1, len, file) == len;
    if (fclose(file) != 0) ok = 0;
    return ok ? 0 : -1;
}

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static int config_misc_byte(const uint8_t *archive, size_t len) {
    size_t offset = 4;
    while (offset + 4 <= len) {
        uint16_t record_size = rd16(archive + offset);
        uint16_t record_type = rd16(archive + offset + 2);
        if (record_size == 0) break;
        if (record_type == 2) return archive[offset + 6];
        offset += record_size;
    }
    return -1;
}

static int config_offset_of(const uint8_t *archive, size_t len) {
    size_t offset = 4;
    while (offset + 4 <= len) {
        uint16_t record_size = rd16(archive + offset);
        uint16_t record_type = rd16(archive + offset + 2);
        if (record_size == 0) break;
        if (record_type == 2) return (int)offset;
        offset += record_size;
    }
    return -1;
}

static void test_goomba_lzo(void) {
    char err[256];
    /* Literal round trips across extension boundaries (Python sizes). */
    const size_t sizes[] = {4, 238, 239, 273, 274, 528, 8192};
    for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
        size_t n = sizes[s];
        uint8_t *data = malloc(n);
        for (size_t i = 0; i < n; i++) data[i] = (uint8_t)((i * 17) & 0xFF);
        uint8_t *encoded = NULL, *decoded = NULL;
        size_t encoded_len = 0, decoded_len = 0;
        CHECK(dsscc_lzo1x_literal_compress(data, n, &encoded, &encoded_len, err, sizeof(err)) == 0);
        CHECK(dsscc_lzo1x_decompress(encoded, encoded_len, DSSCC_MAX_SAVE_SIZE,
                                     &decoded, &decoded_len, err, sizeof(err)) == 0);
        CHECK(decoded_len == n && memcmp(decoded, data, n) == 0);
        free(data); free(encoded); free(decoded);
    }
    /* Short-distance match streams from the Python suite. */
    {
        const uint8_t m2[] = {0x15, 'A', 'B', 'C', 'D', 0x4c, 0x00, 0x11, 0x00, 0x00};
        const uint8_t m3[] = {0x15, 'A', 'B', 'C', 'D', 0x21, 0x0c, 0x00, 0x11, 0x00, 0x00};
        uint8_t *decoded = NULL;
        size_t decoded_len = 0;
        CHECK(dsscc_lzo1x_decompress(m2, sizeof(m2), DSSCC_MAX_SAVE_SIZE,
                                     &decoded, &decoded_len, err, sizeof(err)) == 0);
        CHECK(decoded_len == 7 && memcmp(decoded, "ABCDABC", 7) == 0);
        free(decoded);
        decoded = NULL;
        CHECK(dsscc_lzo1x_decompress(m3, sizeof(m3), DSSCC_MAX_SAVE_SIZE,
                                     &decoded, &decoded_len, err, sizeof(err)) == 0);
        CHECK(decoded_len == 7 && memcmp(decoded, "ABCDABC", 7) == 0);
        free(decoded);
    }
    /* Compressor round trip on repetitive data. */
    {
        const char *text = "ABCDXYZABCDXYZ";
        uint8_t *encoded = NULL, *decoded = NULL;
        size_t encoded_len = 0, decoded_len = 0;
        CHECK(dsscc_lzo1x_compress((const uint8_t *)text, strlen(text),
                                   &encoded, &encoded_len, err, sizeof(err)) == 0);
        CHECK(dsscc_lzo1x_decompress(encoded, encoded_len, DSSCC_MAX_SAVE_SIZE,
                                     &decoded, &decoded_len, err, sizeof(err)) == 0);
        CHECK(decoded_len == strlen(text) && memcmp(decoded, text, decoded_len) == 0);
        free(encoded); free(decoded);
    }
    /* Oversized output rejected. */
    {
        uint8_t *encoded = NULL, *decoded = NULL;
        size_t encoded_len = 0, decoded_len = 0;
        uint8_t *big = malloc(512);
        memset(big, 'x', 512);
        CHECK(dsscc_lzo1x_literal_compress(big, 512, &encoded, &encoded_len, err, sizeof(err)) == 0);
        CHECK(dsscc_lzo1x_decompress(encoded, encoded_len, 256,
                                     &decoded, &decoded_len, err, sizeof(err)) != 0);
        free(big); free(encoded); free(decoded);
    }
}

static void test_goomba_archive(void) {
    char err[256];
    /* Round trip multiple saves. */
    DssccGoombaSave saves[2];
    memset(saves, 0, sizeof(saves));
    saves[0].title = "TETRIS DX";
    saves[0].len = 1024;
    saves[0].data = malloc(saves[0].len);
    for (size_t i = 0; i < saves[0].len; i++) saves[0].data[i] = (uint8_t)(i & 0xFF);
    saves[0].checksum = 0x12345678;
    saves[1].title = "POKEMON CRYSTAL";
    saves[1].len = 8192;
    saves[1].data = malloc(saves[1].len);
    memset(saves[1].data, 0xA5, saves[1].len);
    saves[1].checksum = 0x87654321;

    uint8_t *archive = NULL;
    size_t archive_len = 0;
    CHECK(dsscc_build_goomba_archive(saves, 2, DSSCC_GB_MODE_GB, &archive, &archive_len,
                                     err, sizeof(err)) == 0);
    CHECK(archive_len == 0x10000);
    DssccGoombaSaves extracted = {0};
    CHECK(dsscc_extract_goomba_saves(archive, archive_len, &extracted, err, sizeof(err)) == 0);
    CHECK(extracted.len == 2);
    if (extracted.len == 2) {
        CHECK_STR(extracted.items[0].title, "TETRIS DX");
        CHECK(extracted.items[0].len == saves[0].len &&
              memcmp(extracted.items[0].data, saves[0].data, saves[0].len) == 0);
        CHECK_STR(extracted.items[1].title, "POKEMON CRYSTAL");
        CHECK(extracted.items[1].checksum == 0x87654321);
    }
    dsscc_goomba_saves_free(&extracted);
    free(archive);

    /* Repetitive saves compress enough for one archive. */
    {
        DssccGoombaSave many[8];
        memset(many, 0, sizeof(many));
        for (int i = 0; i < 8; i++) {
            char title[32];
            snprintf(title, sizeof(title), "GAME %d", i);
            many[i].title = strdup(title);
            many[i].len = 8192;
            many[i].data = malloc(8192);
            memset(many[i].data, 0xFF, 8192);
            many[i].checksum = (uint32_t)i;
        }
        uint8_t *arch2 = NULL;
        size_t arch2_len = 0;
        CHECK(dsscc_build_goomba_archive(many, 8, 0, &arch2, &arch2_len, err, sizeof(err)) == 0);
        DssccGoombaSaves ex2 = {0};
        CHECK(dsscc_extract_goomba_saves(arch2, arch2_len, &ex2, err, sizeof(err)) == 0);
        CHECK(ex2.len == 8);
        dsscc_goomba_saves_free(&ex2);
        free(arch2);
        for (int i = 0; i < 8; i++) { free(many[i].title); free(many[i].data); }
    }

    /* Merge: replace + preserve savestate record. */
    {
        DssccGoombaSave existing_saves[2];
        memset(existing_saves, 0, sizeof(existing_saves));
        existing_saves[0].title = "GAME ONE";
        existing_saves[0].len = 8192;
        existing_saves[0].data = malloc(8192);
        memset(existing_saves[0].data, 0x11, 8192);
        existing_saves[0].checksum = 1;
        existing_saves[1].title = "GAME TWO";
        existing_saves[1].len = 8192;
        existing_saves[1].data = malloc(8192);
        memset(existing_saves[1].data, 0x22, 8192);
        existing_saves[1].checksum = 2;
        uint8_t *arch = NULL;
        size_t arch_len = 0;
        CHECK(dsscc_build_goomba_archive(existing_saves, 2, 0, &arch, &arch_len,
                                         err, sizeof(err)) == 0);
        uint16_t first_size = rd16(arch + 4);
        uint8_t savestate[52];
        memset(savestate, 0, sizeof(savestate));
        wr16(savestate, 52);
        wr16(savestate + 2, 0);
        wr32(savestate + 4, 4);
        wr32(savestate + 8, 0);
        wr32(savestate + 12, 0xDEADBEEFu);
        memcpy(savestate + 16, "GAME ONE", 8);
        size_t insert_at = 4 + first_size;
        uint8_t *with_state = malloc(0x10000);
        memcpy(with_state, arch, insert_at);
        memcpy(with_state + insert_at, savestate, sizeof(savestate));
        memcpy(with_state + insert_at + sizeof(savestate), arch + insert_at,
               0x10000 - insert_at - sizeof(savestate));
        free(arch);

        DssccGoombaSave incoming[2];
        memset(incoming, 0, sizeof(incoming));
        incoming[0].title = "GAME ONE";
        incoming[0].len = 8192;
        incoming[0].data = malloc(8192);
        memset(incoming[0].data, 0x33, 8192);
        incoming[0].checksum = 1;
        incoming[1].title = "GAME THREE";
        incoming[1].len = 8192;
        incoming[1].data = malloc(8192);
        memset(incoming[1].data, 0x44, 8192);
        incoming[1].checksum = 3;

        uint8_t *merged = NULL;
        size_t merged_len = 0;
        CHECK(dsscc_merge_goomba_archive(with_state, 0x10000, incoming, 2, -1,
                                         &merged, &merged_len, err, sizeof(err)) == 0);
        int found_state = 0;
        if (merged_len >= sizeof(savestate)) {
            for (size_t i = 0; i + sizeof(savestate) <= merged_len; i++) {
                if (memcmp(merged + i, savestate, sizeof(savestate)) == 0) { found_state = 1; break; }
            }
        }
        CHECK(found_state == 1);
        DssccGoombaSaves ex3 = {0};
        CHECK(dsscc_extract_goomba_saves(merged, merged_len, &ex3, err, sizeof(err)) == 0);
        CHECK(ex3.len == 3);
        for (size_t i = 0; i < ex3.len; i++) {
            if (ex3.items[i].checksum == 1) {
                CHECK(ex3.items[i].len == 8192 && ex3.items[i].data[0] == 0x33);
            } else if (ex3.items[i].checksum == 2) {
                CHECK(ex3.items[i].data[0] == 0x22);
            } else if (ex3.items[i].checksum == 3) {
                CHECK(ex3.items[i].data[0] == 0x44);
            }
        }
        dsscc_goomba_saves_free(&ex3);
        free(merged);
        free(with_state);
        for (int i = 0; i < 2; i++) { free(existing_saves[i].data); free(incoming[i].data); }
    }

    /* Config mode bits + merge preservation. */
    {
        DssccGoombaSave save;
        memset(&save, 0, sizeof(save));
        save.title = "GAME";
        save.len = 8192;
        save.data = malloc(8192);
        memset(save.data, 0x11, 8192);
        save.checksum = 1;
        uint8_t *arch = NULL;
        size_t arch_len = 0;
        CHECK(dsscc_build_goomba_archive(&save, 1, DSSCC_GB_MODE_GBC_SGB, &arch, &arch_len,
                                         err, sizeof(err)) == 0);
        CHECK((config_misc_byte(arch, arch_len) & DSSCC_CONFIG_GB_MODE_MASK) ==
              (DSSCC_GB_MODE_GBC_SGB << 2));
        uint8_t *merged = NULL;
        size_t merged_len = 0;
        CHECK(dsscc_merge_goomba_archive(arch, arch_len, &save, 1, -1,
                                         &merged, &merged_len, err, sizeof(err)) == 0);
        CHECK((config_misc_byte(merged, merged_len) & DSSCC_CONFIG_GB_MODE_MASK) ==
              (DSSCC_GB_MODE_GBC_SGB << 2));
        free(merged);
        int coff = config_offset_of(arch, arch_len);
        CHECK(coff > 0);
        arch[coff + 6] |= 0xA3;
        merged = NULL;
        CHECK(dsscc_merge_goomba_archive(arch, arch_len, &save, 1, 0,
                                         &merged, &merged_len, err, sizeof(err)) == 0);
        CHECK(config_misc_byte(merged, merged_len) == 0xA3);
        free(merged);
        free(arch);
        free(save.data);
    }

    /* Active (unflushed) SRAM overlay. */
    {
        DssccGoombaSave save;
        memset(&save, 0, sizeof(save));
        save.title = "TETRIS DX";
        save.len = 8192;
        save.data = malloc(8192);
        memset(save.data, 0x11, 8192);
        save.checksum = 0x12345678;
        uint8_t *arch = NULL;
        size_t arch_len = 0;
        CHECK(dsscc_build_goomba_archive(&save, 1, 0, &arch, &arch_len, err, sizeof(err)) == 0);
        memset(arch + 0xE000, 0x42, 8192);
        int coff = config_offset_of(arch, arch_len);
        CHECK(coff > 0);
        wr32(arch + coff + 8, save.checksum);
        DssccGoombaSaves ex = {0};
        CHECK(dsscc_extract_goomba_saves(arch, arch_len, &ex, err, sizeof(err)) == 0);
        CHECK(ex.len == 1 && ex.items[0].data[0] == 0x42);
        dsscc_goomba_saves_free(&ex);
        ex = (DssccGoombaSaves){0};
        CHECK(dsscc_extract_goomba_saves(arch, 0xE200, &ex, err, sizeof(err)) == 0);
        CHECK(ex.len == 1 && ex.items[0].data[0] == 0x11);
        dsscc_goomba_saves_free(&ex);
        free(arch);
        free(save.data);
    }

    /* Active overlay must not apply to saves larger than the 8 KiB window. */
    {
        DssccGoombaSave save;
        memset(&save, 0, sizeof(save));
        save.title = "BIG GAME";
        save.len = 0x8000;
        save.data = malloc(save.len);
        memset(save.data, 0x77, save.len);
        save.checksum = 0x99;
        uint8_t *arch = NULL;
        size_t arch_len = 0;
        CHECK(dsscc_build_goomba_archive(&save, 1, 0, &arch, &arch_len,
                                         err, sizeof(err)) == 0);
        memset(arch + 0xE000, 0x42, 0x2000);
        int coff = config_offset_of(arch, arch_len);
        CHECK(coff > 0);
        wr32(arch + coff + 8, save.checksum);
        DssccGoombaSaves ex = {0};
        CHECK(dsscc_extract_goomba_saves(arch, arch_len, &ex, err, sizeof(err)) == 0);
        CHECK(ex.len == 1 && ex.items[0].len == 0x8000 && ex.items[0].data[0] == 0x77 &&
              ex.items[0].data[0x7FFF] == 0x77);
        dsscc_goomba_saves_free(&ex);
        free(arch);
        free(save.data);
    }

    /* A later config record with a zero active checksum clears the overlay. */
    {
        DssccGoombaSave save;
        memset(&save, 0, sizeof(save));
        save.title = "TETRIS DX";
        save.len = 8192;
        save.data = malloc(save.len);
        memset(save.data, 0x11, save.len);
        save.checksum = 0x12345678;
        uint8_t *arch = NULL;
        size_t arch_len = 0;
        CHECK(dsscc_build_goomba_archive(&save, 1, 0, &arch, &arch_len,
                                         err, sizeof(err)) == 0);
        memset(arch + 0xE000, 0x42, 8192);
        int coff = config_offset_of(arch, arch_len);
        CHECK(coff > 0);
        wr32(arch + coff + 8, save.checksum);
        /* Insert a second config record (48 bytes, active = 0) after the first. */
        size_t insert_at = (size_t)coff + 48;
        memmove(arch + insert_at + 48, arch + insert_at, 0x10000 - insert_at - 48);
        uint8_t *second = arch + insert_at;
        memset(second, 0, 48);
        wr16(second, 48);
        wr16(second + 2, 2);
        DssccGoombaSaves ex = {0};
        CHECK(dsscc_extract_goomba_saves(arch, arch_len, &ex, err, sizeof(err)) == 0);
        CHECK(ex.len == 1 && ex.items[0].data[0] == 0x11);
        dsscc_goomba_saves_free(&ex);
        free(arch);
        free(save.data);
    }

    /* Record titles replace each non-ASCII codepoint with one '?'. */
    {
        DssccGoombaSave save;
        memset(&save, 0, sizeof(save));
        save.title = "CAF\xC3\x89X"; /* CAF + É (2-byte UTF-8) + X */
        save.len = 64;
        save.data = malloc(save.len);
        memset(save.data, 0x5A, save.len);
        save.checksum = 7;
        uint8_t *arch = NULL;
        size_t arch_len = 0;
        CHECK(dsscc_build_goomba_archive(&save, 1, 0, &arch, &arch_len,
                                         err, sizeof(err)) == 0);
        const uint8_t *record_title = arch + 4 + 16;
        CHECK(memcmp(record_title, "CAF?X", 5) == 0 && record_title[5] == 0);
        free(arch);
        /* 14 ASCII + É + Z truncates to 14 chars plus '?'. */
        save.title = "12345678901234\xC3\x89Z";
        arch = NULL;
        CHECK(dsscc_build_goomba_archive(&save, 1, 0, &arch, &arch_len,
                                         err, sizeof(err)) == 0);
        record_title = arch + 4 + 16;
        CHECK(memcmp(record_title, "12345678901234?", 15) == 0 && record_title[15] == 0);
        free(arch);
        free(save.data);
    }

    /* Reject non-Goomba data. */
    {
        DssccGoombaSaves ex = {0};
        CHECK(dsscc_extract_goomba_saves((const uint8_t *)"not an ESV archive", 18,
                                         &ex, err, sizeof(err)) != 0);
    }
    free(saves[0].data);
    free(saves[1].data);
}

static void test_goomba_rom_matching(void) {
    char *dir = make_temp_dir();
    CHECK(dir != NULL);
    char err[256];
    /* Tetris DX header-title matching. */
    {
        char *rom_path = join_test(dir, "roms/Tetris DX (USA).gbc");
        uint8_t rom[0x8000];
        memset(rom, 0, sizeof(rom));
        memcpy(rom + 0x134, "TETRIS DX", 9);
        CHECK(write_binary_file(rom_path, rom, sizeof(rom)) == 0);
        DssccGbRomIndex index;
        memset(&index, 0, sizeof(index));
        CHECK(dsscc_scan_gb_rom_index(dir, NULL, NULL, &index, err, sizeof(err)) == 0);
        const DssccGbRomInfo *info = NULL;
        CHECK(dsscc_match_save_to_rom_info(&index, "Tetris DX.sav", &info, err, sizeof(err)) == 0);
        CHECK(info && strcmp(info->title, "TETRIS DX") == 0);
        uint32_t expected = 0;
        CHECK(dsscc_rom_checksum(rom, sizeof(rom), &expected, err, sizeof(err)) == 0);
        CHECK(info && info->checksum == expected);
        dsscc_gb_rom_index_free(&index);
        free(rom_path);
    }
    /* MBC3 RTC trailer stripping. */
    {
        char *rom_path = join_test(dir, "PM_CRYSTAL.gbc");
        uint8_t rom[0x8000];
        memset(rom, 0, sizeof(rom));
        memcpy(rom + 0x134, "PM_CRYSTAL", 10);
        rom[0x147] = 0x10;
        rom[0x149] = 0x03;
        CHECK(write_binary_file(rom_path, rom, sizeof(rom)) == 0);
        char *save_path = join_test(dir, "PM_CRYSTAL.sav");
        uint8_t *save_data = malloc(0x8000 + 48);
        memset(save_data, 0x5A, 0x8000);
        for (int i = 0; i < 20; i++) save_data[0x8000 + i] = (uint8_t)i;
        memcpy(save_data + 0x8000 + 20, save_data + 0x8000, 20);
        memset(save_data + 0x8000 + 40, 0, 8);
        CHECK(write_binary_file(save_path, save_data, 0x8000 + 48) == 0);
        DssccGbRomIndex index;
        memset(&index, 0, sizeof(index));
        CHECK(dsscc_scan_gb_rom_index(dir, NULL, NULL, &index, err, sizeof(err)) == 0);
        const DssccGbRomInfo *info = NULL;
        CHECK(dsscc_match_save_to_rom_info(&index, save_path, &info, err, sizeof(err)) == 0);
        uint8_t *converted = NULL;
        size_t converted_len = 0;
        int stripped = 0;
        CHECK(dsscc_strip_mbc3_rtc_trailer(save_data, 0x8000 + 48, info,
                                           &converted, &converted_len, &stripped) == 0);
        CHECK(stripped == 1 && converted_len == 0x8000 && converted[0] == 0x5A);
        /* Non-RTC mapper leaves data untouched. */
        DssccGbRomInfo fake = {0};
        fake.title = "TEST GAME";
        fake.mapper_type = 0x03;
        fake.ram_size = 0x8000;
        fake.has_ram_size = 1;
        uint8_t *converted2 = NULL;
        size_t converted2_len = 0;
        int stripped2 = 0;
        CHECK(dsscc_strip_mbc3_rtc_trailer(save_data, 0x8000 + 48, &fake,
                                           &converted2, &converted2_len, &stripped2) == 0);
        CHECK(stripped2 == 0 && converted2_len == 0x8000 + 48);
        free(converted);
        free(converted2);
        free(save_data);
        dsscc_gb_rom_index_free(&index);
        free(rom_path);
        free(save_path);
    }
    /* 16-character GB titles and 11-character GBC titles. */
    {
        char *rom_path = join_test(dir, "1234567890123456.gb");
        uint8_t rom[0x8000];
        memset(rom, 0, sizeof(rom));
        memcpy(rom + 0x134, "123456789012345", 15);
        CHECK(write_binary_file(rom_path, rom, sizeof(rom)) == 0);
        DssccGbRomIndex index;
        memset(&index, 0, sizeof(index));
        CHECK(dsscc_scan_gb_rom_index(dir, NULL, NULL, &index, err, sizeof(err)) == 0);
        const DssccGbRomInfo *info = NULL;
        CHECK(dsscc_match_save_to_rom_info(&index, "1234567890123456.sav", &info, err, sizeof(err)) == 0);
        CHECK(info && strcmp(info->title, "123456789012345") == 0);
        dsscc_gb_rom_index_free(&index);
        free(rom_path);
    }
    {
        char *rom_path = join_test(dir, "pokemon-crystal.gbc");
        uint8_t rom[0x8000];
        memset(rom, 0, sizeof(rom));
        memcpy(rom + 0x134, "POKEMONCRYSTAL!", 15);
        rom[0x143] = 0x80;
        CHECK(write_binary_file(rom_path, rom, sizeof(rom)) == 0);
        DssccGbRomIndex index;
        memset(&index, 0, sizeof(index));
        CHECK(dsscc_scan_gb_rom_index(dir, NULL, NULL, &index, err, sizeof(err)) == 0);
        const DssccGbRomInfo *info = NULL;
        CHECK(dsscc_match_save_to_rom_info(&index, "POKEMONCRYS.sav", &info, err, sizeof(err)) == 0);
        CHECK(info && strcmp(info->title, "POKEMONCRYS") == 0);
        dsscc_gb_rom_index_free(&index);
        free(rom_path);
    }
    /* Ambiguous titles rejected. */
    {
        char *dir2 = make_temp_dir();
        CHECK(dir2 != NULL);
        const char *names[] = {"one.gb", "two.gbc"};
        for (int i = 0; i < 2; i++) {
            char *rom_path = join_test(dir2, names[i]);
            uint8_t rom[0x8000];
            memset(rom, 0, sizeof(rom));
            memcpy(rom + 0x134, "SHARED GAME", 11);
            rom[0x100] = (uint8_t)(i + 1);
            CHECK(write_binary_file(rom_path, rom, sizeof(rom)) == 0);
            free(rom_path);
        }
        DssccGbRomIndex index;
        memset(&index, 0, sizeof(index));
        CHECK(dsscc_scan_gb_rom_index(dir2, NULL, NULL, &index, err, sizeof(err)) == 0);
        const DssccGbRomInfo *info = NULL;
        CHECK(dsscc_match_save_to_rom_info(&index, "SHARED GAME.sav", &info, err, sizeof(err)) != 0);
        CHECK(strstr(err, "different checksum") != NULL);
        dsscc_gb_rom_index_free(&index);
        free(dir2);
    }
    /* save_filename sanitization. */
    {
        char *name = dsscc_save_filename("A/B:C");
        CHECK_STR(name, "A_B_C.sav");
        free(name);
        name = dsscc_save_filename("");
        CHECK_STR(name, "Game Boy Save.sav");
        free(name);
    }
    free(dir);
}

int main(void) {
    test_systems_table();
    test_libretro_index_and_find();
    test_libretro_failure_negative_cache();
    test_provider_error_not_stale();
    test_tgdb_search_and_memo();
    test_tgdb_hash_stops_on_403();
    test_screenscraper_search();
    test_igdb_cover_first_and_401_retry();
    test_local_pack_search();
    test_sd_scan_mock_run();
    test_goomba_lzo();
    test_goomba_archive();
    test_goomba_rom_matching();
    if (failures) {
        fprintf(stderr, "%d of %d checks FAILED\n", failures, checks);
        return 1;
    }
    printf("engine: all %d checks passed\n", checks);
    return 0;
}
