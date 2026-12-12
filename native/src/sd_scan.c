#include "dsscc/sd_scan.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#ifdef _WIN32
#include <direct.h>
#include <process.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

/* CRT rename may refuse to replace an existing destination on Windows. */
static int replace_file_atomic(const char *from, const char *to) {
#ifdef _WIN32
    return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ? 0 : -1;
#else
    return rename(from, to);
#endif
}

#include "dsscc/hash.h"
#include "dsscc/local_pack.h"
#include "fs_walk.h"

static char *xstrdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char *copy = malloc(n);
    if (copy) memcpy(copy, s, n);
    return copy;
}

static int ascii_ieq(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++; b++;
    }
    return *a == *b;
}

static int ci_cmp(const char *a, const char *b) {
    while (*a && *b) {
        int ca = tolower((unsigned char)*a);
        int cb = tolower((unsigned char)*b);
        if (ca != cb) return ca - cb;
        a++; b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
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
        sb->buf = grown; sb->cap = new_cap;
    }
    sb->buf[sb->len++] = c;
    sb->buf[sb->len] = '\0';
    return 0;
}

static int sb_puts(StrBuf *sb, const char *s) {
    for (; *s; s++) if (sb_putc(sb, *s) != 0) return -1;
    return 0;
}

static int sb_putn(StrBuf *sb, const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) if (sb_putc(sb, s[i]) != 0) return -1;
    return 0;
}

static void sb_free(StrBuf *sb) {
    free(sb->buf);
    sb->buf = NULL; sb->len = sb->cap = 0;
}

static void report_progress(const DssccSdScanOptions *options, const char *heading,
                            long current, long total, const char *detail) {
    if (options->progress) {
        options->progress(options->progress_ctx, heading, current, total, detail ? detail : "");
    }
}

static int scan_cancelled(const DssccSdScanOptions *options) {
    return options->cancel_flag && *options->cancel_flag;
}

/* ------------------------------------------------------------------ */
/* Custom art name validation (port of validate_custom_art_name)       */
/* ------------------------------------------------------------------ */

char *dsscc_validate_custom_art_name(const char *value) {
    const char *text = value ? value : "";
    while (*text == ' ' || *text == '\t') text++;
    size_t len = strlen(text);
    while (len > 0 && (text[len - 1] == ' ' || text[len - 1] == '\t')) len--;
    char *name = malloc(len + 1);
    if (!name) return NULL;
    memcpy(name, text, len);
    name[len] = '\0';
    /* Strip a trailing .bmp (case-insensitive). */
    if (len >= 4 && ascii_ieq(name + len - 4, ".bmp")) {
        name[len - 4] = '\0';
        len -= 4;
        while (len > 0 && (name[len - 1] == ' ' || name[len - 1] == '\t')) name[--len] = '\0';
    }
    if (len == 0) { free(name); return NULL; }
    for (size_t i = 0; i < len; i++) {
        if (strchr("<>:\"/\\|?*", name[i])) { free(name); return NULL; }
    }
    /* Windows device names. */
    {
        char base[64];
        size_t base_len = 0;
        for (size_t i = 0; i < len && name[i] != '.'; i++) {
            if (base_len < sizeof(base) - 1) base[base_len++] = (char)tolower((unsigned char)name[i]);
        }
        while (base_len > 0 && (base[base_len - 1] == ' ' || base[base_len - 1] == '.')) base_len--;
        base[base_len] = '\0';
        static const char *const devices[] = {"con", "prn", "aux", "nul", "conin$", "conout$"};
        int bad = 0;
        for (size_t i = 0; i < sizeof(devices) / sizeof(devices[0]); i++) {
            if (strcmp(base, devices[i]) == 0) bad = 1;
        }
        if ((strncmp(base, "com", 3) == 0 || strncmp(base, "lpt", 3) == 0) && base_len == 4) {
            char c = base[3];
            if ((c >= '1' && c <= '9')) bad = 1;
        }
        if (bad) { free(name); return NULL; }
    }
    /* Length in codepoints (UTF-8 lead bytes). */
    size_t codepoints = 0;
    for (size_t i = 0; i < len; i++) {
        if (((unsigned char)name[i] & 0xC0) != 0x80) codepoints++;
    }
    if (codepoints > 96) { free(name); return NULL; }
    return name;
}

/* ------------------------------------------------------------------ */
/* Path helpers                                                        */
/* ------------------------------------------------------------------ */

static const char *path_base(const char *path) {
    const char *slash = strrchr(path, '/');
    const char *bslash = strrchr(path, '\\');
    if (bslash && (!slash || bslash > slash)) slash = bslash;
    return slash ? slash + 1 : path;
}

static char *join2(const char *a, const char *b) {
    size_t la = strlen(a), lb = strlen(b);
    int slash = la == 0 || (a[la - 1] != '/' && a[la - 1] != '\\');
    char *out = malloc(la + lb + 2);
    if (!out) return NULL;
    memcpy(out, a, la);
    size_t pos = la;
    if (slash) out[pos++] = '/';
    memcpy(out + pos, b, lb + 1);
    return out;
}

/* Stem of a path's basename (final extension removed). */
static char *path_stem(const char *path) {
    const char *base = path_base(path);
    const char *dot = strrchr(base, '.');
    if (!dot || dot == base) return xstrdup(base);
    size_t len = (size_t)(dot - base);
    char *stem = malloc(len + 1);
    if (!stem) return NULL;
    memcpy(stem, base, len);
    stem[len] = '\0';
    return stem;
}

static void size_dimensions(const char *size_name, long *width, long *height, const char **folder) {
    if (size_name && strcmp(size_name, "120x80") == 0) {
        *width = 120; *height = 80; *folder = "IMGS";
    } else {
        *width = 80; *height = 80; *folder = "IMGS2";
    }
}

/* One of the '/'-separated halves of a (possibly combined) system name. */
static int system_folder_match(const char *system_name, const char *folder) {
    const char *p = system_name;
    while (p) {
        const char *slash = strchr(p, '/');
        size_t len = slash ? (size_t)(slash - p) : strlen(p);
        while (len > 0 && *p == ' ') { p++; len--; }
        while (len > 0 && p[len - 1] == ' ') len--;
        if (len > 0 && strlen(folder) == len) {
            int equal = 1;
            for (size_t i = 0; i < len; i++) {
                if (tolower((unsigned char)p[i]) != tolower((unsigned char)folder[i])) equal = 0;
            }
            if (equal) return 1;
        }
        p = slash ? slash + 1 : NULL;
    }
    return 0;
}

static char *relative_from_root(const char *root, const char *path, const char *system) {
    size_t root_len = strlen(root);
    while (root_len > 1 && (root[root_len - 1] == '/' || root[root_len - 1] == '\\')) root_len--;
    const char *rel = path;
    if (strncmp(path, root, root_len) == 0) {
        rel = path + root_len;
        while (*rel == '/' || *rel == '\\') rel++;
    }
    /* If the scan root itself is the system folder, keep its name as the
     * first component (mirrored browser paths start with the console). */
    const char *root_base = path_base(root);
    /* path_base on a trailing-slash root returns "" — handled by root_len
     * trimming above for the prefix; recompute base from the trimmed root. */
    char *root_trimmed = malloc(root_len + 1);
    if (!root_trimmed) return NULL;
    memcpy(root_trimmed, root, root_len);
    root_trimmed[root_len] = '\0';
    root_base = path_base(root_trimmed);
    int prepend = 0;
    if (system && system[0] && root_base[0] &&
        system_folder_match(system, root_base)) {
        /* First relative component must differ from the root base. */
        size_t first_len = 0;
        while (rel[first_len] && rel[first_len] != '/' && rel[first_len] != '\\') first_len++;
        if (!(first_len == strlen(root_base) && ci_cmp(rel, root_base) == 0 &&
              (rel[first_len] == '\0' || rel[first_len] == '/' || rel[first_len] == '\\'))) {
            /* ci_cmp compares whole strings; check component equality instead */
            int same = first_len == strlen(root_base);
            if (same) {
                for (size_t i = 0; i < first_len; i++) {
                    if (tolower((unsigned char)rel[i]) != tolower((unsigned char)root_base[i])) same = 0;
                }
            }
            prepend = !same;
        }
    }
    StrBuf sb = {0};
    if (prepend) {
        sb_puts(&sb, root_base);
        sb_putc(&sb, '/');
    }
    sb_puts(&sb, rel);
    free(root_trimmed);
    if (!sb.buf) return xstrdup("");
    for (char *p = sb.buf; *p; p++) if (*p == '\\') *p = '/';
    return sb.buf;
}

/* ------------------------------------------------------------------ */
/* Image file validation + cache writes                                */
/* ------------------------------------------------------------------ */

static int validate_bytes(const DssccSdScanOptions *options, const uint8_t *data, size_t len) {
    DssccProviders *providers = options->providers;
    if (providers->transport.validate_image) {
        return providers->transport.validate_image(providers->transport.ctx, data, len);
    }
    return dsscc_image_bytes_valid_core(data, len);
}

