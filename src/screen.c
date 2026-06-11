#include "screen.h"
#include "runner.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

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

/* Write a full-width row (padded to the viewport), so a reverse attribute
 * spans the whole line for selected entries. */
static void draw_row(struct viewport *vp, int row, const char *s, enum fctl_attr a)
{
	char line[FCTL_VIEW_W + 1];
	int i = 0;
	for (; s[i] && i < FCTL_VIEW_W; i++)
		line[i] = s[i];
	for (; i < FCTL_VIEW_W; i++)
		line[i] = ' ';
	line[FCTL_VIEW_W] = '\0';
	viewport_text(vp, row, 0, line, a);
}

/* ===================================================================== menu */

struct menu_screen {
	struct fctl_screen base;
	char *title;
	const struct menu_item *items;
	size_t n;
	size_t sel, top;
};

static enum nav_action menu_handle(struct fctl_screen *s, struct nav_input ev,
				   struct app *app, struct fctl_screen **out)
{
	struct menu_screen *m = (struct menu_screen *)s;
	switch (ev.type) {
	case EV_UP:
		if (m->sel > 0)
			m->sel--;
		return NAV_KEEP;
	case EV_DOWN:
		if (m->sel + 1 < m->n)
			m->sel++;
		return NAV_KEEP;
	case EV_OK:
	case EV_RIGHT: {
		if (m->n == 0)
			return NAV_KEEP;
		const struct menu_item *it = &m->items[m->sel];
		if (it->items) {
			*out = menu_screen_new(it->label, it->items, it->n_items);
			return *out ? NAV_PUSH : NAV_KEEP;
		}
		const struct action *a = manifest_action(app->manifest, it->action);
		if (!a)
			return NAV_KEEP;
		if (a->n_fields > 0) {
			*out = form_screen_new(it->label, a);
			return *out ? NAV_PUSH : NAV_KEEP;
		}
		struct values *v = values_default(a);
		size_t argc;
		char **argv = build_command(a, v, &argc);
		values_free(v);
		if (!argv)
			return NAV_KEEP;
		*out = output_screen_new(it->label, argv);
		if (!*out) {
			argv_free(argv);
			return NAV_KEEP;
		}
		return NAV_PUSH;
	}
	case EV_LEFT:
		return NAV_POP;
	case EV_QUIT:
		return NAV_EXIT;
	default:
		return NAV_KEEP;
	}
}

static void menu_draw(struct fctl_screen *s, struct viewport *vp)
{
	struct menu_screen *m = (struct menu_screen *)s;
	viewport_clear(vp);
	viewport_title(vp, m->title);
	size_t rows = FCTL_VIEW_H - 1;
	if (m->sel < m->top)
		m->top = m->sel;
	if (m->sel >= m->top + rows)
		m->top = m->sel - rows + 1;
	for (size_t i = 0; i < rows && m->top + i < m->n; i++) {
		size_t idx = m->top + i;
		const struct menu_item *it = &m->items[idx];
		char buf[FCTL_VIEW_W + 8];
		snprintf(buf, sizeof buf, "%c %s%s",
			 idx == m->sel ? '>' : ' ', it->label,
			 it->items ? " >" : "");
		draw_row(vp, (int)i, buf,
			 idx == m->sel ? FCTL_ATTR_REVERSE : FCTL_ATTR_NORMAL);
	}
	viewport_status(vp, "^v move  > open  < back");
}

static void menu_destroy(struct fctl_screen *s)
{
	struct menu_screen *m = (struct menu_screen *)s;
	free(m->title);
	free(m);
}

static const struct screen_vt menu_vt = {
	menu_handle, menu_draw, NULL, NULL, NULL, menu_destroy
};

struct fctl_screen *menu_screen_new(const char *title,
				    const struct menu_item *items, size_t n)
{
	struct menu_screen *m = calloc(1, sizeof(*m));
	if (!m)
		return NULL;
	m->base.vt = &menu_vt;
	m->title = dup_str(title);
	m->items = items;
	m->n = n;
	return &m->base;
}

/* ===================================================================== form */

#define EDIT_MAX 24

struct form_screen {
	struct fctl_screen base;
	char *title;
	const struct action *action;
	struct values *vals;
	size_t sel;
	int editing;
	char editbuf[EDIT_MAX + 1];
	size_t editlen;
};

