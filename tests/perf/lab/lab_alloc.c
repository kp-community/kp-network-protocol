/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A counting allocator over malloc and free (lab_alloc.h). */

#include "lab_alloc.h"

#include <string.h>

#include "kpnp_malloc_alloc.h"

/* The plain adapter every lab_alloc calls: stateless, so one value serves them all. */
static kpnp_allocator g_plain;

static void *la_allocate(void *ctx, size_t bytes, size_t align)
{
	lab_alloc *a = ctx;
	void *p = g_plain.allocate(g_plain.ctx, bytes, align);

	a->calls++;
	if (p == NULL) {
		a->failed++;
		return NULL;
	}
	a->live_bytes += bytes;
	if (a->live_bytes > a->peak_bytes) {
		a->peak_bytes = a->live_bytes;
	}
	return p;
}

static void la_release(void *ctx, void *p, size_t bytes)
{
	lab_alloc *a = ctx;

	g_plain.release(g_plain.ctx, p, bytes);
	a->releases++;
	a->live_bytes -= bytes <= a->live_bytes ? bytes : a->live_bytes;
}

void lab_alloc_init(lab_alloc *a)
{
	kpnp_malloc_alloc_init(&g_plain);
	memset(a, 0, sizeof *a);
	a->port.size = (uint32_t)sizeof a->port;
	a->port.ctx = a;
	a->port.allocate = la_allocate;
	a->port.release = la_release;
}

void lab_alloc_mark(lab_alloc *a)
{
	a->calls_at_mark = a->calls;
}

uint64_t lab_alloc_since_mark(const lab_alloc *a)
{
	return a->calls - a->calls_at_mark;
}
