#include "json.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_DEPTH 64

typedef struct {
    const char *start;
    const char *p;
    char *err;
} Parser;

static void fail(Parser *ps, const char *fmt, ...)
{
    if (ps->err)
        return;
    int line = 1, col = 1;
    for (const char *c = ps->start; c < ps->p; c++) {
        if (*c == '\n') {
            line++;
            col = 1;
        } else {
            col++;
        }
    }
    char msg[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    char buf[224];
    snprintf(buf, sizeof buf, "line %d, column %d: %s", line, col, msg);
    ps->err = strdup(buf);
}

static void skip_ws(Parser *ps)
{
    while (*ps->p == ' ' || *ps->p == '\t' || *ps->p == '\n' || *ps->p == '\r')
        ps->p++;
}

static JVal *new_val(JType type)
{
    JVal *v = calloc(1, sizeof *v);
    if (v)
        v->type = type;
    return v;
}

void json_free(JVal *v)
{
    if (!v)
        return;
    for (int i = 0; i < v->count; i++) {
        json_free(v->items[i]);
        if (v->keys)
            free(v->keys[i]);
    }
    free(v->items);
    free(v->keys);
    free(v->str);
    free(v);
}

static int hex4(const char *s)
{
    int v = 0;
    for (int i = 0; i < 4; i++) {
        int c = (unsigned char)s[i];
        if (c >= '0' && c <= '9')
            v = v * 16 + (c - '0');
        else if (c >= 'a' && c <= 'f')
            v = v * 16 + (c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            v = v * 16 + (c - 'A' + 10);
        else
            return -1;
    }
    return v;
}

static size_t put_utf8(char *out, unsigned cp)
{
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

/* Parses a string starting at the opening quote; returns a malloc'd copy. */
static char *parse_string(Parser *ps)
{
    const char *s = ps->p + 1;
    /* An escape never expands, so the raw span is a safe upper bound. */
    const char *end = s;
    while (*end && *end != '"') {
        if (*end == '\\' && end[1])
            end++;
        end++;
    }
    char *out = malloc((size_t)(end - s) + 1);
    if (!out) {
        fail(ps, "out of memory");
        return NULL;
    }
    size_t n = 0;
    while (*s != '"') {
        unsigned char c = (unsigned char)*s;
        if (c == '\0') {
            ps->p = s;
            fail(ps, "unterminated string");
            free(out);
            return NULL;
        }
        if (c < 0x20) {
            ps->p = s;
            fail(ps, "control character inside a string");
            free(out);
            return NULL;
        }
        if (c != '\\') {
            out[n++] = (char)c;
            s++;
            continue;
        }
        s++;
        switch (*s) {
        case '"': out[n++] = '"'; s++; break;
        case '\\': out[n++] = '\\'; s++; break;
        case '/': out[n++] = '/'; s++; break;
        case 'b': out[n++] = '\b'; s++; break;
        case 'f': out[n++] = '\f'; s++; break;
        case 'n': out[n++] = '\n'; s++; break;
        case 'r': out[n++] = '\r'; s++; break;
        case 't': out[n++] = '\t'; s++; break;
        case 'u': {
            int hi = hex4(s + 1);
            if (hi < 0) {
                ps->p = s;
                fail(ps, "bad \\u escape");
                free(out);
                return NULL;
            }
            s += 5;
            unsigned cp = (unsigned)hi;
            if (hi >= 0xD800 && hi <= 0xDBFF && s[0] == '\\' && s[1] == 'u') {
                int lo = hex4(s + 2);
                if (lo >= 0xDC00 && lo <= 0xDFFF) {
                    cp = 0x10000 + (((unsigned)hi - 0xD800) << 10) + ((unsigned)lo - 0xDC00);
                    s += 6;
                }
            }
            if (cp == 0 || (cp >= 0xD800 && cp <= 0xDFFF))
                cp = 0xFFFD;
            n += put_utf8(out + n, cp);
            break;
        }
        default:
            ps->p = s;
            fail(ps, "bad escape in string");
            free(out);
            return NULL;
        }
    }
    out[n] = '\0';
    ps->p = s + 1;
    return out;
}

static bool push_item(Parser *ps, JVal *v, char *key, JVal *item)
{
    JVal **items = realloc(v->items, sizeof *items * (size_t)(v->count + 1));
    if (items)
        v->items = items;
    char **keys = NULL;
    if (v->type == J_OBJ) {
        keys = realloc(v->keys, sizeof *keys * (size_t)(v->count + 1));
        if (keys)
            v->keys = keys;
    }
    if (!items || (v->type == J_OBJ && !keys)) {
        fail(ps, "out of memory");
        free(key);
        json_free(item);
        return false;
    }
    v->items[v->count] = item;
    if (v->type == J_OBJ)
        v->keys[v->count] = key;
    v->count++;
    return true;
}

static JVal *parse_value(Parser *ps, int depth);

static JVal *parse_container(Parser *ps, int depth, JType type)
{
    char close = type == J_ARR ? ']' : '}';
    JVal *v = new_val(type);
    if (!v) {
        fail(ps, "out of memory");
        return NULL;
    }
    ps->p++;
    skip_ws(ps);
    if (*ps->p == close) {
        ps->p++;
        return v;
    }
    for (;;) {
        char *key = NULL;
        skip_ws(ps);
        if (type == J_OBJ) {
            if (*ps->p != '"') {
                fail(ps, "expected a quoted member name");
                break;
            }
            key = parse_string(ps);
            if (!key)
                break;
            skip_ws(ps);
            if (*ps->p != ':') {
                fail(ps, "expected ':' after member name");
                free(key);
                break;
            }
            ps->p++;
        }
        JVal *item = parse_value(ps, depth + 1);
        if (!item) {
            free(key);
            break;
        }
        if (!push_item(ps, v, key, item))
            break;
        skip_ws(ps);
        if (*ps->p == ',') {
            ps->p++;
            continue;
        }
        if (*ps->p == close) {
            ps->p++;
            return v;
        }
        fail(ps, "expected ',' or '%c'", close);
        break;
    }
    json_free(v);
    return NULL;
}

static JVal *parse_number(Parser *ps)
{
    const char *s = ps->p;
    const char *q = s;
    if (*q == '-')
        q++;
    if (!isdigit((unsigned char)*q)) {
        fail(ps, "unexpected character");
        return NULL;
    }
    while (isdigit((unsigned char)*q))
        q++;
    if (*q == '.') {
        q++;
        if (!isdigit((unsigned char)*q)) {
            ps->p = q;
            fail(ps, "digits expected after decimal point");
            return NULL;
        }
        while (isdigit((unsigned char)*q))
            q++;
    }
    if (*q == 'e' || *q == 'E') {
        q++;
        if (*q == '+' || *q == '-')
            q++;
        if (!isdigit((unsigned char)*q)) {
            ps->p = q;
            fail(ps, "digits expected in exponent");
            return NULL;
        }
        while (isdigit((unsigned char)*q))
            q++;
    }
    /* strtod follows the locale's decimal mark (GTK sets the locale), so the
       digits are converted here instead. */
    double mant = 0.0;
    int exp10 = 0;
    const char *c = s;
    bool neg = false;
    if (*c == '-') {
        neg = true;
        c++;
    }
    for (; isdigit((unsigned char)*c); c++)
        mant = mant * 10.0 + (*c - '0');
    if (*c == '.') {
        for (c++; isdigit((unsigned char)*c); c++) {
            mant = mant * 10.0 + (*c - '0');
            exp10--;
        }
    }
    if (*c == 'e' || *c == 'E') {
        c++;
        bool eneg = false;
        if (*c == '+' || *c == '-')
            eneg = *c++ == '-';
        int e = 0;
        for (; isdigit((unsigned char)*c); c++)
            if (e < 10000)
                e = e * 10 + (*c - '0');
        exp10 += eneg ? -e : e;
    }
    double val = exp10 < 0 ? mant / pow(10.0, -exp10) : mant * pow(10.0, exp10);
    JVal *v = new_val(J_NUM);
    if (!v) {
        fail(ps, "out of memory");
        return NULL;
    }
    v->num = neg ? -val : val;
    ps->p = q;
    return v;
}

static JVal *parse_value(Parser *ps, int depth)
{
    skip_ws(ps);
    if (depth > MAX_DEPTH) {
        fail(ps, "nested too deeply");
        return NULL;
    }
    char c = *ps->p;
    if (c == '{')
        return parse_container(ps, depth, J_OBJ);
    if (c == '[')
        return parse_container(ps, depth, J_ARR);
    if (c == '"') {
        char *s = parse_string(ps);
        if (!s)
            return NULL;
        JVal *v = new_val(J_STR);
        if (!v) {
            free(s);
            fail(ps, "out of memory");
            return NULL;
        }
        v->str = s;
        return v;
    }
    if (!strncmp(ps->p, "true", 4) || !strncmp(ps->p, "false", 5)) {
        JVal *v = new_val(J_BOOL);
        if (!v) {
            fail(ps, "out of memory");
            return NULL;
        }
        v->boolean = c == 't';
        ps->p += v->boolean ? 4 : 5;
        return v;
    }
    if (!strncmp(ps->p, "null", 4)) {
        JVal *v = new_val(J_NULL);
        if (!v) {
            fail(ps, "out of memory");
            return NULL;
        }
        ps->p += 4;
        return v;
    }
    if (c == '\0') {
        fail(ps, "unexpected end of file");
        return NULL;
    }
    return parse_number(ps);
}

JVal *json_parse(const char *text, char **err)
{
    Parser ps = { text, text, NULL };
    /* Tolerate a UTF-8 byte-order mark. */
    if (!strncmp(ps.p, "\xEF\xBB\xBF", 3))
        ps.p += 3;
    JVal *v = parse_value(&ps, 0);
    if (v) {
        skip_ws(&ps);
        if (*ps.p != '\0') {
            fail(&ps, "unexpected text after the JSON value");
            json_free(v);
            v = NULL;
        }
    }
    if (err)
        *err = ps.err;
    else
        free(ps.err);
    return v;
}

const JVal *json_get(const JVal *obj, const char *key)
{
    if (!obj || obj->type != J_OBJ)
        return NULL;
    for (int i = 0; i < obj->count; i++)
        if (!strcmp(obj->keys[i], key))
            return obj->items[i];
    return NULL;
}
