#include "runner.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <time.h>
#include <sys/wait.h>

#define RING_CAP 1024

struct runner {
	pid_t pid;
	int fd;          /* read end of pipe, -1 when closed */
	int started;
	int exited;
	int status;      /* WIFEXITED/etc raw status */
	int returncode;  /* normalized exit code */
	struct timespec t_start, t_end;
	int end_valid;

	/* ring of lines */
	char *ring[RING_CAP];
	size_t start;    /* index of oldest line */
	size_t count;    /* lines currently held (<= RING_CAP) */
	size_t total;    /* total lines ever produced */

	/* pending partial line */
	char *pend;
	size_t pend_len, pend_cap;
};

struct runner *runner_create(void)
{
	struct runner *r = calloc(1, sizeof(*r));
	if (r) {
		r->fd = -1;
		r->returncode = 127;
	}
	return r;
}

static void push_line(struct runner *r, const char *s, size_t n)
{
	char *line = malloc(n + 1);
	if (!line)
		return;
	memcpy(line, s, n);
	line[n] = '\0';
	if (r->count < RING_CAP) {
		r->ring[(r->start + r->count) % RING_CAP] = line;
		r->count++;
	} else {
		free(r->ring[r->start]);
		r->ring[r->start] = line;
		r->start = (r->start + 1) % RING_CAP;
	}
	r->total++;
}

static void pend_push(struct runner *r, char c)
{
	if (r->pend_len + 1 > r->pend_cap) {
		size_t nc = r->pend_cap ? r->pend_cap * 2 : 128;
		char *nb = realloc(r->pend, nc);
		if (!nb)
			return;
		r->pend = nb;
		r->pend_cap = nc;
	}
	r->pend[r->pend_len++] = c;
}

static void flush_pending(struct runner *r)
{
	if (r->pend_len > 0) {
		push_line(r, r->pend, r->pend_len);
		r->pend_len = 0;
	}
}

int runner_start(struct runner *r, char *const argv[])
{
	int pipefd[2];
	if (pipe(pipefd) != 0)
		return -1;
	clock_gettime(CLOCK_MONOTONIC, &r->t_start);
	pid_t pid = fork();
	if (pid < 0) {
		close(pipefd[0]);
		close(pipefd[1]);
		return -1;
	}
	if (pid == 0) {
		/* child: stdout+stderr -> pipe write end */
		close(pipefd[0]);
		dup2(pipefd[1], STDOUT_FILENO);
		dup2(pipefd[1], STDERR_FILENO);
		if (pipefd[1] > STDERR_FILENO)
			close(pipefd[1]);
		execvp(argv[0], argv);
		_exit(127);
	}
	close(pipefd[1]);
	r->pid = pid;
	r->fd = pipefd[0];
	int fl = fcntl(r->fd, F_GETFL, 0);
	if (fl != -1)
		fcntl(r->fd, F_SETFL, fl | O_NONBLOCK);
	r->started = 1;
	return 0;
}

int runner_fd(const struct runner *r)
{
	return r->fd;
}

static void reap(struct runner *r)
{
	int status;
	pid_t w = waitpid(r->pid, &status, 0);
	if (w == r->pid) {
		r->status = status;
		if (WIFEXITED(status))
			r->returncode = WEXITSTATUS(status);
		else if (WIFSIGNALED(status))
			r->returncode = 128 + WTERMSIG(status);
		else
			r->returncode = 1;
	}
	r->exited = 1;
	clock_gettime(CLOCK_MONOTONIC, &r->t_end);
	r->end_valid = 1;
}

void runner_pump(struct runner *r)
{
	if (r->fd < 0)
		return;
	char buf[4096];
	for (;;) {
		ssize_t n = read(r->fd, buf, sizeof buf);
		if (n > 0) {
			for (ssize_t i = 0; i < n; i++) {
				char c = buf[i];
				if (c == '\n')
					flush_pending(r);
				else if (c != '\r')
					pend_push(r, c);
			}
			continue;
		}
		if (n == 0) {
			/* EOF: flush trailing partial, close, reap */
			flush_pending(r);
			close(r->fd);
			r->fd = -1;
			reap(r);
			return;
		}
		if (errno == EINTR)
			continue;
		/* EAGAIN: nothing more right now */
		return;
	}
}

int runner_running(const struct runner *r)
{
	return r->started && !r->exited;
}

int runner_returncode(const struct runner *r)
{
	return r->returncode;
}

double runner_duration(const struct runner *r)
{
	if (!r->started)
		return 0.0;
	struct timespec end;
	if (r->end_valid)
		end = r->t_end;
	else
		clock_gettime(CLOCK_MONOTONIC, &end);
	return (double)(end.tv_sec - r->t_start.tv_sec) +
	       (double)(end.tv_nsec - r->t_start.tv_nsec) / 1e9;
}

size_t runner_nlines(const struct runner *r)
{
	return r->count;
}

size_t runner_total(const struct runner *r)
{
	return r->total;
}

const char *runner_line(const struct runner *r, size_t i)
{
	if (i >= r->count)
		return "";
	return r->ring[(r->start + i) % RING_CAP];
}

void runner_cancel(struct runner *r)
{
	if (runner_running(r))
		kill(r->pid, SIGTERM);
}

void runner_free(struct runner *r)
{
	if (!r)
		return;
	if (r->fd >= 0)
		close(r->fd);
	if (runner_running(r)) {
		kill(r->pid, SIGTERM);
		waitpid(r->pid, NULL, 0);
	}
	for (size_t i = 0; i < r->count; i++)
		free(r->ring[(r->start + i) % RING_CAP]);
	free(r->pend);
	free(r);
}
