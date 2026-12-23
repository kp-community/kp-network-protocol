/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The harness of the server endpoint's tests (server_harness.h). Not part of the library. */

#include "server_harness.h"

#include <string.h>

#include "kpnp/codec/control.h"
#include "kpnp/codec/decl.h"
#include "kpnp/codec/frame.h"
#include "kpnp/codec/header.h"
#include "kpnp_test_dgram.h"

static kpnp_test_alloc g_alloc;
static uint8_t g_req[2048];

kpnp_test_alloc *sh_alloc(void)
{
	return &g_alloc;
}

static kpnp_result sh_fill(void *ctx, kpnp_mspan out)
{
	sh_random *r = ctx;
	size_t i;

	if (r->fail) {
		return KPNP_E_RANDOM;
	}
	if (r->script_at < r->script_n) {
		uint32_t v = r->script[r->script_at++];

		for (i = 0u; i < out.n; i++) {
			out.p[i] = (uint8_t)(i < 4u ? v >> (8u * i) : 0u);
		}
		return KPNP_OK;
	}
	return r->inner.port.fill(r->inner.port.ctx, out);
}

void sh_config(sh *h, size_t conns)
{
	memset(h, 0, sizeof *h);
	kpnp_test_alloc_init(&g_alloc, 0u, 0u);
	kpnp_test_random_init(&h->rnd.inner, 7u, 0u);
	h->rnd.port.size = (uint32_t)sizeof h->rnd.port;
	h->rnd.port.ctx = &h->rnd;
	h->rnd.port.fill = sh_fill;
	h->lim.size = (uint32_t)sizeof h->lim;
	h->lim.mtu = 1200u;
	h->lim.rate = kpnp_rate_of(1000000u);
	h->lim.window = 65536u;
	h->lim.max_message = 65536u;
	h->lim.max_table_bytes = 65536u;
	h->lim.max_manifest = 4096u;
	h->lim.ack_delay = kpnp_dur_of_ms(25u);
	h->cfg.size = (uint32_t)sizeof h->cfg;
	h->cfg.limits = &h->lim;
	h->cfg.alloc = &g_alloc.port;
	h->cfg.random = &h->rnd.port;
	h->cfg.max_connections = conns;
	h->cfg.level_arena_budget = 0u; /* the default: the floor counts the table values (kpnp/kpnp.h) */
	h->cfg.software = "harness 1";
	h->ev.size = (uint32_t)sizeof h->ev;
	h->level.size = (uint32_t)sizeof h->level;
	h->level.tick_len = kpnp_dur_of(100000u);
	h->level.game = "main";
	h->level.map = "m1";
	h->level.title = "Level";
	h->level.movement = "kp.pmove";
}

kpnp_result sh_level(sh *h, uint64_t level_flags)
{
	h->level.flags = level_flags;
	return kpnp_server_level_begin(h->s, &h->level);
}

kpnp_result sh_create(sh *h, uint64_t level_flags)
{
	kpnp_result r = kpnp_server_create(&h->cfg, &h->s);

	if (r == KPNP_OK) {
		r = sh_level(h, level_flags);
	}
	return r;
}

kpnp_result sh_classes_min(sh *h)
{
	kpnp_class_desc c[2];

	memset(c, 0, sizeof c);
	c[0].size = c[1].size = (uint32_t)sizeof c[0];
	c[0].id = kpnp_class_id_of(1u);
	c[0].kind = KPNP_KIND_PLAYER;
	c[0].name = "kp.player";
	c[1].id = kpnp_class_id_of(2u);
	c[1].kind = KPNP_KIND_INPUT;
	c[1].name = "kp.input";
	return kpnp_server_classes(h->s, c, 2u);
}

bool sh_destroy(sh *h)
{
	kpnp_server_destroy(h->s);
	h->s = NULL;
	return kpnp_test_alloc_clean(&g_alloc) && kpnp_test_alloc_drain(&g_alloc) == 0u;
}

kpnp_addr sh_addr(uint8_t host, uint16_t port)
{
	kpnp_addr a;

	memset(&a, 0, sizeof a);
	a.size = (uint32_t)sizeof a;
	a.family = KPNP_AF_IPV4;
	a.ip[0] = 10u;
	a.ip[3] = host;
	a.port = port;
	return a;
}

