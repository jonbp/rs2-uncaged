#include "json.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { const char *p, *why; } In;

static void skip(In *in) { while (*in->p && strchr(" \t\r\n", *in->p)) in->p++; }
static bool fail(In *in, const char *why) { if (!in->why) in->why = why; return false; }
static int hex4(const char *p) {
    int v = 0;
    for (int i = 0; i < 4; i++) {
        char c = p[i];
        int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) return -1;
        v = v * 16 + d;
    }
    return v;
}
static char *string(In *in) {
    const char *e = ++in->p;
    while (*e && *e != '"') e += *e == '\\' && e[1] ? 2 : 1;
    if (!*e) { fail(in, "unterminated string"); return NULL; }
    char *out = malloc((size_t)(e - in->p) + 1), *o = out;     /* escapes never grow the text */
    if (!out) { fail(in, "out of memory"); return NULL; }
    while (in->p < e) {
        char c = *in->p++;
        if (c != '\\') { *o++ = c; continue; }
        c = *in->p++;
        const char *k = strchr("n\nt\tr\rb\bf\f", c);
        if (c == 'u') {
            int u = hex4(in->p);
            if (u <= 0) { fail(in, "bad \\u escape"); free(out); return NULL; }
            in->p += 4;
            if (u < 0x80) *o++ = (char)u;
            else if (u < 0x800) { *o++ = (char)(0xC0 | u >> 6); *o++ = (char)(0x80 | (u & 63)); }
            else { *o++ = (char)(0xE0 | u >> 12); *o++ = (char)(0x80 | (u >> 6 & 63)); *o++ = (char)(0x80 | (u & 63)); }
        } else if (c == '"' || c == '\\' || c == '/') *o++ = c;
        else if (k && (k - "n\nt\tr\rb\bf\f") % 2 == 0) *o++ = k[1];
        else { fail(in, "bad escape in string"); free(out); return NULL; }
    }
    *o = 0; in->p = e + 1;
    return out;
}
static Json *value(In *in, int depth);
static bool members(In *in, Json *j, char close, int depth) {
    Json **tail = &j->child;
    in->p++; skip(in);
    if (*in->p == close) { in->p++; return true; }
    for (;;) {
        char *key = NULL;
        skip(in);
        if (close == '}') {
            if (*in->p != '"') return fail(in, "expected a \"name\"");
            if (!(key = string(in))) return false;
            skip(in);
            if (*in->p != ':') { free(key); return fail(in, "expected ':'"); }
            in->p++;
        }
        Json *v = value(in, depth + 1);
        if (!v) { free(key); return false; }
        v->key = key; *tail = v; tail = &v->next;
        skip(in);
        if (*in->p == ',') { in->p++; continue; }
        if (*in->p == close) { in->p++; return true; }
        return fail(in, close == '}' ? "expected ',' or '}'" : "expected ',' or ']'");
    }
}
static Json *value(In *in, int depth) {
    skip(in);
    Json *j = calloc(1, sizeof *j);
    if (!j) { fail(in, "out of memory"); return NULL; }
    bool ok = true;
    char c = *in->p;
    if (depth > 64) ok = fail(in, "nested too deeply");
    else if (c == '{') { j->kind = J_OBJ; ok = members(in, j, '}', depth); }
    else if (c == '[') { j->kind = J_ARR; ok = members(in, j, ']', depth); }
    else if (c == '"') { j->kind = J_STR; ok = (j->str = string(in)) != NULL; }
    else if (!strncmp(in->p, "true", 4)) { j->kind = J_BOOL; j->num = 1; in->p += 4; }
    else if (!strncmp(in->p, "false", 5)) { j->kind = J_BOOL; in->p += 5; }
    else if (!strncmp(in->p, "null", 4)) in->p += 4;
    else if (c == '-' || (c >= '0' && c <= '9')) { char *e; j->kind = J_NUM; j->num = strtod(in->p, &e); in->p = e; }
    else ok = fail(in, c ? "unexpected character" : "unexpected end of file");
    if (!ok) { json_free(j); return NULL; }
    return j;
}
Json *json_parse(const char *text, char *err, size_t n) {
    if (!strncmp(text, "\xEF\xBB\xBF", 3)) text += 3;
    In in = {text, NULL};
    Json *j = value(&in, 0);
    if (j) { skip(&in); if (*in.p) { fail(&in, "extra text after the end"); json_free(j); j = NULL; } }
    if (!j) {
        int line = 1;
        for (const char *p = text; p < in.p; p++) line += *p == '\n';
        snprintf(err, n, "line %d: %s", line, in.why ? in.why : "syntax error");
    }
    return j;
}
void json_free(Json *j) {
    while (j) { Json *n = j->next; json_free(j->child); free(j->str); free(j->key); free(j); j = n; }
}
const Json *json_get(const Json *o, const char *key) {
    if (o && o->kind == J_OBJ) for (const Json *c = o->child; c; c = c->next) if (!strcmp(c->key, key)) return c;
    return NULL;
}
const Json *json_find(const Json *o, const char *key, JKind kind) { const Json *j = json_get(o, key); return j && j->kind == kind ? j : NULL; }
const char *json_str(const Json *o, const char *key, const char *otherwise) { const Json *j = json_find(o, key, J_STR); return j ? j->str : otherwise; }

