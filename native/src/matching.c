#include "dsscc/matching.h"

#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "unicode_decomp.inc"

/* ------------------------------------------------------------------ */
/* Codepoint vector helpers                                            */
/* ------------------------------------------------------------------ */

typedef struct {
    uint32_t *items;
    size_t len;
    size_t cap;
} CpVec;

static int cpvec_push(CpVec *vec, uint32_t cp) {
    if (vec->len == vec->cap) {
        size_t new_cap = vec->cap ? vec->cap * 2 : 32;
        uint32_t *grown = realloc(vec->items, new_cap * sizeof(uint32_t));
        if (!grown) return -1;
        vec->items = grown;
        vec->cap = new_cap;
    }
    vec->items[vec->len++] = cp;
    return 0;
}

static void cpvec_free(CpVec *vec) {
    free(vec->items);
    vec->items = NULL;
    vec->len = vec->cap = 0;
}

static int cp_is_space(uint32_t cp) {
    if (cp <= 0x20) return 1;
    if (cp == 0xA0 || cp == 0xFEFF) return 1;
    if (cp >= 0x2000 && cp <= 0x200A) return 1;
    if (cp == 0x202F || cp == 0x205F || cp == 0x3000) return 1;
    return 0;
}

static int cp_is_alnum(uint32_t cp) {
    if (cp >= 0x80) return 1;
    return (cp >= '0' && cp <= '9') || (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z');
}

static uint32_t cp_ascii_lower(uint32_t cp) {
    if (cp >= 'A' && cp <= 'Z') return cp + 32;
    return cp;
}

/* Simple case folding (no decomposition): ASCII, ß/ẞ, Greek and Cyrillic. */
static int cp_casefold(uint32_t cp, uint32_t out[2]) {
    if (cp == 0x00DF || cp == 0x1E9E) { out[0] = 's'; out[1] = 's'; return 2; }
    if (cp >= 'A' && cp <= 'Z') { out[0] = cp + 32; return 1; }
    if (cp >= 0x0391 && cp <= 0x03AB && cp != 0x03A2) { out[0] = cp + 0x20; return 1; }
    if (cp == 0x03C2) { out[0] = 0x03C3; return 1; }
    if (cp >= 0x0410 && cp <= 0x042F) { out[0] = cp + 0x20; return 1; }
    if (cp >= 0x0400 && cp <= 0x040F) { out[0] = cp + 0x50; return 1; }
    out[0] = cp;
    return 1;
}

static void utf8_decode(const char *text, CpVec *out) {
    const unsigned char *p = (const unsigned char *)(text ? text : "");
    while (*p) {
        uint32_t cp;
        int extra;
        if (*p < 0x80) { cp = *p++; extra = 0; }
        else if ((*p & 0xE0) == 0xC0) { cp = *p++ & 0x1F; extra = 1; }
        else if ((*p & 0xF0) == 0xE0) { cp = *p++ & 0x0F; extra = 2; }
        else if ((*p & 0xF8) == 0xF0) { cp = *p++ & 0x07; extra = 3; }
        else { cp = 0xFFFD; p++; extra = 0; }
        int valid = 1;
        for (int i = 0; i < extra; i++) {
            if ((p[i] & 0xC0) != 0x80) { valid = 0; break; }
            cp = (cp << 6) | (uint32_t)(p[i] & 0x3F);
        }
        if (valid) p += extra;
        else cp = 0xFFFD;
        cpvec_push(out, cp);
    }
}

static char *cpvec_to_utf8(const CpVec *vec) {
    char *buf = NULL;
    size_t len = 0, cap = 0;
    for (size_t i = 0; i < vec->len; i++) {
        uint32_t cp = vec->items[i];
        char tmp[4];
        int n = 0;
        if (cp < 0x80) tmp[n++] = (char)cp;
        else if (cp < 0x800) { tmp[n++] = (char)(0xC0 | (cp >> 6)); tmp[n++] = (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) {
            tmp[n++] = (char)(0xE0 | (cp >> 12));
            tmp[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            tmp[n++] = (char)(0x80 | (cp & 0x3F));
        } else {
            tmp[n++] = (char)(0xF0 | (cp >> 18));
            tmp[n++] = (char)(0x80 | ((cp >> 12) & 0x3F));
            tmp[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            tmp[n++] = (char)(0x80 | (cp & 0x3F));
        }
        for (int k = 0; k < n; k++) {
            if (len + 1 >= cap) {
                size_t new_cap = cap ? cap * 2 : 64;
                char *grown = realloc(buf, new_cap);
                if (!grown) { free(buf); return NULL; }
                buf = grown; cap = new_cap;
            }
            buf[len++] = tmp[k];
        }
    }
    if (!buf) {
        buf = malloc(1);
        if (!buf) return NULL;
    }
    buf[len] = '\0';
    return buf;
}

static char *xstrdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *copy = malloc(n);
    if (copy) memcpy(copy, s, n);
    return copy;
}

/* ------------------------------------------------------------------ */
/* String sets                                                         */
/* ------------------------------------------------------------------ */

void dsscc_strset_init(DssccStrSet *set) {
    set->items = NULL;
    set->len = 0;
    set->cap = 0;
}

void dsscc_strset_free(DssccStrSet *set) {
    if (!set) return;
    for (size_t i = 0; i < set->len; i++) free(set->items[i]);
    free(set->items);
    set->items = NULL;
    set->len = set->cap = 0;
}

int dsscc_strset_contains(const DssccStrSet *set, const char *value) {
    if (!set || !value) return 0;
    for (size_t i = 0; i < set->len; i++) {
        if (strcmp(set->items[i], value) == 0) return 1;
    }
    return 0;
}

void dsscc_strset_add(DssccStrSet *set, const char *value) {
    if (!set || !value || dsscc_strset_contains(set, value)) return;
    if (set->len == set->cap) {
        size_t new_cap = set->cap ? set->cap * 2 : 8;
        char **grown = realloc(set->items, new_cap * sizeof(char *));
        if (!grown) return;
        set->items = grown;
        set->cap = new_cap;
    }
    set->items[set->len] = xstrdup(value);
    if (set->items[set->len]) set->len++;
}

size_t dsscc_strset_intersection_count(const DssccStrSet *a, const DssccStrSet *b) {
    size_t count = 0;
    if (!a || !b) return 0;
    for (size_t i = 0; i < a->len; i++) {
        if (dsscc_strset_contains(b, a->items[i])) count++;
    }
    return count;
}

int dsscc_strset_equal(const DssccStrSet *a, const DssccStrSet *b) {
    if (!a || !b) return 0;
    return a->len == b->len && dsscc_strset_intersection_count(a, b) == a->len;
}

int dsscc_strset_is_subset(const DssccStrSet *a, const DssccStrSet *b) {
    if (!a || !b) return 0;
    return dsscc_strset_intersection_count(a, b) == a->len;
}

int dsscc_strset_intersects(const DssccStrSet *a, const DssccStrSet *b) {
    return dsscc_strset_intersection_count(a, b) > 0;
}

/* ------------------------------------------------------------------ */
/* Static tag tables                                                   */
/* ------------------------------------------------------------------ */

static const char *const REGION_TAGS[] = {
    "usa", "us", "u", "europe", "e", "eu", "japan", "j", "world", "w",
    "australia", "australasia", "brazil", "canada", "china", "france",
    "germany", "hong kong", "italy", "korea", "netherlands", "spain",
    "sweden", "taiwan", "asia", "russia", "scandinavia", "united kingdom",
    "uk", "unknown", "international", "pal", "ntsc",
};
static const char *const LANGUAGE_TAGS[] = {
    "en", "ja", "fr", "de", "es", "it", "nl", "pt", "sv", "no", "da",
    "fi", "zh", "ko", "pl", "ru", "el", "he", "ar", "tr", "cs", "hu",
    "th", "vi", "id", "ms", "ca", "eu", "hr", "sk", "sl", "ro", "bg",
};
static const char *const STATUS_TAGS[] = {
    "beta", "proto", "prototype", "demo", "sample", "unl", "unlicensed",
    "alt", "virtual console", "not for resale", "nfr", "bios", "hack",
    "overdump", "bad dump", "rev a", "rev b", "rev c", "rev 0", "rev 1",
    "rev 2", "rev 3", "rev 4", "revision 1", "revision 2", "revision 3",
    "revision 4", "sgb enhanced", "gb compatible", "rumble version", "enhanced",
};
static const char *const SUPPORTED_EXTENSIONS[] = {
    ".gba", ".agb", ".bin", ".mb", ".gb", ".gbc", ".nes", ".sms",
    ".gg", ".sg", ".pce", ".ngp", ".ngc", ".ngpc", ".ws", ".wsc",
    ".rom", ".sv", ".z80", ".col", ".arc", ".sc", ".scv", ".a26",
    ".zip", ".7z", ".smc", ".sfc", ".n64", ".z64", ".v64",
    ".png", ".jpg", ".jpeg", ".bmp", ".webp", ".gif", ".tif", ".tiff", ".avif",
};
static const char *const STOPWORDS[] = {
    "the", "of", "a", "an", "and", "version", "edition",
};

static int str_in_table(const char *const *table, size_t count, const char *value) {
    for (size_t i = 0; i < count; i++) {
        if (strcmp(table[i], value) == 0) return 1;
    }
    return 0;
}
#define IN_TABLE(table, value) str_in_table((table), sizeof(table) / sizeof((table)[0]), (value))

/* Casefold + whitespace-collapse a codepoint slice into a UTF-8 string. */
static char *slice_folded_string(const uint32_t *cps, size_t len) {
    CpVec out = {0};
    int pending_space = 0;
    for (size_t i = 0; i < len; i++) {
        uint32_t cp = cps[i];
        if (cp_is_space(cp)) {
            if (out.len > 0) pending_space = 1;
            continue;
        }
        if (pending_space) { cpvec_push(&out, ' '); pending_space = 0; }
        uint32_t folded[2];
        int n = cp_casefold(cp, folded);
        for (int k = 0; k < n; k++) cpvec_push(&out, folded[k]);
    }
    char *result = cpvec_to_utf8(&out);
    cpvec_free(&out);
    return result;
}

static int all_comma_parts_in(const char *content, const char *const *a, size_t na,
                              const char *const *b, size_t nb) {
    /* content is whitespace-collapsed; split on commas, trim each part. */
    int parts = 0;
    const char *p = content;
    if (!*p) return 0;
    for (;;) {
        const char *comma = strchr(p, ',');
        size_t part_len = comma ? (size_t)(comma - p) : strlen(p);
        while (part_len > 0 && *p == ' ') { p++; part_len--; }
        while (part_len > 0 && p[part_len - 1] == ' ') part_len--;
        char *part = malloc(part_len + 1);
        if (!part) return 0;
        memcpy(part, p, part_len);
        part[part_len] = '\0';
        int ok = str_in_table(a, na, part) || (b && str_in_table(b, nb, part));
        free(part);
        if (!ok) return 0;
        parts++;
        if (!comma) break;
        p = comma + 1;
    }
    return parts > 1;
}

static int is_region_tag_content(const char *content) {
    if (IN_TABLE(REGION_TAGS, content)) return 1;
    return all_comma_parts_in(content, REGION_TAGS, sizeof(REGION_TAGS) / sizeof(REGION_TAGS[0]), NULL, 0);
}

static int is_version_tag_content(const char *content) {
    /* rev|revision + optional space + alnum run, full match. */
    const char *p = content;
    int is_rev = 0;
    if (strncmp(p, "revision", 8) == 0) { p += 8; is_rev = 1; }
    else if (strncmp(p, "rev", 3) == 0) { p += 3; is_rev = 1; }
    if (is_rev) {
        while (*p == ' ') p++;
        if (!*p) return 0;
        for (; *p; p++) {
            if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9'))) return 0;
        }
        return 1;
    }
    /* v|version + digits with [._-] separators. */
    if (strncmp(p, "version", 7) == 0) {
        p += 7;
    } else if (*p == 'v') {
        p++;
    } else {
        return 0;
    }
    while (*p == ' ') p++;
    int digits = 0;
    int last_was_digit_group = 0;
    for (; *p; p++) {
        if (*p >= '0' && *p <= '9') { digits = 1; last_was_digit_group = 1; }
        else if (*p == '.' || *p == '_' || *p == '-') {
            if (!last_was_digit_group) return 0;
            last_was_digit_group = 0;
        } else return 0;
    }
    return digits && last_was_digit_group;
}

static int is_status_variant_content(const char *content) {
    static const char *const words[] = {"beta", "proto", "prototype", "sample", "demo", "hack", "alt"};
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
        size_t wl = strlen(words[i]);
        if (strncmp(content, words[i], wl) != 0) continue;
        const char *p = content + wl;
        while (*p == ' ') p++;
        int ok = 1;
        for (; *p; p++) if (*p < '0' || *p > '9') ok = 0;
        if (ok) return 1;
    }
    return 0;
}

static int is_release_tag_content(const char *content) {
    if (IN_TABLE(REGION_TAGS, content) || IN_TABLE(STATUS_TAGS, content)) return 1;
    if (all_comma_parts_in(content, REGION_TAGS, sizeof(REGION_TAGS) / sizeof(REGION_TAGS[0]),
                           LANGUAGE_TAGS, sizeof(LANGUAGE_TAGS) / sizeof(LANGUAGE_TAGS[0]))) {
        return 1;
    }
    if (IN_TABLE(LANGUAGE_TAGS, content)) return 1;
    if (is_version_tag_content(content)) return 1;
    if (is_status_variant_content(content)) return 1;
    return 0;
}

/* Squashed (whitespace-free, casefolded) bracket content matches the
 * No-Intro dump-tag pattern: "!" | [abcfhmoprtux]\d* | t[+-][a-z]{2,3}(\d+(\.\d+)*)? */
static int is_bracket_tag(const uint32_t *cps, size_t len) {
    uint32_t folded[512];
    size_t n = 0;
    for (size_t i = 0; i < len; i++) {
        if (cp_is_space(cps[i])) continue;
        uint32_t f[2];
        int count = cp_casefold(cps[i], f);
        for (int k = 0; k < count; k++) {
            if (n < sizeof(folded) / sizeof(folded[0])) folded[n++] = f[k];
        }
    }
    if (n == 0) return 0;
    if (n == 1 && folded[0] == '!') return 1;
    if (folded[0] >= 0x80) return 0;
    char first = (char)folded[0];
    if (strchr("abcfhmoprtux", first)) {
        int all_digits = 1;
        for (size_t i = 1; i < n; i++) {
            if (folded[i] < '0' || folded[i] > '9') all_digits = 0;
        }
        if (all_digits) return 1;
        /* Fall through: "t+eng" style tags also start with a set letter. */
    }
    if (first == 't' && n >= 4 && (folded[1] == '+' || folded[1] == '-')) {
        size_t i = 2;
        size_t letters = 0;
        while (i < n && folded[i] >= 'a' && folded[i] <= 'z') { i++; letters++; }
        if (letters < 2 || letters > 3) return 0;
        if (i == n) return 1;
        /* Optional digits with dot separators. */
        int last_digit = 0;
        for (; i < n; i++) {
            if (folded[i] >= '0' && folded[i] <= '9') last_digit = 1;
            else if (folded[i] == '.') {
                if (!last_digit) return 0;
                last_digit = 0;
            } else return 0;
        }
        return last_digit;
    }
    return 0;
}

static void strip_bracket_tags(const CpVec *in, CpVec *out) {
    size_t i = 0;
    while (i < in->len) {
        if (in->items[i] != '[') {
            cpvec_push(out, in->items[i++]);
            continue;
        }
        size_t j = i + 1;
        while (j < in->len && in->items[j] != ']') j++;
        if (j >= in->len) {
            for (; i < in->len; i++) cpvec_push(out, in->items[i]);
            break;
        }
        if (is_bracket_tag(in->items + i + 1, j - (i + 1))) {
            while (out->len > 0 && cp_is_space(out->items[out->len - 1])) out->len--;
            cpvec_push(out, ' ');
        } else {
            for (size_t k = i; k <= j; k++) cpvec_push(out, in->items[k]);
        }
        i = j + 1;
    }
}

static void strip_paren_tags(const CpVec *in, CpVec *out, int preserve_regions) {
    size_t i = 0;
    while (i < in->len) {
        if (in->items[i] != '(') {
            cpvec_push(out, in->items[i++]);
            continue;
        }
        size_t j = i + 1;
        while (j < in->len && in->items[j] != ')' && in->items[j] != '(') j++;
        if (j >= in->len || in->items[j] != ')') {
            cpvec_push(out, in->items[i++]);
            continue;
        }
        char *content = slice_folded_string(in->items + i + 1, j - (i + 1));
        int region = content && is_region_tag_content(content);
        int release = !region && content && is_release_tag_content(content);
        free(content);
        if (region && preserve_regions) {
            for (size_t k = i; k <= j; k++) cpvec_push(out, in->items[k]);
        } else if (region || release) {
            cpvec_push(out, ' ');
        } else {
            for (size_t k = i; k <= j; k++) cpvec_push(out, in->items[k]);
        }
        i = j + 1;
    }
}

char *dsscc_strip_nointro_tags(const char *title, int preserve_regions) {
    const char *original = title ? title : "";
    CpVec input = {0}, after_brackets = {0}, after_parens = {0};
    utf8_decode(original, &input);
    strip_bracket_tags(&input, &after_brackets);
    strip_paren_tags(&after_brackets, &after_parens, preserve_regions);
    CpVec cleaned = {0};
    int pending_space = 0;
    for (size_t i = 0; i < after_parens.len; i++) {
        uint32_t cp = after_parens.items[i];
        if (cp == '_') cp = ' ';
        if (cp_is_space(cp)) {
            if (cleaned.len > 0) pending_space = 1;
            continue;
        }
        if (pending_space) { cpvec_push(&cleaned, ' '); pending_space = 0; }
        cpvec_push(&cleaned, cp);
    }
    while (cleaned.len > 0) {
        uint32_t last = cleaned.items[cleaned.len - 1];
        if (last == ' ' || last == '\t' || last == '-' || last == '_' || last == ',' || last == ';')
            cleaned.len--;
        else break;
    }
    char *result = cpvec_to_utf8(&cleaned);
    cpvec_free(&input);
    cpvec_free(&after_brackets);
    cpvec_free(&after_parens);
    cpvec_free(&cleaned);
    if (!result || result[0] == '\0') {
        free(result);
        /* Fall back to the whitespace-trimmed original. */
        CpVec orig = {0};
        utf8_decode(original, &orig);
        size_t start = 0, end = orig.len;
        while (start < end && cp_is_space(orig.items[start])) start++;
        while (end > start && cp_is_space(orig.items[end - 1])) end--;
        CpVec trimmed = {0};
        for (size_t i = start; i < end; i++) cpvec_push(&trimmed, orig.items[i]);
        result = cpvec_to_utf8(&trimmed);
        cpvec_free(&orig);
        cpvec_free(&trimmed);
    }
    return result ? result : xstrdup("");
}

/* ------------------------------------------------------------------ */
/* Title filename / clean_title                                        */
/* ------------------------------------------------------------------ */

char *dsscc_title_filename(const char *value);
static char *title_filename_str(const char *value) {
    const char *name = value ? value : "";
    for (const char *p = name; *p; p++) {
        if (*p == '/' || *p == '\\') name = p + 1;
    }
    const char *dot = NULL;
    for (const char *p = name; *p; p++) {
        if (*p == '.') dot = p;
    }
    if (!dot || dot == name || dot[1] == '\0') return xstrdup(name);
    char suffix[32];
    size_t slen = strlen(dot);
    if (slen >= sizeof(suffix)) return xstrdup(name);
    for (size_t i = 0; i < slen; i++) suffix[i] = (char)tolower((unsigned char)dot[i]);
    suffix[slen] = '\0';
    for (size_t i = 0; i < sizeof(SUPPORTED_EXTENSIONS) / sizeof(SUPPORTED_EXTENSIONS[0]); i++) {
        if (strcmp(suffix, SUPPORTED_EXTENSIONS[i]) == 0) {
            size_t keep = (size_t)(dot - name);
            char *result = malloc(keep + 1);
            if (!result) return NULL;
            memcpy(result, name, keep);
            result[keep] = '\0';
            return result;
        }
    }
    return xstrdup(name);
}

static int word_equals_ci(const uint32_t *cps, size_t start, const char *word) {
    size_t wl = strlen(word);
    for (size_t i = 0; i < wl; i++) {
        uint32_t folded[2];
        /* Compare per codepoint, ASCII words only. */
        (void)folded;
        char c = (char)cp_ascii_lower(cps[start + i]);
        if (c != word[i]) return 0;
    }
    return 1;
}

/* Tail after a variant keyword may contain only digits, single letters,
 * v<digits>, and version-ish words to end-of-string. */
static int variant_tail_allowed(const uint32_t *cps, size_t len, size_t pos) {
    static const char *const allowed_words[] = {
        "version", "rev", "beta", "proto", "prototype", "demo",
        "sample", "alpha", "hack", "fixed", "trashman",
    };
    size_t i = pos;
    while (i < len) {
        while (i < len && (cp_is_space(cps[i]) || cps[i] == '-' || cps[i] == '_' || cps[i] == '.')) i++;
        if (i >= len) return 1;
        if (!cp_is_alnum(cps[i])) return 0;
        size_t start = i;
        while (i < len && cp_is_alnum(cps[i])) i++;
        size_t token_len = i - start;
        /* Build a lowercase ASCII rendering for classification; non-ASCII
         * tokens are never variant tails. */
        char token[64];
        int ascii = token_len < sizeof(token);
        for (size_t k = 0; k < token_len && ascii; k++) {
            if (cps[start + k] >= 0x80) ascii = 0;
            else token[k] = (char)cp_ascii_lower(cps[start + k]);
        }
        if (!ascii) return 0;
        token[token_len] = '\0';
        int all_digits = 1;
        for (size_t k = 0; k < token_len; k++) {
            if (token[k] < '0' || token[k] > '9') all_digits = 0;
        }
        if (all_digits) continue;
        /* Single letter optionally followed by digits (also covers v<digits>). */
        if (token_len >= 1 && token[0] >= 'a' && token[0] <= 'z') {
            int rest_digits = 1;
            for (size_t k = 1; k < token_len; k++) {
                if (token[k] < '0' || token[k] > '9') rest_digits = 0;
            }
            if (rest_digits && token_len == 1) continue;
            /* v<digits> with more letters is not a tail token. */
            if (!(token_len > 1 && token[0] == 'v' && rest_digits)) {
                /* fall through to word check */
            } else {
                continue;
            }
        }
        int ok = 0;
        for (size_t w = 0; w < sizeof(allowed_words) / sizeof(allowed_words[0]); w++) {
            if (strcmp(token, allowed_words[w]) == 0) { ok = 1; break; }
        }
        if (!ok) return 0;
    }
    return 1;
}

char *dsscc_clean_title(const char *value) {
    char *named = title_filename_str(value ? value : "");
    if (!named) return NULL;
    char *stripped = dsscc_strip_nointro_tags(named, 0);
    free(named);
    if (!stripped) return NULL;
    CpVec cps = {0};
    utf8_decode(stripped, &cps);
    static const char *const keywords[] = {
        "prototype", "proto", "beta", "demo", "hack", "fixed", "trashman", "rev",
    };
    size_t cut = (size_t)-1;
    for (size_t i = 1; i < cps.len && cut == (size_t)-1; i++) {
        uint32_t prev = cps.items[i - 1];
        if (!(prev == ' ' || prev == '-' || prev == '_')) continue;
        for (size_t w = 0; w < sizeof(keywords) / sizeof(keywords[0]); w++) {
            size_t wl = strlen(keywords[w]);
            if (i + wl > cps.len) continue;
            if (!word_equals_ci(cps.items, i, keywords[w])) continue;
            size_t after = i + wl;
            if (after < cps.len && cp_is_alnum(cps.items[after])) continue;
            if (variant_tail_allowed(cps.items, cps.len, after)) {
                cut = i;
                break;
            }
        }
    }
    CpVec out = {0};
    size_t limit = (cut == (size_t)-1) ? cps.len : cut;
    for (size_t i = 0; i < limit; i++) {
        uint32_t cp = cps.items[i];
        if (cp == '_') cp = ' ';
        cpvec_push(&out, cp);
    }
    /* Collapse whitespace and strip " -_." from both ends. */
    CpVec collapsed = {0};
    int pending_space = 0;
    for (size_t i = 0; i < out.len; i++) {
        uint32_t cp = out.items[i];
        if (cp_is_space(cp)) {
            if (collapsed.len > 0) pending_space = 1;
            continue;
        }
        if (pending_space) { cpvec_push(&collapsed, ' '); pending_space = 0; }
        cpvec_push(&collapsed, cp);
    }
    while (collapsed.len > 0) {
        uint32_t last = collapsed.items[collapsed.len - 1];
        if (last == ' ' || last == '-' || last == '_' || last == '.') collapsed.len--;
        else break;
    }
    size_t start = 0;
    while (start < collapsed.len) {
        uint32_t first = collapsed.items[start];
        if (first == ' ' || first == '-' || first == '_' || first == '.') start++;
        else break;
    }
    CpVec trimmed = {0};
    for (size_t i = start; i < collapsed.len; i++) cpvec_push(&trimmed, collapsed.items[i]);
    char *result = cpvec_to_utf8(&trimmed);
    cpvec_free(&cps);
    cpvec_free(&out);
    cpvec_free(&collapsed);
    cpvec_free(&trimmed);
    free(stripped);
    return result ? result : xstrdup("");
}

/* ------------------------------------------------------------------ */
/* Match text / tokens                                                 */
/* ------------------------------------------------------------------ */

static const DssccDecomp *find_decomp(uint32_t cp) {
    size_t lo = 0, hi = sizeof(kUnicodeDecomp) / sizeof(kUnicodeDecomp[0]);
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (kUnicodeDecomp[mid].codepoint < cp) lo = mid + 1;
        else if (kUnicodeDecomp[mid].codepoint > cp) hi = mid;
        else return &kUnicodeDecomp[mid];
    }
    return NULL;
}

/* Python _title_match_text: clean_title, casefold, NFKD, strip combining
 * marks, then &/%/! word replacements. */
static void title_match_text(const char *value, CpVec *out) {
    char *cleaned = dsscc_clean_title(value ? value : "");
    CpVec input = {0};
    utf8_decode(cleaned ? cleaned : "", &input);
    free(cleaned);
    for (size_t i = 0; i < input.len; i++) {
        uint32_t cp = input.items[i];
        uint32_t seq[8];
        int seq_len = 0;
        const DssccDecomp *entry = find_decomp(cp);
        if (entry) {
            CpVec decoded = {0};
            utf8_decode(entry->replacement, &decoded);
            for (size_t k = 0; k < decoded.len && seq_len < 8; k++) seq[seq_len++] = decoded.items[k];
            cpvec_free(&decoded);
        } else {
            uint32_t folded[2];
            int count = cp_casefold(cp, folded);
            for (int k = 0; k < count; k++) seq[seq_len++] = folded[k];
        }
        for (int k = 0; k < seq_len; k++) {
            uint32_t c = seq[k];
            if (c == '&') {
                const char *word = "and";
                while (*word) cpvec_push(out, (uint32_t)*word++);
            } else if (c == '%') {
                const char *word = " percent ";
                while (*word) cpvec_push(out, (uint32_t)*word++);
            } else if (c == '!') {
                const char *word = " exclamation ";
                while (*word) cpvec_push(out, (uint32_t)*word++);
            } else {
                cpvec_push(out, c);
            }
        }
    }
    cpvec_free(&input);
}

char *dsscc_normalize_for_match(const char *value) {
    CpVec text = {0};
    title_match_text(value, &text);
    CpVec kept = {0};
    for (size_t i = 0; i < text.len; i++) {
        uint32_t cp = text.items[i];
        if (cp != '_' && cp_is_alnum(cp)) cpvec_push(&kept, cp);
    }
    /* token boundaries are already removed by keeping only alnum codepoints */
    char *result = cpvec_to_utf8(&kept);
    cpvec_free(&text);
    cpvec_free(&kept);
    return result ? result : xstrdup("");
}

char *dsscc_exact_index_key(const char *value) {
    char *normalized = dsscc_normalize_for_match(value ? value : "");
    if (normalized && normalized[0] != '\0') return normalized;
    free(normalized);
    char *named = title_filename_str(value ? value : "");
    if (!named) return xstrdup("");
    /* ASCII-lowercase the fallback key; non-ASCII passes through. */
    for (char *p = named; *p; p++) *p = (char)tolower((unsigned char)*p);
    return named;
}

static void tokens_from_match_text(const CpVec *text, DssccStrSet *out) {
    size_t i = 0;
    while (i < text->len) {
        while (i < text->len && !(text->items[i] != '_' && cp_is_alnum(text->items[i]))) i++;
        if (i >= text->len) break;
        CpVec token = {0};
        while (i < text->len && text->items[i] != '_' && cp_is_alnum(text->items[i])) {
            cpvec_push(&token, text->items[i++]);
        }
        char *word = cpvec_to_utf8(&token);
        if (word) {
            dsscc_strset_add(out, word);
            free(word);
        }
        cpvec_free(&token);
    }
}

void dsscc_tokens_for_match(const char *value, DssccStrSet *out) {
    CpVec text = {0};
    title_match_text(value, &text);
    tokens_from_match_text(&text, out);
    cpvec_free(&text);
}

void dsscc_content_tokens(const char *value, DssccStrSet *out) {
    DssccStrSet tokens;
    dsscc_strset_init(&tokens);
    dsscc_tokens_for_match(value, &tokens);
    for (size_t i = 0; i < tokens.len; i++) {
        if (!IN_TABLE(STOPWORDS, tokens.items[i])) dsscc_strset_add(out, tokens.items[i]);
    }
    dsscc_strset_free(&tokens);
}

/* Raw tokenization (no cleaning/NFKD): casefolded alnum runs. */
static void raw_tokens(const char *value, DssccStrSet *out) {
    CpVec input = {0};
    utf8_decode(value ? value : "", &input);
    size_t i = 0;
    while (i < input.len) {
        while (i < input.len && !(input.items[i] != '_' && cp_is_alnum(input.items[i]))) i++;
        if (i >= input.len) break;
        CpVec token = {0};
        while (i < input.len && input.items[i] != '_' && cp_is_alnum(input.items[i])) {
            uint32_t folded[2];
            int count = cp_casefold(input.items[i], folded);
            for (int k = 0; k < count; k++) cpvec_push(&token, folded[k]);
            i++;
        }
        char *word = cpvec_to_utf8(&token);
        if (word) {
            dsscc_strset_add(out, word);
            free(word);
        }
        cpvec_free(&token);
    }
    cpvec_free(&input);
}

static const char *region_alias_for(const char *token) {
    static const struct { const char *alias; const char *canonical; } map[] = {
        {"usa", "usa"}, {"us", "usa"}, {"europe", "europe"}, {"eu", "europe"},
        {"uk", "europe"}, {"japan", "japan"}, {"jp", "japan"},
        {"australia", "australia"}, {"france", "france"}, {"germany", "germany"},
        {"spain", "spain"}, {"italy", "italy"}, {"brazil", "brazil"},
        {"korea", "korea"}, {"canada", "canada"}, {"china", "china"},
        {"asia", "asia"}, {"world", "world"},
    };
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        if (strcmp(token, map[i].alias) == 0) return map[i].canonical;
    }
    return NULL;
}