static void render_value(struct form_screen *f, size_t i, char *buf, size_t cap)
{
	const struct field *fl = &f->action->fields[i];
	if (f->editing && f->sel == i) {
		snprintf(buf, cap, "%s_", f->editbuf);
		return;
	}
	switch (fl->type) {
	case FIELD_TOGGLE:
		snprintf(buf, cap, "%s", f->vals->bools[i] ? "[x]" : "[ ]");
		break;
	case FIELD_ENUM:
		snprintf(buf, cap, "< %s >", f->vals->strs[i] ? f->vals->strs[i] : "");
		break;
	case FIELD_INT:
		snprintf(buf, cap, "%d", f->vals->ints[i]);
		break;
	case FIELD_TEXT:
	default:
		snprintf(buf, cap, "%s", f->vals->strs[i] ? f->vals->strs[i] : "");
		break;
	}
}

static void form_activate(struct form_screen *f, size_t i)
{
	const struct field *fl = &f->action->fields[i];
	switch (fl->type) {
	case FIELD_TOGGLE:
		f->vals->bools[i] = !f->vals->bools[i];
		break;
	case FIELD_ENUM: {
		size_t cur = 0;
		for (size_t k = 0; k < fl->n_options; k++)
			if (f->vals->strs[i] &&
			    strcmp(f->vals->strs[i], fl->options[k]) == 0) {
				cur = k;
				break;
			}
		size_t next = (cur + 1) % fl->n_options;
		values_set(f->vals, fl->id, fl->options[next]);
		break;
	}
	case FIELD_INT:
		f->vals->ints[i] += fl->step;
		if (fl->has_max && f->vals->ints[i] > fl->max)
			f->vals->ints[i] = fl->has_min ? fl->min : 0;
		break;
	case FIELD_TEXT:
	default: {
		f->editing = 1;
		const char *cur = f->vals->strs[i] ? f->vals->strs[i] : "";
		f->editlen = strlen(cur);
		if (f->editlen > EDIT_MAX)
			f->editlen = EDIT_MAX;
		memcpy(f->editbuf, cur, f->editlen);
		f->editbuf[f->editlen] = '\0';
		break;
	}
	}
}

static enum nav_action form_handle(struct fctl_screen *s, struct nav_input ev,
				   struct app *app, struct fctl_screen **out)
{
	(void)app;
	struct form_screen *f = (struct form_screen *)s;
	size_t nrows = f->action->n_fields + 1;

	if (f->editing) {
		size_t i = f->sel;
		switch (ev.type) {
		case EV_OK:
		case EV_RIGHT:
			f->editbuf[f->editlen] = '\0';
			values_set(f->vals, f->action->fields[i].id, f->editbuf);
			f->editing = 0;
			break;
		case EV_LEFT:
			if (f->editlen > 0)
				f->editbuf[--f->editlen] = '\0';
			else
				f->editing = 0;
			break;
		case EV_CHAR:
			if (f->editlen < EDIT_MAX && ev.ch >= 32 && ev.ch < 127) {
				f->editbuf[f->editlen++] = (char)ev.ch;
				f->editbuf[f->editlen] = '\0';
			}
			break;
		default:
			break;
		}
		return NAV_KEEP;
	}

	switch (ev.type) {
	case EV_UP:
		if (f->sel > 0)
			f->sel--;
		return NAV_KEEP;
	case EV_DOWN:
		if (f->sel + 1 < nrows)
			f->sel++;
		return NAV_KEEP;
	case EV_OK:
	case EV_RIGHT:
		if (f->sel == f->action->n_fields) {
			size_t argc;
			char **argv = build_command(f->action, f->vals, &argc);
			if (!argv)
				return NAV_KEEP;
			*out = output_screen_new(f->title, argv);
			if (!*out) {
				argv_free(argv);
				return NAV_KEEP;
			}
			return NAV_PUSH;
		}
		form_activate(f, f->sel);
		return NAV_KEEP;
	case EV_LEFT:
		return NAV_POP;
	case EV_QUIT:
		return NAV_EXIT;
	default:
		return NAV_KEEP;
	}
}

