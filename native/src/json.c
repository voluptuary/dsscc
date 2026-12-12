#include "dsscc/json.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *p;
    const char *end;
    char *errbuf;
    size_t errbuf_size;
    int failed;
} Parser;

static void set_error(Parser *parser, const char *message) {
    if (!parser->failed && parser->errbuf && parser->errbuf_size > 0) {
        snprintf(parser->errbuf, parser->errbuf_size, "%s", message);
    }
    parser->failed = 1;
}

static int buf_putc(char **buf, size_t *len, size_t *cap, char ch) {
    if (*len + 1 >= *cap) {
        size_t new_cap = *cap ? *cap * 2 : 64;
        char *grown = realloc(*buf, new_cap);
        if (!grown) return -1;
        *buf = grown;
        *cap = new_cap;
    }
    (*buf)[(*len)++] = ch;
    return 0;
}

static int buf_put_utf8(char **buf, size_t *len, size_t *cap, uint32_t cp) {
    char tmp[4];
    int n = 0;
    if (cp < 0x80) {
        tmp[n++] = (char)cp;
    } else if (cp < 0x800) {
        tmp[n++] = (char)(0xC0 | (cp >> 6));
        tmp[n++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        tmp[n++] = (char)(0xE0 | (cp >> 12));
        tmp[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        tmp[n++] = (char)(0x80 | (cp & 0x3F));
    } else {
        tmp[n++] = (char)(0xF0 | (cp >> 18));
        tmp[n++] = (char)(0x80 | ((cp >> 12) & 0x3F));
        tmp[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        tmp[n++] = (char)(0x80 | (cp & 0x3F));
    }
    for (int i = 0; i < n; i++) {
        if (buf_putc(buf, len, cap, tmp[i]) != 0) return -1;
    }
    return 0;
}

static DssccJson *new_value(Parser *parser, DssccJsonType type) {
    DssccJson *value = calloc(1, sizeof(DssccJson));
    if (value) value->type = type;
    else set_error(parser, "out of memory");
    return value;
}

static void skip_ws(Parser *parser) {
    while (parser->p < parser->end) {
        char c = *parser->p;
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') parser->p++;
        else break;
    }
}

static int parse_hex4(Parser *parser, uint32_t *out) {
    if (parser->end - parser->p < 4) return -1;
    uint32_t value = 0;
    for (int i = 0; i < 4; i++) {
        char c = parser->p[i];
        value <<= 4;
        if (c >= '0' && c <= '9') value |= (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f') value |= (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') value |= (uint32_t)(c - 'A' + 10);
        else return -1;
    }
    parser->p += 4;
    *out = value;
    return 0;
}

/* Parses a string literal; returns malloc'd NUL-terminated UTF-8 or NULL. */
static char *parse_string_raw(Parser *parser) {
    if (parser->p >= parser->end || *parser->p != '"') {
        set_error(parser, "expected string");
        return NULL;
    }
    parser->p++;
    char *buf = NULL;
    size_t len = 0, cap = 0;
    while (parser->p < parser->end) {
        unsigned char c = (unsigned char)*parser->p++;
        if (c == '"') {
            if (buf_putc(&buf, &len, &cap, '\0') != 0) {
                free(buf);
                set_error(parser, "out of memory");
                return NULL;
            }
            return buf;
        }
        if (c == '\\') {
            if (parser->p >= parser->end) break;
            char esc = *parser->p++;
            char simple = 0;
            switch (esc) {
                case '"': simple = '"'; break;
                case '\\': simple = '\\'; break;
                case '/': simple = '/'; break;
                case 'b': simple = '\b'; break;
                case 'f': simple = '\f'; break;
                case 'n': simple = '\n'; break;
                case 'r': simple = '\r'; break;
                case 't': simple = '\t'; break;
                case 'u': {
                    uint32_t cp = 0;
                    if (parse_hex4(parser, &cp) != 0) {
                        free(buf);
                        set_error(parser, "invalid \\u escape");
                        return NULL;
                    }
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        uint32_t low = 0;
                        if (parser->end - parser->p >= 6 && parser->p[0] == '\\' && parser->p[1] == 'u' &&
                            parse_hex4(parser, &low) == 0 && low >= 0xDC00 && low <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                        } else {
                            cp = 0xFFFD;
                        }
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        cp = 0xFFFD;
                    }
                    if (buf_put_utf8(&buf, &len, &cap, cp) != 0) {
                        free(buf);
                        set_error(parser, "out of memory");
                        return NULL;
                    }
                    continue;
                }
                default:
                    free(buf);
                    set_error(parser, "invalid escape");
                    return NULL;
            }
            if (buf_putc(&buf, &len, &cap, simple) != 0) {
                free(buf);
                set_error(parser, "out of memory");
                return NULL;
            }
            continue;
        }
        if (c < 0x20) {
            free(buf);
            set_error(parser, "control character in string");
            return NULL;
        }
        if (buf_putc(&buf, &len, &cap, (char)c) != 0) {
            free(buf);
            set_error(parser, "out of memory");
            return NULL;
        }
    }
    free(buf);
    set_error(parser, "unterminated string");
    return NULL;
}

static DssccJson *parse_value(Parser *parser, int depth);

static int append_item(Parser *parser, DssccJson *parent, char *key, DssccJson *child) {
    if (parent->len == parent->cap) {
        size_t new_cap = parent->cap ? parent->cap * 2 : 8;
        DssccJson **items = realloc(parent->items, new_cap * sizeof(*items));
        if (!items) { set_error(parser, "out of memory"); return -1; }
        parent->items = items;
        if (parent->type == DSSCC_JSON_OBJECT) {
            char **keys = realloc(parent->keys, new_cap * sizeof(*keys));
            if (!keys) { set_error(parser, "out of memory"); return -1; }
            parent->keys = keys;
        }
        parent->cap = new_cap;
    }
    if (parent->type == DSSCC_JSON_OBJECT) parent->keys[parent->len] = key;
    parent->items[parent->len] = child;
    parent->len++;
    return 0;
}

static DssccJson *parse_value(Parser *parser, int depth) {
    if (depth > 200) {
        set_error(parser, "JSON nesting too deep");
        return NULL;
    }
    skip_ws(parser);
    if (parser->p >= parser->end) {
        set_error(parser, "unexpected end of JSON");
        return NULL;
    }
    char c = *parser->p;
    if (c == '{') {
        parser->p++;
        DssccJson *object = new_value(parser, DSSCC_JSON_OBJECT);
        if (!object) return NULL;
        skip_ws(parser);
        if (parser->p < parser->end && *parser->p == '}') { parser->p++; return object; }
        for (;;) {
            skip_ws(parser);
            char *key = parse_string_raw(parser);
            if (!key) { dsscc_json_free(object); return NULL; }
            skip_ws(parser);
            if (parser->p >= parser->end || *parser->p != ':') {
                free(key);
                set_error(parser, "expected ':' in object");
                dsscc_json_free(object);
                return NULL;
            }
            parser->p++;
            DssccJson *child = parse_value(parser, depth + 1);
            if (!child) { free(key); dsscc_json_free(object); return NULL; }
            if (append_item(parser, object, key, child) != 0) {
                free(key);
                dsscc_json_free(child);
                dsscc_json_free(object);
                return NULL;
            }
            skip_ws(parser);
            if (parser->p < parser->end && *parser->p == ',') { parser->p++; continue; }
            if (parser->p < parser->end && *parser->p == '}') { parser->p++; return object; }
            set_error(parser, "expected ',' or '}' in object");
            dsscc_json_free(object);
            return NULL;
        }
    }
    if (c == '[') {
        parser->p++;
        DssccJson *array = new_value(parser, DSSCC_JSON_ARRAY);
        if (!array) return NULL;
        skip_ws(parser);
        if (parser->p < parser->end && *parser->p == ']') { parser->p++; return array; }
        for (;;) {
            DssccJson *child = parse_value(parser, depth + 1);
            if (!child) { dsscc_json_free(array); return NULL; }
            if (append_item(parser, array, NULL, child) != 0) {
                dsscc_json_free(child);
                dsscc_json_free(array);
                return NULL;
            }
            skip_ws(parser);
            if (parser->p < parser->end && *parser->p == ',') { parser->p++; continue; }
            if (parser->p < parser->end && *parser->p == ']') { parser->p++; return array; }
            set_error(parser, "expected ',' or ']' in array");
            dsscc_json_free(array);
            return NULL;
        }
    }
    if (c == '"') {
        char *text = parse_string_raw(parser);
        if (!text) return NULL;
        DssccJson *value = new_value(parser, DSSCC_JSON_STRING);
        if (!value) { free(text); return NULL; }
        value->string = text;
        return value;
    }
    if (c == 't' && parser->end - parser->p >= 4 && memcmp(parser->p, "true", 4) == 0) {
        parser->p += 4;
        DssccJson *value = new_value(parser, DSSCC_JSON_BOOL);
        if (value) value->boolean = 1;
        return value;
    }
    if (c == 'f' && parser->end - parser->p >= 5 && memcmp(parser->p, "false", 5) == 0) {
        parser->p += 5;
        return new_value(parser, DSSCC_JSON_BOOL);
    }
    if (c == 'n' && parser->end - parser->p >= 4 && memcmp(parser->p, "null", 4) == 0) {
        parser->p += 4;
        return new_value(parser, DSSCC_JSON_NULL);
    }
    /* Number. */
    const char *start = parser->p;
    if (parser->p < parser->end && *parser->p == '-') parser->p++;
    if (parser->p >= parser->end || *parser->p < '0' || *parser->p > '9') {
        set_error(parser, "unexpected character in JSON");
        return NULL;
    }
    if (*parser->p == '0') {
        parser->p++;
    } else {
        while (parser->p < parser->end && *parser->p >= '0' && *parser->p <= '9') parser->p++;
    }
    if (parser->p < parser->end && *parser->p == '.') {
        parser->p++;
        if (parser->p >= parser->end || *parser->p < '0' || *parser->p > '9') {
            set_error(parser, "invalid number fraction");
            return NULL;
        }
        while (parser->p < parser->end && *parser->p >= '0' && *parser->p <= '9') parser->p++;
    }
    if (parser->p < parser->end && (*parser->p == 'e' || *parser->p == 'E')) {
        parser->p++;
        if (parser->p < parser->end && (*parser->p == '+' || *parser->p == '-')) parser->p++;
        if (parser->p >= parser->end || *parser->p < '0' || *parser->p > '9') {
            set_error(parser, "invalid number exponent");
            return NULL;
        }
        while (parser->p < parser->end && *parser->p >= '0' && *parser->p <= '9') parser->p++;
    }
    {
        size_t len = (size_t)(parser->p - start);
        char *raw = malloc(len + 1);
        DssccJson *value;
        if (!raw) { set_error(parser, "out of memory"); return NULL; }
        memcpy(raw, start, len);
        raw[len] = '\0';
        value = new_value(parser, DSSCC_JSON_NUMBER);
        if (!value) { free(raw); return NULL; }
        value->number = strtod(raw, NULL);
        value->string = raw;
        return value;
    }
}

int dsscc_json_parse(const char *text, size_t len, DssccJson **out,
                     char *errbuf, size_t errbuf_size) {
    Parser parser;
    if (!out) return -1;
    *out = NULL;
    if (!text) {
        if (errbuf && errbuf_size) snprintf(errbuf, errbuf_size, "no JSON text");
        return -1;
    }
    parser.p = text;
    parser.end = text + len;
    parser.errbuf = errbuf;
    parser.errbuf_size = errbuf_size;
    parser.failed = 0;
    DssccJson *value = parse_value(&parser, 0);
    if (!value) return -1;
    skip_ws(&parser);
    if (parser.p != parser.end) {
        set_error(&parser, "trailing characters after JSON value");
        dsscc_json_free(value);
        return -1;
    }
    *out = value;
    return 0;
}

void dsscc_json_free(DssccJson *value) {
    if (!value) return;
    free(value->string);
    for (size_t i = 0; i < value->len; i++) {
        dsscc_json_free(value->items ? value->items[i] : NULL);
        if (value->keys) free(value->keys[i]);
    }
    free(value->items);
    free(value->keys);
    free(value);
}

const DssccJson *dsscc_json_get(const DssccJson *object, const char *key) {
    if (!object || object->type != DSSCC_JSON_OBJECT || !key) return NULL;
    /* Last duplicate wins, matching Python dict semantics. */
    const DssccJson *found = NULL;
    for (size_t i = 0; i < object->len; i++) {
        if (object->keys[i] && strcmp(object->keys[i], key) == 0) found = object->items[i];
    }
    return found;
}

const char *dsscc_json_string(const DssccJson *value) {
    if (!value || value->type != DSSCC_JSON_STRING) return NULL;
    return value->string;
}

double dsscc_json_number(const DssccJson *value) {
    if (!value || value->type != DSSCC_JSON_NUMBER) return 0;
    return value->number;
}

int dsscc_json_escape_append(char **buf, size_t *len, size_t *cap, const char *value) {
    static const char hex[] = "0123456789abcdef";
    if (buf_putc(buf, len, cap, '"') != 0) return -1;
    for (const unsigned char *p = (const unsigned char *)(value ? value : ""); *p; p++) {
        unsigned char c = *p;
        char simple = 0;
        switch (c) {
            case '"': simple = '"'; break;
            case '\\': simple = '\\'; break;
            case '\b': simple = 'b'; break;
            case '\f': simple = 'f'; break;
            case '\n': simple = 'n'; break;
            case '\r': simple = 'r'; break;
            case '\t': simple = 't'; break;
            default: break;
        }
        if (simple) {
            if (buf_putc(buf, len, cap, '\\') != 0 || buf_putc(buf, len, cap, simple) != 0) return -1;
        } else if (c < 0x20) {
            char esc[7] = {'\\', 'u', '0', '0', hex[(c >> 4) & 0xF], hex[c & 0xF], 0};
            for (int i = 0; esc[i]; i++) {
                if (buf_putc(buf, len, cap, esc[i]) != 0) return -1;
            }
        } else {
            if (buf_putc(buf, len, cap, (char)c) != 0) return -1;
        }
    }
    return buf_putc(buf, len, cap, '"');
}
