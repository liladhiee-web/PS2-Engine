#ifndef JSON_MIN_H
#define JSON_MIN_H

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
    J_NULL = 0, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ
} JsonType;

typedef struct JsonVal {
    JsonType type;
    double num;
    char *str;
    struct JsonVal *items; /* array items OR object values */
    char **keys;           /* object keys */
    int count;
} JsonVal;

static inline void json_free(JsonVal *v) {
    if (!v) return;
    free(v->str);
    if (v->type == J_OBJ && v->keys) {
        for (int i = 0; i < v->count; i++) free(v->keys[i]);
        free(v->keys);
    }
    if ((v->type == J_ARR || v->type == J_OBJ) && v->items) {
        for (int i = 0; i < v->count; i++) json_free(&v->items[i]);
        free(v->items);
    }
    memset(v, 0, sizeof(*v));
}

static inline const char *j_skip_ws(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

static inline char *j_parse_string(const char **cur) {
    const char *p = *cur;
    if (*p != '"') return NULL;
    p++;
    size_t cap = 32, len = 0;
    char *out = (char *)malloc(cap);
    if (!out) return NULL;
    while (*p && *p != '"') {
        char ch = *p++;
        if (ch == '\\' && *p) {
            char esc = *p++;
            if (esc == 'n') ch = '\n';
            else if (esc == 'r') ch = '\r';
            else if (esc == 't') ch = '\t';
            else ch = esc;
        }
        if (len + 2 > cap) {
            cap *= 2;
            char *n = (char *)realloc(out, cap);
            if (!n) { free(out); return NULL; }
            out = n;
        }
        out[len++] = ch;
    }
    if (*p == '"') p++;
    out[len] = '\0';
    *cur = p;
    return out;
}

static inline bool j_parse_val(const char **cur, JsonVal *out, int depth) {
    memset(out, 0, sizeof(*out));
    if (depth > 64) return false;
    const char *p = j_skip_ws(*cur);
    if (*p == '\0') return false;

    if (*p == '"') {
        out->type = J_STR;
        out->str = j_parse_string(&p);
        *cur = p;
        return out->str != NULL;
    } else if (*p == '{') {
        out->type = J_OBJ;
        p = j_skip_ws(p + 1);
        int cap = 0;
        while (*p && *p != '}') {
            p = j_skip_ws(p);
            if (*p != '"') return false;
            char *key = j_parse_string(&p);
            if (!key) return false;
            p = j_skip_ws(p);
            if (*p != ':') { free(key); return false; }
            p++;
            JsonVal val;
            if (!j_parse_val(&p, &val, depth + 1)) { free(key); json_free(&val); return false; }
            if (out->count >= cap) {
                cap = (cap == 0) ? 8 : cap * 2;
                out->keys = (char **)realloc(out->keys, (size_t)cap * sizeof(char *));
                out->items = (JsonVal *)realloc(out->items, (size_t)cap * sizeof(JsonVal));
            }
            out->keys[out->count] = key;
            out->items[out->count] = val;
            out->count++;
            p = j_skip_ws(p);
            if (*p == ',') p++;
            else break;
        }
        p = j_skip_ws(p);
        if (*p == '}') p++;
        *cur = p;
        return true;
    } else if (*p == '[') {
        out->type = J_ARR;
        p = j_skip_ws(p + 1);
        int cap = 0;
        while (*p && *p != ']') {
            JsonVal val;
            if (!j_parse_val(&p, &val, depth + 1)) { json_free(&val); return false; }
            if (out->count >= cap) {
                cap = (cap == 0) ? 8 : cap * 2;
                out->items = (JsonVal *)realloc(out->items, (size_t)cap * sizeof(JsonVal));
            }
            out->items[out->count++] = val;
            p = j_skip_ws(p);
            if (*p == ',') p++;
            else break;
        }
        p = j_skip_ws(p);
        if (*p == ']') p++;
        *cur = p;
        return true;
    } else if (strncmp(p, "true", 4) == 0) {
        out->type = J_BOOL; out->num = 1.0; *cur = p + 4; return true;
    } else if (strncmp(p, "false", 5) == 0) {
        out->type = J_BOOL; out->num = 0.0; *cur = p + 5; return true;
    } else if (strncmp(p, "null", 4) == 0) {
        out->type = J_NULL; *cur = p + 4; return true;
    } else {
        char *end = NULL;
        double d = strtod(p, &end);
        if (end == p) return false;
        out->type = J_NUM;
        out->num = d;
        *cur = end;
        return true;
    }
}

static inline const JsonVal *j_get(const JsonVal *obj, const char *key) {
    if (!obj || obj->type != J_OBJ) return NULL;
    for (int i = 0; i < obj->count; i++) {
        if (strcmp(obj->keys[i], key) == 0) return &obj->items[i];
    }
    return NULL;
}

static inline const JsonVal *j_at(const JsonVal *arr, int idx) {
    if (!arr || arr->type != J_ARR || idx < 0 || idx >= arr->count) return NULL;
    return &arr->items[idx];
}

static inline int j_int(const JsonVal *v, int def) {
    if (!v || v->type != J_NUM) return def;
    return (int)v->num;
}

static inline float j_flt(const JsonVal *v, float def) {
    if (!v || v->type != J_NUM) return def;
    return (float)v->num;
}

static inline const char *j_str(const JsonVal *v, const char *def) {
    if (!v || v->type != J_STR || !v->str) return def;
    return v->str;
}

static inline bool j_bool(const JsonVal *v, bool def) {
    if (!v || v->type != J_BOOL) return def;
    return v->num != 0.0;
}

#endif
