#include "surface.h"
#include "font8x16.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/fb.h>

/*
 * Linux framebuffer backend: mmap /dev/fb0 at 32 bits per pixel and blit the
 * embedded 8x16 VGA font. Each character cell is 8x16 px, so the 42x22 grid
 * occupies a 336x352 region centered in the panel. On a real device this is
 * the ~256x144 LCD path; on a dev box /dev/fb0 is whatever the console
 * framebuffer provides.
 *
 * This file always compiles. If /dev/fb0 is missing or not 32bpp, create()
 * prints a clear message and returns NULL so main() can exit nonzero without
 * crashing.
 */
#define CELL_W FCTL_FONT_W
#define CELL_H FCTL_FONT_H

struct fb_surface {
	struct fctl_surface base;
	unsigned char *cell;
	unsigned char *attr;
	int fd;
	unsigned char *mem;
	size_t memlen;
	uint32_t line_length;
	uint32_t xoff, yoff;     /* panning offset in pixels */
	int originx, originy;    /* top-left of the grid in the panel */
	int xres, yres;
};

static void put_at(struct fb_surface *f, int x, int y, unsigned char ch,
		   enum fctl_attr at)
{
	if (x < 0 || y < 0 || x >= f->base.w || y >= f->base.h)
		return;
	size_t idx = (size_t)y * (size_t)f->base.w + (size_t)x;
	f->cell[idx] = ch;
	f->attr[idx] = (unsigned char)at;
}

static void fb_putglyph(struct fctl_surface *s, int x, int y, unsigned char ch,
			enum fctl_attr attr)
{
	put_at((struct fb_surface *)s, x, y, ch, attr);
}

static void fb_fill(struct fctl_surface *s, int x, int y, int w, int h,
		    unsigned char ch, enum fctl_attr attr)
{
	struct fb_surface *f = (struct fb_surface *)s;
	for (int yy = y; yy < y + h; yy++)
		for (int xx = x; xx < x + w; xx++)
			put_at(f, xx, yy, ch, attr);
}

static inline void set_px(struct fb_surface *f, int px, int py, uint32_t color)
{
	int rx = px + (int)f->xoff;
	int ry = py + (int)f->yoff;
	if (rx < 0 || ry < 0 || px >= f->xres || py >= f->yres)
		return;
	size_t off = (size_t)ry * f->line_length + (size_t)rx * 4u;
	if (off + 4u > f->memlen)
		return;
	*(uint32_t *)(f->mem + off) = color;
}

static void fb_present(struct fctl_surface *s)
{
	struct fb_surface *f = (struct fb_surface *)s;
	const uint32_t white = 0x00FFFFFFu;
	const uint32_t black = 0x00000000u;
	for (int cy = 0; cy < s->h; cy++) {
		for (int cx = 0; cx < s->w; cx++) {
			size_t idx = (size_t)cy * (size_t)s->w + (size_t)cx;
			const unsigned char *g = FCTL_FONT_GLYPH(f->cell[idx]);
			uint32_t fg = white, bg = black;
			if (f->attr[idx]) {
				fg = black;
				bg = white;
			}
			int bx = f->originx + cx * CELL_W;
			int by = f->originy + cy * CELL_H;
			for (int row = 0; row < CELL_H; row++) {
				unsigned char bits = g[row];
				for (int col = 0; col < CELL_W; col++) {
					uint32_t c = (bits & (0x80u >> col))
							     ? fg : bg;
					set_px(f, bx + col, by + row, c);
				}
			}
		}
	}
}

static void fb_destroy(struct fctl_surface *s)
{
	struct fb_surface *f = (struct fb_surface *)s;
	if (f->mem && f->mem != MAP_FAILED)
		munmap(f->mem, f->memlen);
	if (f->fd >= 0)
		close(f->fd);
	free(f->cell);
	free(f->attr);
	free(f);
}

struct fctl_surface *surface_fb_create(int cols, int rows)
{
	const char *dev = "/dev/fb0";
	int fd = open(dev, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		fprintf(stderr,
			"flipctld: framebuffer backend needs %s: %s\n",
			dev, strerror(errno));
		return NULL;
	}
	struct fb_var_screeninfo vinfo;
	struct fb_fix_screeninfo finfo;
	if (ioctl(fd, FBIOGET_VSCREENINFO, &vinfo) != 0 ||
	    ioctl(fd, FBIOGET_FSCREENINFO, &finfo) != 0) {
		fprintf(stderr, "flipctld: cannot query %s: %s\n", dev,
			strerror(errno));
		close(fd);
		return NULL;
	}
	if (vinfo.bits_per_pixel != 32) {
		fprintf(stderr,
			"flipctld: %s is %u bpp; this backend needs 32 bpp\n",
			dev, vinfo.bits_per_pixel);
		close(fd);
		return NULL;
	}
	size_t memlen = finfo.smem_len;
	unsigned char *mem = mmap(NULL, memlen, PROT_READ | PROT_WRITE,
				  MAP_SHARED, fd, 0);
	if (mem == MAP_FAILED) {
		fprintf(stderr, "flipctld: mmap %s failed: %s\n", dev,
			strerror(errno));
		close(fd);
		return NULL;
	}
	struct fb_surface *f = calloc(1, sizeof(*f));
	if (!f) {
		munmap(mem, memlen);
		close(fd);
		return NULL;
	}
	f->base.w = cols;
	f->base.h = rows;
	f->base.putglyph = fb_putglyph;
	f->base.fill = fb_fill;
	f->base.present = fb_present;
	f->base.destroy = fb_destroy;
	f->fd = fd;
	f->mem = mem;
	f->memlen = memlen;
	f->line_length = finfo.line_length;
	f->xoff = vinfo.xoffset;
	f->yoff = vinfo.yoffset;
	f->xres = (int)vinfo.xres;
	f->yres = (int)vinfo.yres;
	f->originx = ((int)vinfo.xres - cols * CELL_W) / 2;
	f->originy = ((int)vinfo.yres - rows * CELL_H) / 2;
	if (f->originx < 0)
		f->originx = 0;
	if (f->originy < 0)
		f->originy = 0;
	size_t cells = (size_t)cols * (size_t)rows;
	f->cell = malloc(cells);
	f->attr = malloc(cells);
	if (!f->cell || !f->attr) {
		fb_destroy(&f->base);
		return NULL;
	}
	memset(f->cell, ' ', cells);
	memset(f->attr, 0, cells);
	return &f->base;
}