void dsscc_region_tokens(const char *value, DssccStrSet *out) {
    DssccStrSet tokens;
    dsscc_strset_init(&tokens);
    raw_tokens(value, &tokens);
    for (size_t i = 0; i < tokens.len; i++) {
        const char *canonical = region_alias_for(tokens.items[i]);
        if (canonical) dsscc_strset_add(out, canonical);
    }
    dsscc_strset_free(&tokens);
    if (dsscc_strset_contains(out, "world")) {
        dsscc_strset_add(out, "usa");
        dsscc_strset_add(out, "europe");
        dsscc_strset_add(out, "japan");
    }
}

void dsscc_title_regions(const char *title, DssccStrSet *out) {
    const char *value = title ? title : "";
    DssccStrSet tokens;
    dsscc_strset_init(&tokens);
    raw_tokens(value, &tokens);
    /* Tagged (parenthesized/bracketed) tokens only for abbreviations. */
    DssccStrSet tagged;
    dsscc_strset_init(&tagged);
    {
        CpVec input = {0};
        utf8_decode(value, &input);
        size_t i = 0;
        while (i < input.len) {
            if (input.items[i] != '(' && input.items[i] != '[') { i++; continue; }
            uint32_t close = input.items[i] == '(' ? ')' : ']';
            size_t j = i + 1;
            CpVec slice = {0};
            while (j < input.len && input.items[j] != close) {
                cpvec_push(&slice, input.items[j++]);
            }
            char *slice_text = cpvec_to_utf8(&slice);
            if (slice_text) {
                DssccStrSet slice_tokens;
                dsscc_strset_init(&slice_tokens);
                raw_tokens(slice_text, &slice_tokens);
                for (size_t k = 0; k < slice_tokens.len; k++) {
                    dsscc_strset_add(&tagged, slice_tokens.items[k]);
                }
                dsscc_strset_free(&slice_tokens);
                free(slice_text);
            }
            cpvec_free(&slice);
            i = (j < input.len) ? j + 1 : j;
        }
        cpvec_free(&input);
    }
    if (dsscc_strset_contains(&tokens, "usa") || dsscc_strset_contains(&tagged, "us")) {
        dsscc_strset_add(out, "USA");
    }
    if (dsscc_strset_contains(&tokens, "europe") ||
        dsscc_strset_contains(&tagged, "eu") || dsscc_strset_contains(&tagged, "uk")) {
        dsscc_strset_add(out, "Europe");
    }
    if (dsscc_strset_contains(&tokens, "japan") || dsscc_strset_contains(&tagged, "jp")) {
        dsscc_strset_add(out, "Japan");
    }
    static const char *const other_markers[] = {
        "australia", "china", "korea", "asia", "taiwan",
    };
    int other = 0;
    for (size_t i = 0; i < sizeof(other_markers) / sizeof(other_markers[0]); i++) {
        if (dsscc_strset_contains(&tokens, other_markers[i])) other = 1;
    }
    if (dsscc_strset_contains(&tokens, "hong") && dsscc_strset_contains(&tokens, "kong")) other = 1;
    if (dsscc_strset_contains(&tagged, "world")) other = 1;
    if (other) dsscc_strset_add(out, "Other");
    dsscc_strset_free(&tokens);
    dsscc_strset_free(&tagged);
    if (out->len == 0) dsscc_strset_add(out, "Other");
}

