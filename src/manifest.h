/*
 * manifest.h - the FlipCTL app manifest model.
 *
 * A manifest declares a menu tree, a set of actions, and for each action a
 * parameter form plus a command template (a token list). This mirrors the
 * schema of the flipctl-proto demo manifests exactly: the same four field
 * types and the same {param} substitution rules, so the C core consumes the
 * proto's JSON unchanged.
 */
#ifndef FCTL_MANIFEST_H
#define FCTL_MANIFEST_H

#include <stddef.h>

enum field_type {
	FIELD_TOGGLE,
	FIELD_ENUM,
	FIELD_INT,
	FIELD_TEXT
};

struct field {
	char *id;
	char *label;
	enum field_type type;

	/* text / enum default */
	char *def_str;
	/* int */
	int def_int;
	int min, max, step;
	int has_min, has_max;
	/* enum options */
	char **options;
	size_t n_options;
	/* toggle */
	char *flag;
	int def_bool;
};

struct action {
	char *name;
	struct field *fields;
	size_t n_fields;
	char **command;       /* template tokens */
	size_t n_command;
};

struct menu_item {
	char *label;
	char *action;             /* leaf: action name; NULL for a submenu */
	struct menu_item *items;  /* submenu entries; NULL for a leaf */
	size_t n_items;
};

struct manifest {
	char *app;
	char *title;
	struct menu_item *menu;
	size_t n_menu;
	struct action *actions;
	size_t n_actions;
};

/* Load and validate a manifest file. On failure returns NULL and writes a
 * message into err (errlen bytes). */
struct manifest *manifest_load(const char *path, char *err, size_t errlen);
void manifest_free(struct manifest *m);

const struct action *manifest_action(const struct manifest *m, const char *name);

/* Mutable per-form parameter values, parallel to action->fields. */
struct values {
	const struct action *action;
	/* one slot per field */
	char **strs;   /* text/enum: owned current string; NULL otherwise */
	int *ints;     /* int: current value */
	int *bools;    /* toggle: current on/off */
};

struct values *values_default(const struct action *action);
void values_free(struct values *v);

/* Set a value from a raw string (used by --set and text entry). Returns 0 on
 * success, -1 if the field id is unknown. */
int values_set(struct values *v, const char *id, const char *raw);

/* Build the argv from the command template and current values. Returns a
 * NULL-terminated, owned char* array; *argc receives the count. */
char **build_command(const struct action *action, const struct values *v, size_t *argc);
void argv_free(char **argv);

#endif /* FCTL_MANIFEST_H */
