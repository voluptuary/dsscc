#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dsscc/bmp.h"
#include "dsscc/hash.h"
#include "dsscc/image_ops.h"
#include "dsscc/json.h"
#include "dsscc/matching.h"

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

static void test_clean_title(void) {
    char *r;
    r = dsscc_clean_title("Demo Derby (USA)"); CHECK_STR(r, "Demo Derby"); free(r);
    r = dsscc_clean_title("The Beta Test (USA)"); CHECK_STR(r, "The Beta Test"); free(r);
    r = dsscc_clean_title("Beta Blockers (USA)"); CHECK_STR(r, "Beta Blockers"); free(r);
    r = dsscc_clean_title("Game - Beta 2"); CHECK_STR(r, "Game"); free(r);
    r = dsscc_clean_title("Game - Proto 1"); CHECK_STR(r, "Game"); free(r);
    r = dsscc_clean_title("Mario Kart - Super Circuit (USA)");
    CHECK_STR(r, "Mario Kart - Super Circuit"); free(r);
    r = dsscc_clean_title("Tetris (USA) (Rev 1) [!]"); CHECK_STR(r, "Tetris"); free(r);
    r = dsscc_clean_title("Game.Beta (USA)"); CHECK_STR(r, "Game.Beta"); free(r);
}

static void test_strip_nointro(void) {
    char *r;
    r = dsscc_strip_nointro_tags("Game (The Lost Levels) (USA)", 1);
    CHECK_STR(r, "Game (The Lost Levels) (USA)"); free(r);
    r = dsscc_strip_nointro_tags("Game (The Lost Levels) (USA)", 0);
    CHECK_STR(r, "Game (The Lost Levels)"); free(r);
    r = dsscc_strip_nointro_tags("Tetris (USA) (Rev 1)", 0);
    CHECK_STR(r, "Tetris"); free(r);
    r = dsscc_strip_nointro_tags("Game [b] [T+Eng]", 1);
    CHECK_STR(r, "Game"); free(r);
}

static void test_normalize_and_tokens(void) {
    char *r;
    r = dsscc_normalize_for_match("Pokémon FireRed (USA)");
    CHECK_STR(r, "pokemonfirered"); free(r);
    r = dsscc_normalize_for_match("Tetris 2 (USA)");
    CHECK_STR(r, "tetris2"); free(r);
    r = dsscc_normalize_for_match("Straße");
    CHECK_STR(r, "strasse"); free(r);
    /* NFKD strips the dakuten combining mark, matching Python. */
    r = dsscc_normalize_for_match("ポケモン赤");
    CHECK_STR(r, "ホケモン赤"); free(r);
    r = dsscc_normalize_for_match("Æon Flux");
    CHECK_STR(r, "æonflux"); free(r);

    DssccStrSet tokens;
    dsscc_strset_init(&tokens);
    dsscc_tokens_for_match("X-Men (USA)", &tokens);
    CHECK(dsscc_strset_contains(&tokens, "x"));
    CHECK(dsscc_strset_contains(&tokens, "men"));
    dsscc_strset_free(&tokens);

    dsscc_strset_init(&tokens);
    dsscc_content_tokens("The Legend of Zelda (USA)", &tokens);
    CHECK(!dsscc_strset_contains(&tokens, "the"));
    CHECK(!dsscc_strset_contains(&tokens, "of"));
    CHECK(dsscc_strset_contains(&tokens, "legend"));
    dsscc_strset_free(&tokens);
}

static void test_compat_and_score(void) {
    CHECK(!dsscc_title_search_compatible("Tetris 2 (USA)", "Tetris (USA)"));
    CHECK(!dsscc_title_search_compatible("Bomberman 2", "Bomberman"));
    CHECK(!dsscc_title_search_compatible("Pokemon X", "Pokemon Y"));
    CHECK(!dsscc_title_search_compatible("X-Men (USA)", "Men (USA)"));
    CHECK(dsscc_title_search_compatible("Tetris (USA)", "Tetris (USA)"));
    CHECK(dsscc_title_search_compatible("Pokemon FireRed (USA)",
                                        "Pokemon - FireRed Version (USA)"));
    double score = dsscc_title_match_score("Tetris (USA)", "Tetris (USA)");
    CHECK(fabs(score - 5.35) < 1e-9);
}

