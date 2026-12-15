#include "json.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "util/log.h"

#define SC_JSON_MAX_DEPTH 64

struct sc_json_parser {
    const char *s;
    size_t len;
    size_t pos;
    unsigned depth;
    const char *error; // static string
};

static struct sc_json_value *
parse_value(struct sc_json_parser *p);

static inline bool
at_end(struct sc_json_parser *p) {
    return p->pos >= p->len;
}

static inline char
peek(struct sc_json_parser *p) {
    return at_end(p) ? '\0' : p->s[p->pos];
}

static void
skip_ws(struct sc_json_parser *p) {
    while (!at_end(p)) {
        char c = p->s[p->pos];
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
            break;
        }
        ++p->pos;
    }
}

static bool
fail(struct sc_json_parser *p, const char *error) {
    if (!p->error) {
        p->error = error;
    }
    return false;
}

static bool
expect_literal(struct sc_json_parser *p, const char *lit) {
    size_t n = strlen(lit);
    if (p->len - p->pos < n || memcmp(&p->s[p->pos], lit, n)) {
        return fail(p, "invalid literal");
    }
    p->pos += n;
    return true;
}

static struct sc_json_value *
new_value(struct sc_json_parser *p, enum sc_json_type type) {
    struct sc_json_value *v = calloc(1, sizeof(*v));
    if (!v) {
        LOG_OOM();
        fail(p, "out of memory");
        return NULL;
    }
    v->type = type;
    return v;
}

static int
hex_digit(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static bool
parse_hex4(struct sc_json_parser *p, uint32_t *out) {
    if (p->len - p->pos < 4) {
        return fail(p, "truncated \\u escape");
    }
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
        int d = hex_digit(p->s[p->pos++]);
        if (d < 0) {
            return fail(p, "invalid \\u escape");
        }
        v = (v << 4) | d;
    }
    *out = v;
    return true;
}

static bool
append_utf8(struct sc_strbuf *buf, uint32_t cp) {
    char tmp[4];
    size_t n;
    if (cp < 0x80) {
        tmp[0] = cp;
        n = 1;
    } else if (cp < 0x800) {
        tmp[0] = 0xC0 | (cp >> 6);
        tmp[1] = 0x80 | (cp & 0x3F);
        n = 2;
    } else if (cp < 0x10000) {
        tmp[0] = 0xE0 | (cp >> 12);
        tmp[1] = 0x80 | ((cp >> 6) & 0x3F);
        tmp[2] = 0x80 | (cp & 0x3F);
        n = 3;
    } else {
        tmp[0] = 0xF0 | (cp >> 18);
        tmp[1] = 0x80 | ((cp >> 12) & 0x3F);
        tmp[2] = 0x80 | ((cp >> 6) & 0x3F);
        tmp[3] = 0x80 | (cp & 0x3F);
        n = 4;
    }

    for (size_t i = 0; i < n; ++i) {
        if (!sc_strbuf_append_char(buf, tmp[i])) {
            return false;
        }
    }
    return true;
}

// Parse a string literal (the current char must be '"')
static char *
parse_string_raw(struct sc_json_parser *p) {
    assert(peek(p) == '"');
    ++p->pos;

    struct sc_strbuf buf;
    if (!sc_strbuf_init(&buf, 32)) {
        LOG_OOM();
        fail(p, "out of memory");
        return NULL;
    }
    // sc_strbuf_init() does not terminate the (empty) string
    buf.s[0] = '\0';

    for (;;) {
        if (at_end(p)) {
            fail(p, "unterminated string");
            goto error;
        }

        unsigned char c = p->s[p->pos++];
        if (c == '"') {
            break;
        }

        if (c < 0x20) {
            fail(p, "control character in string");
            goto error;
        }

        bool ok;
        if (c != '\\') {
            ok = sc_strbuf_append_char(&buf, c);
        } else {
            if (at_end(p)) {
                fail(p, "unterminated string");
                goto error;
            }
            char e = p->s[p->pos++];
            switch (e) {
                case '"': ok = sc_strbuf_append_char(&buf, '"'); break;
                case '\\': ok = sc_strbuf_append_char(&buf, '\\'); break;
                case '/': ok = sc_strbuf_append_char(&buf, '/'); break;
                case 'b': ok = sc_strbuf_append_char(&buf, '\b'); break;
                case 'f': ok = sc_strbuf_append_char(&buf, '\f'); break;
                case 'n': ok = sc_strbuf_append_char(&buf, '\n'); break;
                case 'r': ok = sc_strbuf_append_char(&buf, '\r'); break;
                case 't': ok = sc_strbuf_append_char(&buf, '\t'); break;
                case 'u': {
                    uint32_t cp;
                    if (!parse_hex4(p, &cp)) {
                        goto error;
                    }
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        // High surrogate, a low surrogate must follow
                        uint32_t lo;
                        if (p->len - p->pos < 2 || p->s[p->pos] != '\\'
                                || p->s[p->pos + 1] != 'u') {
                            fail(p, "invalid surrogate pair");
                            goto error;
                        }
                        p->pos += 2;
                        if (!parse_hex4(p, &lo)) {
                            goto error;
                        }
                        if (lo < 0xDC00 || lo > 0xDFFF) {
                            fail(p, "invalid surrogate pair");
                            goto error;
                        }
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        fail(p, "invalid surrogate pair");
                        goto error;
                    } else if (cp == 0) {
                        fail(p, "U+0000 in string is not supported");
                        goto error;
                    }
                    ok = append_utf8(&buf, cp);
                    break;
                }
                default:
                    fail(p, "invalid escape sequence");
                    goto error;
            }
        }

        if (!ok) {
            LOG_OOM();
            fail(p, "out of memory");
            goto error;
        }
    }

    return buf.s;

