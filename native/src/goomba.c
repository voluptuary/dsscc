#include "dsscc/goomba.h"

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

static void set_err(char *errbuf, size_t errbuf_size, const char *message) {
    if (errbuf && errbuf_size > 0) snprintf(errbuf, errbuf_size, "%s", message);
}

/* ------------------------------------------------------------------ */
/* Bounded IO                                                          */
/* ------------------------------------------------------------------ */

int dsscc_read_bounded_file(const char *path, size_t maximum, const char *description,
                            uint8_t **out, size_t *out_len, char *errbuf, size_t errbuf_size) {
    FILE *file = fopen(path, "rb");
    if (!file) {
        snprintf(errbuf, errbuf_size, "Could not open %s.", path);
        return -1;
    }
    uint8_t *buffer = malloc(maximum + 1);
    if (!buffer) {
        fclose(file);
        set_err(errbuf, errbuf_size, "Out of memory reading file.");
        return -1;
    }
    size_t read = fread(buffer, 1, maximum + 1, file);
    fclose(file);
    if (read > maximum) {
        free(buffer);
        snprintf(errbuf, errbuf_size, "%s exceeds the supported %zu-byte limit.",
                 description ? description : "The file", maximum);
        return -1;
    }
    *out = buffer;
    *out_len = read;
    return 0;
}

static int mkdir_one_goomba(const char *path) {
#ifdef _WIN32
    return _mkdir(path);
#else
    return mkdir(path, 0777);
#endif
}

