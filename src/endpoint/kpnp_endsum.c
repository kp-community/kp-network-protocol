/* SPDX-License-Identifier: GPL-2.0-or-later */
/* What both endpoints give of one connection besides its events (kpnp_endpump.h, kpnp/diag.h): the statistics a
   pull gives, the diagnostic events taken from delivery's queue, how the end reads publicly, and the summary that
   the ending event points to, frozen when that event is queued. */

#include <string.h>

#include "base/kpnp_diag.h"
#include "endpoint/kpnp_endpump.h"

/* The counts of a connection that never opened: none, or the one pending time-out that ended it. A client ended
   before its answer has nothing counted (its five seconds run from the answer, when it has a delivery). */
static const uint64_t counts_zero[KPNP_DIAG_LAST + 1u] = {0u};
static const uint64_t counts_pending[KPNP_DIAG_LAST + 1u] = {[KPNP_DIAG_PENDING_TIMEOUT] = 1u};

/* ---- statistics ---- */

/* The live statistics at the library's own size: delivery's, the session's overlay, opened as given. */
static void live(const kpnp_endconn *c, kpnp_time_us opened, kpnp_conn_stats *src)
{
	kpnp_time_us latest;

	memset(src, 0, sizeof *src);
	src->size = (uint32_t)sizeof *src;
	(void)kpnp_delivery_stats(c->d, src); /* the library's own size: never refused */
	kpnp_session_fill_stats(c->sess, src);
	latest = kpnp_time_of(src->opened.v + src->age.v); /* delivery's latest now */
	src->opened = opened;
	src->age = kpnp_time_since(latest, opened);
}

kpnp_result kpnp_endpump_stats(const kpnp_endconn *c, kpnp_time_us opened, kpnp_conn_stats *out)
{
	kpnp_conn_stats src;

	live(c, opened, &src);
	return kpnp_stats_fill(out, &src, sizeof src, sizeof src);
}

kpnp_result kpnp_endpump_stats_none(kpnp_time_us opened, kpnp_time_us now, kpnp_conn_stats *out)
{
	kpnp_conn_stats src;

	memset(&src, 0, sizeof src);
	src.size = (uint32_t)sizeof src;
	src.opened = opened;
	src.age = kpnp_time_since(now, opened);
	return kpnp_stats_fill(out, &src, sizeof src, sizeof src);
}

kpnp_result kpnp_endpump_stats_frozen(const kpnp_endsum *s, kpnp_conn_stats *out)
{
	return kpnp_stats_fill(out, &s->stats, sizeof s->stats, sizeof s->stats);
}

/* ---- diagnostics ---- */

/* A code that ends the connection: a protocol error found here, or a giving up. */
static bool ends(uint32_t diag)
{
	const kpnp_diag_info *i = kpnp_diag_info_of(diag);

	return i != NULL && (i->kind == KPNP_DIAGK_PROTOCOL || i->kind == KPNP_DIAGK_ENDED);
}

/* A code only the endpoint finds, which delivery never counted: a client's five seconds, this side's own fault.
   (The pending time-out has no delivery: its counts are counts_pending.) */
static bool endpoint_found(uint32_t diag)
{
	return diag == KPNP_DIAG_CONNECT_TIMEOUT || diag == KPNP_DIAG_OWN_FAULT;
}

/* Delivery's diagnostic as the event gives it; the text is the table's, which lives as long as the library. */
static void event_of(const kpnp_delivery_diag *g, kpnp_ev_diag *out)
{
	const kpnp_diag_info *i = kpnp_diag_info_of(g->diag);

	memset(out, 0, sizeof *out);
	out->diag = g->diag;
	out->code = g->code;
	out->msg_type = g->msg_type;
	out->has_msg_type = g->has_msg_type;
	out->text = i != NULL ? i->text : kpnp_span_of(NULL, 0u);
}

/* The ending one is kept for the summary (the first, should there be two); false for it. */
static bool keep_ending(kpnp_endconn *c, const kpnp_ev_diag *ev)
{
	if (!ends(ev->diag)) {
		return false;
	}
	if (c->ending.diag == 0u) {
		c->ending = *ev;
	}
	return true;
}

void kpnp_endpump_diags(kpnp_endconn *c, const kpnp_endring *ring, kpnp_endpump_diag_sink f, void *o)
{
	kpnp_delivery_diag g;
	kpnp_ev_diag ev;

	/* kpnp/diag.h: one that finds no room waits in delivery's queue, in order, for a later call */
	while (kpnp_endring_room(ring) >= 1u && kpnp_delivery_next_diag(c->d, &g) == KPNP_OK) {
		event_of(&g, &ev);
		if (!keep_ending(c, &ev)) {
			f(o, &ev);
		}
	}
}