kpnp_result sh_connect_line(sh *h, const kpnp_addr *from, const char *line, const char *refusal,
	kpnp_connect_ans *ans)
{
	kpnp_connect_req q;
	size_t n = strlen(line);

	memset(&q, 0, sizeof q);
	memset(g_req, 0xFF, 4u);
	memcpy(g_req + 4u, line, n + 1u); /* the zero is not part of the request */
	q.size = (uint32_t)sizeof q;
	q.request = kpnp_span_of(g_req, n + 4u);
	q.from = from;
	q.refusal_text = refusal;
	memset(ans, 0, sizeof *ans);
	ans->size = (uint32_t)sizeof *ans;
	return kpnp_server_connect(h->s, &q, h->now, ans);
}

kpnp_result sh_accept(sh *h, sh_client *c, uint8_t host, uint16_t port)
{
	kpnp_connect_ans ans;
	kpnp_result r;

	memset(c, 0, sizeof *c);
	c->addr = sh_addr(host, port);
	r = sh_connect_line(h, &c->addr, SH_LINE_WORD, NULL, &ans);
	if (r == KPNP_OK && ans.kind != KPNP_ANS_ACCEPT) {
		r = KPNP_E_STATE;
	}
	c->cid = ans.conn;
	return r;
}

kpnp_span sh_stream_dg(sh_client *c, uint64_t type, const void *body, size_t n)
{
	static kpnp_dg g;
	uint8_t framed[1200];
	size_t len = kpnp_dg_frame(framed, type, body, n);

	kpnp_dg_start(&g, c->cid.v, c->seq++);
	kpnp_dg_stream(&g, 0u, c->off, framed, len);
	c->off += len;
	return kpnp_dg_span(&g);
}

kpnp_result sh_send(sh *h, sh_client *c, uint64_t type, const void *body, size_t n)
{
	kpnp_span d = sh_stream_dg(c, type, body, n);

	return sh_dgram(h, &c->addr, d);
}

kpnp_result sh_send_hello_from(sh *h, sh_client *c, const kpnp_addr *from)
{
	uint8_t body[64];
	size_t len = 0u;
	kpnp_hello m;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.offered_count = 1u;
	m.offered[0] = kpnp_proto_ver_of(1u);
	if (kpnp_hello_write(&m, KPNP_FROM_CLIENT, kpnp_mspan_of(body, sizeof body), &len) != KPNP_OK) {
		return KPNP_E_INVALID;
	}
	return sh_dgram(h, from, sh_stream_dg(c, KPNP_MSG_HELLO, body, len));
}

kpnp_result sh_send_hello(sh *h, sh_client *c)
{
	return sh_send_hello_from(h, c, &c->addr);
}

kpnp_result sh_send_close(sh *h, sh_client *c, uint64_t reason)
{
	kpnp_dg g;

	kpnp_dg_start(&g, c->cid.v, c->seq++);
	kpnp_dg_close(&g, reason, "bye", 3u);
	return sh_dgram(h, &c->addr, kpnp_dg_span(&g));
}

kpnp_result sh_connected(sh *h, sh_client *c, uint8_t host, uint16_t port)
{
	kpnp_result r = sh_accept(h, c, host, port);

	if (r == KPNP_OK) {
		r = sh_send_hello(h, c);
	}
	if (r == KPNP_OK) {
		r = sh_next(h);
	}
	if (r == KPNP_OK && (h->ev.kind != KPNP_SEV_CONNECTED || !kpnp_conn_id_eq(h->ev.conn, c->cid))) {
		r = KPNP_E_STATE;
	}
	return r;
}

kpnp_result sh_dgram(sh *h, const kpnp_addr *from, kpnp_span d)
{
	return kpnp_server_datagram(h->s, from, d, h->now);
}

kpnp_result sh_poll(sh *h, kpnp_conn_id c, sh_out *out)
{
	kpnp_outgoing o;

	memset(&o, 0, sizeof o);
	o.size = (uint32_t)sizeof o;
	o.buf = kpnp_mspan_of(out->b, sizeof out->b);
	memset(&out->to, 0, sizeof out->to);
	out->to.size = (uint32_t)sizeof out->to;
	out->n = 0u;
	{
		kpnp_result r = kpnp_server_poll(h->s, c, h->now, &o, &out->to);

		out->n = o.len;
		return r;
	}
}

size_t sh_poll_all(sh *h, kpnp_conn_id c)
{
	sh_out o;
	size_t n = 0u;

	while (n < 64u && sh_poll(h, c, &o) == KPNP_OK) {
		n++;
	}
	return n;
}

