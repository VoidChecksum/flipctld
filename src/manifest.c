#include "manifest.h"
#include "json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>

static int manifest_validate_refs(const struct manifest *m, char *err, size_t errlen);

static char *dup_str(const char *s)
{
	if (!s)
		s = "";
	size_t n = strlen(s) + 1;
	char *p = malloc(n);
	if (p)
		memcpy(p, s, n);
	return p;
}

static void seterr(char *err, size_t errlen, const char *fmt, ...)
{
	if (!err || errlen == 0)
		return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(err, errlen, fmt, ap);
	va_end(ap);
}

static char *read_file(const char *path, char *err, size_t errlen)
{
	FILE *fh = fopen(path, "rb");
	if (!fh) {
		seterr(err, errlen, "cannot open %s", path);
		return NULL;
	}
	if (fseek(fh, 0, SEEK_END) != 0) {
		seterr(err, errlen, "cannot seek %s", path);
		fclose(fh);
		return NULL;
	}
	long sz = ftell(fh);
	if (sz < 0) {
		seterr(err, errlen, "cannot size %s", path);
		fclose(fh);
		return NULL;
	}
	rewind(fh);
	char *buf = malloc((size_t)sz + 1);
	if (!buf) {
		seterr(err, errlen, "out of memory");
		fclose(fh);
		return NULL;
	}
	size_t got = fread(buf, 1, (size_t)sz, fh);
	fclose(fh);
	buf[got] = '\0';
	return buf;
}

static enum field_type field_type_from(const char *s, int *ok)
{
	*ok = 1;
	if (strcmp(s, "toggle") == 0)
		return FIELD_TOGGLE;
	if (strcmp(s, "enum") == 0)
		return FIELD_ENUM;
	if (strcmp(s, "int") == 0)
		return FIELD_INT;
	if (strcmp(s, "text") == 0)
		return FIELD_TEXT;
	*ok = 0;
	return FIELD_TEXT;
}

static void field_free(struct field *f)
{
	free(f->id);
	free(f->label);
	free(f->def_str);
	free(f->flag);
	for (size_t i = 0; i < f->n_options; i++)
		free(f->options[i]);
	free(f->options);
}

static void action_free(struct action *a)
{
	free(a->name);
	for (size_t i = 0; i < a->n_fields; i++)
		field_free(&a->fields[i]);
	free(a->fields);
	for (size_t i = 0; i < a->n_command; i++)
		free(a->command[i]);
	free(a->command);
}

static void menu_free(struct menu_item *items, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		free(items[i].label);
		free(items[i].action);
		if (items[i].items)
			menu_free(items[i].items, items[i].n_items);
	}
	free(items);
}

void manifest_free(struct manifest *m)
{
	if (!m)
		return;
	free(m->app);
	free(m->title);
	menu_free(m->menu, m->n_menu);
	for (size_t i = 0; i < m->n_actions; i++)
		action_free(&m->actions[i]);
	free(m->actions);
	free(m);
}

