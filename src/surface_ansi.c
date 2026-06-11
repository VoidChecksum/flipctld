#include "surface.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/ioctl.h>

/*
 * ANSI terminal backend. Keeps a cell grid and repaints it centered in the
 * real terminal on every present(). Because present() re-queries the terminal
 * size each call, a SIGWINCH simply triggers a redraw with fresh centering —
 * nothing caches the geometry, so resizing never corrupts the frame.
 */
struct ansi_surface {
	struct fctl_surface base;
	unsigned char *cell;
	unsigned char *attr;
	int outfd;
	char *out;     /* reusable output buffer */
	size_t outcap;
};

static void put_at(struct ansi_surface *a, int x, int y, unsigned char ch,
		   enum fctl_attr at)
{
	if (x < 0 || y < 0 || x >= a->base.w || y >= a->base.h)
		return;
	size_t idx = (size_t)y * (size_t)a->base.w + (size_t)x;
	a->cell[idx] = ch;
	a->attr[idx] = (unsigned char)at;
}

static void ansi_putglyph(struct fctl_surface *s, int x, int y,
			  unsigned char ch, enum fctl_attr attr)
{
	put_at((struct ansi_surface *)s, x, y, ch, attr);
}

static void ansi_fill(struct fctl_surface *s, int x, int y, int w, int h,
		      unsigned char ch, enum fctl_attr attr)
{
	struct ansi_surface *a = (struct ansi_surface *)s;
	for (int yy = y; yy < y + h; yy++)
		for (int xx = x; xx < x + w; xx++)
			put_at(a, xx, yy, ch, attr);
}

static void emit(char **p, char *end, const char *s, size_t n)
{
	if (*p + n > end)
		return;
	memcpy(*p, s, n);
	*p += n;
}

static void ansi_present(struct fctl_surface *s)
{
	struct ansi_surface *a = (struct ansi_surface *)s;
	struct winsize ws;
	int cols = 80, rows = 24;
	if (ioctl(a->outfd, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) {
		cols = ws.ws_col;
		rows = ws.ws_row;
	}
	int top = (rows - s->h) / 2;
	if (top < 0)
		top = 0;
	int left = (cols - s->w) / 2;
	if (left < 0)
		left = 0;

	char *p = a->out;
	char *end = a->out + a->outcap;
	char tmp[32];
	emit(&p, end, "\x1b[2J", 4);
	int cur = -1;
	for (int y = 0; y < s->h; y++) {
		if (top + y >= rows)
			break;
		int n = snprintf(tmp, sizeof tmp, "\x1b[%d;%dH", top + y + 1,
				 left + 1);
		emit(&p, end, tmp, (size_t)n);
		for (int x = 0; x < s->w; x++) {
			if (left + x >= cols)
				break;
			size_t idx = (size_t)y * (size_t)s->w + (size_t)x;
			int at = a->attr[idx];
			if (at != cur) {
				if (at)
					emit(&p, end, "\x1b[7m", 4);
				else
					emit(&p, end, "\x1b[0m", 4);
				cur = at;
			}
			char ch = (char)a->cell[idx];
			if (ch < 32 || ch > 126)
				ch = ' ';
			emit(&p, end, &ch, 1);
		}
	}
	emit(&p, end, "\x1b[0m", 4);
	ssize_t want = p - a->out;
	ssize_t off = 0;
	while (off < want) {
		ssize_t w = write(a->outfd, a->out + off, (size_t)(want - off));
		if (w <= 0)
			break;
		off += w;
	}
}

static void ansi_destroy(struct fctl_surface *s)
{
	struct ansi_surface *a = (struct ansi_surface *)s;
	/* show cursor, reset attributes, leave a clean line */
	const char *tail = "\x1b[0m\x1b[?25h\n";
	ssize_t r = write(a->outfd, tail, strlen(tail));
	(void)r;
	free(a->cell);
	free(a->attr);
	free(a->out);
	free(a);
}

struct fctl_surface *surface_ansi_create(int cols, int rows)
{
	struct ansi_surface *a = calloc(1, sizeof(*a));
	if (!a)
		return NULL;
	a->base.w = cols;
	a->base.h = rows;
	a->base.putglyph = ansi_putglyph;
	a->base.fill = ansi_fill;
	a->base.present = ansi_present;
	a->base.destroy = ansi_destroy;
	a->outfd = STDOUT_FILENO;
	size_t cells = (size_t)cols * (size_t)rows;
	a->cell = malloc(cells);
	a->attr = malloc(cells);
	a->outcap = cells * 12 + (size_t)rows * 16 + 64;
	a->out = malloc(a->outcap);
	if (!a->cell || !a->attr || !a->out) {
		free(a->cell);
		free(a->attr);
		free(a->out);
		free(a);
		return NULL;
	}
	memset(a->cell, ' ', cells);
	memset(a->attr, 0, cells);
	/* hide the cursor for the duration of the UI */
	ssize_t r = write(a->outfd, "\x1b[?25l", 6);
	(void)r;
	return &a->base;
}