void dsscc_explicit_title_regions(const char *title, DssccStrSet *out) {
    /* Mirrors the Python gate: a region word immediately after '(' inside a
     * parenthetical tag. */
    static const char *const markers[] = {
        "usa", "us", "europe", "eu", "japan", "jp", "world", "australia",
        "asia", "brazil", "canada", "china", "korea", "taiwan", "france",
        "germany", "italy", "spain",
    };
    const char *value = title ? title : "";
    int found = 0;
    for (const char *p = value; *p && !found; p++) {
        if (*p != '(') continue;
        const char *q = p + 1;
        for (size_t i = 0; i < sizeof(markers) / sizeof(markers[0]); i++) {
            size_t wl = strlen(markers[i]);
            int match = 1;
            for (size_t k = 0; k < wl; k++) {
                if (tolower((unsigned char)q[k]) != markers[i][k]) { match = 0; break; }
            }
            if (match) {
                unsigned char after = (unsigned char)q[wl];
                if (!((after >= 'a' && after <= 'z') || (after >= '0' && after <= '9'))) {
                    found = 1;
                    break;
                }
            }
        }
    }
    if (found) dsscc_title_regions(title, out);
}

char *dsscc_title_filename(const char *value) {
    return title_filename_str(value ? value : "");
}

/* ------------------------------------------------------------------ */
/* Compatibility / scoring                                             */
/* ------------------------------------------------------------------ */