error:
    free(buf.s);
    return NULL;
}

static bool
is_digit(char c) {
    return c >= '0' && c <= '9';
}

// Locale-independent number parsing
static struct sc_json_value *
parse_number(struct sc_json_parser *p) {
    bool negative = false;
    if (peek(p) == '-') {
        negative = true;
        ++p->pos;
    }

    if (!is_digit(peek(p))) {
        fail(p, "invalid number");
        return NULL;
    }

    double value = 0;
    if (peek(p) == '0') {
        ++p->pos;
        if (is_digit(peek(p))) {
            fail(p, "leading zeros are not allowed");
            return NULL;
        }
    } else {
        while (is_digit(peek(p))) {
            value = value * 10 + (p->s[p->pos++] - '0');
        }
    }

    if (peek(p) == '.') {
        ++p->pos;
        if (!is_digit(peek(p))) {
            fail(p, "invalid number");
            return NULL;
        }
        double scale = 0.1;
        while (is_digit(peek(p))) {
            value += (p->s[p->pos++] - '0') * scale;
            scale /= 10;
        }
    }

    if (peek(p) == 'e' || peek(p) == 'E') {
        ++p->pos;
        bool exp_negative = false;
        if (peek(p) == '+' || peek(p) == '-') {
            exp_negative = peek(p) == '-';
            ++p->pos;
        }
        if (!is_digit(peek(p))) {
            fail(p, "invalid number");
            return NULL;
        }
        int exp = 0;
        while (is_digit(peek(p))) {
            if (exp < 10000) {
                exp = exp * 10 + (p->s[p->pos] - '0');
            }
            ++p->pos;
        }
        for (int i = 0; i < exp && value != 0; ++i) {
            value = exp_negative ? value / 10 : value * 10;
        }
    }

    struct sc_json_value *v = new_value(p, SC_JSON_NUMBER);
    if (v) {
        v->number = negative ? -value : value;
    }
    return v;
}

static bool
push_item(struct sc_json_parser *p, struct sc_json_value *array,
          struct sc_json_value *item) {
    size_t n = array->array.count;
    struct sc_json_value **items =
        realloc(array->array.items, (n + 1) * sizeof(*items));
    if (!items) {
        LOG_OOM();
        return fail(p, "out of memory");
    }
    items[n] = item;
    array->array.items = items;
    array->array.count = n + 1;
    return true;
}

static bool
push_member(struct sc_json_parser *p, struct sc_json_value *object,
            char *key, struct sc_json_value *value) {
    size_t n = object->object.count;
    struct sc_json_member *members =
        realloc(object->object.members, (n + 1) * sizeof(*members));
    if (!members) {
        LOG_OOM();
        return fail(p, "out of memory");
    }
    members[n].key = key;
    members[n].value = value;
    object->object.members = members;
    object->object.count = n + 1;
    return true;
}

static struct sc_json_value *
parse_array(struct sc_json_parser *p) {
    assert(peek(p) == '[');
    ++p->pos;

    struct sc_json_value *array = new_value(p, SC_JSON_ARRAY);
    if (!array) {
        return NULL;
    }

    skip_ws(p);
    if (peek(p) == ']') {
        ++p->pos;
        return array;
    }

    for (;;) {
        struct sc_json_value *item = parse_value(p);
        if (!item) {
            goto error;
        }
        if (!push_item(p, array, item)) {
            sc_json_free(item);
            goto error;
        }

        skip_ws(p);
        char c = peek(p);
        ++p->pos;
        if (c == ']') {
            return array;
        }
        if (c != ',') {
            fail(p, "expected ',' or ']'");
            goto error;
        }
    }

error:
    sc_json_free(array);
    return NULL;
}