void kpnp_endpump_end_of(const kpnp_endconn *c, const kpnp_delivery_end_info *e, kpnp_endclose *out)
{
	out->cause = c->faulted ? (uint32_t)KPNP_CAUSE_FAULT : (uint32_t)e->cause;
	out->reason = e->reason;
	out->text = e->text;
	out->diag = c->faulted ? (uint32_t)KPNP_DIAG_OWN_FAULT : e->diag;
	out->when = e->when;
}

/* ---- the summary ---- */

/* The members every summary has, counts the array it points to. */
static void summary(const kpnp_endinfo *i, const uint64_t *counts, kpnp_endsum *out)
{
	out->sum.size = (uint32_t)sizeof out->sum;
	out->sum.closed = i->closed;
	out->sum.stats = &out->stats;
	out->sum.peer = i->peer;
	out->sum.diag_counts = counts;
	out->sum.diag_code_count = (size_t)KPNP_DIAG_LAST + 1u;
	out->sum.version = i->version;
	out->sum.close_diag = i->close_diag;
}

/* The ending diagnostic event of code diag (0: none): the table's text, and the result and message type delivery
   gave it, or for this side's own fault the result the library could not get past. c is NULL for a connection
   that never opened. */
static void end_event(const kpnp_endconn *c, uint32_t diag, kpnp_endsum *out)
{
	const kpnp_diag_info *i = kpnp_diag_info_of(diag);

	if (i == NULL) {
		return;
	}
	out->end.diag = diag;
	out->end.text = i->text;
	out->end.code = i->code;
	if (c != NULL && c->ending.diag == diag) {
		out->end.code = c->ending.code;
		out->end.msg_type = c->ending.msg_type;
		out->end.has_msg_type = c->ending.has_msg_type;
	} else if (c != NULL && diag == KPNP_DIAG_OWN_FAULT) {
		out->end.code = c->fault_code;
	}
	out->end_due = true;
}

void kpnp_endpump_freeze(kpnp_endconn *c, const kpnp_endinfo *i, kpnp_endsum *out)
{
	kpnp_delivery_diag g;
	kpnp_ev_diag ev;
	kpnp_ev_hello h;
	size_t n = 0u;
	const uint64_t *counts = kpnp_delivery_diag_counts(c->d, &n);

	while (kpnp_delivery_next_diag(c->d, &g) == KPNP_OK) {
		event_of(&g, &ev);
		(void)keep_ending(c, &ev); /* the others are dropped at the end; their counts stay */
	}
	memset(out, 0, sizeof *out);
	live(c, i->opened, &out->stats);
	memset(c->diag_counts, 0, ((size_t)KPNP_DIAG_LAST + 1u) * sizeof c->diag_counts[0]);
	if (counts != NULL && n != 0u) {
		n = n < (size_t)KPNP_DIAG_LAST + 1u ? n : (size_t)KPNP_DIAG_LAST + 1u;
		memcpy(c->diag_counts, counts, n * sizeof counts[0]);
	}
	if (endpoint_found(i->close_diag)) {
		c->diag_counts[i->close_diag]++;
		out->stats.diagnostics++;
	}
	summary(i, c->diag_counts, out);
	kpnp_endpump_hello(c, &h); /* the CONNECTED event's storage, filled again with the same values */
	out->sum.ext = h.ext;
	out->sum.ext_count = h.ext_count;
	out->sum.software = h.software;
	end_event(c, i->close_diag, out);
}

void kpnp_endpump_freeze_none(const kpnp_endinfo *i, kpnp_endsum *out)
{
	bool timed_out = i->close_diag == KPNP_DIAG_PENDING_TIMEOUT;

	memset(out, 0, sizeof *out);
	out->stats.size = (uint32_t)sizeof out->stats;
	out->stats.opened = i->opened;
	out->stats.age = kpnp_time_since(i->closed, i->opened);
	out->stats.diagnostics = timed_out ? 1u : 0u;
	summary(i, timed_out ? counts_pending : counts_zero, out);
	out->sum.close_diag = timed_out ? i->close_diag : 0u;
	out->sum.software = kpnp_span_of(NULL, 0u);
	end_event(NULL, out->sum.close_diag, out);
}

bool kpnp_endpump_end_diag(kpnp_endsum *s, kpnp_ev_diag *out)
{
	if (!s->end_due) {
		return false;
	}
	*out = s->end;
	s->end_due = false;
	return true;
}
