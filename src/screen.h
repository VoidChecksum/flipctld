/*
 * screen.h - the UI core: a navigation stack of logic screens.
 *
 * Each screen is a small struct behind a vtable (handle_key + draw, plus
 * optional poll hooks for screens that stream a child process). The model is
 * the proto's exactly: Up/Down move, Right = OK/open, Left = back, and a
 * stack where OK pushes and back pops. handle() returns a navigation verb the
 * event loop applies to the stack.
 */
#ifndef FCTL_SCREEN_H
#define FCTL_SCREEN_H

#include "manifest.h"
#include "viewport.h"
#include "input.h"

struct app {
	const struct manifest *manifest;
};

enum nav_action {
	NAV_KEEP,    /* stay on this screen */
	NAV_PUSH,    /* push *out */
	NAV_REPLACE, /* replace top with *out */
	NAV_POP,     /* pop this screen */
	NAV_EXIT     /* unwind the whole stack and quit */
};

struct fctl_screen;

struct screen_vt {
	enum nav_action (*handle)(struct fctl_screen *s, struct nav_input ev,
				  struct app *app, struct fctl_screen **out);
	void (*draw)(struct fctl_screen *s, struct viewport *vp);
	/* fd to multiplex while this screen is active, or -1 (may be NULL). */
	int (*pollfd)(struct fctl_screen *s);
	/* repaint cadence in ms; -1 to block on input (may be NULL). */
	int (*timeout_ms)(struct fctl_screen *s);
	/* called when pollfd became readable (may be NULL). */
	void (*on_io)(struct fctl_screen *s);
	void (*destroy)(struct fctl_screen *s);
};

struct fctl_screen {
	const struct screen_vt *vt;
};

struct fctl_screen *menu_screen_new(const char *title,
				    const struct menu_item *items, size_t n);
struct fctl_screen *form_screen_new(const char *title, const struct action *action);
/* Takes ownership of argv (a NULL-terminated, owned vector). */
struct fctl_screen *output_screen_new(const char *title, char **argv);
struct fctl_screen *result_screen_new(const char *title, int rc, double duration,
				      size_t nlines);

#endif /* FCTL_SCREEN_H */