static int read_valid_image_file(const DssccSdScanOptions *options, const char *path,
                                 uint8_t **out, size_t *out_len) {
    FILE *file = fopen(path, "rb");
    if (!file) return -1;
    StrBuf sb = {0};
    uint8_t chunk[65536];
    size_t read;
    int too_big = 0;
    while ((read = fread(chunk, 1, sizeof(chunk), file)) > 0) {
        if (sb.len + read > 25 * 1024 * 1024) { too_big = 1; break; }
        if (sb.len + read + 1 >= sb.cap) {
            size_t new_cap = sb.cap ? sb.cap * 2 : 65536;
            while (new_cap < sb.len + read + 1) new_cap *= 2;
            char *grown = realloc(sb.buf, new_cap);
            if (!grown) { fclose(file); sb_free(&sb); return -1; }
            sb.buf = grown; sb.cap = new_cap;
        }
        memcpy(sb.buf + sb.len, chunk, read);
        sb.len += read;
    }
    int had_error = ferror(file);
    fclose(file);
    if (too_big || had_error) { sb_free(&sb); return -1; }
    if (!validate_bytes(options, (const uint8_t *)(sb.buf ? sb.buf : ""), sb.len)) {
        sb_free(&sb);
        return -1;
    }
    *out = (uint8_t *)(sb.buf ? sb.buf : xstrdup(""));
    *out_len = sb.len;
    return 0;
}

static unsigned long temp_counter = 0;

static int mkdir_one(const char *path) {
#ifdef _WIN32
    return _mkdir(path);
#else
    return mkdir(path, 0777);
#endif
}

static int write_bytes_atomic(const char *path, const uint8_t *data, size_t len) {
    /* Ensure parent directory exists (single level + grandparents best-effort
     * handled by mkdir -p equivalent walk). */
    {
        char parent[1024];
        snprintf(parent, sizeof(parent), "%s", path);
        char *slash = strrchr(parent, '/');
        char *bslash = strrchr(parent, '\\');
        if (bslash && (!slash || bslash > slash)) slash = bslash;
        if (slash) {
            *slash = '\0';
            /* mkdir -p */
            for (char *p = parent + 1; *p; p++) {
                if (*p == '/' || *p == '\\') {
                    *p = '\0';
                    mkdir_one(parent);
                    *p = '/';
                }
            }
            mkdir_one(parent);
        }
    }
    char temp_path[1024];
    long pid = 0;
#ifdef _WIN32
    pid = (long)_getpid();
#else
    pid = (long)getpid();
#endif
    int written = snprintf(temp_path, sizeof(temp_path), "%s.tmp%ld.%ld.%lu",
                           path, (long)time(NULL), pid, temp_counter++);
    if (written < 0 || (size_t)written >= sizeof(temp_path)) return -1;
    FILE *file = fopen(temp_path, "wb");
    if (!file) return -1;
    int ok = len == 0 || fwrite(data, 1, len, file) == len;
    if (fclose(file) != 0) ok = 0;
    if (!ok) { remove(temp_path); return -1; }
    if (replace_file_atomic(temp_path, path) != 0) { remove(temp_path); return -1; }
    return 0;
}

/* Writes image bytes to the cache (unless a valid file is already there and
 * overwrite is false) and returns the bytes to use (malloc'd copy). */
static int scan_file_valid(const DssccSdScanOptions *options, const char *path) {
    uint8_t *data = NULL;
    size_t len = 0;
    if (read_valid_image_file(options, path, &data, &len) != 0) return 0;
    free(data);
    return 1;
}

static int cache_image_bytes(const DssccSdScanOptions *options, const char *cache_path,
                             const uint8_t *data, size_t len, int overwrite,
                             uint8_t **out, size_t *out_len) {
    if (!validate_bytes(options, data, len)) return -1;
    if (!overwrite && scan_file_valid(options, cache_path)) {
        return read_valid_image_file(options, cache_path, out, out_len);
    }
    if (write_bytes_atomic(cache_path, data, len) != 0) return -1;
    uint8_t *copy = malloc(len ? len : 1);
    if (!copy) return -1;
    memcpy(copy, data, len);
    *out = copy;
    *out_len = len;
    return 0;
}

static char *sha256_prefix32(const char *identity, size_t identity_len) {
    char hex[65];
    dsscc_sha256_hex((const uint8_t *)identity, identity_len, hex);
    hex[32] = '\0';
    return xstrdup(hex);
}

static char *lower_dup(const char *value) {
    char *copy = xstrdup(value ? value : "");
    if (!copy) return NULL;
    for (char *p = copy; *p; p++) *p = (char)tolower((unsigned char)*p);
    return copy;
}

static char *sd_cache_path_for(const DssccSdScanOptions *options, const char *source,
                               const char *system, const char *name) {
    char *sys = lower_dup(system);
    char *src = lower_dup(source);
    char *nm = lower_dup(name);
    if (!sys || !src || !nm) { free(sys); free(src); free(nm); return NULL; }
    size_t total = strlen(sys) + 1 + strlen(src) + 1 + strlen(nm);
    char *identity = malloc(total + 1);
    if (!identity) { free(sys); free(src); free(nm); return NULL; }
    char *p = identity;
    memcpy(p, sys, strlen(sys)); p += strlen(sys); *p++ = '\0';
    memcpy(p, src, strlen(src)); p += strlen(src); *p++ = '\0';
    memcpy(p, nm, strlen(nm)); p += strlen(nm); *p = '\0';
    char *digest = sha256_prefix32(identity, total);
    free(identity); free(sys); free(src); free(nm);
    if (!digest) return NULL;
    StrBuf sb = {0};
    sb_puts(&sb, options->providers->cache_dir);
    sb_puts(&sb, "/SD scan artwork/");
    sb_puts(&sb, digest);
    sb_puts(&sb, ".png");
    free(digest);
    return sb.buf;
}

static char *sd_rom_cache_path_for(const DssccSdScanOptions *options, const char *folder,
                                   const char *system, const char *relative) {
    char *rel_copy = xstrdup(relative ? relative : "");
    if (rel_copy) {
        for (char *p = rel_copy; *p; p++) if (*p == '\\') *p = '/';
    }
    char *sys = lower_dup(system);
    char *src = lower_dup(folder);
    char *rel = lower_dup(rel_copy);
    free(rel_copy);
    if (!sys || !src || !rel) { free(sys); free(src); free(rel); return NULL; }
    size_t total = strlen(sys) + 1 + strlen(src) + 1 + strlen(rel);
    char *identity = malloc(total + 1);
    if (!identity) { free(sys); free(src); free(rel); return NULL; }
    char *p = identity;
    memcpy(p, sys, strlen(sys)); p += strlen(sys); *p++ = '\0';
    memcpy(p, src, strlen(src)); p += strlen(src); *p++ = '\0';
    memcpy(p, rel, strlen(rel)); p += strlen(rel); *p = '\0';
    char *digest = sha256_prefix32(identity, total);
    free(identity); free(sys); free(src); free(rel);
    if (!digest) return NULL;
    StrBuf sb = {0};
    sb_puts(&sb, options->providers->cache_dir);
    sb_puts(&sb, "/SD scan ROM artwork/");
    sb_puts(&sb, digest);
    sb_puts(&sb, ".png");
    free(digest);
    return sb.buf;
}

static char *redact_credentials(const char *message) {
    static const char *const keys[] = {"apikey", "devpassword", "devid", "ssid", "sspassword", "password"};
    const char *text = message ? message : "";
    StrBuf sb = {0};
    size_t i = 0;
    while (text[i]) {
        int matched = 0;
        for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]) && !matched; k++) {
            size_t kl = strlen(keys[k]);
            int equal = 1;
            for (size_t j = 0; j < kl; j++) {
                if (tolower((unsigned char)text[i + j]) != keys[k][j]) equal = 0;
            }
            if (equal && text[i + kl] == '=') {
                sb_putn(&sb, text + i, kl + 1);
                sb_puts(&sb, "[redacted]");
                i += kl + 1;
                while (text[i] && text[i] != '&' && text[i] != ' ' && text[i] != '\t' &&
                       text[i] != '\n' && text[i] != '\r') i++;
                matched = 1;
            }
        }
        if (!matched) sb_putc(&sb, text[i++]);
    }
    if (!sb.buf) return xstrdup("");
    return sb.buf;
}

/* ------------------------------------------------------------------ */
/* Walk / candidates                                                   */
/* ------------------------------------------------------------------ */

static const char *const SCAN_EXCLUDED[] = {
    "$recycle.bin", "system volume information", "system", "saver", "rts",
    "cheat", "patch", "imgs", "imgs2", "backup", "themes", "kernels",
};

typedef struct {
    char *path;
    const char *system; /* borrowed from systems table */
} FoundRom;

