/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.server_held: an event that holds stored bytes which are not a record (white-box: the server's event ring and
   store, through kpnp_srv_bytes_in), on a real server with a client played by hand (server_harness.h): given with
   its body as the event's span, in the order it was queued; its bytes popped when the event is taken, so that the
   store's use is what it was before; kept across kpnp_server_level_begin, which drops the events of a record of the
   level before; given at the first size of the event as at the struct's own; and, when the body does not fit the
   store, no event, the loss counted on the connection. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "endpoint/kpnp_server_impl.h"
#include "server_harness.h"

static sh g;
static sh_client g_a;

#define SEV_FIRST ((uint32_t)offsetof(kpnp_server_event, acked))

/* A server with one connection that has given its CONNECTED event, and a level begun with its minimum classes. */
static void start(void)
{
	sh_config(&g, 2u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_classes_min(&g) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &g_a, 1u, 4001u) == KPNP_OK);
	TEST_CHECK(g.s->ring.n == 0u && g.s->store.live == 0u);
}

static void finish(void)
{
	TEST_CHECK(sh_destroy(&g));
}

/* An EXT_MESSAGE event of the connection with body, offset and place set; NULL when the store could not take it. */
static kpnp_srv_event *push(const void *body, size_t n, uint32_t offset, uint32_t place)
{
	kpnp_srv_slot *x = kpnp_srv_lookup(g.s, g_a.cid);
	kpnp_srv_event *e;

	TEST_ASSERT(x != NULL);
	e = kpnp_srv_bytes_in(g.s, x, KPNP_SEV_EXT_MESSAGE, kpnp_span_of(body, n));
	if (e != NULL) {
		e->ev.u.ext_message.offset = offset;
		e->ev.u.ext_message.place = place;
	}
	return e;
}

/* The next event at size into g.ev, which is zeroed first. */
static kpnp_result next_at(uint32_t size)
{
	memset(&g.ev, 0, sizeof g.ev);
	g.ev.size = size;
	return kpnp_server_next_event(g.s, &g.ev);
}

static bool body_is(const kpnp_server_event *ev, const char *want)
{
	size_t n = strlen(want);

	return ev->u.ext_message.body.n == n && (n == 0u || memcmp(ev->u.ext_message.body.p, want, n) == 0);
}

/* 4.7: the event is given with its body as its span, its own members as set, and then no event waits; its bytes are
   gone from the store at that call, so the store holds what it held before. */
static void given_with_its_body(void)
{
	start();
	TEST_ASSERT(push("hello", 5u, 3u, KPNP_EXT_STREAM0) != NULL);
	TEST_CHECK(g.s->store.live == 1u && g.s->ring.n == 1u);
	TEST_ASSERT(next_at((uint32_t)sizeof g.ev) == KPNP_OK);
	TEST_CHECK(g.ev.kind == KPNP_SEV_EXT_MESSAGE && kpnp_conn_id_eq(g.ev.conn, g_a.cid));
	TEST_CHECK(body_is(&g.ev, "hello"));
	TEST_CHECK(g.ev.u.ext_message.offset == 3u && g.ev.u.ext_message.place == KPNP_EXT_STREAM0);
	TEST_CHECK(g.s->store.live == 0u && g.s->ring.n == 0u);
	TEST_CHECK(next_at((uint32_t)sizeof g.ev) == KPNP_EMPTY);
	finish();
}

/* An empty body is an event with an empty span. */
static void empty_body(void)
{
	start();
	TEST_ASSERT(push(NULL, 0u, 0u, KPNP_EXT_DIRECT) != NULL);
	TEST_ASSERT(next_at((uint32_t)sizeof g.ev) == KPNP_OK);
	TEST_CHECK(g.ev.kind == KPNP_SEV_EXT_MESSAGE && body_is(&g.ev, ""));
	TEST_CHECK(g.s->store.live == 0u);
	finish();
}

/* Events given in the order they were queued, each with its own body, and the store whole again after the last. */
static void in_order(void)
{
	start();
	TEST_ASSERT(push("one", 3u, 1u, KPNP_EXT_DIRECT) != NULL);
	TEST_ASSERT(push("second", 6u, 2u, KPNP_EXT_STREAM0) != NULL);
	TEST_ASSERT(push("3", 1u, 3u, KPNP_EXT_DIRECT) != NULL);
	TEST_CHECK(g.s->store.live == 3u);
	TEST_ASSERT(next_at((uint32_t)sizeof g.ev) == KPNP_OK);
	TEST_CHECK(body_is(&g.ev, "one") && g.ev.u.ext_message.offset == 1u);
	TEST_ASSERT(next_at((uint32_t)sizeof g.ev) == KPNP_OK);
	TEST_CHECK(body_is(&g.ev, "second") && g.ev.u.ext_message.offset == 2u);
	TEST_ASSERT(next_at((uint32_t)sizeof g.ev) == KPNP_OK);
	TEST_CHECK(body_is(&g.ev, "3") && g.ev.u.ext_message.offset == 3u);
	TEST_CHECK(g.s->store.live == 0u && g.s->ring.n == 0u);
	finish();
}

