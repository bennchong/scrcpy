#ifndef SC_AUTOMATION_JSON_H
#define SC_AUTOMATION_JSON_H

#include "common.h"

#include <stdbool.h>
#include <stddef.h>

#include "util/strbuf.h"

/**
 * Minimal JSON support (RFC 8259), sufficient for automation scripts.
 *
 * The parser builds a tree of values. Numbers are stored as double; strings
 * are decoded to NUL-terminated UTF-8 (strings containing U+0000 are
 * rejected).
 */

enum sc_json_type {
    SC_JSON_NULL,
    SC_JSON_BOOL,
    SC_JSON_NUMBER,
    SC_JSON_STRING,
    SC_JSON_ARRAY,
    SC_JSON_OBJECT,
};

struct sc_json_member;

struct sc_json_value {
    enum sc_json_type type;
    union {
        bool boolean;
        double number;
        char *string; // owned
        struct {
            struct sc_json_value **items; // owned
            size_t count;
        } array;
        struct {
            struct sc_json_member *members; // owned
            size_t count;
        } object;
    };
};

struct sc_json_member {
    char *key; // owned
    struct sc_json_value *value; // owned
};

/**
 * Parse a JSON document
 *
 * Return NULL on error (the error is logged).
 */
struct sc_json_value *
sc_json_parse(const char *s, size_t len);

void
sc_json_free(struct sc_json_value *value);

/**
 * Return the value of the member `key` of an object, or NULL if the value is
 * not an object or has no such member
 */
const struct sc_json_value *
sc_json_object_get(const struct sc_json_value *object, const char *key);

/**
 * Append a JSON string literal (with quotes and escapes) to buf
 */
bool
sc_json_append_string(struct sc_strbuf *buf, const char *s);

#endif
