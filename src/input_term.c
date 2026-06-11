#include "input.h"

#include <stdlib.h>
#include <stdio.h>
#include <unistd.h>
#include <fcntl.h>
#include <termios.h>

struct term_input {
	struct fctl_input base;
	struct termios saved;
	int raw_active;
	unsigned char buf[256];
	size_t len, pos;
};

/* Decode one event from the byte buffer, refilling from fd 0 as needed. */
static int term_read(struct fctl_input *b, struct nav_input *out)
{
	struct term_input *t = (struct term_input *)b;

	if (t->pos >= t->len) {
		t->pos = t->len = 0;
		ssize_t n = read(b->fd, t->buf, sizeof t->buf);
		if (n <= 0)
			return 0;
		t->len = (size_t)n;
	}

	unsigned char c = t->buf[t->pos++];

	if (c == 0x1b) {
		/* CSI / SS3 arrow keys arrive as a 3-byte burst. */
		if (t->pos < t->len &&
		    (t->buf[t->pos] == '[' || t->buf[t->pos] == 'O')) {
			t->pos++; /* consume '[' or 'O' */
			if (t->pos < t->len) {
				unsigned char f = t->buf[t->pos++];
				switch (f) {
				case 'A': out->type = EV_UP; return 1;
				case 'B': out->type = EV_DOWN; return 1;
				case 'C': out->type = EV_RIGHT; return 1;
				case 'D': out->type = EV_LEFT; return 1;
				default: out->type = EV_LEFT; return 1;
				}
			}
		}
		out->type = EV_LEFT; /* bare ESC = back */
		return 1;
	}
	if (c == '\r' || c == '\n') {
		out->type = EV_OK;
		return 1;
	}
	if (c == 127 || c == 8) {
		out->type = EV_LEFT; /* backspace = back / erase */
		return 1;
	}
	if (c == 'q') {
		out->type = EV_QUIT;
		return 1;
	}
	if (c >= 32 && c < 127) {
		out->type = EV_CHAR;
		out->ch = c;
		return 1;
	}
	out->type = EV_NONE; /* other control byte: consumed, ignored */
	return 1;
}

static void term_destroy(struct fctl_input *b)
{
	struct term_input *t = (struct term_input *)b;
	if (t->raw_active)
		tcsetattr(b->fd, TCSAFLUSH, &t->saved);
	free(t);
}

struct fctl_input *input_term_create(void)
{
	int fd = STDIN_FILENO;
	if (!isatty(fd)) {
		fprintf(stderr, "flipctld: terminal input needs a TTY on stdin\n");
		return NULL;
	}
	struct term_input *t = calloc(1, sizeof(*t));
	if (!t)
		return NULL;
	t->base.fd = fd;
	t->base.read_event = term_read;
	t->base.destroy = term_destroy;

	if (tcgetattr(fd, &t->saved) != 0) {
		fprintf(stderr, "flipctld: tcgetattr failed\n");
		free(t);
		return NULL;
	}
	struct termios raw = t->saved;
	raw.c_lflag &= (tcflag_t)~(ICANON | ECHO | ISIG | IEXTEN);
	raw.c_iflag &= (tcflag_t)~(IXON | ICRNL | INPCK | ISTRIP | BRKINT);
	raw.c_cc[VMIN] = 0;
	raw.c_cc[VTIME] = 0;
	if (tcsetattr(fd, TCSAFLUSH, &raw) != 0) {
		fprintf(stderr, "flipctld: tcsetattr failed\n");
		free(t);
		return NULL;
	}
	t->raw_active = 1;
	/* Non-blocking so read_event drains cleanly and returns 0 at end. */
	int fl = fcntl(fd, F_GETFL, 0);
	if (fl != -1)
		fcntl(fd, F_SETFL, fl | O_NONBLOCK);
	return &t->base;
}