typedef struct {
    char *normalized;
    DssccStrSet tokens;
    DssccStrSet content;
    DssccStrSet regions;
} QueryStats;

static void query_stats_init(QueryStats *stats, const char *value) {
    stats->normalized = dsscc_normalize_for_match(value);
    dsscc_strset_init(&stats->tokens);
    dsscc_strset_init(&stats->content);
    dsscc_strset_init(&stats->regions);
    dsscc_tokens_for_match(value, &stats->tokens);
    for (size_t i = 0; i < stats->tokens.len; i++) {
        if (!IN_TABLE(STOPWORDS, stats->tokens.items[i])) {
            dsscc_strset_add(&stats->content, stats->tokens.items[i]);
        }
    }
    dsscc_region_tokens(value, &stats->regions);
}

static void query_stats_free(QueryStats *stats) {
    free(stats->normalized);
    dsscc_strset_free(&stats->tokens);
    dsscc_strset_free(&stats->content);
    dsscc_strset_free(&stats->regions);
}

static int compatible_from_stats(const DssccStrSet *query_content,
                                 const DssccStrSet *cand_content,
                                 const char *query_normalized,
                                 const char *cand_normalized) {
    if (!query_content || !cand_content || query_content->len == 0 || cand_content->len == 0) return 0;
    if (dsscc_strset_equal(query_content, cand_content)) return 1;
    if (query_normalized && cand_normalized && query_normalized[0] &&
        strcmp(query_normalized, cand_normalized) == 0) {
        return 1;
    }
    if (query_normalized && cand_normalized && query_normalized[0] &&
        strncmp(cand_normalized, query_normalized, strlen(query_normalized)) == 0) {
        const char *suffix = cand_normalized + strlen(query_normalized);
        /* Tokenize the suffix (normalized text has no separators, so this
         * approximates the Python glued-token behaviour). */
        DssccStrSet suffix_tokens;
        dsscc_strset_init(&suffix_tokens);
        raw_tokens(suffix, &suffix_tokens);
        int ok = suffix_tokens.len > 0;
        for (size_t i = 0; i < suffix_tokens.len && ok; i++) {
            if (!IN_TABLE(STOPWORDS, suffix_tokens.items[i])) ok = 0;
        }
        dsscc_strset_free(&suffix_tokens);
        return ok;
    }
    return 0;
}