int dsscc_write_bytes_atomic(const char *path, const uint8_t *data, size_t len) {
    char parent[1024];
    snprintf(parent, sizeof(parent), "%s", path);
    char *slash = strrchr(parent, '/');
    char *bslash = strrchr(parent, '\\');
    if (bslash && (!slash || bslash > slash)) slash = bslash;
    if (slash) {
        *slash = '\0';
        for (char *p = parent + 1; *p; p++) {
            if (*p == '/' || *p == '\\') {
                *p = '\0';
                mkdir_one_goomba(parent);
                *p = '/';
            }
        }
        mkdir_one_goomba(parent);
    }
    char temp_path[1024];
    static unsigned long counter = 0;
    long pid = 0;
#ifdef _WIN32
    pid = (long)_getpid();
#else
    pid = (long)getpid();
#endif
    /* parent holds the directory part only when a separator was found;
     * a bare filename writes beside the current directory. */
    const char *dir_part = slash ? parent : ".";
    int written = snprintf(temp_path, sizeof(temp_path), "%s/.dsscc-%ld-%ld-%lu.tmp",
                           dir_part, (long)time(NULL), pid, counter++);
    if (written < 0 || (size_t)written >= sizeof(temp_path)) return -1;
    FILE *file = fopen(temp_path, "wb");
    if (!file) return -1;
    int ok = len == 0 || fwrite(data, 1, len, file) == len;
    if (fclose(file) != 0) ok = 0;
    if (!ok) { remove(temp_path); return -1; }
#ifdef _WIN32
    /* CRT rename may refuse to replace an existing merge destination. */
    if (!MoveFileExA(temp_path, path,
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        remove(temp_path);
        return -1;
    }
#else
    if (rename(temp_path, path) != 0) { remove(temp_path); return -1; }
#endif
    return 0;
}

/* ------------------------------------------------------------------ */
/* LZO1X decompress                                                    */
/* ------------------------------------------------------------------ */

typedef struct {
    const uint8_t *data;
    size_t len;
    size_t offset;
    uint8_t *out;
    size_t out_len;
    size_t out_cap;
    size_t max_output;
    char *errbuf;
    size_t errbuf_size;
    int failed;
} LzoState;

static int lzo_read_byte(LzoState *state, uint32_t *value) {
    if (state->offset >= state->len) {
        set_err(state->errbuf, state->errbuf_size, "The LZO stream ended unexpectedly.");
        state->failed = 1;
        return -1;
    }
    *value = state->data[state->offset++];
    return 0;
}

static int lzo_reserve(LzoState *state, size_t extra) {
    if (state->out_len + extra > state->max_output) {
        set_err(state->errbuf, state->errbuf_size, "The decompressed save is larger than supported.");
        state->failed = 1;
        return -1;
    }
    if (state->out_len + extra > state->out_cap) {
        size_t new_cap = state->out_cap ? state->out_cap : 1024;
        while (new_cap < state->out_len + extra) new_cap *= 2;
        uint8_t *grown = realloc(state->out, new_cap);
        if (!grown) {
            set_err(state->errbuf, state->errbuf_size, "Out of memory decompressing save.");
            state->failed = 1;
            return -1;
        }
        state->out = grown;
        state->out_cap = new_cap;
    }
    return 0;
}

static int lzo_copy_literals(LzoState *state, size_t count) {
    if (state->offset + count > state->len) {
        set_err(state->errbuf, state->errbuf_size, "The LZO stream contains a truncated literal run.");
        state->failed = 1;
        return -1;
    }
    if (lzo_reserve(state, count) != 0) return -1;
    memcpy(state->out + state->out_len, state->data + state->offset, count);
    state->out_len += count;
    state->offset += count;
    return 0;
}

static int lzo_copy_match(LzoState *state, size_t distance, size_t count) {
    if (distance == 0 || distance > state->out_len) {
        set_err(state->errbuf, state->errbuf_size, "The LZO stream contains an invalid back-reference.");
        state->failed = 1;
        return -1;
    }
    if (lzo_reserve(state, count) != 0) return -1;
    size_t start = state->out_len - distance;
    for (size_t i = 0; i < count; i++) {
        state->out[state->out_len++] = state->out[start + i];
    }
    return 0;
}

static int lzo_extended_length(LzoState *state, uint32_t value, uint32_t base, uint32_t *result) {
    if (value) {
        *result = value + base;
        return 0;
    }
    for (;;) {
        uint32_t byte = 0;
        if (lzo_read_byte(state, &byte) != 0) return -1;
        if (byte) {
            *result = base + byte;
            return 0;
        }
        base += 255;
    }
}

int dsscc_lzo1x_decompress(const uint8_t *data, size_t len, size_t max_output,
                           uint8_t **out, size_t *out_len, char *errbuf, size_t errbuf_size) {
    *out = NULL;
    *out_len = 0;
    LzoState state;
    memset(&state, 0, sizeof(state));
    state.data = data;
    state.len = len;
    state.max_output = max_output;
    state.errbuf = errbuf;
    state.errbuf_size = errbuf_size;

    uint32_t token = 0;
    if (lzo_read_byte(&state, &token) != 0) goto fail;
    if (token > 17) {
        if (lzo_copy_literals(&state, token - 17) != 0) goto fail;
        if (lzo_read_byte(&state, &token) != 0) goto fail;
        if (token < 16) {
            set_err(errbuf, errbuf_size, "The LZO stream has an invalid initial match.");
            goto fail;
        }
    }
    for (;;) {
        if (token < 16) {
            if (token == 0) {
                uint32_t extended = 0;
                if (lzo_extended_length(&state, token, 15, &extended) != 0) goto fail;
                token = extended;
            }
            if (lzo_copy_literals(&state, (size_t)token + 3) != 0) goto fail;
            if (lzo_read_byte(&state, &token) != 0) goto fail;
            if (token < 16) {
                size_t token_pos = state.offset - 1;
                uint32_t low = 0;
                if (lzo_read_byte(&state, &low) != 0) goto fail;
                size_t distance = 0x801 + (token >> 2) + ((size_t)low << 2);
                if (lzo_copy_match(&state, distance, 3) != 0) goto fail;
                uint32_t literal_count = data[token_pos] & 3;
                if (literal_count && lzo_copy_literals(&state, literal_count) != 0) goto fail;
                if (lzo_read_byte(&state, &token) != 0) goto fail;
                if (literal_count == 0) continue;
            }
        }
        /* Match loop. */
        for (;;) {
            size_t distance = 0;
            size_t match_count = 0;
            uint32_t literal_code = 0; /* byte whose low 2 bits hold trailing literals */
            if (token >= 64) {
                uint32_t low = 0;
                literal_code = token;
                if (lzo_read_byte(&state, &low) != 0) goto fail;
                distance = 1 + ((token >> 2) & 7) + ((size_t)low << 3);
                match_count = (token >> 5) + 1;
            } else if (token >= 32) {
                uint32_t length = token & 31;
                if (length == 0) {
                    if (lzo_extended_length(&state, 0, 31, &length) != 0) goto fail;
                }
                uint32_t low = 0, high = 0;
                if (lzo_read_byte(&state, &low) != 0) goto fail;
                literal_code = low;
                if (lzo_read_byte(&state, &high) != 0) goto fail;
                distance = 1 + (low >> 2) + ((size_t)high << 6);
                match_count = length + 2;
            } else if (token >= 16) {
                size_t distance_base = (token & 8) << 11;
                uint32_t length = token & 7;
                if (length == 0) {
                    if (lzo_extended_length(&state, 0, 7, &length) != 0) goto fail;
                }
                uint32_t low = 0, high = 0;
                if (lzo_read_byte(&state, &low) != 0) goto fail;
                literal_code = low;
                if (lzo_read_byte(&state, &high) != 0) goto fail;
                distance = distance_base + (low >> 2) + ((size_t)high << 6);
                if (distance == 0) {
                    int trailing_nonzero = 0;
                    for (size_t i = state.offset; i < state.len; i++) {
                        if (data[i] != 0) trailing_nonzero = 1;
                    }
                    if (trailing_nonzero) {
                        set_err(errbuf, errbuf_size, "The LZO stream has unexpected data after its end marker.");
                        goto fail;
                    }
                    *out = state.out ? state.out : malloc(1);
                    *out_len = state.out_len;
                    return 0;
                }
                distance += 0x4000;
                match_count = length + 2;
            } else {
                uint32_t low = 0;
                literal_code = token;
                if (lzo_read_byte(&state, &low) != 0) goto fail;
                distance = 1 + (token >> 2) + ((size_t)low << 2);
                match_count = 2;
            }
            if (lzo_copy_match(&state, distance, match_count) != 0) goto fail;
            uint32_t literal_count = literal_code & 3;
            if (literal_count == 0) {
                if (lzo_read_byte(&state, &token) != 0) goto fail;
                break;
            }
            if (lzo_copy_literals(&state, literal_count) != 0) goto fail;
            if (lzo_read_byte(&state, &token) != 0) goto fail;
            if (token < 16) {
                size_t token_pos = state.offset - 1;
                uint32_t low = 0;
                if (lzo_read_byte(&state, &low) != 0) goto fail;
                size_t dist2 = 1 + (token >> 2) + ((size_t)low << 2);
                if (lzo_copy_match(&state, dist2, 3) != 0) goto fail;
                uint32_t lit2 = data[token_pos] & 3;
                if (lit2 && lzo_copy_literals(&state, lit2) != 0) goto fail;
                if (lzo_read_byte(&state, &token) != 0) goto fail;
                if (lit2 == 0) break;
            }
        }
    }
fail:
    free(state.out);
    if (!state.failed && errbuf && errbuf_size > 0 && errbuf[0] == '\0') {
        set_err(errbuf, errbuf_size, "Invalid LZO1X stream.");
    }
    return -1;
}

/* ------------------------------------------------------------------ */
/* LZO1X compress (literal + hash-table matches, mirrors the Python)   */
/* ------------------------------------------------------------------ */

typedef struct {
    uint8_t *buf;
    size_t len;
    size_t cap;
    int failed;
} ByteBuf;

static int bb_putc(ByteBuf *bb, uint8_t byte) {
    if (bb->len + 1 > bb->cap) {
        size_t nc = bb->cap ? bb->cap * 2 : 1024;
        uint8_t *grown = realloc(bb->buf, nc);
        if (!grown) { bb->failed = 1; return -1; }
        bb->buf = grown; bb->cap = nc;
    }
    bb->buf[bb->len++] = byte;
    return 0;
}

static int bb_put(ByteBuf *bb, const uint8_t *data, size_t len) {
    for (size_t i = 0; i < len; i++) {
        if (bb_putc(bb, data[i]) != 0) return -1;
    }
    return 0;
}

static void literal_run_prefix(ByteBuf *out, size_t length, int initial) {
    if (initial) {
        if (length <= 238) {
            bb_putc(out, (uint8_t)(length + 17));
            return;
        }
        size_t remainder = length - 18;
        bb_putc(out, 0);
        while (remainder > 255) {
            bb_putc(out, 0);
            remainder -= 255;
        }
        bb_putc(out, (uint8_t)remainder);
        return;
    }
    if (length <= 18) {
        bb_putc(out, (uint8_t)(length - 3));
        return;
    }
    size_t remainder = length - 18;
    bb_putc(out, 0);
    while (remainder > 255) {
        bb_putc(out, 0);
        remainder -= 255;
    }
    bb_putc(out, (uint8_t)remainder);
}

int dsscc_lzo1x_literal_compress(const uint8_t *data, size_t len,
                                 uint8_t **out, size_t *out_len,
                                 char *errbuf, size_t errbuf_size) {
    *out = NULL;
    *out_len = 0;
    if (len == 0) {
        set_err(errbuf, errbuf_size, "Empty save data cannot be encoded as an LZO1X stream.");
        return -1;
    }
    ByteBuf bb = {0};
    if (len <= 238) {
        bb_putc(&bb, (uint8_t)(len + 17));
    } else {
        size_t remainder = len - 18;
        bb_putc(&bb, 0);
        while (remainder > 255) {
            bb_putc(&bb, 0);
            remainder -= 255;
        }
        bb_putc(&bb, (uint8_t)remainder);
    }
    bb_put(&bb, data, len);
    static const uint8_t end_marker[] = {0x11, 0x00, 0x00};
    bb_put(&bb, end_marker, sizeof(end_marker));
    if (bb.failed) {
        free(bb.buf);
        set_err(errbuf, errbuf_size, "Out of memory compressing save.");
        return -1;
    }
    *out = bb.buf;
    *out_len = bb.len;
    return 0;
}

typedef struct PosNode {
    int index;
    struct PosNode *next;
} PosNode;

#define POS_BUCKETS 32768

static uint32_t pos_key(const uint8_t *data, size_t index) {
    return (uint32_t)data[index] | ((uint32_t)data[index + 1] << 8) |
           ((uint32_t)data[index + 2] << 16);
}

static void positions_remember(PosNode **buckets, PosNode ***all_nodes, size_t *all_count,
                               size_t *all_cap, const uint8_t *data, size_t len,
                               size_t start, size_t end) {
    size_t limit = end < len - 2 ? end : (len >= 2 ? len - 2 : 0);
    if (len < 2) return;
    for (size_t index = start; index < limit; index++) {
        uint32_t key = pos_key(data, index);
        size_t bucket = (size_t)((key * 2654435761u) >> 17) & (POS_BUCKETS - 1);
        PosNode *node = malloc(sizeof(PosNode));
        if (!node) return;
        node->index = (int)index;
        node->next = buckets[bucket];
        buckets[bucket] = node;
        if (*all_count == *all_cap) {
            size_t nc = *all_cap ? *all_cap * 2 : 1024;
            PosNode **grown = realloc(*all_nodes, nc * sizeof(PosNode *));
            if (!grown) return;
            *all_nodes = grown;
            *all_cap = nc;
        }
        (*all_nodes)[(*all_count)++] = node;
    }
}

static int positions_find(PosNode **buckets, const uint8_t *data, size_t len,
                          size_t index, size_t *distance_out, size_t *length_out) {
    if (index + 3 > len) return 0;
    uint32_t key = pos_key(data, index);
    size_t bucket = (size_t)((key * 2654435761u) >> 17) & (POS_BUCKETS - 1);
    size_t best_distance = 0, best_length = 0;
    size_t limit = len - index < 33 ? len - index : 33;
    for (PosNode *node = buckets[bucket]; node; node = node->next) {
        size_t candidate = (size_t)node->index;
        if (candidate >= index) continue;
        size_t distance = index - candidate;
        if (distance > 0x4000) break;
        if (pos_key(data, candidate) != key) continue;
        size_t length = 3;
        while (length < limit && data[candidate + length] == data[index + length]) length++;
        if (length > best_length) {
            best_distance = distance;
            best_length = length;
            if (length == limit) break;
        }
    }
    if (best_length < 3) return 0;
    *distance_out = best_distance;
    *length_out = best_length;
    return 1;
}

static size_t positions_find_next(PosNode **buckets, PosNode ***all_nodes, size_t *all_count,
                                  size_t *all_cap, const uint8_t *data, size_t len,
                                  size_t start, size_t *distance_out, size_t *length_out,
                                  int *found) {
    size_t index = start;
    *found = 0;
    while (index + 3 <= len) {
        if (positions_find(buckets, data, len, index, distance_out, length_out)) {
            *found = 1;
            return index;
        }
        positions_remember(buckets, all_nodes, all_count, all_cap, data, len, index, index + 1);
        index++;
    }
    return len;
}

int dsscc_lzo1x_compress(const uint8_t *data, size_t len,
                         uint8_t **out, size_t *out_len,
                         char *errbuf, size_t errbuf_size) {
    *out = NULL;
    *out_len = 0;
    if (len == 0) {
        set_err(errbuf, errbuf_size, "Empty save data cannot be encoded as an LZO1X stream.");
        return -1;
    }
    PosNode **buckets = calloc(POS_BUCKETS, sizeof(PosNode *));
    PosNode **all_nodes = NULL;
    size_t all_count = 0, all_cap = 0;
    ByteBuf output = {0};
    int failed = 0;
    if (!buckets) {
        set_err(errbuf, errbuf_size, "Out of memory compressing save.");
        return -1;
    }
    positions_remember(buckets, &all_nodes, &all_count, &all_cap, data, len, 0, len < 4 ? len : 4);
    size_t distance = 0, length = 0;
    int have_match = 0;
    size_t first_match_at = positions_find_next(buckets, &all_nodes, &all_count, &all_cap,
                                                data, len, len < 4 ? len : 4,
                                                &distance, &length, &have_match);
    if (!have_match) {
        int rc = dsscc_lzo1x_literal_compress(data, len, out, out_len, errbuf, errbuf_size);
        for (size_t i = 0; i < all_count; i++) free(all_nodes[i]);
        free(all_nodes);
        free(buckets);
        return rc;
    }
    literal_run_prefix(&output, first_match_at, 1);
    bb_put(&output, data, first_match_at);
    size_t index = first_match_at;
    while (have_match) {
        uint8_t command[3];
        size_t literal_code_offset;
        if (distance <= 2048 && length <= 8) {
            size_t distance_code = distance - 1;
            command[0] = (uint8_t)(((length - 1) << 5) | ((distance_code & 7) << 2));
            command[1] = (uint8_t)(distance_code >> 3);
            literal_code_offset = 0;
        } else {
            size_t distance_code = distance - 1;
            command[0] = (uint8_t)(32 | (length - 2));
            command[1] = (uint8_t)((distance_code & 0x3F) << 2);
            command[2] = (uint8_t)(distance_code >> 6);
            literal_code_offset = 1;
        }
        size_t match_end = index + length;
        positions_remember(buckets, &all_nodes, &all_count, &all_cap, data, len, index, match_end);
        size_t next_distance = 0, next_length = 0;
        int next_found = 0;
        size_t next_match_at = positions_find_next(buckets, &all_nodes, &all_count, &all_cap,
                                                   data, len, match_end,
                                                   &next_distance, &next_length, &next_found);
        size_t trailing = next_match_at - match_end;
        if (trailing <= 3) {
            command[literal_code_offset] |= (uint8_t)trailing;
            size_t command_len = literal_code_offset == 0 ? 2 : 3;
            bb_put(&output, command, command_len);
            bb_put(&output, data + match_end, trailing);
        } else {
            size_t command_len = literal_code_offset == 0 ? 2 : 3;
            bb_put(&output, command, command_len);
            literal_run_prefix(&output, trailing, 0);
            bb_put(&output, data + match_end, trailing);
        }
        index = next_match_at;
        distance = next_distance;
        length = next_length;
        have_match = next_found;
    }
    {
        static const uint8_t end_marker[] = {0x11, 0x00, 0x00};
        bb_put(&output, end_marker, sizeof(end_marker));
    }
    failed = output.failed;
    for (size_t i = 0; i < all_count; i++) free(all_nodes[i]);
    free(all_nodes);
    free(buckets);
    if (failed) {
        free(output.buf);
        set_err(errbuf, errbuf_size, "Out of memory compressing save.");
        return -1;
    }
    *out = output.buf;
    *out_len = output.len;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Archive records                                                     */
/* ------------------------------------------------------------------ */

static uint16_t get_u16le(const uint8_t *p) {
    return (uint16_t)(p[0] | (p[1] << 8));
}
static uint32_t get_u32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}
static void put_u16le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
}
static void put_u32le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

