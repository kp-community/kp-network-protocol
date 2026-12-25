/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A client's side of the endpoint simulator (esim_world.h): its engine's events, polls and pulls, the answer to
   its connect request, its datagrams, and the connect request with the word. */

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "conn/kpnp_delivery_impl.h"
#include "endpoint/kpnp_client_impl.h"
#include "esim_lab.h"
#include "esim_repl.h"
#include "esim_world.h"

static void client_ext_base(esim_peer *p, const kpnp_ev_hello *h)
{
	size_t i;

	p->res.c_ext = h->ext_count;
	for (i = 0u; i < h->ext_count; i++) {
		const kpnp_ext_info *e = kpnp_strided_at(h->ext, i);

		if (e->base != 0u) {
			p->res.c_ext_block++;
			if (p->res.c_ext_base == 0u) {
				p->res.c_ext_base = e->base;
			}
		}
	}
}

static void client_closed(esim_world *w, esim_peer *p, const kpnp_client_event *ev)
{
	const kpnp_ev_closed *c = &ev->u.closed;

	p->res.c_closed++;
	p->res.c_cause = c->cause;
	p->res.c_reason = c->reason.v;
	p->res.c_close_diag = c->summary != NULL ? c->summary->close_diag : 0u;
	p->res.c_end_at = w->now;
	if (p->res.c_close_diag != 0u &&
		(p->c_last_kind != KPNP_CEV_DIAGNOSTIC || p->c_last_diag != p->res.c_close_diag)) {
		esim_breach(w, "%s: close_diag %" PRIu64 " without its DIAGNOSTIC event just before CLOSED", p->cfg->name,
			p->res.c_close_diag);
	}
	esim_line(w, "%s ev CLOSED cause=%u reason=%" PRIu64 " close_diag=%" PRIu64, p->cfg->name, c->cause, c->reason.v,
		p->res.c_close_diag);
	esim_check_summary(w, 'c', p, c->summary, p->has_c_pull ? &p->c_pull : NULL);
	if (c->summary != NULL && c->summary->stats != NULL) {
		p->res.c_sum = *c->summary->stats;
	}
	p->over = true;
	p->live = false;
	if (w->now < p->ended_at) {
		p->ended_at = w->now;
	}
}

static void client_event_kind(esim_world *w, esim_peer *p, const kpnp_client_event *ev)
{
	switch (ev->kind) {
	case KPNP_CEV_CONNECTED:
		p->res.c_connected++;
		client_ext_base(p, &ev->u.connected);
		esim_check_client_ext(w, p, &ev->u.connected);
		esim_line(w, "%s ev CONNECTED ext=%zu", p->cfg->name, ev->u.connected.ext_count);
		return;
	case KPNP_CEV_CLOSED:
		client_closed(w, p, ev);
		return;
	case KPNP_CEV_LEVEL:
		p->res.c_level++;
		esim_line(w, "%s ev LEVEL serial=%" PRIu64, p->cfg->name, ev->u.level.serial.v);
		return;
	case KPNP_CEV_CLASS:
		p->res.c_class++;
		p->res.c_bound += ev->u.cls.bound;
		esim_line(w, "%s ev CLASS %u bound=%u", p->cfg->name, ev->u.cls.id.v, ev->u.cls.bound);
		return;
	case KPNP_CEV_READY:
		p->res.c_ready++;
		esim_line(w, "%s ev READY serial=%" PRIu64, p->cfg->name, ev->u.ready.serial.v);
		if (kpnp_client_enter(p->c, ev->u.ready.serial) == KPNP_OK) {
			p->sent.enter++;
			p->sent.last = w->now;
		}
		return;
	case KPNP_CEV_GAME_BYTES:
		return; /* the world's units: counted by the lab, with no line for each */
	default:
		p->res.c_param += ev->kind == KPNP_CEV_PARAM ? 1u : 0u;
		p->res.c_diag += ev->kind == KPNP_CEV_DIAGNOSTIC ? 1u : 0u;
		esim_line(w, "%s ev %u", p->cfg->name, ev->kind);
		return;
	}
}