kpnp_result sh_next(sh *h)
{
	kpnp_result r;

	do {
		h->ev.size = (uint32_t)sizeof h->ev;
		r = kpnp_server_next_event(h->s, &h->ev);
	} while (r == KPNP_OK && h->ev.kind == KPNP_SEV_DIAGNOSTIC && !h->diags);
	return r;
}

size_t sh_drain(sh *h, uint32_t kind)
{
	size_t n = 0u;

	while (sh_next(h) == KPNP_OK) {
		n += kind == 0u || h->ev.kind == kind ? 1u : 0u;
	}
	return n;
}

size_t sh_count(const sh_out *o, kpnp_conn_id conn, uint64_t type)
{
	kpnp_header hd;
	kpnp_frame_iter it;
	kpnp_msg_view m;
	size_t len = 0u;
	size_t n = 0u;

	memset(&hd, 0, sizeof hd);
	hd.size = (uint32_t)sizeof hd;
	if (kpnp_header_decode(kpnp_span_of(o->b, o->n), false, &hd, &len) != KPNP_OK ||
	    !kpnp_conn_id_eq(hd.conn, conn)) {
		return 0u;
	}
	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	if (kpnp_frame_begin(&it, kpnp_span_of(o->b + len, o->n - len)) != KPNP_OK) {
		return 0u;
	}
	while (kpnp_frame_next(&it, &m) == KPNP_OK) {
		n += m.type.v == type ? 1u : 0u;
	}
	return n;
}

/* The STREAM messages of stream 0 in one datagram of conn, into s. */
static void s0_take(const sh_out *o, kpnp_conn_id conn, sh_s0 *s)
{
	kpnp_header hd;
	kpnp_frame_iter it;
	kpnp_msg_view m;
	size_t len = 0u;

	memset(&hd, 0, sizeof hd);
	hd.size = (uint32_t)sizeof hd;
	if (kpnp_header_decode(kpnp_span_of(o->b, o->n), false, &hd, &len) != KPNP_OK ||
	    !kpnp_conn_id_eq(hd.conn, conn)) {
		return;
	}
	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	if (kpnp_frame_begin(&it, kpnp_span_of(o->b + len, o->n - len)) != KPNP_OK) {
		return;
	}
	while (kpnp_frame_next(&it, &m) == KPNP_OK) {
		kpnp_stream st;

		memset(&st, 0, sizeof st);
		st.size = (uint32_t)sizeof st;
		if (m.type.v != KPNP_MSG_STREAM || kpnp_stream_read(m.body, KPNP_FROM_SERVER, &st) != KPNP_OK ||
		    st.stream.v != 0u || st.offset.v > sizeof s->b || st.data.n > sizeof s->b - st.offset.v) {
			continue;
		}
		if (st.data.n != 0u) {
			memcpy(s->b + st.offset.v, st.data.p, st.data.n);
		}
		if (st.offset.v + st.data.n > s->n) {
			s->n = (size_t)st.offset.v + st.data.n;
		}
	}
}

void sh_s0_collect(sh *h, kpnp_conn_id c, sh_s0 *s)
{
	sh_out o;
	size_t k;

	for (k = 0u; k < 64u && sh_poll(h, c, &o) == KPNP_OK; k++) {
		s0_take(&o, c, s);
	}
}

size_t sh_s0_messages(const sh_s0 *s, uint64_t *types, size_t cap, uint64_t *serial)
{
	kpnp_span rest = kpnp_span_of(s->b, s->n);
	kpnp_msg_view m;
	size_t used = 0u;
	size_t n = 0u;

	*serial = 0u;
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	while (rest.n != 0u && kpnp_frame_stream_next(rest, 65536u, &m, &used) == KPNP_OK) {
		if (n < cap) {
			types[n] = m.type.v;
		}
		n++;
		if (m.type.v == KPNP_MSG_LEVEL) {
			kpnp_level lv;

			memset(&lv, 0, sizeof lv);
			lv.size = (uint32_t)sizeof lv;
			if (kpnp_level_read(m.body, 2048u, &lv) == KPNP_OK) {
				*serial = lv.serial.v;
			}
		}
		rest = kpnp_span_of(rest.p + used, rest.n - used);
	}
	return n;
}

void sh_at(sh *h, uint64_t us)
{
	h->now = kpnp_time_of(h->now.v + us);
}
