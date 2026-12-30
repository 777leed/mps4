#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"

struct Json {
    JsonType type;
    double   num;
    int      boolean;
    char    *str;
    Json   **items;          /* array elements, or object values */
    char   **keys;           /* object keys (same order as items) */
    int      count;
};

typedef struct {
    const char *p, *end;
    int depth;
} Parser;

static void skip_ws(Parser *p)
{
    while (p->p < p->end && (*p->p == ' ' || *p->p == '\t' || *p->p == '\r' || *p->p == '\n'))
        p->p++;
}

static Json *node_new(JsonType type)
{
    Json *v = calloc(1, sizeof(*v));
    if (v)
        v->type = type;
    return v;
}

void json_free(Json *v)
{
    if (!v)
        return;
    if (v->type == JSON_STRING)
        free(v->str);
    if (v->type == JSON_ARRAY || v->type == JSON_OBJECT) {
        for (int i = 0; i < v->count; i++) {
            json_free(v->items[i]);
            if (v->keys)
                free(v->keys[i]);
        }
        free(v->items);
        free(v->keys);
    }
    free(v);
}

typedef struct {
    char *data;
    size_t len, cap;
} Buf;

static int buf_put(Buf *b, unsigned char c)
{
    if (b->len + 2 > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 64;
        char *grown = realloc(b->data, cap);
        if (!grown)
            return 0;
        b->data = grown;
        b->cap = cap;
    }
    b->data[b->len++] = (char)c;
    b->data[b->len] = '\0';
    return 1;
}