/* Build a field from a JSON object. Returns 0 on success. */
static int build_field(const struct json_value *fv, struct field *out,
		       const char *act, char *err, size_t errlen)
{
	memset(out, 0, sizeof(*out));
	const char *id = json_as_str(json_obj_get(fv, "id"));
	if (!id) {
		seterr(err, errlen, "action %s: field without id", act);
		return -1;
	}
	const char *type = json_as_str(json_obj_get(fv, "type"));
	int ok;
	if (!type) {
		seterr(err, errlen, "action %s: field %s has no type", act, id);
		return -1;
	}
	enum field_type t = field_type_from(type, &ok);
	if (!ok) {
		seterr(err, errlen,
		       "action %s: field %s has bad type %s "
		       "(want toggle/enum/int/text)", act, id, type);
		return -1;
	}
	out->id = dup_str(id);
	out->type = t;
	const char *label = json_as_str(json_obj_get(fv, "label"));
	out->label = dup_str(label ? label : id);
	out->step = 1;

	const struct json_value *def = json_obj_get(fv, "default");
	switch (t) {
	case FIELD_TOGGLE:
		out->def_bool = json_as_bool(def, 0);
		out->flag = dup_str(json_as_str(json_obj_get(fv, "flag")));
		break;
	case FIELD_INT: {
		out->def_int = json_as_int(def, 0);
		const struct json_value *mn = json_obj_get(fv, "min");
		const struct json_value *mx = json_obj_get(fv, "max");
		const struct json_value *st = json_obj_get(fv, "step");
		if (json_is_num(mn)) {
			out->has_min = 1;
			out->min = json_as_int(mn, 0);
		}
		if (json_is_num(mx)) {
			out->has_max = 1;
			out->max = json_as_int(mx, 0);
		}
		if (json_is_num(st))
			out->step = json_as_int(st, 1);
		break;
	}
	case FIELD_ENUM: {
		const struct json_value *opts = json_obj_get(fv, "options");
		if (!opts || opts->type != JSON_ARR || opts->u.arr.len == 0) {
			seterr(err, errlen,
			       "action %s: enum field %s needs non-empty options",
			       act, id);
			return -1;
		}
		out->n_options = opts->u.arr.len;
		out->options = calloc(out->n_options, sizeof(char *));
		if (!out->options) {
			seterr(err, errlen, "out of memory");
			return -1;
		}
		for (size_t i = 0; i < out->n_options; i++) {
			const char *o = json_as_str(&opts->u.arr.items[i]);
			if (!o) {
				seterr(err, errlen,
				       "action %s: enum %s option %zu not a string",
				       act, id, i);
				return -1;
			}
			out->options[i] = dup_str(o);
		}
		const char *ds = json_as_str(def);
		out->def_str = dup_str(ds ? ds : out->options[0]);
		break;
	}
	case FIELD_TEXT:
	default:
		out->def_str = dup_str(json_as_str(def));
		break;
	}
	return 0;
}

static int build_action(const char *name, const struct json_value *av,
			struct action *out, char *err, size_t errlen)
{
	memset(out, 0, sizeof(*out));
	out->name = dup_str(name);
	const struct json_value *cmd = json_obj_get(av, "command");
	if (!cmd || cmd->type != JSON_ARR) {
		seterr(err, errlen, "action %s: command must be a token list", name);
		return -1;
	}
	out->n_command = cmd->u.arr.len;
	out->command = calloc(out->n_command ? out->n_command : 1, sizeof(char *));
	if (!out->command) {
		seterr(err, errlen, "out of memory");
		return -1;
	}
	for (size_t i = 0; i < out->n_command; i++) {
		const char *tok = json_as_str(&cmd->u.arr.items[i]);
		if (!tok) {
			seterr(err, errlen, "action %s: command token %zu not a string",
			       name, i);
			return -1;
		}
		out->command[i] = dup_str(tok);
	}
	const struct json_value *form = json_obj_get(av, "form");
	if (form) {
		if (form->type != JSON_ARR) {
			seterr(err, errlen, "action %s: form must be an array", name);
			return -1;
		}
		out->n_fields = form->u.arr.len;
		out->fields = calloc(out->n_fields ? out->n_fields : 1,
				     sizeof(struct field));
		if (!out->fields) {
			seterr(err, errlen, "out of memory");
			return -1;
		}
		for (size_t i = 0; i < out->n_fields; i++) {
			if (build_field(&form->u.arr.items[i], &out->fields[i],
					name, err, errlen) < 0)
				return -1;
		}
	}
	return 0;
}

/* Recursively build a menu item array from a JSON array. */
static int build_menu(const struct json_value *arr, struct menu_item **out,
		      size_t *n_out, char *err, size_t errlen)
{
	if (arr->type != JSON_ARR) {
		seterr(err, errlen, "menu must be an array");
		return -1;
	}
	size_t n = arr->u.arr.len;
	struct menu_item *items = calloc(n ? n : 1, sizeof(struct menu_item));
	if (!items) {
		seterr(err, errlen, "out of memory");
		return -1;
	}
	for (size_t i = 0; i < n; i++) {
		const struct json_value *it = &arr->u.arr.items[i];
		const char *label = json_as_str(json_obj_get(it, "label"));
		items[i].label = dup_str(label ? label : "(item)");
		const struct json_value *sub = json_obj_get(it, "items");
		const char *act = json_as_str(json_obj_get(it, "action"));
		if (sub) {
			if (build_menu(sub, &items[i].items, &items[i].n_items,
				       err, errlen) < 0) {
				menu_free(items, i + 1);
				return -1;
			}
		} else if (act) {
			items[i].action = dup_str(act);
		} else {
			seterr(err, errlen,
			       "menu item %s has neither action nor items",
			       label ? label : "?");
			menu_free(items, i + 1);
			return -1;
		}
	}
	*out = items;
	*n_out = n;
	return 0;
}

