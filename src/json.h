/* A small read-only JSON reader for the TMDB, AniList and Jikan replies.
 * It understands objects, arrays, strings with escapes (including \uXXXX),
 * numbers, booleans and null. The tree owns all memory; free it with
 * json_free(). */
#ifndef JSON_H
#define JSON_H

#include <stddef.h>

typedef enum {
    JSON_NULL, JSON_BOOL, JSON_NUMBER, JSON_STRING, JSON_ARRAY, JSON_OBJECT
} JsonType;

typedef struct Json Json;

Json       *json_parse(const char *text, size_t len);
void        json_free(Json *value);
JsonType    json_type(const Json *value);
const Json *json_get(const Json *object, const char *key);
const Json *json_at(const Json *array, int index);
int         json_count(const Json *array);
const char *json_string(const Json *value);          /* NULL unless a string */
double      json_number(const Json *value, double fallback);
int         json_int(const Json *value, int fallback);
int         json_bool(const Json *value, int fallback);

#endif
