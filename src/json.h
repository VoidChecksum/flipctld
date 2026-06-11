/*
 * json.h - minimal strict JSON reader.
 *
 * Parses objects, arrays, strings, numbers, booleans and null into an owned
 * DOM tree. No comments, no trailing commas, no NaN/Infinity. Strings are
 * unescaped (\" \\ \/ \b \f \n \r \t \uXXXX, including surrogate pairs) and
 * stored NUL-terminated. The whole document must be consumed; trailing
 * non-whitespace is an error.
 */
#ifndef FCTL_JSON_H
#define FCTL_JSON_H

#include <stddef.h>

enum json_type {
	JSON_NULL,
	JSON_BOOL,
	JSON_NUM,
	JSON_STR,
	JSON_ARR,
	JSON_OBJ
};

struct json_value {
	enum json_type type;
	union {
		int boolean;
		double num;
		char *str;                 /* JSON_STR: owned, unescaped */
		struct {
			struct json_value *items;
			size_t len;
		} arr;
		struct {
			char **keys;           /* owned key strings */
			struct json_value *vals;
			size_t len;
		} obj;
	} u;
};

/* Parse NUL-terminated text. On success returns an owned tree (free with
 * json_free). On failure returns NULL and writes a message into err (a buffer
 * of errlen bytes), including a 1-based line:col position. */
struct json_value *json_parse(const char *text, char *err, size_t errlen);
void json_free(struct json_value *v);

/* Object lookup by key; NULL if not an object or key absent. */
const struct json_value *json_obj_get(const struct json_value *obj, const char *key);

/* Typed helpers; return defaults / NULL on type mismatch or NULL input. */
const char *json_as_str(const struct json_value *v);
int json_is_num(const struct json_value *v);
double json_as_num(const struct json_value *v, double fallback);
int json_as_int(const struct json_value *v, int fallback);
int json_as_bool(const struct json_value *v, int fallback);

#endif /* FCTL_JSON_H */