#define GOOMBA_HEADER_SIZE 48
#define GOOMBA_ARCHIVE_DATA_LIMIT 0xE000

typedef struct {
    const uint8_t *ptr;
    size_t len;
} RecordSlice;

static int archive_records(const uint8_t *data, size_t len, uint32_t *state_id_out,
                           RecordSlice **records_out, size_t *records_len_out,
                           char *errbuf, size_t errbuf_size) {
    *records_out = NULL;
    *records_len_out = 0;
    if (len < 4) {
        set_err(errbuf, errbuf_size, "The file is too small to be a Jagoomba/Goomba save archive.");
        return -1;
    }
    uint32_t state_id = get_u32le(data);
    if (state_id != 0x57A731D8u && state_id != 0x57A731D9u) {
        set_err(errbuf, errbuf_size, "This is not a recognized Jagoomba/Goomba Color save archive.");
        return -1;
    }
    RecordSlice *records = NULL;
    size_t count = 0, cap = 0;
    size_t offset = 4;
    int terminated = 0;
    for (int iter = 0; iter < 1024; iter++) {
        if (offset + 4 > len) {
            set_err(errbuf, errbuf_size, "The save archive ended before its record terminator.");
            free(records);
            return -1;
        }
        uint16_t record_size = get_u16le(data + offset);
        if (record_size == 0) { terminated = 1; break; }
        if (record_size < GOOMBA_HEADER_SIZE || record_size % 4 != 0 ||
            offset + record_size > len) {
            set_err(errbuf, errbuf_size, "The save archive contains an invalid record size.");
            free(records);
            return -1;
        }
        if (count == cap) {
            size_t nc = cap ? cap * 2 : 16;
            RecordSlice *grown = realloc(records, nc * sizeof(RecordSlice));
            if (!grown) {
                free(records);
                set_err(errbuf, errbuf_size, "Out of memory reading archive.");
                return -1;
            }
            records = grown; cap = nc;
        }
        records[count].ptr = data + offset;
        records[count].len = record_size;
        count++;
        offset += record_size;
    }
    if (!terminated) {
        set_err(errbuf, errbuf_size, "The save archive contains too many records.");
        free(records);
        return -1;
    }
    *state_id_out = state_id;
    *records_out = records;
    *records_len_out = count;
    return 0;
}