static double score_from_stats(const QueryStats *query, const DssccNameEntry *cand) {
    size_t overlap = dsscc_strset_intersection_count(&query->tokens, &cand->tokens);
    if (query->tokens.len == 0 || cand->tokens.len == 0 || overlap == 0) return 0.0;
    double score = ((double)overlap / (double)query->tokens.len) * 3.0 +
                   ((double)overlap / (double)cand->tokens.len);
    if (query->regions.len > 0 && cand->regions.len > 0) {
        if (dsscc_strset_intersects(&query->regions, &cand->regions)) score += 0.6;
        else score -= 0.2;
    }
    if (query->normalized && query->normalized[0] && cand->normalized &&
        strstr(cand->normalized, query->normalized)) {
        score += 0.5;
    }
    if (dsscc_strset_is_subset(&cand->tokens, &query->tokens)) score += 0.25;
    return score;
}

int dsscc_title_search_compatible(const char *query, const char *candidate) {
    QueryStats qs, cs;
    query_stats_init(&qs, query);
    query_stats_init(&cs, candidate);
    int result = compatible_from_stats(&qs.content, &cs.content, qs.normalized, cs.normalized);
    query_stats_free(&qs);
    query_stats_free(&cs);
    return result;
}

double dsscc_title_match_score(const char *query, const char *candidate) {
    QueryStats qs, cs;
    query_stats_init(&qs, query);
    query_stats_init(&cs, candidate);
    DssccNameEntry entry;
    entry.normalized = cs.normalized;
    entry.name = NULL;
    entry.tokens = cs.tokens;
    entry.content = cs.content;
    entry.regions = cs.regions;
    double score = score_from_stats(&qs, &entry);
    query_stats_free(&qs);
    query_stats_free(&cs);
    return score;
}

