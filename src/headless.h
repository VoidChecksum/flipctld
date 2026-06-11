/*
 * headless.h - the TTY-free pipeline used by CI.
 *
 * Mirrors the proto's --headless: take an action plus k=v overrides, build the
 * argv exactly as the UI would, run it, and stream the captured output. No
 * surface, no input device, no terminal required.
 */
#ifndef FCTL_HEADLESS_H
#define FCTL_HEADLESS_H

#include "manifest.h"

struct kv {
	const char *key;
	const char *val;
};

/* Returns the child's exit code (0..255), or 2 on a usage error. With
 * dry_run set, prints the constructed argv and returns 0 without executing. */
int run_headless(const struct manifest *m, const char *action_name,
		 const struct kv *overrides, size_t n_overrides, int dry_run);

#endif /* FCTL_HEADLESS_H */