static char *display_title(const uint8_t *raw, size_t len) {
    size_t end = 0;
    while (end < len && raw[end] != '\0') end++;
    /* ASCII decode with replacement (non-ASCII bytes become U+FFFD),
     * then strip ASCII whitespace at both ends. */
    char *out = malloc(end * 3 + 1);
    if (!out) return NULL;
    size_t w = 0;
    for (size_t i = 0; i < end; i++) {
        unsigned char b = raw[i];
        if (b >= 0x80) {
            out[w++] = (char)0xEF;
            out[w++] = (char)0xBF;
            out[w++] = (char)0xBD;
        } else {
            out[w++] = (char)b;
        }
    }
    out[w] = '\0';
    /* Strip trailing ASCII whitespace (Python str.strip also removes \v\f). */
    while (w > 0 && (out[w - 1] == ' ' || out[w - 1] == '\t' || out[w - 1] == '\n' ||
                     out[w - 1] == '\r' || out[w - 1] == '\v' || out[w - 1] == '\f')) {
        out[--w] = '\0';
    }
    /* Strip leading whitespace by shifting. */
    size_t lead = 0;
    while (out[lead] == ' ' || out[lead] == '\t' || out[lead] == '\n' || out[lead] == '\r' ||
           out[lead] == '\v' || out[lead] == '\f') lead++;
    if (lead) memmove(out, out + lead, strlen(out + lead) + 1);
    return out;
}

void dsscc_goomba_saves_free(DssccGoombaSaves *saves) {
    if (!saves) return;
    for (size_t i = 0; i < saves->len; i++) {
        free(saves->items[i].title);
        free(saves->items[i].data);
    }
    free(saves->items);
    saves->items = NULL;
    saves->len = saves->cap = 0;
}

static int saves_push(DssccGoombaSaves *saves, const char *title,
                      uint8_t *data, size_t len, uint32_t checksum) {
    if (saves->len == saves->cap) {
        size_t nc = saves->cap ? saves->cap * 2 : 8;
        DssccGoombaSave *grown = realloc(saves->items, nc * sizeof(DssccGoombaSave));
        if (!grown) return -1;
        saves->items = grown;
        saves->cap = nc;
    }
    DssccGoombaSave *save = &saves->items[saves->len++];
    save->title = xstrdup(title);
    save->data = data;
    save->len = len;
    save->checksum = checksum;
    return 0;
}

static int parse_archive_saves(const uint8_t *data, size_t len, int require_saves,
                               DssccGoombaSaves *out, uint32_t *active_checksum,
                               int *has_active, char *errbuf, size_t errbuf_size) {
    memset(out, 0, sizeof(*out));
    if (active_checksum) *active_checksum = 0;
    if (has_active) *has_active = 0;
    uint32_t state_id = 0;
    RecordSlice *records = NULL;
    size_t records_len = 0;
    if (archive_records(data, len, &state_id, &records, &records_len, errbuf, errbuf_size) != 0) {
        return -1;
    }
    for (size_t r = 0; r < records_len; r++) {
        const uint8_t *record = records[r].ptr;
        uint16_t record_type = get_u16le(record + 2);
        uint32_t uncompressed_size = get_u32le(record + 4);
        uint32_t checksum = get_u32le(record + 12);
        if (record_type == 1) {
            if (uncompressed_size == 0 || uncompressed_size > DSSCC_MAX_SAVE_SIZE) {
                set_err(errbuf, errbuf_size, "The archive contains a save with an unsupported size.");
                free(records);
                dsscc_goomba_saves_free(out);
                return -1;
            }
            uint8_t *payload = NULL;
            size_t payload_len = 0;
            if (dsscc_lzo1x_decompress(record + GOOMBA_HEADER_SIZE,
                                       records[r].len - GOOMBA_HEADER_SIZE,
                                       DSSCC_MAX_SAVE_SIZE, &payload, &payload_len,
                                       errbuf, errbuf_size) != 0) {
                free(records);
                dsscc_goomba_saves_free(out);
                return -1;
            }
            if (payload_len != uncompressed_size) {
                free(payload);
                set_err(errbuf, errbuf_size, "The decompressed save size does not match its archive header.");
                free(records);
                dsscc_goomba_saves_free(out);
                return -1;
            }
            char *title = display_title(record + 16, 32);
            if (!title || title[0] == '\0') {
                free(title);
                free(payload);
                set_err(errbuf, errbuf_size, "The archive contains a save without a game title.");
                free(records);
                dsscc_goomba_saves_free(out);
                return -1;
            }
            if (saves_push(out, title, payload, payload_len, checksum) != 0) {
                free(title);
                free(payload);
                free(records);
                dsscc_goomba_saves_free(out);
                set_err(errbuf, errbuf_size, "Out of memory reading archive.");
                return -1;
            }
            free(title);
        } else if (record_type == 2 && records[r].len >= 12) {
            /* Last config record wins; a zero active checksum clears it. */
            uint32_t active = get_u32le(record + 8);
            if (active_checksum) *active_checksum = active;
            if (has_active) *has_active = active != 0;
        }
    }
    free(records);
    if (require_saves && out->len == 0) {
        set_err(errbuf, errbuf_size, "The archive does not contain any Game Boy or Game Boy Color SRAM saves.");
        dsscc_goomba_saves_free(out);
        return -1;
    }
    return 0;
}