struct manifest *manifest_load(const char *path, char *err, size_t errlen)
{
	char *text = read_file(path, err, errlen);
	if (!text)
		return NULL;
	char jerr[160];
	struct json_value *root = json_parse(text, jerr, sizeof jerr);
	free(text);
	if (!root) {
		seterr(err, errlen, "%s: JSON %s", path, jerr);
		return NULL;
	}
	if (root->type != JSON_OBJ) {
		seterr(err, errlen, "%s: top-level value must be an object", path);
		json_free(root);
		return NULL;
	}
	struct manifest *m = calloc(1, sizeof(*m));
	if (!m) {
		seterr(err, errlen, "out of memory");
		json_free(root);
		return NULL;
	}
	const char *app = json_as_str(json_obj_get(root, "app"));
	const char *title = json_as_str(json_obj_get(root, "title"));
	const struct json_value *menu = json_obj_get(root, "menu");
	const struct json_value *actions = json_obj_get(root, "actions");
	if (!app || !title || !menu || !actions) {
		seterr(err, errlen, "%s: missing required key (app/title/menu/actions)",
		       path);
		goto fail;
	}
	if (actions->type != JSON_OBJ) {
		seterr(err, errlen, "%s: actions must be an object", path);
		goto fail;
	}
	m->app = dup_str(app);
	m->title = dup_str(title);

	m->n_actions = actions->u.obj.len;
	m->actions = calloc(m->n_actions ? m->n_actions : 1, sizeof(struct action));
	if (!m->actions) {
		seterr(err, errlen, "out of memory");
		goto fail;
	}
	for (size_t i = 0; i < m->n_actions; i++) {
		if (build_action(actions->u.obj.keys[i], &actions->u.obj.vals[i],
				 &m->actions[i], err, errlen) < 0)
			goto fail;
	}
	if (build_menu(menu, &m->menu, &m->n_menu, err, errlen) < 0)
		goto fail;

	/* Cross-check: every menu leaf references a known action. */
	if (manifest_validate_refs(m, err, errlen) < 0)
		goto fail;

	json_free(root);
	return m;

fail:
	manifest_free(m);
	json_free(root);
	return NULL;
}

const struct action *manifest_action(const struct manifest *m, const char *name)
{
	for (size_t i = 0; i < m->n_actions; i++)
		if (strcmp(m->actions[i].name, name) == 0)
			return &m->actions[i];
	return NULL;
}

static int check_menu_refs(const struct manifest *m, const struct menu_item *items,
			   size_t n, char *err, size_t errlen)
{
	for (size_t i = 0; i < n; i++) {
		if (items[i].items) {
			if (check_menu_refs(m, items[i].items, items[i].n_items,
					    err, errlen) < 0)
				return -1;
		} else if (items[i].action &&
			   !manifest_action(m, items[i].action)) {
			seterr(err, errlen, "menu references unknown action %s",
			       items[i].action);
			return -1;
		}
	}
	return 0;
}

static int manifest_validate_refs(const struct manifest *m, char *err, size_t errlen)
{
	return check_menu_refs(m, m->menu, m->n_menu, err, errlen);
}

/* ----- values ----- */

struct values *values_default(const struct action *action)
{
	struct values *v = calloc(1, sizeof(*v));
	if (!v)
		return NULL;
	v->action = action;
	size_t n = action->n_fields;
	v->strs = calloc(n ? n : 1, sizeof(char *));
	v->ints = calloc(n ? n : 1, sizeof(int));
	v->bools = calloc(n ? n : 1, sizeof(int));
	if ((n && (!v->strs || !v->ints || !v->bools))) {
		values_free(v);
		return NULL;
	}
	for (size_t i = 0; i < n; i++) {
		const struct field *f = &action->fields[i];
		switch (f->type) {
		case FIELD_TOGGLE:
			v->bools[i] = f->def_bool;
			break;
		case FIELD_INT:
			v->ints[i] = f->def_int;
			break;
		case FIELD_ENUM:
		case FIELD_TEXT:
		default:
			v->strs[i] = dup_str(f->def_str);
			break;
		}
	}
	return v;
}

