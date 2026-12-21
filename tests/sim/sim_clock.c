/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The virtual clock of the simulator (sim_clock.h): a binary heap ordered by time and insertion order. */

#include "sim_clock.h"

#include <stdlib.h>

#define CLOCK_FIRST_CAP 64u

void sim_clock_init(sim_clock *c)
{
	c->heap = NULL;
	c->count = 0u;
	c->cap = 0u;
	c->order = 0u;
	c->now = 0u;
}

void sim_clock_free(sim_clock *c)
{
	free(c->heap);
	c->heap = NULL;
	c->count = 0u;
	c->cap = 0u;
}

static bool before(const sim_event *a, const sim_event *b)
{
	return a->at != b->at ? a->at < b->at : a->order < b->order;
}

static bool grow(sim_clock *c)
{
	size_t cap = c->cap == 0u ? CLOCK_FIRST_CAP : c->cap * 2u;
	sim_event *heap = realloc(c->heap, cap * sizeof *heap);

	if (heap == NULL) {
		return false;
	}
	c->heap = heap;
	c->cap = cap;
	return true;
}

static void swap_events(sim_event *a, sim_event *b)
{
	sim_event tmp = *a;

	*a = *b;
	*b = tmp;
}

static void sift_up(sim_clock *c, size_t i)
{
	while (i > 0u) {
		size_t parent = (i - 1u) / 2u;

		if (!before(&c->heap[i], &c->heap[parent])) {
			return;
		}
		swap_events(&c->heap[i], &c->heap[parent]);
		i = parent;
	}
}

static void sift_down(sim_clock *c, size_t i)
{
	for (;;) {
		size_t least = i;
		size_t left = 2u * i + 1u;
		size_t right = left + 1u;

		if (left < c->count && before(&c->heap[left], &c->heap[least])) {
			least = left;
		}
		if (right < c->count && before(&c->heap[right], &c->heap[least])) {
			least = right;
		}
		if (least == i) {
			return;
		}
		swap_events(&c->heap[i], &c->heap[least]);
		i = least;
	}
}

bool sim_clock_push(sim_clock *c, uint64_t at, sim_event_kind kind, uint32_t side, uint32_t arg)
{
	sim_event *e;

	if (c->count == c->cap && !grow(c)) {
		return false;
	}
	e = &c->heap[c->count];
	e->at = at < c->now ? c->now : at;
	e->order = c->order++;
	e->kind = kind;
	e->side = side;
	e->arg = arg;
	c->count++;
	sift_up(c, c->count - 1u);
	return true;
}

bool sim_clock_peek(const sim_clock *c, uint64_t *at)
{
	if (c->count == 0u) {
		return false;
	}
	*at = c->heap[0].at;
	return true;
}

bool sim_clock_pop(sim_clock *c, sim_event *out)
{
	if (c->count == 0u) {
		return false;
	}
	*out = c->heap[0];
	c->count--;
	c->heap[0] = c->heap[c->count];
	sift_down(c, 0u);
	c->now = out->at;
	return true;
}
