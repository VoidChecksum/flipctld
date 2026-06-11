/*
 * input.h - the button-input abstraction.
 *
 * Both input sources reduce to the same five-event D-pad model the proto
 * uses (the device's physical buttons map onto it directly). Text entry adds
 * an EV_CHAR carrying a printable byte; it is only produced by the terminal
 * source, since the device enters text through an on-screen keyboard.
 *
 * Two sources implement this interface:
 *   - terminal keys (input_term.c): arrows + Enter + Backspace, raw stdin.
 *   - kernel input layer (input_evdev.c): /dev/input/eventN, EV_KEY presses.
 */
#ifndef FCTL_INPUT_H
#define FCTL_INPUT_H

enum nav_event {
	EV_NONE = 0,
	EV_UP,
	EV_DOWN,
	EV_LEFT,   /* back / erase */
	EV_RIGHT,  /* open / change */
	EV_OK,     /* confirm / run */
	EV_QUIT,
	EV_CHAR    /* printable byte for text entry; ch is valid */
};

struct nav_input {
	enum nav_event type;
	int ch;
};

struct fctl_input {
	int fd; /* pollable file descriptor */
	/* Pop the next event. Returns 1 if one was produced (in *out), 0 if no
	 * event is currently available (buffer drained / would block). */
	int (*read_event)(struct fctl_input *in, struct nav_input *out);
	void (*destroy)(struct fctl_input *in);
};

/* Constructors. The terminal source puts fd 0 into raw mode and restores it
 * on destroy. The evdev source opens the given device node. Return NULL on
 * failure after printing a message. */
struct fctl_input *input_term_create(void);
struct fctl_input *input_evdev_create(const char *path);

#endif /* FCTL_INPUT_H */