void values_free(struct values *v)
{
	if (!v)
		return;
	if (v->action) {
		for (size_t i = 0; i < v->action->n_fields; i++)
			free(v->strs[i]);
	}
	free(v->strs);
	free(v->ints);
	free(v->bools);
	free(v);
}

int values_set(struct values *v, const char *id, const char *raw)
{
	const struct action *a = v->action;
	for (size_t i = 0; i < a->n_fields; i++) {
		const struct field *f = &a->fields[i];
		if (strcmp(f->id, id) != 0)
			continue;
		switch (f->type) {
		case FIELD_TOGGLE:
			v->bools[i] = (strcmp(raw, "1") == 0 ||
				       strcasecmp(raw, "true") == 0 ||
				       strcasecmp(raw, "on") == 0 ||
				       strcasecmp(raw, "yes") == 0);
			break;
		case FIELD_INT:
			v->ints[i] = (int)strtol(raw, NULL, 10);
			break;
		case FIELD_ENUM:
		case FIELD_TEXT:
		default:
			free(v->strs[i]);
			v->strs[i] = dup_str(raw);
			break;
		}
		return 0;
	}
	return -1;
}

/* Expand one command template token against the values. Writes an owned
 * string into *out (may be empty). Returns 0 on success. */
static int expand_token(const char *token, const struct action *a,
			const struct values *v, char **out)
{
	size_t cap = strlen(token) + 16, len = 0;
	char *buf = malloc(cap);
	if (!buf)
		return -1;
	for (const char *p = token; *p;) {
		if (*p == '{') {
			const char *end = strchr(p, '}');
			if (end) {
				size_t idn = (size_t)(end - p - 1);
				char id[64];
				if (idn < sizeof(id)) {
					memcpy(id, p + 1, idn);
					id[idn] = '\0';
					/* find field */
					int fi = -1;
					for (size_t i = 0; i < a->n_fields; i++)
						if (strcmp(a->fields[i].id, id) == 0) {
							fi = (int)i;
							break;
						}
					if (fi >= 0) {
						const struct field *f = &a->fields[fi];
						char num[32];
						const char *rep = "";
						if (f->type == FIELD_TOGGLE) {
							rep = v->bools[fi] ? f->flag : "";
						} else if (f->type == FIELD_INT) {
							snprintf(num, sizeof num, "%d",
								 v->ints[fi]);
							rep = num;
						} else {
							rep = v->strs[fi] ? v->strs[fi] : "";
						}
						size_t rl = strlen(rep);
						while (len + rl + 1 > cap) {
							cap *= 2;
							char *nb = realloc(buf, cap);
							if (!nb) {
								free(buf);
								return -1;
							}
							buf = nb;
						}
						memcpy(buf + len, rep, rl);
						len += rl;
						p = end + 1;
						continue;
					}
				}
			}
		}
		/* literal byte */
		if (len + 2 > cap) {
			cap *= 2;
			char *nb = realloc(buf, cap);
			if (!nb) {
				free(buf);
				return -1;
			}
			buf = nb;
		}
		buf[len++] = *p++;
	}
	buf[len] = '\0';
	*out = buf;
	return 0;
}

char **build_command(const struct action *action, const struct values *v, size_t *argc)
{
	char **argv = calloc(action->n_command + 1, sizeof(char *));
	if (!argv)
		return NULL;
	size_t n = 0;
	for (size_t i = 0; i < action->n_command; i++) {
		const char *token = action->command[i];
		char *out = NULL;
		if (expand_token(token, action, v, &out) < 0) {
			argv_free(argv);
			return NULL;
		}
		/* A token that carried only an empty/off value disappears. */
		if (out[0] == '\0' && token[0] != '\0') {
			free(out);
			continue;
		}
		argv[n++] = out;
	}
	argv[n] = NULL;
	if (argc)
		*argc = n;
	return argv;
}

void argv_free(char **argv)
{
	if (!argv)
		return;
	for (size_t i = 0; argv[i]; i++)
		free(argv[i]);
	free(argv);
}
