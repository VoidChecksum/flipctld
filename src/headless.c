#include "headless.h"
#include "runner.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <poll.h>

static void print_params(const struct action *a, const struct values *v)
{
	printf("[flipctl] params={");
	for (size_t i = 0; i < a->n_fields; i++) {
		const struct field *f = &a->fields[i];
		if (i)
			printf(", ");
		switch (f->type) {
		case FIELD_TOGGLE:
			printf("%s=%s", f->id, v->bools[i] ? "on" : "off");
			break;
		case FIELD_INT:
			printf("%s=%d", f->id, v->ints[i]);
			break;
		case FIELD_ENUM:
		case FIELD_TEXT:
		default:
			printf("%s=%s", f->id, v->strs[i] ? v->strs[i] : "");
			break;
		}
	}
	printf("}\n");
}

static void print_argv(char **argv)
{
	printf("[flipctl] argv=[");
	for (size_t i = 0; argv[i]; i++)
		printf("%s%s", i ? ", " : "", argv[i]);
	printf("]\n");
}

int run_headless(const struct manifest *m, const char *action_name,
		 const struct kv *overrides, size_t n_overrides, int dry_run)
{
	const struct action *a = manifest_action(m, action_name);
	if (!a) {
		fprintf(stderr, "flipctld: unknown action '%s'; have:",
			action_name);
		for (size_t i = 0; i < m->n_actions; i++)
			fprintf(stderr, " %s", m->actions[i].name);
		fprintf(stderr, "\n");
		return 2;
	}
	struct values *v = values_default(a);
	if (!v)
		return 2;
	for (size_t i = 0; i < n_overrides; i++) {
		if (values_set(v, overrides[i].key, overrides[i].val) < 0) {
			fprintf(stderr, "flipctld: unknown param '%s'; form has:",
				overrides[i].key);
			for (size_t k = 0; k < a->n_fields; k++)
				fprintf(stderr, " %s", a->fields[k].id);
			fprintf(stderr, "\n");
			values_free(v);
			return 2;
		}
	}
	size_t argc;
	char **argv = build_command(a, v, &argc);
	if (!argv) {
		values_free(v);
		return 2;
	}

	printf("[flipctl] app=%s action=%s\n", m->app, action_name);
	print_params(a, v);
	print_argv(argv);

	if (dry_run) {
		argv_free(argv);
		values_free(v);
		return 0;
	}
	if (argc == 0) {
		fprintf(stderr, "flipctld: empty command\n");
		argv_free(argv);
		values_free(v);
		return 2;
	}

	struct runner *r = runner_create();
	if (!r || runner_start(r, argv) != 0) {
		fprintf(stderr, "flipctld: cannot launch '%s'\n", argv[0]);
		runner_free(r);
		argv_free(argv);
		values_free(v);
		return 127;
	}

	size_t printed = 0;
	while (runner_fd(r) >= 0) {
		struct pollfd pfd = { runner_fd(r), POLLIN, 0 };
		poll(&pfd, 1, 200);
		runner_pump(r);
		size_t total = runner_total(r);
		size_t have = runner_nlines(r);
		size_t base = total - have; /* global index of ring[0] */
		for (; printed < total; printed++) {
			if (printed < base)
				continue; /* dropped from the ring */
			printf("  | %s\n", runner_line(r, printed - base));
		}
	}
	/* flush any tail produced right at EOF */
	{
		size_t total = runner_total(r);
		size_t have = runner_nlines(r);
		size_t base = total - have;
		for (; printed < total; printed++) {
			if (printed < base)
				continue;
			printf("  | %s\n", runner_line(r, printed - base));
		}
	}

	int rc = runner_returncode(r);
	printf("[flipctl] exit=%d duration=%.2fs\n", rc, runner_duration(r));
	runner_free(r);
	argv_free(argv);
	values_free(v);
	return rc;
}