static void form_draw(struct fctl_screen *s, struct viewport *vp)
{
	struct form_screen *f = (struct form_screen *)s;
	viewport_clear(vp);
	viewport_title(vp, f->title);
	for (size_t i = 0; i < f->action->n_fields; i++) {
		const struct field *fl = &f->action->fields[i];
		char label[15];
		snprintf(label, sizeof label, "%-14.14s", fl->label);
		char value[64];
		render_value(f, i, value, sizeof value);
		char buf[FCTL_VIEW_W + 96];
		snprintf(buf, sizeof buf, " %s%s", label, value);
		draw_row(vp, (int)(i * 2), buf,
			 f->sel == i ? FCTL_ATTR_REVERSE : FCTL_ATTR_NORMAL);
	}
	int run_row = (int)(f->action->n_fields * 2 + 1);
	draw_row(vp, run_row, "        [ Run ]",
		 f->sel == f->action->n_fields ? FCTL_ATTR_REVERSE
					       : FCTL_ATTR_NORMAL);
	if (f->editing)
		viewport_status(vp, "type text  > save  < erase");
	else
		viewport_status(vp, "^v move  > change/run  < back");
}

static void form_destroy(struct fctl_screen *s)
{
	struct form_screen *f = (struct form_screen *)s;
	values_free(f->vals);
	free(f->title);
	free(f);
}

static const struct screen_vt form_vt = {
	form_handle, form_draw, NULL, NULL, NULL, form_destroy
};

struct fctl_screen *form_screen_new(const char *title, const struct action *action)
{
	struct form_screen *f = calloc(1, sizeof(*f));
	if (!f)
		return NULL;
	f->base.vt = &form_vt;
	f->title = dup_str(title);
	f->action = action;
	f->vals = values_default(action);
	if (!f->vals) {
		free(f->title);
		free(f);
		return NULL;
	}
	return &f->base;
}

/* =================================================================== output */

struct output_screen {
	struct fctl_screen base;
	char *title;
	char **argv;
	char *header;
	struct runner *runner;
	size_t scroll;
	int follow;
};

static char *join_header(char **argv)
{
	size_t len = 3; /* "$ " + NUL */
	for (size_t i = 0; argv[i]; i++)
		len += strlen(argv[i]) + 1;
	char *h = malloc(len);
	if (!h)
		return NULL;
	size_t p = 0;
	h[p++] = '$';
	h[p++] = ' ';
	for (size_t i = 0; argv[i]; i++) {
		if (i)
			h[p++] = ' ';
		size_t l = strlen(argv[i]);
		memcpy(h + p, argv[i], l);
		p += l;
	}
	h[p] = '\0';
	return h;
}

static enum nav_action output_handle(struct fctl_screen *s, struct nav_input ev,
				     struct app *app, struct fctl_screen **out)
{
	(void)app;
	struct output_screen *o = (struct output_screen *)s;
	switch (ev.type) {
	case EV_UP:
		o->follow = 0;
		if (o->scroll > 0)
			o->scroll--;
		return NAV_KEEP;
	case EV_DOWN:
		o->scroll++;
		return NAV_KEEP;
	case EV_LEFT:
		runner_cancel(o->runner);
		return NAV_POP;
	case EV_QUIT:
		runner_cancel(o->runner);
		return NAV_EXIT;
	case EV_OK:
	case EV_RIGHT:
		if (!runner_running(o->runner)) {
			*out = result_screen_new(o->title,
						 runner_returncode(o->runner),
						 runner_duration(o->runner),
						 runner_total(o->runner));
			return *out ? NAV_REPLACE : NAV_KEEP;
		}
		return NAV_KEEP;
	default:
		return NAV_KEEP;
	}
}

static void output_draw(struct fctl_screen *s, struct viewport *vp)
{
	struct output_screen *o = (struct output_screen *)s;
	runner_pump(o->runner);
	viewport_clear(vp);
	char title[FCTL_VIEW_W + 32];
	if (runner_running(o->runner))
		snprintf(title, sizeof title, "%s [RUN]", o->title);
	else
		snprintf(title, sizeof title, "%s [EXIT %d]", o->title,
			 runner_returncode(o->runner));
	viewport_title(vp, title);

	size_t total = 1 + runner_nlines(o->runner);
	size_t rows = FCTL_VIEW_H;
	size_t max_scroll = total > rows ? total - rows : 0;
	if (o->follow)
		o->scroll = max_scroll;
	if (o->scroll > max_scroll)
		o->scroll = max_scroll;
	if (o->scroll == max_scroll)
		o->follow = 1;
	for (size_t i = 0; i < rows && o->scroll + i < total; i++) {
		size_t idx = o->scroll + i;
		const char *line = (idx == 0) ? o->header
					      : runner_line(o->runner, idx - 1);
		viewport_text(vp, (int)i, 0, line, FCTL_ATTR_NORMAL);
	}
	if (runner_running(o->runner))
		viewport_status(vp, "^v scroll  < cancel");
	else
		viewport_status(vp, "> summary  < back");
}