/* The event of a record, as the session's sink gives it, for the connection's current level. */
static void push_record(uint8_t tag)
{
	kpnp_srv_slot *x = kpnp_srv_lookup(g.s, g_a.cid);
	kpnp_session_event v;
	uint8_t rec[2];

	TEST_ASSERT(x != NULL);
	rec[0] = tag;
	rec[1] = 0u;
	x->level_gen = g.s->level_gen; /* the connection was sent no level: the record belongs to the current one */
	memset(&v, 0, sizeof v);
	v.kind = KPNP_SESEV_INPUT;
	v.record = kpnp_span_of(rec, sizeof rec);
	kpnp_srv_record_in(g.s, x, &v);
}

/* A new level drops the events of a record of the level before, counting each on its connection, and leaves the
   event of stored bytes between two of them, which is then given as it was; the dropped records' bytes give
   themselves back in ring order around it. */
static void kept_across_a_level(void)
{
	kpnp_conn_stats st;
	uint64_t before;

	start();
	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	TEST_ASSERT(kpnp_server_conn_stats(g.s, g_a.cid, &st) == KPNP_OK);
	before = st.events_dropped;
	push_record(1u);
	TEST_ASSERT(push("kept", 4u, 5u, KPNP_EXT_STREAM0) != NULL);
	push_record(2u);
	TEST_CHECK(g.s->store.live == 3u && g.s->ring.n == 3u);
	TEST_ASSERT(sh_level(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_CHECK(g.s->store.live == 3u && g.s->ring.n == 3u); /* dropped entries stay until they are stepped over */
	TEST_ASSERT(next_at((uint32_t)sizeof g.ev) == KPNP_OK);
	TEST_CHECK(g.ev.kind == KPNP_SEV_EXT_MESSAGE && body_is(&g.ev, "kept") && g.ev.u.ext_message.offset == 5u);
	TEST_CHECK(next_at((uint32_t)sizeof g.ev) == KPNP_EMPTY);
	TEST_CHECK(g.s->store.live == 0u && g.s->ring.n == 0u);
	TEST_ASSERT(kpnp_server_conn_stats(g.s, g_a.cid, &st) == KPNP_OK);
	TEST_CHECK(st.events_dropped == before + 2u);
	finish();
}

/* The members of u are inside API v1's size: a caller of the first size is given the body and the members too. */
static void first_size(void)
{
	start();
	TEST_ASSERT(push("short", 5u, 9u, KPNP_EXT_DIRECT) != NULL);
	TEST_ASSERT(next_at(SEV_FIRST) == KPNP_OK);
	TEST_CHECK(g.ev.kind == KPNP_SEV_EXT_MESSAGE && body_is(&g.ev, "short"));
	TEST_CHECK(g.ev.u.ext_message.offset == 9u && g.ev.u.ext_message.place == KPNP_EXT_DIRECT);
	finish();
}

/* A body the store cannot take (longer than the largest event) gives no event and counts a loss on the connection;
   nothing else in the ring or the store changes, and a body that fits is taken after it. */
static void dropped_when_it_does_not_fit(void)
{
	static uint8_t big[65536u + 1u];
	kpnp_conn_stats st;
	uint64_t before;

	start();
	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	TEST_ASSERT(kpnp_server_conn_stats(g.s, g_a.cid, &st) == KPNP_OK);
	before = st.events_dropped;
	TEST_ASSERT(g.s->store.largest < sizeof big);
	TEST_CHECK(push(big, g.s->store.largest + 1u, 0u, KPNP_EXT_STREAM0) == NULL);
	TEST_CHECK(g.s->ring.n == 0u && g.s->store.live == 0u);
	TEST_ASSERT(kpnp_server_conn_stats(g.s, g_a.cid, &st) == KPNP_OK);
	TEST_CHECK(st.events_dropped == before + 1u);
	TEST_CHECK(push(big, g.s->store.largest, 0u, KPNP_EXT_STREAM0) != NULL);
	TEST_ASSERT(next_at((uint32_t)sizeof g.ev) == KPNP_OK);
	TEST_CHECK(g.ev.u.ext_message.body.n == g.s->store.largest);
	finish();
}

TEST_LIST = {
	{"given_with_its_body", given_with_its_body},
	{"empty_body", empty_body},
	{"in_order", in_order},
	{"kept_across_a_level", kept_across_a_level},
	{"first_size", first_size},
	{"dropped_when_it_does_not_fit", dropped_when_it_does_not_fit},
	{NULL, NULL}
};