int dsscc_extract_goomba_saves(const uint8_t *data, size_t len,
                               DssccGoombaSaves *out, char *errbuf, size_t errbuf_size) {
    uint32_t active = 0;
    int has_active = 0;
    if (parse_archive_saves(data, len, 0, out, &active, &has_active, errbuf, errbuf_size) != 0) {
        return -1;
    }
    if (out->len == 0) {
        set_err(errbuf, errbuf_size, "The archive does not contain any Game Boy or Game Boy Color SRAM saves.");
        dsscc_goomba_saves_free(out);
        return -1;
    }
    if (!has_active || len < DSSCC_ARCHIVE_SIZE) return 0;
    /* The unflushed SRAM window is the last 8 KiB of the archive; larger
     * saves keep their archived payload (mirrors the Python extractor). */
    for (size_t i = 0; i < out->len; i++) {
        DssccGoombaSave *save = &out->items[i];
        if (save->checksum == active && save->len <= 0x2000) {
            memcpy(save->data, data + 0xE000, save->len);
        }
    }
    return 0;
}

static int encode_sram_record(const DssccGoombaSave *save, uint8_t **out, size_t *out_len,
                              char *errbuf, size_t errbuf_size) {
    if (save->len == 0 || save->len > DSSCC_MAX_SAVE_SIZE) {
        snprintf(errbuf, errbuf_size, "%s: save size must be between 1 byte and 32 KiB.",
                 save->title ? save->title : "Save");
        return -1;
    }
    uint8_t *compressed = NULL;
    size_t compressed_len = 0;
    if (dsscc_lzo1x_compress(save->data, save->len, &compressed, &compressed_len,
                             errbuf, errbuf_size) != 0) {
        return -1;
    }
    size_t record_size = GOOMBA_HEADER_SIZE + compressed_len;
    size_t padding = (4 - (record_size % 4)) % 4;
    record_size += padding;
    uint8_t *record = calloc(1, record_size);
    if (!record) {
        free(compressed);
        set_err(errbuf, errbuf_size, "Out of memory building archive.");
        return -1;
    }
    put_u16le(record, (uint16_t)record_size);
    put_u16le(record + 2, 1);
    put_u32le(record + 4, (uint32_t)save->len);
    put_u32le(record + 8, 0);
    put_u32le(record + 12, save->checksum);
    /* Title: ASCII with '?' replacement per non-ASCII codepoint, 15
     * characters max (mirrors encode("ascii", "replace")[:15]), zero-padded. */
    {
        const unsigned char *p = (const unsigned char *)(save->title ? save->title : "");
        size_t tlen = 0;
        while (*p && tlen < 15) {
            unsigned char c = *p;
            if (c < 0x80) {
                record[16 + tlen++] = c;
                p++;
                continue;
            }
            /* Consume one UTF-8 sequence (or a lone byte) per '?'. */
            size_t want = (c >= 0xF0) ? 4 : (c >= 0xE0) ? 3 : (c >= 0xC0) ? 2 : 1;
            size_t taken = 1;
            while (taken < want && p[taken] >= 0x80 && p[taken] < 0xC0) taken++;
            p += taken;
            record[16 + tlen++] = '?';
        }
    }
    memcpy(record + GOOMBA_HEADER_SIZE, compressed, compressed_len);
    free(compressed);
    *out = record;
    *out_len = record_size;
    return 0;
}

static int append_bytes_dyn(uint8_t **buf, size_t *len, size_t *cap,
                            const uint8_t *data, size_t add) {
    if (*len + add > *cap) {
        size_t nc = *cap ? *cap : 4096;
        while (nc < *len + add) nc *= 2;
        uint8_t *grown = realloc(*buf, nc);
        if (!grown) return -1;
        *buf = grown;
        *cap = nc;
    }
    memcpy(*buf + *len, data, add);
    *len += add;
    return 0;
}

static int append_config_record(uint8_t **buf, size_t *len, size_t *cap, int gameboy_mode) {
    uint8_t config[GOOMBA_HEADER_SIZE];
    memset(config, 0, sizeof(config));
    put_u16le(config, GOOMBA_HEADER_SIZE);
    put_u16le(config + 2, 2);
    put_u32le(config + 8, 0);
    memcpy(config + 16, "CFG", 3);
    config[6] = (uint8_t)(gameboy_mode << 2);
    return append_bytes_dyn(buf, len, cap, config, sizeof(config));
}

int dsscc_build_goomba_archive(const DssccGoombaSave *saves, size_t count,
                               int gameboy_mode, uint8_t **out, size_t *out_len,
                               char *errbuf, size_t errbuf_size) {
    *out = NULL;
    *out_len = 0;
    if (count == 0) {
        set_err(errbuf, errbuf_size, "Select at least one .sav file to create an ESV archive.");
        return -1;
    }
    if (gameboy_mode < 0 || gameboy_mode > 3) {
        set_err(errbuf, errbuf_size, "The Game Boy mode must be between 0 and 3.");
        return -1;
    }
    uint8_t *archive = NULL;
    size_t len = 0, cap = 0;
    uint8_t state_id[4];
    put_u32le(state_id, 0x57A731D8u);
    append_bytes_dyn(&archive, &len, &cap, state_id, 4);
    for (size_t i = 0; i < count; i++) {
        uint8_t *record = NULL;
        size_t record_len = 0;
        if (encode_sram_record(&saves[i], &record, &record_len, errbuf, errbuf_size) != 0) {
            free(archive);
            return -1;
        }
        append_bytes_dyn(&archive, &len, &cap, record, record_len);
        free(record);
    }
    append_config_record(&archive, &len, &cap, gameboy_mode);
    {
        static const uint8_t terminator[8] = {0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF};
        append_bytes_dyn(&archive, &len, &cap, terminator, sizeof(terminator));
    }
    if (len > GOOMBA_ARCHIVE_DATA_LIMIT) {
        free(archive);
        set_err(errbuf, errbuf_size, "The selected saves exceed the space available in a Jagoomba/Goomba archive.");
        return -1;
    }
    while (len < DSSCC_ARCHIVE_SIZE) {
        if (append_bytes_dyn(&archive, &len, &cap, (const uint8_t *)"\0", 1) != 0) {
            free(archive);
            set_err(errbuf, errbuf_size, "Out of memory building archive.");
            return -1;
        }
    }
    *out = archive;
    *out_len = len;
    return 0;
}