static int hex4(const char *s, unsigned *out)
{
    unsigned v = 0;

    for (int i = 0; i < 4; i++) {
        char c = s[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
        else return 0;
    }
    *out = v;
    return 1;
}

static int buf_utf8(Buf *b, unsigned cp)
{
    if (cp < 0x80)
        return buf_put(b, (unsigned char)cp);
    if (cp < 0x800)
        return buf_put(b, (unsigned char)(0xC0 | (cp >> 6))) &&
               buf_put(b, (unsigned char)(0x80 | (cp & 0x3F)));
    if (cp < 0x10000)
        return buf_put(b, (unsigned char)(0xE0 | (cp >> 12))) &&
               buf_put(b, (unsigned char)(0x80 | ((cp >> 6) & 0x3F))) &&
               buf_put(b, (unsigned char)(0x80 | (cp & 0x3F)));
    return buf_put(b, (unsigned char)(0xF0 | (cp >> 18))) &&
           buf_put(b, (unsigned char)(0x80 | ((cp >> 12) & 0x3F))) &&
           buf_put(b, (unsigned char)(0x80 | ((cp >> 6) & 0x3F))) &&
           buf_put(b, (unsigned char)(0x80 | (cp & 0x3F)));
}

static char *parse_string_raw(Parser *p)
{
    Buf b = { 0 };

    if (p->p >= p->end || *p->p != '"')
        return NULL;
    p->p++;
    if (!buf_put(&b, 0))                     /* make data non-NULL for empty strings */
        return NULL;
    b.len = 0;
    while (p->p < p->end) {
        unsigned char c = (unsigned char)*p->p++;
        if (c == '"') {
            b.data[b.len] = '\0';
            return b.data;
        }
        if (c == '\\') {
            if (p->p >= p->end)
                break;
            char e = *p->p++;
            switch (e) {
            case '"': if (!buf_put(&b, '"')) goto fail; break;
            case '\\': if (!buf_put(&b, '\\')) goto fail; break;
            case '/': if (!buf_put(&b, '/')) goto fail; break;
            case 'b': if (!buf_put(&b, '\b')) goto fail; break;
            case 'f': if (!buf_put(&b, '\f')) goto fail; break;
            case 'n': if (!buf_put(&b, '\n')) goto fail; break;
            case 'r': if (!buf_put(&b, '\r')) goto fail; break;
            case 't': if (!buf_put(&b, '\t')) goto fail; break;
            case 'u': {
                unsigned cp;
                if (p->p + 4 > p->end || !hex4(p->p, &cp))
                    goto fail;
                p->p += 4;
                if (cp >= 0xD800 && cp <= 0xDBFF && p->p + 6 <= p->end &&
                    p->p[0] == '\\' && p->p[1] == 'u') {
                    unsigned low;
                    if (hex4(p->p + 2, &low) && low >= 0xDC00 && low <= 0xDFFF) {
                        p->p += 6;
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    }
                }
                if (cp >= 0xD800 && cp <= 0xDFFF)
                    cp = '?';
                if (!buf_utf8(&b, cp))
                    goto fail;
                break;
            }
            default:
                if (!buf_put(&b, (unsigned char)e)) goto fail;
                break;
            }
        } else {
            if (!buf_put(&b, c)) goto fail;
        }
    }
fail:
    free(b.data);
    return NULL;
}

static Json *parse_value(Parser *p);

static Json *parse_array(Parser *p)
{
    Json *arr = node_new(JSON_ARRAY);
    int cap = 0;

    if (!arr)
        return NULL;
    p->p++;                                     /* [ */
    skip_ws(p);
    if (p->p < p->end && *p->p == ']') {
        p->p++;
        return arr;
    }
    while (p->p < p->end) {
        Json *item = parse_value(p);
        if (!item)
            goto fail;
        if (arr->count == cap) {
            int ncap = cap ? cap * 2 : 8;
            Json **grown = realloc(arr->items, (size_t)ncap * sizeof(*grown));
            if (!grown) {
                json_free(item);
                goto fail;
            }
            arr->items = grown;
            cap = ncap;
        }
        arr->items[arr->count++] = item;
        skip_ws(p);
        if (p->p < p->end && *p->p == ',') {
            p->p++;
            skip_ws(p);
            continue;
        }
        if (p->p < p->end && *p->p == ']') {
            p->p++;
            return arr;
        }
        break;
    }
fail:
    json_free(arr);
    return NULL;
}

static Json *parse_object(Parser *p)
{
    Json *obj = node_new(JSON_OBJECT);
    int cap = 0;

    if (!obj)
        return NULL;
    p->p++;                                     /* { */
    skip_ws(p);
    if (p->p < p->end && *p->p == '}') {
        p->p++;
        return obj;
    }
    while (p->p < p->end) {
        skip_ws(p);
        char *key = parse_string_raw(p);
        if (!key)
            goto fail;
        skip_ws(p);
        if (p->p >= p->end || *p->p != ':') {
            free(key);
            goto fail;
        }
        p->p++;
        Json *val = parse_value(p);
        if (!val) {
            free(key);
            goto fail;
        }
        if (obj->count == cap) {
            int ncap = cap ? cap * 2 : 8;
            Json **gn = realloc(obj->items, (size_t)ncap * sizeof(*gn));
            char **gk = realloc(obj->keys, (size_t)ncap * sizeof(*gk));
            if (!gn || !gk) {
                if (gn) obj->items = gn;
                if (gk) obj->keys = gk;
                free(key);
                json_free(val);
                goto fail;
            }
            obj->items = gn;
            obj->keys = gk;
            cap = ncap;
        }
        obj->keys[obj->count] = key;
        obj->items[obj->count] = val;
        obj->count++;
        skip_ws(p);
        if (p->p < p->end && *p->p == ',') {
            p->p++;
            continue;
        }
        if (p->p < p->end && *p->p == '}') {
            p->p++;
            return obj;
        }
        break;
    }
fail:
    json_free(obj);
    return NULL;
}

static Json *parse_value(Parser *p)
{
    Json *v;

    if (p->depth > 48)
        return NULL;
    skip_ws(p);
    if (p->p >= p->end)
        return NULL;
    char c = *p->p;
    if (c == '{' || c == '[') {
        p->depth++;
        v = c == '{' ? parse_object(p) : parse_array(p);
        p->depth--;
        return v;
    }
    if (c == '"') {
        char *s = parse_string_raw(p);
        if (!s)
            return NULL;
        v = node_new(JSON_STRING);
        if (!v) {
            free(s);
            return NULL;
        }
        v->str = s;
        return v;
    }
    if (p->end - p->p >= 4 && strncmp(p->p, "true", 4) == 0) {
        p->p += 4;
        v = node_new(JSON_BOOL);
        if (v) v->boolean = 1;
        return v;
    }
    if (p->end - p->p >= 5 && strncmp(p->p, "false", 5) == 0) {
        p->p += 5;
        v = node_new(JSON_BOOL);
        return v;
    }
    if (p->end - p->p >= 4 && strncmp(p->p, "null", 4) == 0) {
        p->p += 4;
        return node_new(JSON_NULL);
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
        char num[80];
        size_t n = 0;
        const char *start = p->p;
        while (p->p < p->end && n + 1 < sizeof(num) &&
               (isdigit((unsigned char)*p->p) || *p->p == '-' || *p->p == '+' ||
                *p->p == '.' || *p->p == 'e' || *p->p == 'E'))
            num[n++] = *p->p++;
        if (p->p == start)
            return NULL;
        num[n] = '\0';
        v = node_new(JSON_NUMBER);
        if (v)
            v->num = strtod(num, NULL);
        return v;
    }
    return NULL;
}

Json *json_parse(const char *text, size_t len)
{
    Parser p = { text, text + len, 0 };
    Json *v = parse_value(&p);

    return v;
}

JsonType json_type(const Json *v) { return v ? v->type : JSON_NULL; }
int json_count(const Json *v)
{
    return v && (v->type == JSON_ARRAY || v->type == JSON_OBJECT) ? v->count : 0;
}

const Json *json_get(const Json *obj, const char *key)
{
    if (!obj || obj->type != JSON_OBJECT || !key)
        return NULL;
    for (int i = 0; i < obj->count; i++)
        if (strcmp(obj->keys[i], key) == 0)
            return obj->items[i];
    return NULL;
}

const Json *json_at(const Json *arr, int index)
{
    if (!arr || arr->type != JSON_ARRAY || index < 0 || index >= arr->count)
        return NULL;
    return arr->items[index];
}

const char *json_string(const Json *v)
{
    return v && v->type == JSON_STRING && v->str ? v->str : NULL;
}

double json_number(const Json *v, double fallback)
{
    return v && v->type == JSON_NUMBER ? v->num : fallback;
}

int json_int(const Json *v, int fallback)
{
    if (!v || v->type != JSON_NUMBER)
        return fallback;
    return (int)(v->num >= 0 ? v->num + 0.5 : v->num - 0.5);
}

int json_bool(const Json *v, int fallback)
{
    return v && v->type == JSON_BOOL ? v->boolean : fallback;
}