typedef struct {
    const char *root;
    int include_gba;
    FoundRom *items;
    size_t len;
    size_t cap;
    size_t files_found;
    size_t skipped_folders;
} WalkCtx;

static int walk_cb(void *ctx, const char *path, int is_dir) {
    WalkCtx *walk = (WalkCtx *)ctx;
    const char *base = path_base(path);
    if (is_dir) {
        /* Relative depth: components below root. */
        size_t rel_len = strlen(path) - strlen(walk->root);
        const char *rel = path + strlen(walk->root);
        while (*rel == '/' || *rel == '\\') rel++;
        int components = 0;
        const char *p = rel;
        while (*p) {
            if (*p == '/' || *p == '\\') components++;
            p++;
        }
        components += (rel_len > 0 && rel[0]) ? 1 : 0;
        int at_root = components <= 1;
        if (base[0] == '.') { walk->skipped_folders++; return 1; }
        if (ascii_ieq(base, "imgs") || ascii_ieq(base, "imgs2")) {
            walk->skipped_folders++;
            return 1;
        }
        if (at_root) {
            for (size_t i = 0; i < sizeof(SCAN_EXCLUDED) / sizeof(SCAN_EXCLUDED[0]); i++) {
                if (ascii_ieq(base, SCAN_EXCLUDED[i])) {
                    walk->skipped_folders++;
                    return 1;
                }
            }
        }
        return 0;
    }
    if (base[0] == '.') return 0;
    if (ascii_ieq(base, "ezkernel.bin") || ascii_ieq(base, "ezkernelnew.bin")) return 0;
    const char *dot = strrchr(base, '.');
    if (!dot || dot == base) return 0;
    char ext[32];
    size_t elen = strlen(dot);
    if (elen >= sizeof(ext)) return 0;
    for (size_t i = 0; i < elen; i++) ext[i] = (char)tolower((unsigned char)dot[i]);
    ext[elen] = '\0';
    const char *system = dsscc_system_for_extension(ext);
    if (!system) return 0;
    if (strcmp(system, "Game Boy Advance") == 0 && !walk->include_gba) return 0;
    if (walk->len == walk->cap) {
        size_t nc = walk->cap ? walk->cap * 2 : 128;
        FoundRom *grown = realloc(walk->items, nc * sizeof(FoundRom));
        if (!grown) return 1;
        walk->items = grown; walk->cap = nc;
    }
    walk->items[walk->len].path = xstrdup(path);
    walk->items[walk->len].system = system;
    walk->len++;
    walk->files_found++;
    return 0;
}

typedef struct {
    char *path;
    char *system; /* owned copy */
    char *title;
    char *relative;
    char *libretro_art_name;
} Candidate;

typedef struct {
    Candidate *candidate;
    char *provider;
    char *art_name;
    char *source_path;
    uint8_t *image_data;
    size_t image_len;
} Match;

static int kernel_thumbnail_valid(const char *path, long width, long height) {
    FILE *file = fopen(path, "rb");
    if (!file) return 0;
    uint8_t header[54];
    size_t read = fread(header, 1, sizeof(header), file);
    fclose(file);
    if (read < sizeof(header) || header[0] != 'B' || header[1] != 'M') return 0;
    uint32_t offset = (uint32_t)header[10] | ((uint32_t)header[11] << 8) |
                      ((uint32_t)header[12] << 16) | ((uint32_t)header[13] << 24);
    uint32_t dib = (uint32_t)header[14] | ((uint32_t)header[15] << 8) |
                   ((uint32_t)header[16] << 16) | ((uint32_t)header[17] << 24);
    int32_t w = (int32_t)((uint32_t)header[18] | ((uint32_t)header[19] << 8) |
                          ((uint32_t)header[20] << 16) | ((uint32_t)header[21] << 24));
    int32_t h = (int32_t)((uint32_t)header[22] | ((uint32_t)header[23] << 8) |
                          ((uint32_t)header[24] << 16) | ((uint32_t)header[25] << 24));
    uint16_t planes = (uint16_t)(header[26] | (header[27] << 8));
    uint16_t bpp = (uint16_t)(header[28] | (header[29] << 8));
    uint32_t compression = (uint32_t)header[30] | ((uint32_t)header[31] << 8) |
                           ((uint32_t)header[32] << 16) | ((uint32_t)header[33] << 24);
    uint32_t file_size = (uint32_t)header[2] | ((uint32_t)header[3] << 8) |
                         ((uint32_t)header[4] << 16) | ((uint32_t)header[5] << 24);
    if (offset != 54 || dib != 40 || w != width || h != -height || planes != 1 ||
        bpp != 16 || compression != 0) {
        return 0;
    }
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    uint64_t pixel_bytes = (uint64_t)width * (uint64_t)height * 2;
    return file_size >= 54 + pixel_bytes && (uint64_t)st.st_size >= 54 + pixel_bytes;
}

static char *mirrored_candidate_path(const char *output_root, const char *relative) {
    /* Output mirrors the ROM directory tree with the stem's extension -> .bmp. */
    char *stem = path_stem(relative);
    if (!stem) return NULL;
    /* Directory part of relative (everything up to last '/'). */
    const char *slash = strrchr(relative, '/');
    StrBuf sb = {0};
    sb_puts(&sb, output_root);
    if (slash) {
        sb_putc(&sb, '/');
        sb_putn(&sb, relative, (size_t)(slash - relative));
    }
    sb_putc(&sb, '/');
    sb_puts(&sb, stem);
    sb_puts(&sb, ".bmp");
    free(stem);
    return sb.buf;
}

/* ------------------------------------------------------------------ */
/* Existing entries lookup                                             */
/* ------------------------------------------------------------------ */

