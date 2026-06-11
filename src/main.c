/*
 * flipctld - C11 reference implementation of the FlipCTL menu-UI core.
 *
 * Parses a FlipCTL app manifest and drives a D-pad menu UI: menu tree ->
 * parameter form -> live command output -> result summary, navigated with
 * Up/Down (move), Right (OK/open) and Left (back). Rendering and input are
 * pluggable backends (ANSI terminal or Linux framebuffer; terminal keys or
 * the kernel input layer). A headless mode runs the same manifest->argv
 * pipeline without a TTY for CI.
 *
 *   flipctld <manifest.json> [--backend term|fb] [--input term|buttons]
 *            [--input-dev /dev/input/eventN]
 *            [--headless <action> [--set k=v]...]
 *            [--dry-run  <action> [--set k=v]...]
 */
#include "manifest.h"
#include "surface.h"
#include "viewport.h"
#include "input.h"
#include "screen.h"
#include "headless.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <poll.h>

#define MAX_STACK 32

static volatile sig_atomic_t g_resized = 0;

static void on_winch(int sig)
{
	(void)sig;
	g_resized = 1;
}

static int run_ui(struct app *app, struct viewport *vp, struct fctl_input *in)
{
	struct fctl_screen *stack[MAX_STACK];
	int depth = 0;
	stack[depth] = menu_screen_new(app->manifest->title,
				       app->manifest->menu,
				       app->manifest->n_menu);
	if (!stack[depth])
		return 1;
	depth++;

	while (depth > 0) {
		struct fctl_screen *top = stack[depth - 1];
		top->vt->draw(top, vp);
		viewport_present(vp);

		struct pollfd pfds[2];
		int nf = 0;
		pfds[nf].fd = in->fd;
		pfds[nf].events = POLLIN;
		pfds[nf].revents = 0;
		int in_idx = nf++;
		int sfd = top->vt->pollfd ? top->vt->pollfd(top) : -1;
		int s_idx = -1;
		if (sfd >= 0) {
			pfds[nf].fd = sfd;
			pfds[nf].events = POLLIN;
			pfds[nf].revents = 0;
			s_idx = nf++;
		}
		int to = top->vt->timeout_ms ? top->vt->timeout_ms(top) : -1;

		int r = poll(pfds, (nfds_t)nf, to);
		if (r < 0) {
			if (errno == EINTR)
				continue; /* redraw (e.g. SIGWINCH) */
			break;
		}
		if (g_resized) {
			g_resized = 0;
			continue;
		}
		if (s_idx >= 0 &&
		    (pfds[s_idx].revents & (POLLIN | POLLHUP | POLLERR))) {
			if (top->vt->on_io)
				top->vt->on_io(top);
		}
		if (pfds[in_idx].revents & POLLIN) {
			struct nav_input ev;
			while (in->read_event(in, &ev)) {
				if (ev.type == EV_NONE)
					continue;
				struct fctl_screen *cur = stack[depth - 1];
				struct fctl_screen *out = NULL;
				enum nav_action act =
					cur->vt->handle(cur, ev, app, &out);
				if (act == NAV_PUSH) {
					if (depth < MAX_STACK)
						stack[depth++] = out;
					else
						out->vt->destroy(out);
				} else if (act == NAV_REPLACE) {
					cur->vt->destroy(cur);
					stack[depth - 1] = out;
				} else if (act == NAV_POP) {
					cur->vt->destroy(cur);
					depth--;
					if (depth == 0)
						break;
				} else if (act == NAV_EXIT) {
					while (depth > 0) {
						stack[depth - 1]->vt->destroy(
							stack[depth - 1]);
						depth--;
					}
					break;
				}
			}
		}
	}
	return 0;
}

static void usage(FILE *out)
{
	fprintf(out,
		"usage: flipctld <manifest.json> [--backend term|fb] "
		"[--input term|buttons]\n"
		"                [--input-dev /dev/input/eventN]\n"
		"                [--headless <action> [--set k=v]...]\n"
		"                [--dry-run  <action> [--set k=v]...]\n");
}

int main(int argc, char **argv)
{
	if (argc < 2 || strcmp(argv[1], "-h") == 0 ||
	    strcmp(argv[1], "--help") == 0) {
		usage(argc < 2 ? stderr : stdout);
		return argc < 2 ? 2 : 0;
	}

	const char *manifest_path = argv[1];
	const char *backend = "term";
	const char *input_kind = "term";
	const char *input_dev = "/dev/input/event0";
	int headless = 0, dry_run = 0;
	const char *action_name = NULL;
	struct kv overrides[64];
	size_t n_overrides = 0;

	for (int i = 2; i < argc; i++) {
		const char *a = argv[i];
		if (strcmp(a, "--backend") == 0 && i + 1 < argc) {
			backend = argv[++i];
		} else if (strcmp(a, "--input") == 0 && i + 1 < argc) {
			input_kind = argv[++i];
		} else if (strcmp(a, "--input-dev") == 0 && i + 1 < argc) {
			input_dev = argv[++i];
		} else if (strcmp(a, "--headless") == 0 ||
			   strcmp(a, "--dry-run") == 0) {
			headless = 1;
			dry_run = strcmp(a, "--dry-run") == 0;
			if (i + 1 < argc && argv[i + 1][0] != '-')
				action_name = argv[++i];
		} else if (strcmp(a, "--set") == 0 && i + 1 < argc) {
			char *kv = argv[++i];
			char *eq = strchr(kv, '=');
			if (!eq) {
				fprintf(stderr, "flipctld: --set needs k=v\n");
				return 2;
			}
			*eq = '\0';
			if (n_overrides < sizeof overrides / sizeof overrides[0]) {
				overrides[n_overrides].key = kv;
				overrides[n_overrides].val = eq + 1;
				n_overrides++;
			}
		} else {
			fprintf(stderr, "flipctld: unknown argument '%s'\n", a);
			usage(stderr);
			return 2;
		}
	}

	char err[256];
	struct manifest *m = manifest_load(manifest_path, err, sizeof err);
	if (!m) {
		fprintf(stderr, "flipctld: %s\n", err);
		return 2;
	}

	int rc = 0;
	if (headless) {
		if (!action_name) {
			fprintf(stderr, "flipctld: --headless needs an action\n");
			rc = 2;
		} else {
			rc = run_headless(m, action_name, overrides,
					  n_overrides, dry_run);
		}
		manifest_free(m);
		return rc;
	}

	/* Interactive: wire a surface + input source, then run the stack. */
	struct fctl_surface *surface;
	if (strcmp(backend, "fb") == 0)
		surface = surface_fb_create(FCTL_VIEW_W + 2, FCTL_VIEW_H + 2);
	else
		surface = surface_ansi_create(FCTL_VIEW_W + 2, FCTL_VIEW_H + 2);
	if (!surface) {
		manifest_free(m);
		return 1;
	}

	struct fctl_input *input;
	if (strcmp(input_kind, "buttons") == 0)
		input = input_evdev_create(input_dev);
	else
		input = input_term_create();
	if (!input) {
		surface->destroy(surface);
		manifest_free(m);
		return 1;
	}

	struct sigaction sa;
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = on_winch;
	sigaction(SIGWINCH, &sa, NULL); /* no SA_RESTART: poll returns EINTR */

	struct viewport vp;
	viewport_init(&vp, surface);
	struct app app = { m };
	rc = run_ui(&app, &vp, input);

	input->destroy(input);
	surface->destroy(surface);
	manifest_free(m);
	return rc;
}
