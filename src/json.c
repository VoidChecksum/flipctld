#include "json.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

struct parser {
	const char *p;     /* cursor */
	const char *start; /* document start, for line:col */
	char *err;
	size_t errlen;
	int failed;
};

static struct json_value *parse_value(struct parser *ps);

static void fail(struct parser *ps, const char *msg)
{
	if (ps->failed)
		return;
	ps->failed = 1;
	if (!ps->err || ps->errlen == 0)
		return;
	int line = 1, col = 1;
	for (const char *c = ps->start; c < ps->p && *c; c++) {
		if (*c == '\n') {
			line++;
			col = 1;
		} else {
			col++;
		}
	}
	snprintf(ps->err, ps->errlen, "%d:%d: %s", line, col, msg);
}

static void skip_ws(struct parser *ps)
{
	while (*ps->p == ' ' || *ps->p == '\t' || *ps->p == '\n' || *ps->p == '\r')
		ps->p++;
}

static struct json_value *new_value(enum json_type t)
{
	struct json_value *v = calloc(1, sizeof(*v));
	if (v)
		v->type = t;
	return v;
}

/* Append one UTF-8 encoding of codepoint cp into *buf at *len, growing cap. */
static int push_utf8(char **buf, size_t *len, size_t *cap, unsigned cp)
{
	char tmp[4];
	size_t n;
	if (cp < 0x80) {
		tmp[0] = (char)cp;
		n = 1;
	} else if (cp < 0x800) {
		tmp[0] = (char)(0xC0 | (cp >> 6));
		tmp[1] = (char)(0x80 | (cp & 0x3F));
		n = 2;
	} else if (cp < 0x10000) {
		tmp[0] = (char)(0xE0 | (cp >> 12));
		tmp[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
		tmp[2] = (char)(0x80 | (cp & 0x3F));
		n = 3;
	} else {
		tmp[0] = (char)(0xF0 | (cp >> 18));
		tmp[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
		tmp[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
		tmp[3] = (char)(0x80 | (cp & 0x3F));
		n = 4;
	}
	if (*len + n + 1 > *cap) {
		size_t nc = (*cap ? *cap * 2 : 16);
		while (nc < *len + n + 1)
			nc *= 2;
		char *nb = realloc(*buf, nc);
		if (!nb)
			return -1;
		*buf = nb;
		*cap = nc;
	}
	memcpy(*buf + *len, tmp, n);
	*len += n;
	return 0;
}

static int hex4(struct parser *ps, unsigned *out)
{
	unsigned v = 0;
	for (int i = 0; i < 4; i++) {
		char c = ps->p[i];
		v <<= 4;
		if (c >= '0' && c <= '9')
			v |= (unsigned)(c - '0');
		else if (c >= 'a' && c <= 'f')
			v |= (unsigned)(c - 'a' + 10);
		else if (c >= 'A' && c <= 'F')
			v |= (unsigned)(c - 'A' + 10);
		else
			return -1;
	}
	ps->p += 4;
	*out = v;
	return 0;
}

/* Cursor is at the opening quote. Returns owned string or NULL. */
static char *parse_string_raw(struct parser *ps)
{
	if (*ps->p != '"') {
		fail(ps, "expected string");
		return NULL;
	}
	ps->p++;
	char *buf = NULL;
	size_t len = 0, cap = 0;
	for (;;) {
		unsigned char c = (unsigned char)*ps->p;
		if (c == '"') {
			ps->p++;
			if (!buf) {
				buf = malloc(1);
				if (!buf) {
					fail(ps, "out of memory");
					return NULL;
				}
			}
			buf[len] = '\0';
			return buf;
		}
		if (c == '\0') {
			fail(ps, "unterminated string");
			free(buf);
			return NULL;
		}
		if (c == '\\') {
			ps->p++;
			char e = *ps->p++;
			unsigned cp;
			switch (e) {
			case '"': cp = '"'; break;
			case '\\': cp = '\\'; break;
			case '/': cp = '/'; break;
			case 'b': cp = '\b'; break;
			case 'f': cp = '\f'; break;
			case 'n': cp = '\n'; break;
			case 'r': cp = '\r'; break;
			case 't': cp = '\t'; break;
			case 'u': {
				unsigned hi;
				if (hex4(ps, &hi) < 0) {
					fail(ps, "bad \\u escape");
					free(buf);
					return NULL;
				}
				if (hi >= 0xD800 && hi <= 0xDBFF) {
					if (ps->p[0] != '\\' || ps->p[1] != 'u') {
						fail(ps, "unpaired surrogate");
						free(buf);
						return NULL;
					}
					ps->p += 2;
					unsigned lo;
					if (hex4(ps, &lo) < 0 || lo < 0xDC00 || lo > 0xDFFF) {
						fail(ps, "bad low surrogate");
						free(buf);
						return NULL;
					}
					cp = 0x10000 + ((hi - 0xD800) << 10) + (lo - 0xDC00);
				} else {
					cp = hi;
				}
				break;
			}
			default:
				fail(ps, "bad escape");
				free(buf);
				return NULL;
			}
			if (push_utf8(&buf, &len, &cap, cp) < 0) {
				fail(ps, "out of memory");
				free(buf);
				return NULL;
			}
			continue;
		}
		if (c < 0x20) {
			fail(ps, "control char in string");
			free(buf);
			return NULL;
		}
		if (push_utf8(&buf, &len, &cap, c) < 0) {
			fail(ps, "out of memory");
			free(buf);
			return NULL;
		}
		ps->p++;
	}
}

static struct json_value *parse_string(struct parser *ps)
{
	char *s = parse_string_raw(ps);
	if (!s)
		return NULL;
	struct json_value *v = new_value(JSON_STR);
	if (!v) {
		fail(ps, "out of memory");
		free(s);
		return NULL;
	}
	v->u.str = s;
	return v;
}

static struct json_value *parse_number(struct parser *ps)
{
	const char *s = ps->p;
	if (*ps->p == '-')
		ps->p++;
	if (*ps->p == '0') {
		ps->p++;
	} else if (*ps->p >= '1' && *ps->p <= '9') {
		while (*ps->p >= '0' && *ps->p <= '9')
			ps->p++;
	} else {
		fail(ps, "invalid number");
		return NULL;
	}
	if (*ps->p == '.') {
		ps->p++;
		if (!(*ps->p >= '0' && *ps->p <= '9')) {
			fail(ps, "invalid fraction");
			return NULL;
		}
		while (*ps->p >= '0' && *ps->p <= '9')
			ps->p++;
	}
	if (*ps->p == 'e' || *ps->p == 'E') {
		ps->p++;
		if (*ps->p == '+' || *ps->p == '-')
			ps->p++;
		if (!(*ps->p >= '0' && *ps->p <= '9')) {
			fail(ps, "invalid exponent");
			return NULL;
		}
		while (*ps->p >= '0' && *ps->p <= '9')
			ps->p++;
	}
	struct json_value *v = new_value(JSON_NUM);
	if (!v) {
		fail(ps, "out of memory");
		return NULL;
	}
	v->u.num = strtod(s, NULL);
	return v;
}

static struct json_value *parse_literal(struct parser *ps, const char *word,
					enum json_type t, int boolean)
{
	size_t n = strlen(word);
	if (strncmp(ps->p, word, n) != 0) {
		fail(ps, "invalid literal");
		return NULL;
	}
	ps->p += n;
	struct json_value *v = new_value(t);
	if (!v) {
		fail(ps, "out of memory");
		return NULL;
	}
	v->u.boolean = boolean;
	return v;
}

static struct json_value *parse_array(struct parser *ps)
{
	ps->p++; /* [ */
	struct json_value *v = new_value(JSON_ARR);
	if (!v) {
		fail(ps, "out of memory");
		return NULL;
	}
	size_t cap = 0;
	skip_ws(ps);
	if (*ps->p == ']') {
		ps->p++;
		return v;
	}
	for (;;) {
		struct json_value *item = parse_value(ps);
		if (!item) {
			json_free(v);
			return NULL;
		}
		if (v->u.arr.len + 1 > cap) {
			cap = cap ? cap * 2 : 4;
			struct json_value *ni = realloc(v->u.arr.items,
							cap * sizeof(*ni));
			if (!ni) {
				fail(ps, "out of memory");
				json_free(item);
				json_free(v);
				return NULL;
			}
			v->u.arr.items = ni;
		}
		v->u.arr.items[v->u.arr.len++] = *item;
		free(item); /* shallow: contents moved into the array slot */
		skip_ws(ps);
		if (*ps->p == ',') {
			ps->p++;
			skip_ws(ps);
			continue;
		}
		if (*ps->p == ']') {
			ps->p++;
			return v;
		}
		fail(ps, "expected ',' or ']'");
		json_free(v);
		return NULL;
	}
}

static struct json_value *parse_object(struct parser *ps)
{
	ps->p++; /* { */
	struct json_value *v = new_value(JSON_OBJ);
	if (!v) {
		fail(ps, "out of memory");
		return NULL;
	}
	size_t cap = 0;
	skip_ws(ps);
	if (*ps->p == '}') {
		ps->p++;
		return v;
	}
	for (;;) {
		skip_ws(ps);
		char *key = parse_string_raw(ps);
		if (!key) {
			json_free(v);
			return NULL;
		}
		skip_ws(ps);
		if (*ps->p != ':') {
			fail(ps, "expected ':'");
			free(key);
			json_free(v);
			return NULL;
		}
		ps->p++;
		skip_ws(ps);
		struct json_value *val = parse_value(ps);
		if (!val) {
			free(key);
			json_free(v);
			return NULL;
		}
		if (v->u.obj.len + 1 > cap) {
			cap = cap ? cap * 2 : 4;
			char **nk = realloc(v->u.obj.keys, cap * sizeof(*nk));
			if (!nk) {
				fail(ps, "out of memory");
				free(key);
				json_free(val);
				json_free(v);
				return NULL;
			}
			v->u.obj.keys = nk;
			struct json_value *nv = realloc(v->u.obj.vals,
							cap * sizeof(*nv));
			if (!nv) {
				fail(ps, "out of memory");
				free(key);
				json_free(val);
				json_free(v);
				return NULL;
			}
			v->u.obj.vals = nv;
		}
		v->u.obj.keys[v->u.obj.len] = key;
		v->u.obj.vals[v->u.obj.len] = *val;
		v->u.obj.len++;
		free(val); /* shallow move */
		skip_ws(ps);
		if (*ps->p == ',') {
			ps->p++;
			continue;
		}
		if (*ps->p == '}') {
			ps->p++;
			return v;
		}
		fail(ps, "expected ',' or '}'");
		json_free(v);
		return NULL;
	}
}

static struct json_value *parse_value(struct parser *ps)
{
	skip_ws(ps);
	switch (*ps->p) {
	case '{': return parse_object(ps);
	case '[': return parse_array(ps);
	case '"': return parse_string(ps);
	case 't': return parse_literal(ps, "true", JSON_BOOL, 1);
	case 'f': return parse_literal(ps, "false", JSON_BOOL, 0);
	case 'n': return parse_literal(ps, "null", JSON_NULL, 0);
	case '-':
	case '0': case '1': case '2': case '3': case '4':
	case '5': case '6': case '7': case '8': case '9':
		return parse_number(ps);
	default:
		fail(ps, "unexpected token");
		return NULL;
	}
}

struct json_value *json_parse(const char *text, char *err, size_t errlen)
{
	struct parser ps = { text, text, err, errlen, 0 };
	if (err && errlen)
		err[0] = '\0';
	struct json_value *v = parse_value(&ps);
	if (!v)
		return NULL;
	skip_ws(&ps);
	if (*ps.p != '\0') {
		fail(&ps, "trailing data after document");
		json_free(v);
		return NULL;
	}
	return v;
}

static void free_contents(struct json_value *v)
{
	switch (v->type) {
	case JSON_STR:
		free(v->u.str);
		break;
	case JSON_ARR:
		for (size_t i = 0; i < v->u.arr.len; i++)
			free_contents(&v->u.arr.items[i]);
		free(v->u.arr.items);
		break;
	case JSON_OBJ:
		for (size_t i = 0; i < v->u.obj.len; i++) {
			free(v->u.obj.keys[i]);
			free_contents(&v->u.obj.vals[i]);
		}
		free(v->u.obj.keys);
		free(v->u.obj.vals);
		break;
	default:
		break;
	}
}

/* Nested values live by value inside their parent's arrays, so only the
 * top-level node returned by json_parse is individually allocated. Recurse
 * through contents, then free that one node. */
void json_free(struct json_value *v)
{
	if (!v)
		return;
	free_contents(v);
	free(v);
}

const struct json_value *json_obj_get(const struct json_value *obj, const char *key)
{
	if (!obj || obj->type != JSON_OBJ)
		return NULL;
	for (size_t i = 0; i < obj->u.obj.len; i++)
		if (strcmp(obj->u.obj.keys[i], key) == 0)
			return &obj->u.obj.vals[i];
	return NULL;
}

const char *json_as_str(const struct json_value *v)
{
	return (v && v->type == JSON_STR) ? v->u.str : NULL;
}

int json_is_num(const struct json_value *v)
{
	return v && v->type == JSON_NUM;
}

double json_as_num(const struct json_value *v, double fallback)
{
	return (v && v->type == JSON_NUM) ? v->u.num : fallback;
}

int json_as_int(const struct json_value *v, int fallback)
{
	return (v && v->type == JSON_NUM) ? (int)v->u.num : fallback;
}

int json_as_bool(const struct json_value *v, int fallback)
{
	return (v && v->type == JSON_BOOL) ? v->u.boolean : fallback;
}