int dsscc_merge_goomba_archive(const uint8_t *data, size_t len,
                               const DssccGoombaSave *incoming, size_t incoming_count,
                               int gameboy_mode, uint8_t **out, size_t *out_len,
                               char *errbuf, size_t errbuf_size) {
    *out = NULL;
    *out_len = 0;
    if (incoming_count == 0) {
        set_err(errbuf, errbuf_size, "Select at least one .sav file to add to the ESV archive.");
        return -1;
    }
    if (gameboy_mode != -1 && (gameboy_mode < 0 || gameboy_mode > 3)) {
        set_err(errbuf, errbuf_size, "The Game Boy mode must be between 0 and 3.");
        return -1;
    }
    uint32_t state_id = 0;
    RecordSlice *records = NULL;
    size_t records_len = 0;
    if (archive_records(data, len, &state_id, &records, &records_len, errbuf, errbuf_size) != 0) {
        return -1;
    }
    /* Existing saves (with active overlay) keyed by checksum. */
    DssccGoombaSaves old_saves = {0};
    int has_sram_records = 0;
    for (size_t i = 0; i < records_len; i++) {
        if (get_u16le(records[i].ptr + 2) == 1) has_sram_records = 1;
    }
    if (has_sram_records) {
        if (dsscc_extract_goomba_saves(data, len, &old_saves, errbuf, errbuf_size) != 0) {
            free(records);
            return -1;
        }
    }
    /* Merged save set keyed by checksum: old first, incoming replaces. */
    DssccGoombaSaves merged = {0};
    for (size_t i = 0; i < old_saves.len; i++) {
        DssccGoombaSave *save = &old_saves.items[i];
        /* Deep copy (saves_push duplicates title but takes data pointer). */
        uint8_t *copy = malloc(save->len ? save->len : 1);
        if (!copy) continue;
        memcpy(copy, save->data, save->len);
        saves_push(&merged, save->title, copy, save->len, save->checksum);
    }
    for (size_t i = 0; i < incoming_count; i++) {
        const DssccGoombaSave *save = &incoming[i];
        int replaced = 0;
        for (size_t m = 0; m < merged.len; m++) {
            if (merged.items[m].checksum == save->checksum) {
                uint8_t *copy = malloc(save->len ? save->len : 1);
                if (!copy) break;
                memcpy(copy, save->data, save->len);
                free(merged.items[m].data);
                free(merged.items[m].title);
                merged.items[m].data = copy;
                merged.items[m].len = save->len;
                merged.items[m].title = xstrdup(save->title);
                replaced = 1;
                break;
            }
        }
        if (!replaced) {
            uint8_t *copy = malloc(save->len ? save->len : 1);
            if (!copy) continue;
            memcpy(copy, save->data, save->len);
            saves_push(&merged, save->title, copy, save->len, save->checksum);
        }
    }
    dsscc_goomba_saves_free(&old_saves);
    /* Encode every merged save once. */
    uint8_t **encoded = calloc(merged.len ? merged.len : 1, sizeof(uint8_t *));
    size_t *encoded_lens = calloc(merged.len ? merged.len : 1, sizeof(size_t));
    if (!encoded || !encoded_lens) {
        free(encoded); free(encoded_lens);
        free(records);
        dsscc_goomba_saves_free(&merged);
        set_err(errbuf, errbuf_size, "Out of memory merging archive.");
        return -1;
    }
    for (size_t i = 0; i < merged.len; i++) {
        if (encode_sram_record(&merged.items[i], &encoded[i], &encoded_lens[i],
                               errbuf, errbuf_size) != 0) {
            for (size_t k = 0; k < merged.len; k++) free(encoded[k]);
            free(encoded); free(encoded_lens);
            free(records);
            dsscc_goomba_saves_free(&merged);
            return -1;
        }
    }
    uint8_t *archive = NULL;
    size_t archive_len = 0, archive_cap = 0;
    uint8_t state_bytes[4];
    put_u32le(state_bytes, state_id);
    append_bytes_dyn(&archive, &archive_len, &archive_cap, state_bytes, 4);
    uint32_t *used = calloc(merged.len ? merged.len : 1, sizeof(uint32_t));
    size_t used_len = 0;
    int config_found = 0;
    int failed = 0;
    for (size_t r = 0; r < records_len && !failed; r++) {
        const uint8_t *record = records[r].ptr;
        uint16_t record_size = get_u16le(record);
        uint16_t record_type = get_u16le(record + 2);
        if (record_type == 1) {
            uint32_t checksum = get_u32le(record + 12);
            size_t found = (size_t)-1;
            for (size_t m = 0; m < merged.len; m++) {
                if (merged.items[m].checksum == checksum) { found = m; break; }
            }
            int already = 0;
            for (size_t u = 0; u < used_len; u++) if (used[u] == checksum) already = 1;
            if (found != (size_t)-1 && !already) {
                append_bytes_dyn(&archive, &archive_len, &archive_cap, encoded[found], encoded_lens[found]);
                used[used_len++] = checksum;
            }
        } else if (record_type == 2) {
            config_found = 1;
            uint8_t *copy = malloc(record_size);
            if (!copy) { failed = 1; break; }
            memcpy(copy, record, record_size);
            if (gameboy_mode >= 0) {
                copy[6] = (uint8_t)((copy[6] & ~DSSCC_CONFIG_GB_MODE_MASK) | (gameboy_mode << 2));
            }
            if (record_size >= 12) {
                memset(copy + 8, 0, 4);
            }
            append_bytes_dyn(&archive, &archive_len, &archive_cap, copy, record_size);
            free(copy);
        } else {
            append_bytes_dyn(&archive, &archive_len, &archive_cap, record, records[r].len);
        }
    }
    free(records);
    if (!failed) {
        for (size_t m = 0; m < merged.len; m++) {
            int already = 0;
            for (size_t u = 0; u < used_len; u++) if (used[u] == merged.items[m].checksum) already = 1;
            if (!already) {
                append_bytes_dyn(&archive, &archive_len, &archive_cap, encoded[m], encoded_lens[m]);
            }
        }
        if (!config_found) {
            append_config_record(&archive, &archive_len, &archive_cap,
                                 gameboy_mode >= 0 ? gameboy_mode : DSSCC_GB_MODE_GB);
        }
        static const uint8_t terminator[8] = {0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF};
        append_bytes_dyn(&archive, &archive_len, &archive_cap, terminator, sizeof(terminator));
        if (archive_len > GOOMBA_ARCHIVE_DATA_LIMIT) {
            set_err(errbuf, errbuf_size, "The combined saves exceed the space available in the ESV archive.");
            failed = 1;
        } else {
            while (archive_len < DSSCC_ARCHIVE_SIZE) {
                if (append_bytes_dyn(&archive, &archive_len, &archive_cap, (const uint8_t *)"\0", 1) != 0) {
                    failed = 1;
                    break;
                }
            }
        }
    }
    free(used);
    for (size_t i = 0; i < merged.len; i++) free(encoded[i]);
    free(encoded);
    free(encoded_lens);
    dsscc_goomba_saves_free(&merged);
    if (failed) {
        free(archive);
        if (!errbuf[0]) set_err(errbuf, errbuf_size, "Out of memory merging archive.");
        return -1;
    }
    *out = archive;
    *out_len = archive_len;
    return 0;
}

/* ------------------------------------------------------------------ */
/* ROM helpers + index                                                 */
/* ------------------------------------------------------------------ */

