#ifndef DSSCC_JSON_H
#define DSSCC_JSON_H

#include <stddef.h>

typedef enum {
    DSSCC_JSON_NULL = 0,
    DSSCC_JSON_BOOL,
    DSSCC_JSON_NUMBER,
    DSSCC_JSON_STRING,
    DSSCC_JSON_ARRAY,
    DSSCC_JSON_OBJECT,
} DssccJsonType;

typedef struct DssccJson DssccJson;
struct DssccJson {
    DssccJsonType type;
    int boolean;
    double number;
    char *string; /* owned, UTF-8 (numbers/strings only) */
    /* Array: items[0..len). Object: keys[i] pairs with items[i]. */
    DssccJson **items;
    char **keys;
    size_t len;
    size_t cap;
};

/* Parses text[0..len). Returns 0 on success. On failure *out is NULL and,
 * if errbuf is given, a short message is written there. */
int dsscc_json_parse(const char *text, size_t len, DssccJson **out,
                     char *errbuf, size_t errbuf_size);
void dsscc_json_free(DssccJson *value);

/* Object lookup; NULL when absent or not an object. */
const DssccJson *dsscc_json_get(const DssccJson *object, const char *key);
/* String value or NULL. */
const char *dsscc_json_string(const DssccJson *value);
/* Number value (0 when not a number). */
double dsscc_json_number(const DssccJson *value);

/* Appends a JSON-escaped string literal (including quotes) to buf. */
int dsscc_json_escape_append(char **buf, size_t *len, size_t *cap, const char *value);

/* Serializes a DOM value (compact). Returns malloc'd text or NULL. */
char *dsscc_json_stringify(const DssccJson *value);

/* DOM builders/mutators (take ownership of value/child). */
DssccJson *dsscc_json_new(DssccJsonType type);
DssccJson *dsscc_json_new_string(const char *text);
DssccJson *dsscc_json_new_number(double number);
DssccJson *dsscc_json_new_bool(int boolean);
int dsscc_json_object_set(DssccJson *object, const char *key, DssccJson *value);
int dsscc_json_array_push(DssccJson *array, DssccJson *value);

#endif
