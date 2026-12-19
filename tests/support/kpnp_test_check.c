/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "kpnp_test_check.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void kpnp_test_check_init(kpnp_test_check *c)
{
	memset(c, 0, sizeof *c);
}

void kpnp_test_check_that(kpnp_test_check *c, bool ok, const char *file, int line, const char *fmt, ...)
{
	char what[256];
	va_list ap;

	c->checks++;
	if (ok || c->failed++ != 0u) {
		return;
	}
	va_start(ap, fmt);
	(void)vsnprintf(what, sizeof what, fmt, ap);
	va_end(ap);
	(void)snprintf(c->first, sizeof c->first, "%s:%d: %s", file, line, what);
}