/* The time since the client's SNAPSHOT event before (the longest such gap, c_gap_max). */
static void client_snap_gap(const esim_world *w, esim_peer *p, const kpnp_client_event *ev)
{
	if (ev->kind != KPNP_CEV_SNAPSHOT) {
		return;
	}
	if (p->res.c_snap_at != 0u && w->now - p->res.c_snap_at > p->res.c_gap_max) {
		p->res.c_gap_max = w->now - p->res.c_snap_at;
	}
	p->res.c_snap_at = w->now;
}

void esim_client_event(esim_world *w, esim_peer *p, const kpnp_client_event *ev)
{
	w->events++;
	client_snap_gap(w, p, ev);
	esim_lab_client_event(w, p->index, ev);
	client_event_kind(w, p, ev);
	esim_repl_client_event(w, p, ev);
	p->c_last_kind = ev->kind;
	p->c_last_diag = ev->kind == KPNP_CEV_DIAGNOSTIC ? ev->u.diagnostic.diag : 0u;
}

bool esim_client_events(esim_world *w, esim_peer *p)
{
	uint32_t k = 0u;
	kpnp_client_event ev;
	kpnp_result er;

	if (w->now < p->take_at) {
		p->drained = false;
		return false;
	}
	p->take_at = w->now + p->cfg->frame;
	while (!p->over && (p->cfg->take == 0u || k < p->cfg->take)) {
		memset(&ev, 0, sizeof ev);
		ev.size = (uint32_t)sizeof ev;
		ESIM_TIMED(w, ESIM_PH_C_EVENTS, p->index, er = kpnp_client_next_event(p->c, &ev));
		if (er != KPNP_OK) {
			p->drained = true;
			return k != 0u;
		}
		esim_client_event(w, p, &ev);
		k++;
	}
	p->drained = p->over;
	return true;
}

static bool client_poll_one(esim_world *w, esim_peer *p)
{
	kpnp_outgoing out;
	kpnp_result r;

	memset(&out, 0, sizeof out);
	out.size = (uint32_t)sizeof out;
	out.buf = kpnp_mspan_of(w->dg, sizeof w->dg);
	ESIM_TIMED(w, ESIM_PH_C_POLL, p->index, r = kpnp_client_poll(p->c, kpnp_time_of(w->now), &out));
	if (r != KPNP_OK) {
		if (r != KPNP_EMPTY) {
			esim_breach(w, "%s: client poll gave %d", p->cfg->name, (int)r);
		}
		return false;
	}
	if (!p->live) {
		esim_breach(w, "%s: the client sent a datagram before its answer", p->cfg->name);
	}
	if (p->c_got_close) {
		esim_breach(w, "%s: the client sent after it received the server's CLOSE", p->cfg->name);
	}
	esim_send(w, p, 0u, w->dg, out.len);
	return true;
}

bool esim_client_polls(esim_world *w, esim_peer *p, bool count)
{
	bool any = false;
	uint32_t k;

	if (p->c == NULL || !p->asked || p->over || p->crashed) {
		return false;
	}
	for (k = 0u; k < ESIM_POLLS_MAX && client_poll_one(w, p); k++) {
		any = true;
	}
	if (count) {
		w->c_polled++;
		w->c_polled_empty += any ? 0u : 1u;
	}
	return any;
}

void esim_client_pull(esim_peer *p)
{
	kpnp_conn_stats st;

	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	if (p->live && !p->over && kpnp_client_conn_stats(p->c, &st) == KPNP_OK) {
		p->c_pull = st;
		p->has_c_pull = true;
	}
}