static void test_regions(void) {
    DssccStrSet regions;
    dsscc_strset_init(&regions);
    dsscc_region_tokens("Tetris (US)", &regions);
    CHECK(dsscc_strset_contains(&regions, "usa"));
    dsscc_strset_free(&regions);

    dsscc_strset_init(&regions);
    dsscc_region_tokens("Tetris (World)", &regions);
    CHECK(dsscc_strset_contains(&regions, "world"));
    CHECK(dsscc_strset_contains(&regions, "usa"));
    dsscc_strset_free(&regions);

    CHECK(!dsscc_regions_conflict("Tetris (USA)", "Tetris (World)"));
    CHECK(dsscc_regions_conflict("Tetris (USA)", "Tetris (Europe)"));

    dsscc_strset_init(&regions);
    dsscc_title_regions("Among Us", &regions);
    CHECK(regions.len == 1 && dsscc_strset_contains(&regions, "Other"));
    dsscc_strset_free(&regions);

    dsscc_strset_init(&regions);
    dsscc_title_regions("Tetris (US)", &regions);
    CHECK(dsscc_strset_contains(&regions, "USA"));
    dsscc_strset_free(&regions);
}

static void test_variant_rank(void) {
    CHECK(dsscc_variant_rank("Test Drive (USA)") == 0);
    CHECK(dsscc_variant_rank("Internal Affairs (USA)") == 0);
    CHECK(dsscc_variant_rank("Game (Beta).png") == 5);
    CHECK(dsscc_variant_rank("Game (Test Build).png") == 5);
    CHECK(dsscc_variant_rank("Game (Hack).png") == 6);
    CHECK(dsscc_variant_rank("Game [ROM CRC match]") == -100);
    CHECK(dsscc_variant_rank("Mario Kart (USA)") == 0);
}

static void test_find_boxart(void) {
    const char *names[] = {"Tetris (USA).png", "Tetris 2 (USA).png", "Bomberman.png"};
    DssccNameEntry *entries = dsscc_precompute_name_index(names, 3);
    CHECK(entries != NULL);
    const char *found = dsscc_find_boxart_name("Tetris 2 (USA).gba", "Tetris 2 (USA)", entries, 3);
    CHECK(found && strcmp(found, "Tetris 2 (USA).png") == 0);
    /* Sequel art absent: must not fall back to the predecessor. */
    const char *only_pred[] = {"Tetris (USA).png"};
    DssccNameEntry *pred = dsscc_precompute_name_index(only_pred, 1);
    CHECK(dsscc_find_boxart_name("Tetris 2 (USA).gba", "Tetris 2 (USA)", pred, 1) == NULL);
    dsscc_free_name_index(pred, 1);
    dsscc_free_name_index(entries, 3);
}

static void reference_payload(const uint8_t *rgba, uint32_t width, uint32_t height,
                              uint8_t *out) {
    size_t row_bytes = (size_t)width * 2;
    size_t padding = (4 - (row_bytes % 4)) % 4;
    uint8_t *row = out;
    for (uint32_t y = 0; y < height; y++) {
        for (uint32_t x = 0; x < width; x++) {
            const uint8_t *px = rgba + ((size_t)y * width + x) * 4;
            uint16_t word;
            if (px[3] < 128) {
                word = 0;
            } else {
                int r5 = px[0] >> 3, g5 = px[1] >> 3, b5 = px[2] >> 3;
                if (r5 == 0 && g5 == 0 && b5 == 0) { r5 = g5 = b5 = 1; }
                word = (uint16_t)((b5 << 10) | (g5 << 5) | r5);
            }
            row[x * 2] = (uint8_t)(word & 0xFF);
            row[x * 2 + 1] = (uint8_t)(word >> 8);
        }
        memset(row + row_bytes, 0, padding);
        row += row_bytes + padding;
    }
}