static struct sc_json_value *
parse_object(struct sc_json_parser *p) {
    assert(peek(p) == '{');
    ++p->pos;

    struct sc_json_value *object = new_value(p, SC_JSON_OBJECT);
    if (!object) {
        return NULL;
    }

    skip_ws(p);
    if (peek(p) == '}') {
        ++p->pos;
        return object;
    }

    for (;;) {
        skip_ws(p);
        if (peek(p) != '"') {
            fail(p, "expected a string key");
            goto error;
        }
        char *key = parse_string_raw(p);
        if (!key) {
            goto error;
        }

        skip_ws(p);
        if (peek(p) != ':') {
            free(key);
            fail(p, "expected ':'");
            goto error;
        }
        ++p->pos;

        struct sc_json_value *value = parse_value(p);
        if (!value) {
            free(key);
            goto error;
        }

        if (!push_member(p, object, key, value)) {
            free(key);
            sc_json_free(value);
            goto error;
        }

        skip_ws(p);
        char c = peek(p);
        ++p->pos;
        if (c == '}') {
            return object;
        }
        if (c != ',') {
            fail(p, "expected ',' or '}'");
            goto error;
        }
    }

error:
    sc_json_free(object);
    return NULL;
}

static struct sc_json_value *
parse_value(struct sc_json_parser *p) {
    if (++p->depth > SC_JSON_MAX_DEPTH) {
        fail(p, "maximum nesting depth exceeded");
        return NULL;
    }

    skip_ws(p);

    struct sc_json_value *v = NULL;
    char c = peek(p);
    switch (c) {
        case '{':
            v = parse_object(p);
            break;
        case '[':
            v = parse_array(p);
            break;
        case '"': {
            char *s = parse_string_raw(p);
            if (s) {
                v = new_value(p, SC_JSON_STRING);
                if (v) {
                    v->string = s;
                } else {
                    free(s);
                }
            }
            break;
        }
        case 't':
        case 'f':
            if (expect_literal(p, c == 't' ? "true" : "false")) {
                v = new_value(p, SC_JSON_BOOL);
                if (v) {
                    v->boolean = c == 't';
                }
            }
            break;
        case 'n':
            if (expect_literal(p, "null")) {
                v = new_value(p, SC_JSON_NULL);
            }
            break;
        default:
            if (c == '-' || is_digit(c)) {
                v = parse_number(p);
            } else {
                fail(p, at_end(p) ? "unexpected end of input"
                                  : "unexpected character");
            }
    }

    --p->depth;
    return v;
}

struct sc_json_value *
sc_json_parse(const char *s, size_t len) {
    struct sc_json_parser p = {
        .s = s,
        .len = len,
        .pos = 0,
        .depth = 0,
        .error = NULL,
    };

    struct sc_json_value *v = parse_value(&p);
    if (v) {
        skip_ws(&p);
        if (!at_end(&p)) {
            fail(&p, "unexpected trailing characters");
            sc_json_free(v);
            v = NULL;
        }
    }

    if (!v) {
        assert(p.error);
        LOGE("JSON parse error at offset %zu: %s", p.pos, p.error);
    }

    return v;
}

void
sc_json_free(struct sc_json_value *value) {
    if (!value) {
        return;
    }

    switch (value->type) {
        case SC_JSON_STRING:
            free(value->string);
            break;
        case SC_JSON_ARRAY:
            for (size_t i = 0; i < value->array.count; ++i) {
                sc_json_free(value->array.items[i]);
            }
            free(value->array.items);
            break;
        case SC_JSON_OBJECT:
            for (size_t i = 0; i < value->object.count; ++i) {
                free(value->object.members[i].key);
                sc_json_free(value->object.members[i].value);
            }
            free(value->object.members);
            break;
        default:
            break;
    }

    free(value);
}

const struct sc_json_value *
sc_json_object_get(const struct sc_json_value *object, const char *key) {
    if (!object || object->type != SC_JSON_OBJECT) {
        return NULL;
    }

    for (size_t i = 0; i < object->object.count; ++i) {
        if (!strcmp(object->object.members[i].key, key)) {
            return object->object.members[i].value;
        }
    }

    return NULL;
}

bool
sc_json_append_string(struct sc_strbuf *buf, const char *s) {
    if (!sc_strbuf_append_char(buf, '"')) {
        return false;
    }

    for (const char *c = s; *c; ++c) {
        bool ok;
        unsigned char uc = (unsigned char) *c;
        if (uc == '"' || uc == '\\') {
            ok = sc_strbuf_append_char(buf, '\\')
              && sc_strbuf_append_char(buf, *c);
        } else if (uc < 0x20) {
            char tmp[7];
            snprintf(tmp, sizeof(tmp), "\\u%04x", uc);
            ok = sc_strbuf_append_str(buf, tmp);
        } else {
            ok = sc_strbuf_append_char(buf, *c);
        }

        if (!ok) {
            return false;
        }
    }

    return sc_strbuf_append_char(buf, '"');
}