/* ---- building and saving ---------------------------------------------- */
static char *copy(const char *s) { size_t n = strlen(s) + 1; char *d = malloc(n); if (d) memcpy(d, s, n); return d; }
Json *json_new(JKind k) { Json *j = calloc(1, sizeof *j); if (!j) abort(); j->kind = k; return j; }
Json *json_text(const char *s) { Json *j = json_new(J_STR); if (!(j->str = copy(s))) abort(); return j; }
Json *json_number(double v) { Json *j = json_new(J_NUM); j->num = v; return j; }
Json *json_bool(bool v) { Json *j = json_new(J_BOOL); j->num = v; return j; }
void json_add(Json *a, Json *v) { Json **t = &a->child; while (*t) t = &(*t)->next; *t = v; }
Json *json_set(Json *o, const char *key, Json *v) {
    Json **t = &o->child;
    while (*t && strcmp((*t)->key, key)) t = &(*t)->next;
    Json *old = *t, *rest = old ? old->next : NULL;
    if (v) { if (!(v->key = copy(key))) abort(); v->next = rest; *t = v; } else *t = rest;
    if (old) { old->next = NULL; json_free(old); }
    return v;
}
Json *json_obj(Json *o, const char *key, JKind k) { Json *j = (Json *)json_find(o, key, k); return j ? j : json_set(o, key, json_new(k)); }
static void put_string(FILE *f, const char *s) {
    fputc('"', f);
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') fprintf(f, "\\%c", c);
        else if (c < 32) fprintf(f, "\\u%04x", c);
        else fputc(c, f);
    }
    fputc('"', f);
}
static void put(FILE *f, const Json *j, int depth) {
    switch (j->kind) {
    case J_NULL: fputs("null", f); break;
    case J_BOOL: fputs(j->num ? "true" : "false", f); break;
    case J_NUM: fprintf(f, "%.12g", j->num); break;
    case J_STR: put_string(f, j->str); break;
    default:
        fputc(j->kind == J_OBJ ? '{' : '[', f);
        for (const Json *c = j->child; c; c = c->next) {
            fprintf(f, "\n%*s", depth * 2 + 2, "");
            if (j->kind == J_OBJ) { put_string(f, c->key); fputs(": ", f); }
            put(f, c, depth + 1);
            if (c->next) fputc(',', f);
        }
        if (j->child) fprintf(f, "\n%*s", depth * 2, "");
        fputc(j->kind == J_OBJ ? '}' : ']', f);
    }
}
bool json_save(const Json *j, const char *path) {
    char tmp[1200];
    if (snprintf(tmp, sizeof tmp, "%s.new", path) >= (int)sizeof tmp) return false;
    FILE *f = fopen(tmp, "wb");
    if (!f) return false;
    put(f, j, 0); fputc('\n', f);
    bool ok = !ferror(f);
    ok = !fclose(f) && ok;
#ifdef _WIN32
    if (ok) remove(path);
#endif
    if (ok && !rename(tmp, path)) return true;
    remove(tmp);
    return false;
}
bool json_numbers(const Json *j, float *o, int n) {
    int i = 0;
    for (j = j && j->kind == J_ARR ? j->child : NULL; j && i < n; j = j->next) { if (j->kind != J_NUM) return false; o[i++] = (float)j->num; }
    return i == n && !j;
}
float json_number_in(const Json *a, const Json *b, const char *key, float otherwise) {
    const Json *j = json_find(a, key, J_NUM);
    if (!j) j = json_find(b, key, J_NUM);
    return j ? (float)j->num : otherwise;
}