int dsscc_regions_conflict(const char *query, const char *candidate) {
    DssccStrSet a, b;
    dsscc_strset_init(&a);
    dsscc_strset_init(&b);
    dsscc_region_tokens(query, &a);
    dsscc_region_tokens(candidate, &b);
    int result = a.len > 0 && b.len > 0 && !dsscc_strset_intersects(&a, &b);
    dsscc_strset_free(&a);
    dsscc_strset_free(&b);
    return result;
}

/* ------------------------------------------------------------------ */
/* Variant rank                                                        */
/* ------------------------------------------------------------------ */

static int token_starts_with_number(const char *token) {
    return token && token[0] >= '0' && token[0] <= '9';
}

static int token_is(const DssccStrSet *tokens, size_t index, const char *word) {
    return index < tokens->len && strcmp(tokens->items[index], word) == 0;
}

int dsscc_variant_rank(const char *title) {
    /* Hash-match label outranks everything. */
    {
        DssccStrSet tokens;
        dsscc_strset_init(&tokens);
        raw_tokens(title, &tokens);
        for (size_t i = 0; i + 2 < tokens.len; i++) {
            if (strcmp(tokens.items[i], "rom") == 0 &&
                strcmp(tokens.items[i + 2], "match") == 0 &&
                (strcmp(tokens.items[i + 1], "crc") == 0 ||
                 strcmp(tokens.items[i + 1], "md5") == 0 ||
                 strcmp(tokens.items[i + 1], "sha1") == 0 ||
                 strcmp(tokens.items[i + 1], "hash") == 0)) {
                dsscc_strset_free(&tokens);
                return -100;
            }
            if (i + 3 < tokens.len && strcmp(tokens.items[i], "rom") == 0 &&
                strcmp(tokens.items[i + 1], "sha") == 0 &&
                strcmp(tokens.items[i + 2], "1") == 0 &&
                strcmp(tokens.items[i + 3], "match") == 0) {
                dsscc_strset_free(&tokens);
                return -100;
            }
        }
        dsscc_strset_free(&tokens);
    }
    DssccStrSet tokens;
    dsscc_strset_init(&tokens);
    raw_tokens(title, &tokens);
    int rank = 0;
    for (size_t i = 0; i < tokens.len; i++) {
        const char *t = tokens.items[i];
        if (strcmp(t, "virtualconsole") == 0) rank += 2;
        if (strcmp(t, "virtual") == 0 && token_is(&tokens, i + 1, "console")) rank += 2;
        if (strcmp(t, "alt") == 0 || strcmp(t, "alternate") == 0 || strcmp(t, "alternative") == 0) rank += 4;
        if ((strcmp(t, "rev") == 0 || strcmp(t, "revision") == 0) &&
            i + 1 < tokens.len && token_starts_with_number(tokens.items[i + 1])) {
            rank += 2;
        }
        if ((strncmp(t, "rev", 3) == 0 && token_starts_with_number(t + 3)) ||
            (strncmp(t, "revision", 8) == 0 && token_starts_with_number(t + 8))) {
            rank += 2;
        }
    }
    static const char *const dev_words[] = {
        "alpha", "beta", "proto", "prototype", "demo", "sample",
        "preview", "unreleased", "wip", "development",
    };
    int development = 0;
    for (size_t i = 0; i < tokens.len; i++) {
        const char *t = tokens.items[i];
        for (size_t w = 0; w < sizeof(dev_words) / sizeof(dev_words[0]); w++) {
            if (strcmp(t, dev_words[w]) == 0) development = 1;
        }
        if ((strcmp(t, "internal") == 0 || strcmp(t, "debug") == 0) &&
            (token_is(&tokens, i + 1, "build") || token_is(&tokens, i + 1, "version") ||
             token_is(&tokens, i + 1, "demo"))) {
            development = 1;
        }
        if (strcmp(t, "test") == 0 &&
            (token_is(&tokens, i + 1, "build") || token_is(&tokens, i + 1, "version") ||
             token_is(&tokens, i + 1, "rom"))) {
            development = 1;
        }
        if (strcmp(t, "dev") == 0 && token_is(&tokens, i + 1, "build")) development = 1;
        if (strcmp(t, "pre") == 0 && token_is(&tokens, i + 1, "release")) development = 1;
        if (strcmp(t, "work") == 0 && token_is(&tokens, i + 1, "in") &&
            token_is(&tokens, i + 2, "progress")) {
            development = 1;
        }
    }
    static const char *const mod_words[] = {
        "hack", "hacked", "hacking", "mod", "modded", "modification",
        "randomizer", "randomiser", "translation", "translated", "bootleg",
        "pirate", "trainer", "patched", "redux", "remix", "homebrew",
        "cheat", "cheated", "repack", "repacked", "romhack",
    };
    int modified = 0;
    for (size_t i = 0; i < tokens.len; i++) {
        const char *t = tokens.items[i];
        for (size_t w = 0; w < sizeof(mod_words) / sizeof(mod_words[0]); w++) {
            if (strcmp(t, mod_words[w]) == 0) modified = 1;
        }
        if (strcmp(t, "rom") == 0 && token_is(&tokens, i + 1, "hack")) modified = 1;
        if (strcmp(t, "fan") == 0 && token_is(&tokens, i + 1, "translation")) modified = 1;
    }
    if (development) rank += 5;
    dsscc_strset_free(&tokens);
    /* Bracket dump tags: [h0], [b], [t+eng] etc. on the raw title. */
    int dump_found = 0;
    {
        const char *value = title ? title : "";
        for (const char *p = value; *p; p++) {
            if (*p != '[') continue;
            const char *close = strchr(p, ']');
            if (!close) break;
            /* Squash whitespace + lowercase the bracket content. */
            char squashed[64];
            size_t n = 0;
            for (const char *q = p + 1; q < close && n < sizeof(squashed) - 1; q++) {
                unsigned char c = (unsigned char)*q;
                if (c == ' ' || c == '\t') continue;
                squashed[n++] = (char)tolower(c);
            }
            squashed[n] = '\0';
            int is_dump = 0;
            if (n > 0 && (squashed[0] == 'h' || squashed[0] == 'b')) {
                is_dump = 1;
                for (size_t k = 1; k < n; k++) if (squashed[k] < '0' || squashed[k] > '9') is_dump = 0;
            } else if (n > 0 && squashed[0] == 't') {
                size_t k = 1;
                if (k < n && squashed[k] >= '0' && squashed[k] <= '9') k++;
                if (!is_dump && k < n && (squashed[k] == '+' || squashed[k] == '-')) {
                    k++;
                    size_t letters = 0;
                    while (k < n && squashed[k] >= 'a' && squashed[k] <= 'z') { k++; letters++; }
                    is_dump = letters >= 2 && letters <= 5 && k == n;
                } else if (k == n) {
                    is_dump = 1;
                }
            }
            if (is_dump) dump_found = 1;
            p = close;
        }
    }
    if (modified || dump_found) rank += 6;
    return rank;
}

