/*
 * viewport.h - the drawing seam shared by every screen.
 *
 * This is the direct analogue of the proto's Viewport class: a fixed 40x20
 * interior framed by a one-cell border, with helpers to write clipped text,
 * rules, and centered title/status bars. Screens call only these helpers, so
 * the choice of backend (ANSI / framebuffer) never leaks into screen code.
 */
#ifndef FCTL_VIEWPORT_H
#define FCTL_VIEWPORT_H

#include "surface.h"

#define FCTL_VIEW_W 40
#define FCTL_VIEW_H 20

struct viewport {
	struct fctl_surface *s; /* grid is (FCTL_VIEW_W+2) x (FCTL_VIEW_H+2) */
};

void viewport_init(struct viewport *vp, struct fctl_surface *s);

/* Clear the interior to blanks and redraw the border. */
void viewport_clear(struct viewport *vp);
/* Write s at interior cell (col, row), clipped to the right edge. */
void viewport_text(struct viewport *vp, int row, int col, const char *s,
		   enum fctl_attr attr);
/* Horizontal rule across the interior at the given row. */
void viewport_hline(struct viewport *vp, int row);
/* Centered title over the top border / status over the bottom border. */
void viewport_title(struct viewport *vp, const char *title);
void viewport_status(struct viewport *vp, const char *hint);
/* Flush to the device. */
void viewport_present(struct viewport *vp);

#endif /* FCTL_VIEWPORT_H */