int dsscc_rom_checksum(const uint8_t *rom, size_t len, uint32_t *out,
                       char *errbuf, size_t errbuf_size) {
    if (len < 0x4000) {
        set_err(errbuf, errbuf_size, "The matching GB/GBC ROM is smaller than 16 KiB.");
        return -1;
    }
    uint32_t sum = 0;
    for (size_t offset = 0; offset < 0x4000; offset += 128) {
        sum += get_u32le(rom + offset);
    }
    *out = sum;
    return 0;
}

int dsscc_rom_title(const uint8_t *rom, size_t len, char **out,
                    char *errbuf, size_t errbuf_size) {
    *out = NULL;
    if (len < 0x144) {
        set_err(errbuf, errbuf_size, "The GB/GBC ROM header is incomplete.");
        return -1;
    }
    uint8_t title[15];
    memcpy(title, rom + 0x134, 15);
    if (rom[0x143] >= 0x80 && title[11] && title[12] && title[13] && title[14]) {
        title[11] = title[12] = title[13] = title[14] = 0;
    }
    *out = display_title(title, 15);
    return *out ? 0 : -1;
}

static char *normalized_rom_title(const char *title) {
    /* Strip one trailing bracket/paren group, then keep [a-z0-9] folded. */
    const char *text = title ? title : "";
    size_t len = strlen(text);
    while (len > 0 && (text[len - 1] == ' ' || text[len - 1] == '\t')) len--;
    size_t cut = len;
    if (len > 0 && (text[len - 1] == ')' || text[len - 1] == ']')) {
        size_t open = (size_t)-1;
        for (size_t i = 0; i < len; i++) {
            if (text[i] == '(' || text[i] == '[') open = i;
        }
        if (open != (size_t)-1) {
            int interior_ok = 1;
            for (size_t i = open + 1; i + 1 < len; i++) {
                if (text[i] == ')' || text[i] == ']') interior_ok = 0;
            }
            if (interior_ok) cut = open;
        }
    }
    char *out = malloc(cut + 1);
    if (!out) return NULL;
    size_t w = 0;
    for (size_t i = 0; i < cut; i++) {
        unsigned char c = (unsigned char)text[i];
        if (c >= 'A' && c <= 'Z') c = (unsigned char)tolower(c);
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out[w++] = (char)c;
    }
    out[w] = '\0';
    return out;
}

static const char *stem_of(const char *path) {
    const char *base = path;
    const char *slash = strrchr(path, '/');
    const char *bslash = strrchr(path, '\\');
    if (bslash && (!slash || bslash > slash)) slash = bslash;
    if (slash) base = slash + 1;
    return base;
}

static char *stem_string(const char *path) {
    const char *base = stem_of(path);
    const char *dot = strrchr(base, '.');
    if (!dot || dot == base) return xstrdup(base);
    size_t len = (size_t)(dot - base);
    char *stem = malloc(len + 1);
    if (!stem) return NULL;
    memcpy(stem, base, len);
    stem[len] = '\0';
    return stem;
}

static int rom_info_preference_cmp(const DssccGbRomInfo *a, const DssccGbRomInfo *b) {
    char *fa = NULL, *fb = NULL;
    /* Casefolded title compare (ASCII). */
    fa = xstrdup(a->title ? a->title : "");
    fb = xstrdup(b->title ? b->title : "");
    if (fa) for (char *p = fa; *p; p++) *p = (char)tolower((unsigned char)*p);
    if (fb) for (char *p = fb; *p; p++) *p = (char)tolower((unsigned char)*p);
    int cmp = 0;
    if (fa && fb) cmp = strcmp(fa, fb);
    free(fa); free(fb);
    if (cmp != 0) return cmp;
    if (a->mapper_type != b->mapper_type) return a->mapper_type > b->mapper_type ? 1 : -1;
    long ra = a->has_ram_size ? a->ram_size : -1;
    long rb = b->has_ram_size ? b->ram_size : -1;
    if (ra != rb) return ra > rb ? 1 : -1;
    if (a->cgb_compatible != b->cgb_compatible) return a->cgb_compatible > b->cgb_compatible ? 1 : -1;
    return 0;
}

typedef struct {
    char **paths;
    size_t len;
    size_t cap;
} RomPathCtx;

static int rom_collect_cb(void *ctx, const char *path, int is_dir) {
    RomPathCtx *collect = (RomPathCtx *)ctx;
    if (is_dir) return 0;
    const char *dot = strrchr(path, '.');
    if (!dot) return 0;
    if (!(ascii_ieq(dot, ".gb") || ascii_ieq(dot, ".gbc"))) return 0;
    if (collect->len == collect->cap) {
        size_t nc = collect->cap ? collect->cap * 2 : 128;
        char **grown = realloc(collect->paths, nc * sizeof(char *));
        if (!grown) return 1;
        collect->paths = grown; collect->cap = nc;
    }
    collect->paths[collect->len++] = xstrdup(path);
    return 0;
}

int dsscc_scan_gb_rom_index(const char *root,
                            void (*progress)(void *ctx, size_t current, size_t total,
                                             const char *path),
                            void *progress_ctx, DssccGbRomIndex *out,
                            char *errbuf, size_t errbuf_size) {
    memset(out, 0, sizeof(*out));
    RomPathCtx collect = {0};
    if (dsscc_walk_tree(root, rom_collect_cb, &collect) != 0) {
        snprintf(errbuf, errbuf_size, "Could not scan the SD card for GB/GBC ROMs: %s", root);
        for (size_t i = 0; i < collect.len; i++) free(collect.paths[i]);
        free(collect.paths);
        return -1;
    }
    size_t total = collect.len;
    if (progress) progress(progress_ctx, 0, total, root);
    static const struct { int code; long size; } ram_sizes[] = {
        {1, 0x800}, {2, 0x2000}, {3, 0x8000}, {4, 0x20000}, {5, 0x10000},
    };
    for (size_t i = 0; i < collect.len; i++) {
        const char *path = collect.paths[i];
        FILE *file = fopen(path, "rb");
        if (!file) {
            if (progress) progress(progress_ctx, i + 1, total, path);
            continue;
        }
        uint8_t header[0x4000];
        size_t read = fread(header, 1, sizeof(header), file);
        fclose(file);
        char *title = NULL;
        uint32_t checksum = 0;
        int valid = read >= 0x4000 &&
                    dsscc_rom_title(header, read, &title, NULL, 0) == 0 &&
                    dsscc_rom_checksum(header, read, &checksum, NULL, 0) == 0;
        if (!valid) {
            free(title);
            if (progress) progress(progress_ctx, i + 1, total, path);
            continue;
        }
        DssccGbRomInfo info;
        info.title = title;
        info.checksum = checksum;
        info.mapper_type = header[0x147];
        info.ram_size = -1;
        info.has_ram_size = 0;
        for (size_t r = 0; r < sizeof(ram_sizes) / sizeof(ram_sizes[0]); r++) {
            if (ram_sizes[r].code == header[0x149]) {
                info.ram_size = ram_sizes[r].size;
                info.has_ram_size = 1;
            }
        }
        info.cgb_compatible = (header[0x143] & 0x80) != 0;
        char *keys[2];
        keys[0] = normalized_rom_title(info.title);
        char *stem = stem_string(path);
        keys[1] = stem ? normalized_rom_title(stem) : NULL;
        free(stem);
        /* Append the record once; key entries point at it. */
        if (out->records_len == out->records_cap) {
            size_t nc = out->records_cap ? out->records_cap * 2 : 64;
            DssccGbRomInfo *grown = realloc(out->records, nc * sizeof(DssccGbRomInfo));
            if (!grown) {
                free(keys[0]); free(keys[1]);
                free(title);
                if (progress) progress(progress_ctx, i + 1, total, path);
                continue;
            }
            out->records = grown; out->records_cap = nc;
        }
        size_t record_index = out->records_len;
        out->records[out->records_len++] = info; /* takes ownership of title */
        for (int k = 0; k < 2; k++) {
            if (!keys[k] || !keys[k][0]) continue;
            if (k == 1 && keys[0] && strcmp(keys[0], keys[1]) == 0) continue;
            /* Find existing (key, checksum) entry: keep preferred record. */
            size_t found = (size_t)-1;
            for (size_t e = 0; e < out->keys_len; e++) {
                if (strcmp(out->keys[e].key, keys[k]) == 0 &&
                    out->records[out->keys[e].record_index].checksum == checksum) {
                    found = e;
                    break;
                }
            }
            if (found != (size_t)-1) {
                DssccGbRomInfo *existing = &out->records[out->keys[found].record_index];
                if (rom_info_preference_cmp(&info, existing) > 0) {
                    out->keys[found].record_index = record_index;
                }
            } else {
                if (out->keys_len == out->keys_cap) {
                    size_t nc = out->keys_cap ? out->keys_cap * 2 : 64;
                    void *grown_keys = realloc(out->keys, nc * sizeof(*out->keys));
                    if (!grown_keys) continue;
                    out->keys = grown_keys; out->keys_cap = nc;
                }
                out->keys[out->keys_len].key = xstrdup(keys[k]);
                out->keys[out->keys_len].record_index = record_index;
                out->keys_len++;
            }
        }
        free(keys[0]);
        free(keys[1]);
        if (progress) progress(progress_ctx, i + 1, total, path);
    }
    for (size_t i = 0; i < collect.len; i++) free(collect.paths[i]);
    free(collect.paths);
    return 0;
}