/* ------------------------------------------------------------------ */
/* Precomputed name index / find_boxart_name                           */
/* ------------------------------------------------------------------ */

DssccNameEntry *dsscc_precompute_name_index(const char *const *names, size_t count) {
    DssccNameEntry *entries = calloc(count ? count : 1, sizeof(DssccNameEntry));
    if (!entries) return NULL;
    for (size_t i = 0; i < count; i++) {
        QueryStats stats;
        query_stats_init(&stats, names[i]);
        entries[i].normalized = stats.normalized;
        entries[i].name = names[i];
        entries[i].tokens = stats.tokens;
        entries[i].content = stats.content;
        entries[i].regions = stats.regions;
    }
    return entries;
}

void dsscc_free_name_index(DssccNameEntry *entries, size_t count) {
    if (!entries) return;
    for (size_t i = 0; i < count; i++) {
        free(entries[i].normalized);
        dsscc_strset_free(&entries[i].tokens);
        dsscc_strset_free(&entries[i].content);
        dsscc_strset_free(&entries[i].regions);
    }
    free(entries);
}

static const char *choose_exact_candidate(const char *raw_query,
                                            const DssccNameEntry *const *cands,
                                            size_t count) {
    DssccStrSet query_regions;
    dsscc_strset_init(&query_regions);
    dsscc_region_tokens(raw_query, &query_regions);
    const char *best = NULL;
    int best_penalty = 100;
    for (size_t i = 0; i < count; i++) {
        int penalty = 0;
        if (query_regions.len > 0 && cands[i]->regions.len > 0) {
            penalty = dsscc_strset_intersects(&query_regions, &cands[i]->regions) ? 0 : 2;
        } else if (query_regions.len > 0) {
            penalty = 1;
        }
        if (penalty < best_penalty) {
            best_penalty = penalty;
            best = cands[i]->name;
        }
    }
    dsscc_strset_free(&query_regions);
    return best;
}