/* A connectionless packet the client's engine received: the server's answer. */
void esim_client_answer(esim_world *w, esim_peer *p, const uint8_t *b, size_t n)
{
	char text[ESIM_REQ_BYTES];
	kpnp_answer_in in;
	kpnp_answer_out out;
	kpnp_result r;
	size_t len = n - 4u < sizeof text ? n - 4u : sizeof text - 1u;
	bool print;

	if (p->over || p->crashed) {
		return;
	}
	memcpy(text, b + 4, len);
	text[len] = '\0';
	print = len >= 6u && memcmp(text, "print\n", 6u) == 0;
	memset(&in, 0, sizeof in);
	in.size = (uint32_t)sizeof in;
	in.kind = print ? KPNP_AIN_PRINT : KPNP_AIN_CLIENT_CONNECT;
	in.line = print ? text + 6 : text;
	memset(&out, 0, sizeof out);
	out.size = (uint32_t)sizeof out;
	r = kpnp_client_answer(p->c, &in, kpnp_time_of(w->now), &out);
	esim_line(w, "%s answer r=%d aout=%u", p->cfg->name, (int)r, out.kind);
	if (r != KPNP_OK || out.kind == KPNP_AOUT_IGNORED) {
		return;
	}
	p->res.c_aout = out.kind;
	p->answered = true;
	if (out.kind == KPNP_AOUT_KPNP) {
		p->live = true;
		p->res.c_answer_at = w->now;
		if (p->c->conn.d == NULL) {
			esim_breach(w, "%s: no delivery after the accepting answer", p->cfg->name);
		} else if (p->c->conn.d->cfg.pacing.ignore_rate != 0u) {
			esim_breach(w, "%s: the client's delivery ignores the server's rate", p->cfg->name);
		}
	} else {
		p->over = true;
		p->ended_at = w->now;
	}
}

void esim_client_datagram(esim_world *w, esim_peer *p, const uint8_t *b, size_t n)
{
	kpnp_result r;

	if (!p->live || p->over) {
		esim_line(w, "%s drops len=%zu", p->cfg->name, n);
		return;
	}
	esim_repl_client_datagram(w, p, b, n);
	ESIM_TIMED(w, ESIM_PH_C_RECV, p->index, r = kpnp_client_datagram(p->c, kpnp_span_of(b, n), kpnp_time_of(w->now)));
	p->res.c_datagrams += r == KPNP_OK ? 1u : 0u;
	p->c_got_close = p->c_got_close || (r == KPNP_OK && esim_has_close(b, n));
	esim_line(w, "%s takes r=%d", p->cfg->name, (int)r);
}

/* The connect request: the line of protocol 32 padded to the configured size, then the word before its line
   feed. */
void esim_client_request(esim_world *w, esim_peer *p)
{
	char base[ESIM_REQ_BYTES];
	int head = snprintf(base, sizeof base, "\xff\xff\xff\xff" "connect 32 %u 5678 \"\\name\\%s", p->cfg->qport,
		p->cfg->name);
	size_t n = head > 0 ? (size_t)head : 0u;
	kpnp_result r;

	while (n + 2u < p->cfg->request && n + 2u < sizeof base) {
		base[n++] = 'x';
	}
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): packet bytes, the closing quote and line feed */
	memcpy(base + n, "\"\n", 2u);
	n += 2u;
	p->word.size = (uint32_t)sizeof p->word;
	r = kpnp_client_connect_word(p->c, n, &p->word);
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): the request's bytes, not a string */
	memcpy(p->req, base, n);
	if (r == KPNP_OK && p->word.len != 0u && n + p->word.len + 1u <= sizeof p->req) {
		p->req[n - 1u] = ' ';
		/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): the word's bytes; the line feed follows */
		memcpy(p->req + n, p->word.text, p->word.len);
		n += p->word.len;
		p->req[n++] = '\n';
	}
	p->req_n = n;
	esim_line(w, "%s word r=%d len=%u request=%zu", p->cfg->name, (int)r, p->word.len, n);
}