void dsscc_gb_rom_index_free(DssccGbRomIndex *index) {
    if (!index) return;
    for (size_t i = 0; i < index->records_len; i++) free(index->records[i].title);
    free(index->records);
    for (size_t i = 0; i < index->keys_len; i++) free(index->keys[i].key);
    free(index->keys);
    memset(index, 0, sizeof(*index));
}

int dsscc_match_save_to_rom_info(const DssccGbRomIndex *index, const char *save_path,
                                 const DssccGbRomInfo **out, char *errbuf, size_t errbuf_size) {
    *out = NULL;
    char *stem = stem_string(save_path);
    char *key = stem ? normalized_rom_title(stem) : NULL;
    const char *base_name = stem_of(save_path);
    /* Collect records for key (fallback: first 15 chars of stem). */
    const DssccGbRomInfo *matches[64];
    size_t match_count = 0;
    for (int attempt = 0; attempt < 2 && match_count == 0; attempt++) {
        char *lookup_key = NULL;
        if (attempt == 0) {
            lookup_key = key;
        } else {
            char truncated[16];
            size_t bl = strlen(base_name);
            /* stem[:15] in Python is on the stem string (no extension). */
            char *stem_full = stem_string(save_path);
            size_t sl = stem_full ? strlen(stem_full) : 0;
            size_t take = sl < 15 ? sl : 15;
            (void)bl;
            char *tmp = malloc(take + 1);
            if (tmp) {
                memcpy(tmp, stem_full ? stem_full : "", take);
                tmp[take] = '\0';
                lookup_key = normalized_rom_title(tmp);
                free(tmp);
            }
            free(stem_full);
            (void)truncated;
        }
        if (!lookup_key || !lookup_key[0]) continue;
        match_count = 0;
        for (size_t i = 0; i < index->keys_len; i++) {
            if (strcmp(index->keys[i].key, lookup_key) != 0) continue;
            const DssccGbRomInfo *info = &index->records[index->keys[i].record_index];
            int dup = 0;
            for (size_t m = 0; m < match_count; m++) {
                if (matches[m]->checksum == info->checksum) dup = 1;
            }
            if (!dup && match_count < 64) matches[match_count++] = info;
        }
        if (attempt == 1) free(lookup_key);
    }
    free(stem);
    free(key);
    if (match_count == 0) {
        snprintf(errbuf, errbuf_size, "No matching GB/GBC ROM was found for %s.", base_name);
        return -1;
    }
    if (match_count > 1) {
        snprintf(errbuf, errbuf_size, "More than one ROM with a different checksum matches %s.", base_name);
        return -1;
    }
    *out = matches[0];
    return 0;
}

int dsscc_strip_mbc3_rtc_trailer(const uint8_t *data, size_t len,
                                 const DssccGbRomInfo *info,
                                 uint8_t **out, size_t *out_len, int *stripped) {
    *stripped = 0;
    *out = NULL;
    *out_len = 0;
    if (info && (info->mapper_type == 0x0F || info->mapper_type == 0x10) &&
        info->has_ram_size && info->ram_size > 0 &&
        info->ram_size <= DSSCC_MAX_SAVE_SIZE &&
        len == (size_t)info->ram_size + DSSCC_FLASHGBX_MBC3_RTC_SIZE) {
        size_t rtc_start = (size_t)info->ram_size;
        if (memcmp(data + rtc_start, data + rtc_start + 20, 20) == 0) {
            uint8_t *copy = malloc((size_t)info->ram_size ? (size_t)info->ram_size : 1);
            if (!copy) return -1;
            memcpy(copy, data, (size_t)info->ram_size);
            *out = copy;
            *out_len = (size_t)info->ram_size;
            *stripped = 1;
            return 0;
        }
    }
    uint8_t *copy = malloc(len ? len : 1);
    if (!copy) return -1;
    memcpy(copy, data, len);
    *out = copy;
    *out_len = len;
    return 0;
}

char *dsscc_save_filename(const char *title) {
    const char *text = title ? title : "";
    char *safe = xstrdup(text);
    if (!safe) return NULL;
    for (char *p = safe; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x20 || strchr("<>:\"/\\|?*", c)) *p = '_';
    }
    /* Strip spaces/dots at both ends (Python .strip(" .")). */
    size_t len = strlen(safe);
    size_t start = 0;
    while (start < len && (safe[start] == ' ' || safe[start] == '.')) start++;
    while (len > start && (safe[len - 1] == ' ' || safe[len - 1] == '.')) len--;
    const char *core = start < len ? safe + start : safe + len;
    size_t core_len = len - start;
    const char *fallback = "Game Boy Save";
    const char *use = core_len > 0 ? core : fallback;
    size_t use_len = core_len > 0 ? core_len : strlen(fallback);
    char *result = malloc(use_len + 5);
    if (!result) { free(safe); return NULL; }
    memcpy(result, use, use_len);
    memcpy(result + use_len, ".sav", 5);
    free(safe);
    return result;
}