const char *dsscc_find_boxart_name(const char *path_name, const char *title,
                                   const DssccNameEntry *entries, size_t count) {
    const char *queries[2] = {path_name, title};
    for (int qi = 0; qi < 2; qi++) {
        char *query_norm = dsscc_normalize_for_match(queries[qi] ? queries[qi] : "");
        if (!query_norm || query_norm[0] == '\0') { free(query_norm); continue; }
        const DssccNameEntry **exact = NULL;
        size_t exact_len = 0, exact_cap = 0;
        for (size_t i = 0; i < count; i++) {
            if (entries[i].normalized && strcmp(entries[i].normalized, query_norm) == 0) {
                if (exact_len == exact_cap) {
                    exact_cap = exact_cap ? exact_cap * 2 : 8;
                    exact = realloc(exact, exact_cap * sizeof(*exact));
                    if (!exact) { free(query_norm); return NULL; }
                }
                exact[exact_len++] = &entries[i];
            }
        }
        free(query_norm);
        if (exact_len > 0) {
            const char *result = choose_exact_candidate(queries[qi], exact, exact_len);
            free(exact);
            return result;
        }
        free(exact);
    }
    double best_score = 0.0;
    const char *best_name = NULL;
    for (int qi = 0; qi < 2; qi++) {
        QueryStats query;
        query_stats_init(&query, queries[qi] ? queries[qi] : "");
        if (query.tokens.len == 0) {
            query_stats_free(&query);
            continue;
        }
        for (size_t i = 0; i < count; i++) {
            if (!compatible_from_stats(&query.content, &entries[i].content,
                                       query.normalized, entries[i].normalized)) {
                continue;
            }
            if (query.regions.len > 0 && entries[i].regions.len > 0 &&
                !dsscc_strset_intersects(&query.regions, &entries[i].regions)) {
                continue;
            }
            double score = score_from_stats(&query, &entries[i]);
            if (score > best_score) {
                best_score = score;
                best_name = entries[i].name;
            }
        }
        query_stats_free(&query);
    }
    return best_score >= 2.2 ? best_name : NULL;
}