static const DssccExistingEntry *find_existing(const DssccSdScanOptions *options,
                                               const char *relative, const char *size) {
    for (size_t i = 0; i < options->existing_len; i++) {
        const DssccExistingEntry *entry = &options->existing[i];
        if (entry->relative && size &&
            ascii_ieq(entry->relative, relative) && ascii_ieq(entry->size, size)) {
            return entry;
        }
    }
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Main scan                                                           */
/* ------------------------------------------------------------------ */

static int cmp_strp_ci(const void *a, const void *b) {
    return ci_cmp(*(const char *const *)a, *(const char *const *)b);
}

int dsscc_sd_scan(const DssccSdScanOptions *options, const char *root,
                  const char *const *size_names, size_t size_count,
                  DssccSdScanResult *out) {
    memset(out, 0, sizeof(*out));
    if (!options || !options->providers || !root || size_count == 0) return -1;
    DssccProviders *providers = options->providers;
    const char *folder = options->folder && options->folder[0] ? options->folder : "Named_Boxarts";

    report_progress(options, "Scanning SD card folders", -1, -1, root);

    WalkCtx walk = {0};
    walk.root = root;
    walk.include_gba = options->include_gba;
    if (dsscc_walk_tree(root, walk_cb, &walk) != 0) {
        for (size_t i = 0; i < walk.len; i++) free(walk.items[i].path);
        free(walk.items);
        return -1;
    }
    out->files = walk.files_found;
    {
        char detail[256];
        snprintf(detail, sizeof(detail),
                 "Found %zu supported ROM files in scanned folders.%s%s",
                 walk.files_found,
                 walk.skipped_folders ? " Skipped " : "",
                 walk.skipped_folders ? "" : "");
        if (walk.skipped_folders) {
            char full[320];
            snprintf(full, sizeof(full), "%s%zu excluded/hidden folder(s).", detail,
                     walk.skipped_folders);
            report_progress(options, "SD card folder scan complete", 1, 1, full);
        } else {
            report_progress(options, "SD card folder scan complete", 1, 1, detail);
        }
    }

    /* Build candidates (deduped by mirrored relative path). */
    Candidate *candidates = NULL;
    size_t candidates_len = 0, candidates_cap = 0;
    char **unmatched = NULL;
    size_t unmatched_len = 0, unmatched_cap = 0;
    DssccSdUnmatchedGame *unmatched_games = NULL;
    size_t unmatched_games_len = 0, unmatched_games_cap = 0;

    for (size_t fi = 0; fi < walk.len; fi++) {
        if (scan_cancelled(options)) break;
        FoundRom *found = &walk.items[fi];
        if (fi == 0 || (fi + 1) % 10 == 0) {
            char detail[512];
            snprintf(detail, sizeof(detail), "%s: %s", found->system, path_base(found->path));
            report_progress(options, "Matching found games against Libretro", -1, -1, detail);
        }
        char *stem = path_stem(found->path);
        char *target_name = stem ? dsscc_validate_custom_art_name(stem) : NULL;
        free(stem);
        if (!target_name) {
            if (unmatched_len == unmatched_cap) {
                size_t nc = unmatched_cap ? unmatched_cap * 2 : 16;
                char **grown = realloc(unmatched, nc * sizeof(char *));
                if (!grown) break;
                unmatched = grown; unmatched_cap = nc;
            }
            StrBuf sb = {0};
            sb_puts(&sb, "Unsupported filename: ");
            sb_puts(&sb, path_base(found->path));
            unmatched[unmatched_len++] = sb.buf;
            continue;
        }
        char *relative = relative_from_root(root, found->path, found->system);
        if (!relative) { free(target_name); continue; }
        int duplicate = 0;
        for (size_t c = 0; c < candidates_len; c++) {
            if (ascii_ieq(candidates[c].relative, relative)) { duplicate = 1; break; }
        }
        if (duplicate) {
            free(target_name);
            free(relative);
            continue;
        }
        if (candidates_len == candidates_cap) {
            size_t nc = candidates_cap ? candidates_cap * 2 : 128;
            Candidate *grown = realloc(candidates, nc * sizeof(Candidate));
            if (!grown) { free(target_name); free(relative); break; }
            candidates = grown; candidates_cap = nc;
        }
        Candidate *cand = &candidates[candidates_len++];
        cand->path = xstrdup(found->path);
        cand->system = xstrdup(found->system);
        cand->title = target_name;
        cand->relative = relative;
        cand->libretro_art_name = NULL;
    }
    for (size_t i = 0; i < walk.len; i++) free(walk.items[i].path);
    free(walk.items);
    out->cancelled = scan_cancelled(options);

    /* Previous-run output roots (per size below). */
    char **previous_runs = NULL;
    size_t previous_runs_len = 0;
    {
        static const char *const output_names[] = {
            "DS Style Thumbnail Scraper Output",
            "DS Style Thumbnail Scraper output",
        };
        char **all_runs = NULL;
        size_t all_len = 0, all_cap = 0;
        for (size_t n = 0; n < sizeof(output_names) / sizeof(output_names[0]); n++) {
            char *generated = join2(options->base_dir, output_names[n]);
            char **children = NULL;
            size_t child_count = 0;
            if (generated && stat(generated, &(struct stat){0}) == 0 &&
                dsscc_list_subdirs(generated, &children, &child_count) == 0) {
                for (size_t c = 0; c < child_count; c++) {
                    if (ascii_ieq(path_base(children[c]), "Thumbnail Packs")) {
                        char **grandchildren = NULL;
                        size_t gc = 0;
                        if (dsscc_list_subdirs(children[c], &grandchildren, &gc) == 0) {
                            for (size_t g = 0; g < gc; g++) {
                                if (all_len == all_cap) {
                                    size_t nc = all_cap ? all_cap * 2 : 16;
                                    char **grown = realloc(all_runs, nc * sizeof(char *));
                                    if (!grown) break;
                                    all_runs = grown; all_cap = nc;
                                }
                                all_runs[all_len++] = grandchildren[g];
                            }
                            free(grandchildren);
                        }
                    } else {
                        if (all_len == all_cap) {
                            size_t nc = all_cap ? all_cap * 2 : 16;
                            char **grown = realloc(all_runs, nc * sizeof(char *));
                            if (!grown) break;
                            all_runs = grown; all_cap = nc;
                        }
                        all_runs[all_len++] = xstrdup(children[c]);
                    }
                }
            }
            dsscc_free_path_list(children, child_count);
            free(generated);
        }
        /* Sort by basename descending (most recent-looking first). */
        for (size_t i = 0; i < all_len; i++) {
            for (size_t j = i + 1; j < all_len; j++) {
                if (ci_cmp(path_base(all_runs[j]), path_base(all_runs[i])) > 0) {
                    char *tmp = all_runs[i];
                    all_runs[i] = all_runs[j];
                    all_runs[j] = tmp;
                }
            }
        }
        previous_runs = all_runs;
        previous_runs_len = all_len;
    }

    /* Needed sizes (before local phase). */
    unsigned char *needed = calloc((candidates_len ? candidates_len : 1) * size_count, 1);
    DssccSdUpdate *updates = NULL;
    size_t updates_len = 0, updates_cap = 0;
    if (!needed && candidates_len > 0) {
        /* Allocation failure: bail out with what we have. */
    }
    for (size_t ci = 0; ci < candidates_len; ci++) {
        if (scan_cancelled(options)) break;
        Candidate *cand = &candidates[ci];
        if (ci == 0 || (ci + 1) % 10 == 0 || ci + 1 == candidates_len) {
            report_progress(options, "Checking for existing thumbnails",
                            (long)(ci + 1), (long)candidates_len, path_base(cand->path));
        }
        for (size_t si = 0; si < size_count; si++) {
            const char *size_name = size_names[si];
            long width = 80, height = 80;
            const char *folder_name = "IMGS2";
            size_dimensions(size_name, &width, &height, &folder_name);
            const DssccExistingEntry *entry = find_existing(options, cand->relative, size_name);
            if (entry && entry->image_path && entry->image_path[0] &&
                scan_file_valid(options, entry->image_path)) {
                out->skipped_existing++;
                continue;
            }
            /* Existing mirrored thumbnail under any known root? */
            char *roots[64];
            size_t roots_len = 0;
            {
                char *r1 = join2(root, "SYSTEM");
                char *r1_full = r1 ? join2(r1, folder_name) : NULL;
                free(r1);
                char *r2 = join2(root, folder_name);
                roots[roots_len++] = r1_full;
                roots[roots_len++] = r2;
                for (size_t pr = 0; pr < previous_runs_len && roots_len < 64; pr++) {
                    roots[roots_len++] = join2(previous_runs[pr], folder_name);
                }
                int found_thumb = 0;
                char *found_path = NULL;
                for (size_t ri = 0; ri < roots_len && !found_thumb; ri++) {
                    if (!roots[ri]) continue;
                    char *candidate_path = mirrored_candidate_path(roots[ri], cand->relative);
                    if (candidate_path && kernel_thumbnail_valid(candidate_path, width, height)) {
                        found_thumb = 1;
                        found_path = candidate_path;
                    } else {
                        free(candidate_path);
                    }
                }
                for (size_t ri = 0; ri < roots_len; ri++) free(roots[ri]);
                if (found_thumb) {
                    if (entry) {
                        if (updates_len == updates_cap) {
                            size_t nc = updates_cap ? updates_cap * 2 : 16;
                            DssccSdUpdate *grown = realloc(updates, nc * sizeof(DssccSdUpdate));
                            if (grown) { updates = grown; updates_cap = nc; }
                        }
                        if (updates_len < updates_cap) {
                            updates[updates_len].relative = xstrdup(cand->relative);
                            updates[updates_len].size = xstrdup(size_name);
                            updates[updates_len].image_path = found_path;
                            updates_len++;
                        } else {
                            free(found_path);
                        }
                    } else {
                        free(found_path);
                    }
                    out->skipped_existing++;
                    continue;
                }
            }
            if (needed) needed[ci * size_count + si] = 1;
        }
    }
    out->cancelled = scan_cancelled(options);

    /* Local pack phase. */
    DssccLocalPack *local_pack = NULL;
    /* Match records for locally-found results (owned ProviderResults kept
     * in parallel arrays keyed by candidate index). */
    typedef struct {
        int has_filtered;
        int has_any;
        char *label;
        char *source_path;
        uint8_t *data;
        size_t len;
    } LocalMatch;
    LocalMatch *local_matches = calloc(candidates_len ? candidates_len : 1, sizeof(LocalMatch));
    if (options->local_pack_root && options->local_pack_root[0] && local_matches) {
        local_pack = dsscc_local_pack_load(options->local_pack_root);
        if (local_pack && providers->transport.validate_image) {
            /* Validator is applied through the pack's own setter below. */
        }
    }
    if (local_pack) {
        if (providers->transport.validate_image) {
            dsscc_local_pack_set_validator(local_pack, providers->transport.validate_image,
                                           providers->transport.ctx);
        }
        for (size_t ci = 0; ci < candidates_len; ci++) {
            if (scan_cancelled(options)) break;
            Candidate *cand = &candidates[ci];
            if (ci == 0 || (ci + 1) % 20 == 0 || ci + 1 == candidates_len) {
                char detail[512];
                snprintf(detail, sizeof(detail), "%s: %s", cand->system, path_base(cand->path));
                report_progress(options,
                                options->local_priority
                                    ? "Searching local pack before cached/provider artwork"
                                    : "Checking exact local artwork matches",
                                (long)(ci + 1), (long)candidates_len, detail);
            }
            int is_needed = 0;
            if (needed) {
                for (size_t si = 0; si < size_count; si++) {
                    if (needed[ci * size_count + si]) is_needed = 1;
                }
            }
            if (!options->local_priority && !is_needed) {
                char *exact_path = NULL;
                int probe_rc = dsscc_local_pack_exact_path(local_pack, cand->title,
                                                           cand->system, &exact_path);
                free(exact_path);
                if (probe_rc != 0) continue;
            }
            DssccProviderResults local_results = {0};
            int lrc = dsscc_local_pack_search(local_pack, cand->title, cand->system, 0,
                                              &providers->regions, 1, &local_results);
            if (lrc != 0 || local_results.len == 0) {
                dsscc_provider_results_free(&local_results);
                continue;
            }
            DssccProviderResult *result = &local_results.items[0];
            if (!result->image_data || result->image_len == 0 ||
                !validate_bytes(options, result->image_data, result->image_len)) {
                dsscc_provider_results_free(&local_results);
                continue;
            }
            LocalMatch *slot = &local_matches[ci];
            slot->label = xstrdup(result->label);
            slot->source_path = result->source_path ? xstrdup(result->source_path) : NULL;
            slot->data = result->image_data;
            slot->len = result->image_len;
            result->image_data = NULL;
            result->image_len = 0;
            slot->has_any = 1;
            if (options->local_priority ||
                dsscc_local_pack_result_is_exact(local_pack, cand->title,
                                                 slot->source_path ? slot->source_path : "")) {
                slot->has_filtered = 1;
                if (needed) {
                    for (size_t si = 0; si < size_count; si++) needed[ci * size_count + si] = 1;
                }
            }
            dsscc_provider_results_free(&local_results);
        }
    }
    out->cancelled = scan_cancelled(options);

    /* Match phase. */
    Match *matches = NULL;
    size_t matches_len = 0, matches_cap = 0;
    size_t pre_cache_hits = 0;
    for (size_t ci = 0; ci < candidates_len; ci++) {
        if (scan_cancelled(options)) break;
        Candidate *cand = &candidates[ci];
        int is_needed = 0;
        if (needed) {
            for (size_t si = 0; si < size_count; si++) {
                if (needed[ci * size_count + si]) is_needed = 1;
            }
        }
        if (!is_needed) continue;
        if (ci == 0 || (ci + 1) % 5 == 0 || ci + 1 == candidates_len) {
            char detail[512];
            snprintf(detail, sizeof(detail), "%s: %s", cand->system, path_base(cand->path));
            report_progress(options, "Checking cached artwork before providers",
                            (long)(ci + 1), (long)candidates_len, detail);
        }
        Match match;
        memset(&match, 0, sizeof(match));
        match.candidate = cand;
        int matched = 0;
        LocalMatch *local_slot = local_matches ? &local_matches[ci] : NULL;
        if (local_slot && local_slot->has_filtered) {
            match.provider = xstrdup("Local Pack");
            match.art_name = xstrdup(local_slot->label ? local_slot->label : "");
            match.source_path = local_slot->source_path ? xstrdup(local_slot->source_path) : NULL;
            match.image_data = local_slot->data;
            match.image_len = local_slot->len;
            local_slot->data = NULL;
            local_slot->len = 0;
            matched = 1;
        }
        if (!matched) {
            /* Saved custom-art source image for this ROM. */
            uint8_t *cached_data = NULL;
            size_t cached_len = 0;
            for (size_t e = 0; e < options->existing_len && !cached_data; e++) {
                const DssccExistingEntry *entry = &options->existing[e];
                if (!entry->relative || !entry->image_path || !entry->image_path[0]) continue;
                if (!ascii_ieq(entry->relative, cand->relative)) continue;
                if (read_valid_image_file(options, entry->image_path, &cached_data, &cached_len) != 0) {
                    cached_data = NULL;
                }
            }
            if (!cached_data) {
                char *rom_cache = sd_rom_cache_path_for(options, folder, cand->system, cand->relative);
                if (rom_cache) {
                    if (read_valid_image_file(options, rom_cache, &cached_data, &cached_len) != 0) {
                        cached_data = NULL;
                        cached_len = 0;
                        if (scan_file_valid(options, rom_cache)) {
                            /* Present but invalid: drop it. */
                            remove(rom_cache);
                        }
                    }
                    free(rom_cache);
                }
            }
            if (cached_data) {
                char tag[16];
                /* Short digest tag mirrors the Python [rom-cache-xxxxxxxxxx]. */
                char *identity = lower_dup(cand->relative);
                char hex[65];
                dsscc_sha256_hex((const uint8_t *)(identity ? identity : ""), identity ? strlen(identity) : 0, hex);
                free(identity);
                memcpy(tag, hex, 10);
                tag[10] = '\0';
                match.provider = xstrdup("Cached");
                StrBuf label = {0};
                sb_puts(&label, cand->title);
                sb_puts(&label, " [rom-cache-");
                sb_puts(&label, tag);
                sb_puts(&label, "]");
                match.art_name = label.buf;
                match.image_data = cached_data;
                match.image_len = cached_len;
                pre_cache_hits++;
                matched = 1;
            }
        }
        if (!matched) {
            char *query_title = dsscc_strip_nointro_tags(cand->title, 1);
            const char *found_name = dsscc_libretro_find_name(
                providers, query_title ? query_title : cand->title, cand->system, folder);
            if (found_name) {
                cand->libretro_art_name = xstrdup(found_name);
                match.provider = xstrdup("Libretro");
                match.art_name = xstrdup(found_name);
                matched = 1;
            }
            if (!matched) {
                DssccProviderResults fallback = {0};
                int frc = dsscc_search_fallback(providers, query_title ? query_title : cand->title,
                                                cand->system, folder, "Libretro", NULL, 1, &fallback);
                char *fallback_error = NULL;
                if (frc != 0 || fallback.len == 0 ||
                    !validate_bytes(options, fallback.items[0].image_data, fallback.items[0].image_len)) {
                    if (frc == 0 && fallback.len > 0) {
                        fallback_error = xstrdup("No fallback provider returned usable image data");
                    } else {
                        fallback_error = xstrdup(providers->last_error);
                    }
                    dsscc_provider_results_free(&fallback);
                } else {
                    match.provider = xstrdup(fallback.items[0].provider);
                    match.art_name = xstrdup(fallback.items[0].label);
                    match.image_data = fallback.items[0].image_data;
                    match.image_len = fallback.items[0].image_len;
                    fallback.items[0].image_data = NULL;
                    fallback.items[0].image_len = 0;
                    matched = 1;
                    dsscc_provider_results_free(&fallback);
                }
                if (!matched) {
                    /* Final local fallback: reuse the phase-1 result. */
                    if (local_slot && local_slot->has_any && local_slot->data) {
                        match.provider = xstrdup("Local Pack");
                        match.art_name = xstrdup(local_slot->label ? local_slot->label : "");
                        match.source_path = local_slot->source_path
                                                ? xstrdup(local_slot->source_path) : NULL;
                        match.image_data = local_slot->data;
                        match.image_len = local_slot->len;
                        local_slot->data = NULL;
                        local_slot->len = 0;
                        matched = 1;
                    } else if (local_pack) {
                        DssccProviderResults local_results = {0};
                        int lrc = dsscc_local_pack_search(
                            local_pack, query_title ? query_title : cand->title, cand->system, 0,
                            &providers->regions, 1, &local_results);
                        if (lrc == 0 && local_results.len > 0 && local_results.items[0].image_data &&
                            validate_bytes(options, local_results.items[0].image_data,
                                           local_results.items[0].image_len)) {
                            match.provider = xstrdup("Local Pack");
                            match.art_name = xstrdup(local_results.items[0].label);
                            match.source_path = local_results.items[0].source_path
                                                    ? xstrdup(local_results.items[0].source_path) : NULL;
                            match.image_data = local_results.items[0].image_data;
                            match.image_len = local_results.items[0].image_len;
                            local_results.items[0].image_data = NULL;
                            local_results.items[0].image_len = 0;
                            matched = 1;
                        }
                        dsscc_provider_results_free(&local_results);
                    }
                }
                if (!matched) {
                    char *diagnostic = NULL;
                    char *hash_errors_text = NULL;
                    int hash_failed = 0;
                    if (options->use_hash_matching) {
                        report_progress(options, "Trying ROM hash matching",
                                        (long)(ci + 1), (long)candidates_len,
                                        path_base(cand->path));
                        DssccRomHashes hashes;
                        DssccProviderResults hash_results = {0};
                        int hrc = -1;
                        if (dsscc_compute_rom_hashes(cand->path, &hashes) == 0) {
                            const char *hash_values[3] = {hashes.crc, hashes.md5, hashes.sha1};
                            if (dsscc_search_thegamesdb_hash(providers, hash_values,
                                                             query_title ? query_title : cand->title,
                                                             cand->system, &hash_results) == 0 &&
                                hash_results.len > 0) {
                                hrc = 0;
                            } else {
                                char *tgdb_error = xstrdup(providers->last_error);
                                if (dsscc_search_screenscraper_hash(
                                        providers, cand->path, hashes.crc, hashes.md5, hashes.sha1,
                                        hashes.size, query_title ? query_title : cand->title,
                                        cand->system, &hash_results) == 0 &&
                                    hash_results.len > 0) {
                                    hrc = 0;
                                } else {
                                    StrBuf hb = {0};
                                    sb_puts(&hb, "TheGamesDB: ");
                                    sb_puts(&hb, tgdb_error ? tgdb_error : "");
                                    sb_puts(&hb, "; ScreenScraper: ");
                                    sb_puts(&hb, providers->last_error);
                                    hash_errors_text = hb.buf;
                                }
                                free(tgdb_error);
                            }
                            if (hrc != 0 && hash_results.len == 0) {
                                /* fall through to unmatched */
                            }
                        }
                        if (hrc == 0 && hash_results.len > 0 &&
                            validate_bytes(options, hash_results.items[0].image_data,
                                           hash_results.items[0].image_len)) {
                            match.provider = xstrdup(hash_results.items[0].provider);
                            match.art_name = xstrdup(hash_results.items[0].label);
                            match.image_data = hash_results.items[0].image_data;
                            match.image_len = hash_results.items[0].image_len;
                            hash_results.items[0].image_data = NULL;
                            hash_results.items[0].image_len = 0;
                            matched = 1;
                        }
                        dsscc_provider_results_free(&hash_results);
                        if (!matched) hash_failed = 1;
                    }
                    if (!matched) {
                        StrBuf diag = {0};
                        if (hash_failed) {
                            sb_puts(&diag, "Name search failed: ");
                            sb_puts(&diag, fallback_error ? fallback_error : "");
                            sb_puts(&diag, "; hash search failed: ");
                            sb_puts(&diag, hash_errors_text ? hash_errors_text : providers->last_error);
                        } else {
                            sb_puts(&diag, "Provider fallback failed: ");
                            sb_puts(&diag, fallback_error ? fallback_error : "");
                        }
                        diagnostic = redact_credentials(diag.buf ? diag.buf : "");
                        sb_free(&diag);
                        if (unmatched_len == unmatched_cap) {
                            size_t nc = unmatched_cap ? unmatched_cap * 2 : 16;
                            char **grown = realloc(unmatched, nc * sizeof(char *));
                            if (grown) { unmatched = grown; unmatched_cap = nc; }
                        }
                        if (unmatched_len < unmatched_cap) {
                            StrBuf line = {0};
                            sb_puts(&line, cand->system);
                            sb_puts(&line, ": ");
                            sb_puts(&line, path_base(cand->path));
                            sb_puts(&line, " (");
                            sb_puts(&line, diagnostic ? diagnostic : "");
                            sb_puts(&line, ")");
                            unmatched[unmatched_len++] = line.buf;
                        }
                        if (unmatched_games_len == unmatched_games_cap) {
                            size_t nc = unmatched_games_cap ? unmatched_games_cap * 2 : 16;
                            DssccSdUnmatchedGame *grown = realloc(
                                unmatched_games, nc * sizeof(DssccSdUnmatchedGame));
                            if (grown) { unmatched_games = grown; unmatched_games_cap = nc; }
                        }
                        if (unmatched_games_len < unmatched_games_cap) {
                            DssccSdUnmatchedGame *game = &unmatched_games[unmatched_games_len++];
                            game->title = xstrdup(path_base(cand->path));
                            game->system = xstrdup(cand->system);
                            game->path = xstrdup(cand->path);
                            game->relative = xstrdup(cand->relative);
                            game->diagnostic = xstrdup(diagnostic ? diagnostic : "");
                        }
                        free(diagnostic);
                    }
                    free(hash_errors_text);
                }
                free(fallback_error);
            }
            free(query_title);
        }
        if (matched) {
            if (matches_len == matches_cap) {
                size_t nc = matches_cap ? matches_cap * 2 : 64;
                Match *grown = realloc(matches, nc * sizeof(Match));
                if (!grown) {
                    free(match.provider); free(match.art_name); free(match.source_path);
                    free(match.image_data);
                    break;
                }
                matches = grown; matches_cap = nc;
            }
            matches[matches_len++] = match;
        } else {
            free(match.provider);
            free(match.art_name);
            free(match.source_path);
            free(match.image_data);
        }
    }
    out->cancelled = scan_cancelled(options);
    out->matched_files = matches_len;
    out->cache_hits = pre_cache_hits;

    /* Provider labels per match (fallback recovery can override). */
    char **provider_override = calloc(matches_len ? matches_len : 1, sizeof(char *));

    /* Cache/download phase: dedupe by (provider, system, art_name). */
    typedef struct {
        const char *provider;
        const char *system;
        const char *art_name;
        Match *first;
        uint8_t *downloaded;
        size_t downloaded_len;
        char *cache_path;
    } ArtKey;
    ArtKey *keys = NULL;
    size_t keys_len = 0, keys_cap = 0;
    char **download_errors = NULL;
    size_t download_errors_len = 0, download_errors_cap = 0;
    for (size_t mi = 0; mi < matches_len; mi++) {
        Match *match = &matches[mi];
        if (!needed) continue;
        size_t cand_index = (size_t)(match->candidate - candidates);
        int any_needed = 0;
        for (size_t si = 0; si < size_count; si++) {
            if (needed[cand_index * size_count + si]) any_needed = 1;
        }
        if (!any_needed) continue;
        size_t found = (size_t)-1;
        for (size_t k = 0; k < keys_len; k++) {
            if (strcmp(keys[k].provider, match->provider) == 0 &&
                strcmp(keys[k].system, match->candidate->system) == 0 &&
                strcmp(keys[k].art_name, match->art_name) == 0) {
                found = k;
                break;
            }
        }
        if (found == (size_t)-1) {
            if (keys_len == keys_cap) {
                size_t nc = keys_cap ? keys_cap * 2 : 64;
                ArtKey *grown = realloc(keys, nc * sizeof(ArtKey));
                if (!grown) break;
                keys = grown; keys_cap = nc;
            }
            found = keys_len++;
            keys[found].provider = match->provider;
            keys[found].system = match->candidate->system;
            keys[found].art_name = match->art_name;
            keys[found].first = match;
            keys[found].downloaded = NULL;
            keys[found].downloaded_len = 0;
            keys[found].cache_path = NULL;
        }
    }
    for (size_t ki = 0; ki < keys_len; ki++) {
        if (scan_cancelled(options)) break;
        ArtKey *key = &keys[ki];
        Match *match = key->first;
        if (ki == 0 || (ki + 1) % 5 == 0 || ki + 1 == keys_len) {
            char detail[512];
            snprintf(detail, sizeof(detail), "%s: %s", key->system,
                     key->art_name ? key->art_name : "");
            report_progress(options, "Checking cached artwork", (long)(ki + 1),
                            (long)keys_len, detail);
        }
        const char *cache_source = strcmp(key->provider, "Libretro") == 0 ? folder : key->provider;
        key->cache_path = sd_cache_path_for(options, cache_source, key->system, key->art_name);
        if (!key->cache_path) continue;
        if (strcmp(key->provider, "Local Pack") == 0 && match->source_path) {
            continue; /* builder reads the local file directly */
        }
        if (strcmp(key->provider, "Cached") == 0 && match->image_data) {
            uint8_t *bytes = NULL;
            size_t bytes_len = 0;
            if (cache_image_bytes(options, key->cache_path, match->image_data,
                                  match->image_len, 0, &bytes, &bytes_len) == 0) {
                key->downloaded = bytes;
                key->downloaded_len = bytes_len;
            } else {
                char msg[512];
                snprintf(msg, sizeof(msg), "%s: %s (cache write failed)",
                         key->system, key->art_name);
                if (download_errors_len == download_errors_cap) {
                    size_t nc = download_errors_cap ? download_errors_cap * 2 : 16;
                    char **grown = realloc(download_errors, nc * sizeof(char *));
                    if (grown) { download_errors = grown; download_errors_cap = nc; }
                }
                if (download_errors_len < download_errors_cap) {
                    download_errors[download_errors_len++] = xstrdup(msg);
                }
            }
            continue;
        }
        uint8_t *cached_data = NULL;
        size_t cached_len = 0;
        if (read_valid_image_file(options, key->cache_path, &cached_data, &cached_len) == 0) {
            key->downloaded = cached_data;
            key->downloaded_len = cached_len;
            out->cache_hits++;
            continue;
        }
        {
            struct stat cache_st;
            if (stat(key->cache_path, &cache_st) == 0) {
                /* Present but failed validation above: drop it for rebuild. */
                remove(key->cache_path);
            }
        }
        /* Legacy reuse: an existing custom entry image for this ROM. */
        {
            uint8_t *legacy = NULL;
            size_t legacy_len = 0;
            for (size_t e = 0; e < options->existing_len && !legacy; e++) {
                const DssccExistingEntry *entry = &options->existing[e];
                if (!entry->relative || !entry->image_path || !entry->image_path[0]) continue;
                if (!ascii_ieq(entry->relative, match->candidate->relative)) continue;
                if (read_valid_image_file(options, entry->image_path, &legacy, &legacy_len) == 0) {
                    uint8_t *bytes = NULL;
                    size_t bytes_len = 0;
                    if (cache_image_bytes(options, key->cache_path, legacy, legacy_len, 0,
                                          &bytes, &bytes_len) == 0) {
                        key->downloaded = bytes;
                        key->downloaded_len = bytes_len;
                        out->cache_hits++;
                    }
                    free(legacy);
                }
            }
            if (key->downloaded) continue;
        }
        if (strcmp(key->provider, "Libretro") != 0 && match->image_data) {
            uint8_t *bytes = NULL;
            size_t bytes_len = 0;
            if (cache_image_bytes(options, key->cache_path, match->image_data,
                                  match->image_len, 0, &bytes, &bytes_len) == 0) {
                key->downloaded = bytes;
                key->downloaded_len = bytes_len;
            } else {
                key->downloaded = malloc(match->image_len ? match->image_len : 1);
                if (key->downloaded) {
                    memcpy(key->downloaded, match->image_data, match->image_len);
                    key->downloaded_len = match->image_len;
                }
            }
        }
    }
    /* Libretro downloads (sequential in the portable engine). */
    {
        size_t total_downloads = 0;
        for (size_t ki = 0; ki < keys_len; ki++) {
            if (!keys[ki].downloaded && strcmp(keys[ki].provider, "Libretro") == 0) total_downloads++;
        }
        size_t download_index = 0;
        for (size_t ki = 0; ki < keys_len; ki++) {
            ArtKey *key = &keys[ki];
            if (key->downloaded || strcmp(key->provider, "Libretro") != 0) continue;
            if (scan_cancelled(options)) break;
            download_index++;
            {
                char detail[512];
                snprintf(detail, sizeof(detail), "%s: %s", key->system, key->art_name);
                report_progress(options, "Downloading uncached artwork",
                                (long)download_index, (long)total_downloads, detail);
            }
            char *url = dsscc_libretro_raw_url(key->system, folder, key->art_name);
            uint8_t *data = NULL;
            size_t data_len = 0;
            int frc = url ? dsscc_http_get_bytes(providers, url, &data, &data_len) : -1;
            free(url);
            if (frc != 0) {
                int try_fallback = options->auto_fallback;
                if (!try_fallback && options->prompt_fallback) {
                    try_fallback = options->prompt_fallback(
                        options->prompt_ctx, key->system, key->art_name, providers->last_error);
                }
                int recovered = 0;
                if (try_fallback) {
                    Candidate *cand = key->first->candidate;
                    char *query_title = dsscc_strip_nointro_tags(cand->title, 1);
                    DssccProviderResults fb = {0};
                    char prior[512];
                    snprintf(prior, sizeof(prior), "Libretro image download: %s", providers->last_error);
                    int brc = dsscc_search_fallback(
                        providers, query_title ? query_title : cand->title, key->system, folder,
                        "Libretro", prior, 1, &fb);
                    if (brc != 0 && options->use_hash_matching) {
                        DssccRomHashes hashes;
                        if (dsscc_compute_rom_hashes(cand->path, &hashes) == 0) {
                            const char *hash_values[3] = {hashes.crc, hashes.md5, hashes.sha1};
                            brc = dsscc_search_thegamesdb_hash(
                                providers, hash_values, query_title ? query_title : cand->title,
                                key->system, &fb);
                            if (brc != 0) {
                                brc = dsscc_search_screenscraper_hash(
                                    providers, cand->path, hashes.crc, hashes.md5, hashes.sha1,
                                    hashes.size, query_title ? query_title : cand->title,
                                    key->system, &fb);
                            }
                        }
                    }
                    free(query_title);
                    if (brc == 0 && fb.len > 0 && fb.items[0].image_data) {
                        for (size_t mi = 0; mi < matches_len; mi++) {
                            if (strcmp(matches[mi].provider, key->provider) == 0 &&
                                strcmp(matches[mi].candidate->system, key->system) == 0 &&
                                strcmp(matches[mi].art_name, key->art_name) == 0) {
                                free(provider_override[mi]);
                                provider_override[mi] = xstrdup(fb.items[0].provider);
                            }
                        }
                        key->downloaded = fb.items[0].image_data;
                        key->downloaded_len = fb.items[0].image_len;
                        fb.items[0].image_data = NULL;
                        fb.items[0].image_len = 0;
                        /* Cache under the fallback provider's own key. */
                        char *fb_cache = sd_cache_path_for(options, fb.items[0].provider,
                                                           key->system, fb.items[0].label);
                        if (fb_cache) {
                            uint8_t *bytes = NULL;
                            size_t bytes_len = 0;
                            if (cache_image_bytes(options, fb_cache, key->downloaded,
                                                  key->downloaded_len, 0, &bytes, &bytes_len) == 0) {
                                free(key->downloaded);
                                key->downloaded = bytes;
                                key->downloaded_len = bytes_len;
                            }
                            free(fb_cache);
                        }
                        recovered = 1;
                    }
                    dsscc_provider_results_free(&fb);
                }
                if (!recovered) {
                    char msg[640];
                    if (try_fallback) {
                        snprintf(msg, sizeof(msg), "%s: %s (fallback failed: %s)",
                                 key->system, key->art_name, providers->last_error);
                    } else {
                        snprintf(msg, sizeof(msg), "%s: %s (skipped after download error: %s)",
                                 key->system, key->art_name, providers->last_error);
                    }
                    if (download_errors_len == download_errors_cap) {
                        size_t nc = download_errors_cap ? download_errors_cap * 2 : 16;
                        char **grown = realloc(download_errors, nc * sizeof(char *));
                        if (grown) { download_errors = grown; download_errors_cap = nc; }
                    }
                    if (download_errors_len < download_errors_cap) {
                        download_errors[download_errors_len++] = xstrdup(msg);
                    }
                    continue;
                }
            } else {
                key->downloaded = data;
                key->downloaded_len = data_len;
                uint8_t *bytes = NULL;
                size_t bytes_len = 0;
                if (key->cache_path &&
                    cache_image_bytes(options, key->cache_path, data, data_len, 0,
                                      &bytes, &bytes_len) == 0) {
                    free(key->downloaded);
                    key->downloaded = bytes;
                    key->downloaded_len = bytes_len;
                }
            }
        }
    }
    out->cancelled = scan_cancelled(options);

    /* Provider groups for reporting. */
    {
        for (size_t mi = 0; mi < matches_len; mi++) {
            const char *provider = provider_override[mi] ? provider_override[mi] : matches[mi].provider;
            size_t gi = 0;
            int found = 0;
            for (; gi < out->provider_groups_len; gi++) {
                if (strcmp(out->provider_groups[gi].provider, provider) == 0) { found = 1; break; }
            }
            if (!found) {
                DssccSdProviderGroup *grown = realloc(
                    out->provider_groups, (out->provider_groups_len + 1) * sizeof(DssccSdProviderGroup));
                if (!grown) break;
                out->provider_groups = grown;
                gi = out->provider_groups_len++;
                out->provider_groups[gi].provider = xstrdup(provider);
                out->provider_groups[gi].relatives = NULL;
                out->provider_groups[gi].count = 0;
            }
            DssccSdProviderGroup *group = &out->provider_groups[gi];
            char **grown = realloc(group->relatives, (group->count + 1) * sizeof(char *));
            if (!grown) continue;
            group->relatives = grown;
            group->relatives[group->count++] = xstrdup(matches[mi].candidate->relative);
        }
        for (size_t gi = 0; gi < out->provider_groups_len; gi++) {
            DssccSdProviderGroup *group = &out->provider_groups[gi];
            if (group->count > 1) {
                qsort(group->relatives, group->count, sizeof(char *), cmp_strp_ci);
            }
        }
    }

    /* Final phase: additions/updates. */
    DssccSdAddition *additions = NULL;
    size_t additions_len = 0, additions_cap = 0;
    for (size_t mi = 0; mi < matches_len; mi++) {
        if (scan_cancelled(options)) break;
        Match *match = &matches[mi];
        Candidate *cand = match->candidate;
        size_t cand_index = (size_t)(cand - candidates);
        int any_needed = 0;
        if (needed) {
            for (size_t si = 0; si < size_count; si++) {
                if (needed[cand_index * size_count + si]) any_needed = 1;
            }
        }
        if (!any_needed) continue;
        if (mi == 0 || (mi + 1) % 10 == 0 || mi + 1 == matches_len) {
            char detail[512];
            snprintf(detail, sizeof(detail), "%s: %s", cand->system, path_base(cand->path));
            report_progress(options, "Preparing Custom Art entries",
                            (long)(mi + 1), (long)matches_len, detail);
        }
        const char *effective_provider =
            provider_override[mi] ? provider_override[mi] : match->provider;
        char *image_path = NULL;
        if (strcmp(match->provider, "Local Pack") == 0 && match->source_path) {
            if (!scan_file_valid(options, match->source_path)) {
                char msg[640];
                snprintf(msg, sizeof(msg), "%s: %s (local-pack source is no longer available)",
                         cand->system, path_base(cand->path));
                if (download_errors_len == download_errors_cap) {
                    size_t nc = download_errors_cap ? download_errors_cap * 2 : 16;
                    char **grown = realloc(download_errors, nc * sizeof(char *));
                    if (grown) { download_errors = grown; download_errors_cap = nc; }
                }
                if (download_errors_len < download_errors_cap) {
                    download_errors[download_errors_len++] = xstrdup(msg);
                }
                continue;
            }
            image_path = xstrdup(match->source_path);
        } else {
            /* Find downloaded bytes for this match's key. */
            uint8_t *data = NULL;
            size_t data_len = 0;
            char *provider_cache_path = NULL;
            for (size_t ki = 0; ki < keys_len; ki++) {
                if (strcmp(keys[ki].provider, match->provider) == 0 &&
                    strcmp(keys[ki].system, cand->system) == 0 &&
                    strcmp(keys[ki].art_name, match->art_name) == 0) {
                    data = keys[ki].downloaded;
                    data_len = keys[ki].downloaded_len;
                    provider_cache_path = keys[ki].cache_path;
                    break;
                }
            }
            if (!data) continue;
            char *rom_cache = sd_rom_cache_path_for(options, folder, cand->system, cand->relative);
            if (!rom_cache) continue;
            uint8_t *cached_bytes = NULL;
            size_t cached_len = 0;
            int overwrite = options->local_priority &&
                            strcmp(effective_provider, "Local Pack") == 0;
            if (cache_image_bytes(options, rom_cache, data, data_len, overwrite,
                                  &cached_bytes, &cached_len) != 0) {
                char msg[640];
                snprintf(msg, sizeof(msg), "%s: %s (per-ROM cache write failed)",
                         cand->system, path_base(cand->path));
                if (download_errors_len == download_errors_cap) {
                    size_t nc = download_errors_cap ? download_errors_cap * 2 : 16;
                    char **grown = realloc(download_errors, nc * sizeof(char *));
                    if (grown) { download_errors = grown; download_errors_cap = nc; }
                }
                if (download_errors_len < download_errors_cap) {
                    download_errors[download_errors_len++] = xstrdup(msg);
                }
                free(cached_bytes);
            } else {
                free(cached_bytes);
            }
            if (scan_file_valid(options, rom_cache)) {
                image_path = rom_cache;
            } else {
                free(rom_cache);
                if (provider_cache_path && scan_file_valid(options, provider_cache_path)) {
                    image_path = xstrdup(provider_cache_path);
                } else {
                    /* Last resort: write a matched-artwork cache copy. */
                    char *identity_seed = NULL;
                    {
                        StrBuf seed = {0};
                        sb_puts(&seed, cand->system);
                        sb_putc(&seed, '|');
                        sb_puts(&seed, effective_provider);
                        sb_putc(&seed, '|');
                        sb_puts(&seed, match->art_name);
                        /* Hash seed + data together (digest of concatenated). */
                        size_t total = seed.len + data_len;
                        uint8_t *combined = malloc(total ? total : 1);
                        if (combined) {
                            memcpy(combined, seed.buf ? seed.buf : "", seed.len);
                            memcpy(combined + seed.len, data, data_len);
                            char hex[65];
                            dsscc_sha256_hex(combined, total, hex);
                            hex[24] = '\0';
                            identity_seed = xstrdup(hex);
                            free(combined);
                        }
                        sb_free(&seed);
                    }
                    if (!identity_seed) continue;
                    StrBuf path_buf = {0};
                    sb_puts(&path_buf, providers->cache_dir);
                    sb_puts(&path_buf, "/matched artwork/");
                    sb_puts(&path_buf, identity_seed);
                    sb_puts(&path_buf, ".png");
                    free(identity_seed);
                    uint8_t *bytes = NULL;
                    size_t bytes_len = 0;
                    if (path_buf.buf &&
                        cache_image_bytes(options, path_buf.buf, data, data_len, 0,
                                          &bytes, &bytes_len) == 0) {
                        free(bytes);
                        image_path = path_buf.buf;
                    } else {
                        sb_free(&path_buf);
                        continue;
                    }
                }
            }
        }
        for (size_t si = 0; si < size_count; si++) {
            if (needed && !needed[cand_index * size_count + si]) continue;
            const char *size_name = size_names[si];
            if (find_existing(options, cand->relative, size_name)) {
                if (updates_len == updates_cap) {
                    size_t nc = updates_cap ? updates_cap * 2 : 16;
                    DssccSdUpdate *grown = realloc(updates, nc * sizeof(DssccSdUpdate));
                    if (!grown) continue;
                    updates = grown; updates_cap = nc;
                }
                updates[updates_len].relative = xstrdup(cand->relative);
                updates[updates_len].size = xstrdup(size_name);
                updates[updates_len].image_path = xstrdup(image_path);
                updates_len++;
            } else {
                if (additions_len == additions_cap) {
                    size_t nc = additions_cap ? additions_cap * 2 : 32;
                    DssccSdAddition *grown = realloc(additions, nc * sizeof(DssccSdAddition));
                    if (!grown) continue;
                    additions = grown; additions_cap = nc;
                }
                DssccSdAddition *add = &additions[additions_len++];
                add->rom_path = xstrdup(cand->path);
                add->title = xstrdup(cand->title);
                add->system = xstrdup(cand->system);
                add->relative = xstrdup(cand->relative);
                add->image_path = xstrdup(image_path);
                add->size = xstrdup(size_name);
            }
        }
        free(image_path);
    }
    out->cancelled = scan_cancelled(options);
    out->additions = additions;
    out->additions_len = additions_len;
    out->updates = updates;
    out->updates_len = updates_len;
    out->unmatched = unmatched;
    out->unmatched_len = unmatched_len;
    out->unmatched_games = unmatched_games;
    out->unmatched_games_len = unmatched_games_len;
    out->download_errors = download_errors;
    out->download_errors_len = download_errors_len;

    /* Cleanup matches/candidates/caches/keys. */
    for (size_t mi = 0; mi < matches_len; mi++) {
        free(matches[mi].provider);
        free(matches[mi].art_name);
        free(matches[mi].source_path);
        free(matches[mi].image_data);
        free(provider_override[mi]);
    }
    free(matches);
    free(provider_override);
    for (size_t ki = 0; ki < keys_len; ki++) {
        free(keys[ki].downloaded);
        free(keys[ki].cache_path);
    }
    free(keys);
    if (local_matches) {
        for (size_t ci = 0; ci < candidates_len; ci++) {
            free(local_matches[ci].label);
            free(local_matches[ci].source_path);
            free(local_matches[ci].data);
        }
        free(local_matches);
    }
    if (local_pack) dsscc_local_pack_free(local_pack);
    for (size_t ci = 0; ci < candidates_len; ci++) {
        free(candidates[ci].path);
        free(candidates[ci].system);
        free(candidates[ci].title);
        free(candidates[ci].relative);
        free(candidates[ci].libretro_art_name);
    }
    free(candidates);
    free(needed);
    for (size_t i = 0; i < previous_runs_len; i++) free(previous_runs[i]);
    free(previous_runs);
    return 0;
}

void dsscc_sd_scan_result_free(DssccSdScanResult *result) {
    if (!result) return;
    for (size_t i = 0; i < result->additions_len; i++) {
        free(result->additions[i].rom_path);
        free(result->additions[i].title);
        free(result->additions[i].system);
        free(result->additions[i].relative);
        free(result->additions[i].image_path);
        free(result->additions[i].size);
    }
    free(result->additions);
    for (size_t i = 0; i < result->updates_len; i++) {
        free(result->updates[i].relative);
        free(result->updates[i].size);
        free(result->updates[i].image_path);
    }
    free(result->updates);
    for (size_t i = 0; i < result->unmatched_len; i++) free(result->unmatched[i]);
    free(result->unmatched);
    for (size_t i = 0; i < result->unmatched_games_len; i++) {
        free(result->unmatched_games[i].title);
        free(result->unmatched_games[i].system);
        free(result->unmatched_games[i].path);
        free(result->unmatched_games[i].relative);
        free(result->unmatched_games[i].diagnostic);
    }
    free(result->unmatched_games);
    for (size_t i = 0; i < result->download_errors_len; i++) free(result->download_errors[i]);
    free(result->download_errors);
    for (size_t i = 0; i < result->provider_groups_len; i++) {
        free(result->provider_groups[i].provider);
        for (size_t r = 0; r < result->provider_groups[i].count; r++) {
            free(result->provider_groups[i].relatives[r]);
        }
        free(result->provider_groups[i].relatives);
    }
    free(result->provider_groups);
    memset(result, 0, sizeof(*result));
}
