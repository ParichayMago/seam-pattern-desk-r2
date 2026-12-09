/* Minimal JSON reader: just enough to load pattern files without extra libraries. */
#ifndef SEAM_JSON_H
#define SEAM_JSON_H

#include <stdbool.h>

typedef enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } JType;

typedef struct JVal JVal;
struct JVal {
    JType type;
    bool boolean;
    double num;
    char *str;     /* J_STR, UTF-8 */
    int count;     /* J_ARR / J_OBJ */
    JVal **items;  /* J_ARR / J_OBJ values */
    char **keys;   /* J_OBJ only */
};

/* Returns NULL and sets *err (caller frees) on malformed input. */
JVal *json_parse(const char *text, char **err);
void json_free(JVal *v);
/* Member lookup; NULL when obj is not an object or the key is absent. */
const JVal *json_get(const JVal *obj, const char *key);

#endif
