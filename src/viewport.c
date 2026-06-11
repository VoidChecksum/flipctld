#include "viewport.h"

#include <string.h>
#include <stdio.h>

#define GRID_W (FCTL_VIEW_W + 2)
#define GRID_H (FCTL_VIEW_H + 2)

void viewport_init(struct viewport *vp, struct fctl_surface *s)
{
	vp->s = s;
}

static void put(struct viewport *vp, int x, int y, unsigned char ch,
		enum fctl_attr attr)
{
	if (x < 0 || y < 0 || x >= vp->s->w || y >= vp->s->h)
		return;
	vp->s->putglyph(vp->s, x, y, ch, attr);
}

void viewport_clear(struct viewport *vp)
{
	struct fctl_surface *s = vp->s;
	s->fill(s, 0, 0, s->w, s->h, ' ', FCTL_ATTR_NORMAL);
	/* corners */
	put(vp, 0, 0, '+', FCTL_ATTR_NORMAL);
	put(vp, GRID_W - 1, 0, '+', FCTL_ATTR_NORMAL);
	put(vp, 0, GRID_H - 1, '+', FCTL_ATTR_NORMAL);
	put(vp, GRID_W - 1, GRID_H - 1, '+', FCTL_ATTR_NORMAL);
	for (int x = 1; x < GRID_W - 1; x++) {
		put(vp, x, 0, '-', FCTL_ATTR_NORMAL);
		put(vp, x, GRID_H - 1, '-', FCTL_ATTR_NORMAL);
	}
	for (int y = 1; y < GRID_H - 1; y++) {
		put(vp, 0, y, '|', FCTL_ATTR_NORMAL);
		put(vp, GRID_W - 1, y, '|', FCTL_ATTR_NORMAL);
	}
}

void viewport_text(struct viewport *vp, int row, int col, const char *s,
		   enum fctl_attr attr)
{
	if (row < 0 || row >= FCTL_VIEW_H)
		return;
	int x = col + 1;
	int y = row + 1;
	for (int i = 0; s[i] && col + i < FCTL_VIEW_W; i++)
		put(vp, x + i, y, (unsigned char)s[i], attr);
}

void viewport_hline(struct viewport *vp, int row)
{
	if (row < 0 || row >= FCTL_VIEW_H)
		return;
	for (int i = 0; i < FCTL_VIEW_W; i++)
		put(vp, 1 + i, 1 + row, '-', FCTL_ATTR_NORMAL);
}

static void centered(struct viewport *vp, int gy, const char *s)
{
	char buf[GRID_W + 1];
	int n = snprintf(buf, sizeof buf, " %s ", s);
	if (n < 0)
		return;
	if (n > FCTL_VIEW_W)
		n = FCTL_VIEW_W;
	if ((size_t)n >= sizeof buf)
		n = (int)sizeof buf - 1;
	int start = (GRID_W - n) / 2;
	if (start < 1)
		start = 1;
	for (int i = 0; i < n && start + i < GRID_W; i++)
		put(vp, start + i, gy, (unsigned char)buf[i], FCTL_ATTR_NORMAL);
}

void viewport_title(struct viewport *vp, const char *title)
{
	centered(vp, 0, title);
}

void viewport_status(struct viewport *vp, const char *hint)
{
	centered(vp, GRID_H - 1, hint);
}

void viewport_present(struct viewport *vp)
{
	vp->s->present(vp->s);
}
