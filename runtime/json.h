/* Small JSON reader for mod.json and mods.json. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
typedef enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } JKind;
typedef struct Json { JKind kind; double num; char *str, *key; struct Json *child, *next; } Json;
Json *json_parse(const char *text, char *err, size_t err_size);        /* NULL and a message on failure */
void json_free(Json *j);
const Json *json_get(const Json *o, const char *key);
const Json *json_find(const Json *o, const char *key, JKind kind);     /* NULL unless it has that kind */
/* Building and saving. json_set takes over v; NULL removes the key. */
Json *json_new(JKind kind);
Json *json_text(const char *s);
Json *json_number(double v);
Json *json_bool(bool v);
Json *json_set(Json *obj, const char *key, Json *v);
void json_add(Json *arr, Json *v);
Json *json_obj(Json *obj, const char *key, JKind kind);                 /* member of that kind, created if needed */
bool json_save(const Json *j, const char *path);                        /* replaces the file only once it is complete */
const char *json_str(const Json *o, const char *key, const char *otherwise);
bool json_numbers(const Json *j, float *o, int n);                      /* whether it is a list of exactly n numbers */
float json_number_in(const Json *a, const Json *b, const char *key, float otherwise);      /* from a, or else from b */
