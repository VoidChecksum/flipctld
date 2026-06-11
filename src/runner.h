/*
 * runner.h - launch a utility and capture its output.
 *
 * Runs an argument vector directly with fork + execvp (never via a shell, so
 * there is no quoting or injection surface), merges the child's stdout and
 * stderr into one pipe, and reads it non-blocking into a fixed-size ring
 * buffer of text lines that feeds the output screen. The caller multiplexes
 * runner_fd() with the input source via poll(); runner_pump() drains whatever
 * is ready and reaps the child on EOF.
 */
#ifndef FCTL_RUNNER_H
#define FCTL_RUNNER_H

#include <stddef.h>

struct runner;

struct runner *runner_create(void);
void runner_free(struct runner *r);

/* fork + execvp(argv[0], argv). Returns 0 on a successful fork, -1 otherwise.
 * A failed exec inside the child surfaces as exit code 127. */
int runner_start(struct runner *r, char *const argv[]);

/* Pollable read end of the capture pipe, or -1 once the child has exited. */
int runner_fd(const struct runner *r);

/* Non-blocking: read available output into the ring, reap on EOF. */
void runner_pump(struct runner *r);

int runner_running(const struct runner *r);
int runner_returncode(const struct runner *r);
double runner_duration(const struct runner *r);

/* Lines currently held in the ring (capped), and total ever produced. */
size_t runner_nlines(const struct runner *r);
size_t runner_total(const struct runner *r);
const char *runner_line(const struct runner *r, size_t i);

/* SIGTERM the child if still running. */
void runner_cancel(struct runner *r);

#endif /* FCTL_RUNNER_H */