static void test_bmp(void) {
    uint32_t width = 37, height = 23;
    size_t pixels = (size_t)width * height;
    uint8_t *rgba = malloc(pixels * 4);
    CHECK(rgba != NULL);
    uint32_t state = 12345;
    for (size_t i = 0; i < pixels; i++) {
        state = state * 1664525u + 1013904223u;
        rgba[i * 4] = (uint8_t)(state >> 24);
        rgba[i * 4 + 1] = (uint8_t)(state >> 16);
        rgba[i * 4 + 2] = (uint8_t)(state >> 8);
        rgba[i * 4 + 3] = (uint8_t)(state & 0xFF);
    }
    /* Force transparent + near-black opaque samples. */
    rgba[0] = 0; rgba[1] = 0; rgba[2] = 0; rgba[3] = 0;
    rgba[4] = 3; rgba[5] = 5; rgba[6] = 7; rgba[7] = 255;
    DssccImage image = {width, height, rgba};
    uint8_t *encoded = NULL;
    size_t encoded_len = 0;
    CHECK(dsscc_bmp_encode(&image, -1, &encoded, &encoded_len) == 0);
    size_t row_bytes = (size_t)width * 2;
    size_t padding = (4 - (row_bytes % 4)) % 4;
    size_t pixel_bytes = (row_bytes + padding) * height;
    CHECK(encoded_len == 54 + pixel_bytes);
    CHECK(encoded[0] == 'B' && encoded[1] == 'M');
    CHECK(memcmp(encoded + 6, "DST1", 4) == 0);
    uint8_t *expected = malloc(pixel_bytes);
    reference_payload(rgba, width, height, expected);
    CHECK(memcmp(encoded + 54, expected, pixel_bytes) == 0);
    free(expected);
    free(encoded);
    free(rgba);

    /* Opaque image: no marker. */
    uint8_t solid[80 * 80 * 4];
    memset(solid, 0xFF, sizeof(solid));
    DssccImage opaque = {80, 80, solid};
    encoded = NULL;
    CHECK(dsscc_bmp_encode(&opaque, -1, &encoded, &encoded_len) == 0);
    CHECK(memcmp(encoded + 6, "DST1", 4) != 0);
    free(encoded);

    /* File writer creates missing parent directories (mirrors Python). */
    const char *nested = "dsscc_bmp_nested_test/a/b/out.bmp";
    CHECK(dsscc_write_bmp_file(&opaque, nested, -1) == 0);
    FILE *probe = fopen(nested, "rb");
    CHECK(probe != NULL);
    if (probe) {
        uint8_t head[10] = {0};
        CHECK(fread(head, 1, sizeof(head), probe) == sizeof(head));
        CHECK(head[0] == 'B' && head[1] == 'M');
        fclose(probe);
    }
    remove(nested);
}

static void test_json(void) {
    const char *text =
        "{\"name\":\"Flicky\",\"id\":42,\"tags\":[\"a\",\"b\\u00e9\"],"
        "\"nested\":{\"ok\":true,\"n\":null},\"score\":-1.5e2}";
    DssccJson *root = NULL;
    char err[128];
    CHECK(dsscc_json_parse(text, strlen(text), &root, err, sizeof(err)) == 0);
    CHECK(root != NULL);
    const DssccJson *name = dsscc_json_get(root, "name");
    CHECK(name && name->type == DSSCC_JSON_STRING);
    CHECK_STR(name ? name->string : NULL, "Flicky");
    const DssccJson *tags = dsscc_json_get(root, "tags");
    CHECK(tags && tags->type == DSSCC_JSON_ARRAY && tags->len == 2);
    CHECK_STR(tags && tags->len == 2 ? tags->items[1]->string : NULL, "bé");
    const DssccJson *nested = dsscc_json_get(root, "nested");
    const DssccJson *ok = dsscc_json_get(nested, "ok");
    CHECK(ok && ok->type == DSSCC_JSON_BOOL && ok->boolean == 1);
    CHECK(fabs(dsscc_json_number(dsscc_json_get(root, "score")) - (-150.0)) < 1e-9);
    dsscc_json_free(root);

    DssccJson *bad = NULL;
    CHECK(dsscc_json_parse("{\"a\":}", 6, &bad, err, sizeof(err)) != 0);
    CHECK(bad == NULL);
    CHECK(dsscc_json_parse("[1,2] trailing", 14, &bad, err, sizeof(err)) != 0);

    char *buf = NULL;
    size_t len = 0, cap = 0;
    CHECK(dsscc_json_escape_append(&buf, &len, &cap, "a\"b\\c\nd") == 0);
    CHECK_STR(buf, "\"a\\\"b\\\\c\\nd\"");
    free(buf);
}

static void test_hash(void) {
    char out[41];
    dsscc_md5_hex((const uint8_t *)"abc", 3, out);
    CHECK_STR(out, "900150983cd24fb0d6963f7d28e17f72");
    dsscc_md5_hex((const uint8_t *)"", 0, out);
    CHECK_STR(out, "d41d8cd98f00b204e9800998ecf8427e");
    dsscc_sha1_hex((const uint8_t *)"abc", 3, out);
    CHECK_STR(out, "a9993e364706816aba3e25717850c26c9cd0d89d");
    CHECK(dsscc_crc32((const uint8_t *)"123456789", 9, 0) == 0xCBF43926u);
    /* Chained CRC equals one-shot. */
    uint32_t part = dsscc_crc32((const uint8_t *)"1234", 4, 0);
    part = dsscc_crc32((const uint8_t *)"56789", 5, part);
    CHECK(part == 0xCBF43926u);
}

