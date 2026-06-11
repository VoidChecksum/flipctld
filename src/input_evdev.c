#include "input.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <linux/input.h>

/*
 * Reads the device's front-panel buttons straight from the kernel input
 * layer. This is how an embedded Linux app reads its own keys: open the
 * configured /dev/input/eventN node and translate EV_KEY press/repeat events
 * into the same navigation model the terminal source produces. No terminal,
 * no escape sequences.
 */
struct evdev_input {
	struct fctl_input base;
};

static int evdev_read(struct fctl_input *b, struct nav_input *out)
{
	struct input_event ev;
	for (;;) {
		ssize_t n = read(b->fd, &ev, sizeof ev);
		if (n != (ssize_t)sizeof ev) {
			if (n < 0 && errno == EINTR)
				continue;
			return 0; /* EAGAIN / partial / EOF: nothing for now */
		}
		if (ev.type != EV_KEY)
			continue;
		/* value 1 = press, 2 = autorepeat; ignore releases (0). */
		if (ev.value != 1 && ev.value != 2)
			continue;
		switch (ev.code) {
		case KEY_UP: out->type = EV_UP; return 1;
		case KEY_DOWN: out->type = EV_DOWN; return 1;
		case KEY_LEFT: out->type = EV_LEFT; return 1;
		case KEY_RIGHT: out->type = EV_RIGHT; return 1;
		case KEY_ENTER:
		case KEY_KPENTER:
		case KEY_OK: out->type = EV_OK; return 1;
		case KEY_ESC:
		case KEY_POWER: out->type = EV_QUIT; return 1;
		case KEY_BACK:
		case KEY_BACKSPACE: out->type = EV_LEFT; return 1;
		default:
			continue; /* unmapped button: keep reading */
		}
	}
}

static void evdev_destroy(struct fctl_input *b)
{
	struct evdev_input *e = (struct evdev_input *)b;
	if (b->fd >= 0)
		close(b->fd);
	free(e);
}

struct fctl_input *input_evdev_create(const char *path)
{
	int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) {
		fprintf(stderr, "flipctld: cannot open input device %s: %s\n",
			path, strerror(errno));
		return NULL;
	}
	struct evdev_input *e = calloc(1, sizeof(*e));
	if (!e) {
		close(fd);
		return NULL;
	}
	e->base.fd = fd;
	e->base.read_event = evdev_read;
	e->base.destroy = evdev_destroy;
	return &e->base;
}
