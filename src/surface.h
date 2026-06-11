/*
 * surface.h - the render abstraction.
 *
 * The UI core draws into a fixed grid of character cells (the proto's 40x20
 * viewport plus a one-cell border = 42x22). A surface turns those cells into
 * pixels (or terminal output). Screens never touch a backend directly; they
 * draw glyphs and the surface presents them.
 *
 * Two backends implement this interface:
 *   - ANSI terminal  (surface_ansi.c): raw-mode termios, SIGWINCH-safe.
 *   - Linux framebuffer (surface_fb.c): mmap /dev/fb0 at 32bpp, 8x16 font.
 */
#ifndef FCTL_SURFACE_H
#define FCTL_SURFACE_H

enum fctl_attr {
	FCTL_ATTR_NORMAL = 0,
	FCTL_ATTR_REVERSE = 1
};

struct fctl_surface {
	int w; /* width  in character cells */
	int h; /* height in character cells */

	/* Place a single glyph at cell (x, y) with the given attribute. */
	void (*putglyph)(struct fctl_surface *s, int x, int y,
			 unsigned char ch, enum fctl_attr attr);
	/* Fill a rectangle of cells with a glyph + attribute. */
	void (*fill)(struct fctl_surface *s, int x, int y, int w, int h,
		     unsigned char ch, enum fctl_attr attr);
	/* Flush the cell buffer to the output device. */
	void (*present)(struct fctl_surface *s);
	/* Release all backend resources. */
	void (*destroy)(struct fctl_surface *s);
};

/* Backend constructors. Return NULL on failure (after printing a message). */
struct fctl_surface *surface_ansi_create(int cols, int rows);
struct fctl_surface *surface_fb_create(int cols, int rows);

#endif /* FCTL_SURFACE_H */