static DssccPixels solid_image(uint32_t w, uint32_t h, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    DssccPixels image;
    image.width = w;
    image.height = h;
    image.has_alpha = a < 255;
    image.rgba = malloc((size_t)w * h * 4);
    for (size_t i = 0; i < (size_t)w * h; i++) {
        image.rgba[i * 4] = r;
        image.rgba[i * 4 + 1] = g;
        image.rgba[i * 4 + 2] = b;
        image.rgba[i * 4 + 3] = a;
    }
    return image;
}

static const uint8_t *px(const DssccPixels *image, uint32_t x, uint32_t y) {
    return image->rgba + ((size_t)y * image->width + x) * 4;
}

static void test_image_ops(void) {
    DssccPixels out;
    /* Solid resize stays exact. */
    DssccPixels src = solid_image(200, 200, 40, 120, 200, 255);
    CHECK(dsscc_resize_bilinear(&src, 80, 80, &out) == 0);
    CHECK(px(&out, 0, 0)[0] == 40 && px(&out, 79, 79)[2] == 200);
    dsscc_pixels_free(&out);
    /* Identity resize is a copy. */
    CHECK(dsscc_resize_bilinear(&src, 200, 200, &out) == 0);
    CHECK(memcmp(out.rgba, src.rgba, 200u * 200u * 4) == 0);
    dsscc_pixels_free(&out);
    dsscc_pixels_free(&src);

    /* Portrait fit: transparent side padding, opaque center. */
    DssccPixels portrait = solid_image(100, 300, 30, 200, 60, 255);
    CHECK(dsscc_should_fit_art(100, 300, 80, 80) == 1);
    CHECK(dsscc_should_fit_art(200, 200, 80, 80) == 0);
    CHECK(dsscc_fit_to_canvas(&portrait, 80, 80, 1.0, 0.0, 0.0, &out) == 0);
    CHECK(px(&out, 0, 0)[3] == 0);
    CHECK(px(&out, 40, 40)[0] == 30 && px(&out, 40, 40)[3] == 255);
    dsscc_pixels_free(&out);
    dsscc_pixels_free(&portrait);

    /* Near-black opaque art is lifted in fit output. */
    DssccPixels dark = solid_image(100, 300, 3, 3, 3, 255);
    CHECK(dsscc_fit_to_canvas(&dark, 80, 80, 1.0, 0.0, 0.0, &out) == 0);
    CHECK(px(&out, 40, 40)[0] == 8 && px(&out, 40, 40)[1] == 8);
    dsscc_pixels_free(&out);
    dsscc_pixels_free(&dark);

    /* Cover crop dimensions and solid color. */
    DssccPixels wide = solid_image(400, 100, 10, 20, 30, 255);
    CHECK(dsscc_crop_cover(&wide, 120, 80, 1.0, 0.0, 0.0, &out) == 0);
    CHECK(out.width == 120 && out.height == 80);
    CHECK(px(&out, 60, 40)[1] == 20);
    dsscc_pixels_free(&out);
    dsscc_pixels_free(&wide);

    /* Prepare contain: opaque pad for opaque source, transparent for alpha. */
    DssccPixels opaque = solid_image(100, 300, 90, 80, 70, 255);
    CHECK(dsscc_prepare_image(&opaque, 80, 80, 1, 0.5, 0.5, &out) == 0);
    CHECK(px(&out, 0, 0)[0] == 0 && px(&out, 0, 0)[3] == 255);
    dsscc_pixels_free(&out);
    dsscc_pixels_free(&opaque);

    DssccPixels alpha = solid_image(100, 300, 90, 80, 70, 200);
    alpha.has_alpha = 1;
    CHECK(dsscc_prepare_image(&alpha, 80, 80, 1, 0.5, 0.5, &out) == 0);
    CHECK(px(&out, 0, 0)[3] == 0);
    CHECK(px(&out, 40, 40)[3] == 200);
    dsscc_pixels_free(&out);
    dsscc_pixels_free(&alpha);
}

int main(void) {
    test_clean_title();
    test_strip_nointro();
    test_normalize_and_tokens();
    test_compat_and_score();
    test_regions();
    test_variant_rank();
    test_find_boxart();
    test_bmp();
    test_json();
    test_hash();
    test_image_ops();
    if (failures) {
        fprintf(stderr, "%d of %d checks FAILED\n", failures, checks);
        return 1;
    }
    printf("core: all %d checks passed\n", checks);
    return 0;
}