static int output_pollfd(struct fctl_screen *s)
{
	struct output_screen *o = (struct output_screen *)s;
	return runner_fd(o->runner);
}

static int output_timeout(struct fctl_screen *s)
{
	struct output_screen *o = (struct output_screen *)s;
	return runner_running(o->runner) ? 100 : -1;
}

static void output_on_io(struct fctl_screen *s)
{
	struct output_screen *o = (struct output_screen *)s;
	runner_pump(o->runner);
}

static void output_destroy(struct fctl_screen *s)
{
	struct output_screen *o = (struct output_screen *)s;
	runner_free(o->runner);
	free(o->header);
	argv_free(o->argv);
	free(o->title);
	free(o);
}

static const struct screen_vt output_vt = {
	output_handle, output_draw, output_pollfd, output_timeout,
	output_on_io, output_destroy
};

struct fctl_screen *output_screen_new(const char *title, char **argv)
{
	struct output_screen *o = calloc(1, sizeof(*o));
	if (!o)
		return NULL;
	o->base.vt = &output_vt;
	o->title = dup_str(title);
	o->argv = argv;
	o->header = join_header(argv);
	o->follow = 1;
	o->runner = runner_create();
	if (!o->runner || !o->header) {
		runner_free(o->runner);
		free(o->header);
		free(o->title);
		free(o);
		return NULL;
	}
	runner_start(o->runner, argv);
	return &o->base;
}

/* =================================================================== result */

struct result_screen {
	struct fctl_screen base;
	char *title;
	int rc;
	double dur;
	size_t nlines;
};

static enum nav_action result_handle(struct fctl_screen *s, struct nav_input ev,
				     struct app *app, struct fctl_screen **out)
{
	(void)app;
	(void)out;
	(void)s;
	switch (ev.type) {
	case EV_QUIT:
		return NAV_EXIT;
	case EV_LEFT:
	case EV_OK:
	case EV_RIGHT:
		return NAV_POP;
	default:
		return NAV_KEEP;
	}
}

static void result_draw(struct fctl_screen *s, struct viewport *vp)
{
	struct result_screen *r = (struct result_screen *)s;
	viewport_clear(vp);
	viewport_title(vp, "Result");
	char buf[FCTL_VIEW_W + 1];
	snprintf(buf, sizeof buf, "%s: %s", r->title, r->rc == 0 ? "OK" : "FAILED");
	viewport_text(vp, 1, 1, buf, FCTL_ATTR_NORMAL);
	viewport_hline(vp, 2);
	snprintf(buf, sizeof buf, "exit code : %d", r->rc);
	viewport_text(vp, 4, 1, buf, FCTL_ATTR_NORMAL);
	snprintf(buf, sizeof buf, "duration  : %.1fs", r->dur);
	viewport_text(vp, 5, 1, buf, FCTL_ATTR_NORMAL);
	snprintf(buf, sizeof buf, "output    : %zu lines", r->nlines);
	viewport_text(vp, 6, 1, buf, FCTL_ATTR_NORMAL);
	viewport_status(vp, "< back to menu");
}

static void result_destroy(struct fctl_screen *s)
{
	struct result_screen *r = (struct result_screen *)s;
	free(r->title);
	free(r);
}

static const struct screen_vt result_vt = {
	result_handle, result_draw, NULL, NULL, NULL, result_destroy
};

struct fctl_screen *result_screen_new(const char *title, int rc, double duration,
				      size_t nlines)
{
	struct result_screen *r = calloc(1, sizeof(*r));
	if (!r)
		return NULL;
	r->base.vt = &result_vt;
	r->title = dup_str(title);
	r->rc = rc;
	r->dur = duration;
	r->nlines = nlines;
	return &r->base;
}
