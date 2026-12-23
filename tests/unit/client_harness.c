/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The harness of the client endpoint's tests (client_harness.h). Not part of the library. */

#include "client_harness.h"

#include <string.h>

#include "kpnp/codec/control.h"
#include "kpnp/codec/decl.h"
#include "kpnp/codec/frame.h"
#include "kpnp/codec/header.h"
#include "kpnp/codec/negotiate.h"
#include "kpnp/codec/prim.h"
#include "kpnp_test_dgram.h"

static kpnp_test_alloc g_alloc;

kpnp_test_alloc *ch_alloc(void)
{
	return &g_alloc;
}

void ch_config(ch *h)
{
	memset(h, 0, sizeof *h);
	kpnp_test_alloc_init(&g_alloc, 0u, 0u);
	kpnp_test_random_init(&h->rnd, 11u, 0u);
	h->lim.size = (uint32_t)sizeof h->lim;
	h->lim.mtu = 1200u;
	h->lim.rate = kpnp_rate_of(1000000u);
	h->lim.window = 65536u;
	h->lim.max_message = 65536u;
	h->lim.max_table_bytes = 65536u;
	h->lim.max_manifest = 4096u;
	h->lim.max_entities = 2048u;
	h->lim.max_classes = 256u;
	h->lim.max_tables = 64u;
	h->lim.max_table_entries = 65536u;
	h->lim.ack_delay = kpnp_dur_of_ms(25u);
	h->lim.history = 32u;
	h->lim.max_parts = 32u;
	h->ver[0] = kpnp_proto_ver_of(1u);
	h->ext[0].size = h->ext[1].size = (uint32_t)sizeof h->ext[0];
	h->cfg.size = (uint32_t)sizeof h->cfg;
	h->cfg.limits = &h->lim;
	h->cfg.alloc = &g_alloc.port;
	h->cfg.random = &h->rnd.port;
	h->cfg.level_arena_budget = 65536u + 4096u + 65536u; /* the floor and the snapshot pool's room (kpnp/kpnp.h) */
	h->cfg.software = "client harness 1";
	h->cfg.versions = h->ver;
	h->cfg.version_count = 1u;
	h->ev.size = (uint32_t)sizeof h->ev;
	h->word.size = (uint32_t)sizeof h->word;
	h->cid = CH_CID;
}

kpnp_result ch_create(ch *h)
{
	return kpnp_client_create(&h->cfg, &h->c);
}

bool ch_destroy(ch *h)
{
	kpnp_client_destroy(h->c);
	h->c = NULL;
	return kpnp_test_alloc_clean(&g_alloc) && kpnp_test_alloc_drain(&g_alloc) == 0u;
}

kpnp_result ch_word(ch *h, size_t request_len)
{
	h->word.size = (uint32_t)sizeof h->word;
	return kpnp_client_connect_word(h->c, request_len, &h->word);
}

kpnp_result ch_answer(ch *h, uint32_t kind, const char *line)
{
	kpnp_answer_in in;
	kpnp_answer_out out;
	kpnp_result r;

	memset(&in, 0, sizeof in);
	in.size = (uint32_t)sizeof in;
	in.kind = kind;
	in.line = line;
	memset(&out, 0, sizeof out);
	out.size = (uint32_t)sizeof out;
	r = kpnp_client_answer(h->c, &in, h->now, &out);
	h->aout = r == KPNP_OK ? out.kind : 0u;
	return r;
}

void ch_accept_line(uint32_t cid, char *out)
{
	static const char head[] = "client_connect";
	size_t len = 0u;

	memcpy(out, head, sizeof head - 1u);
	(void)kpnp_accept_write(kpnp_proto_ver_of(1u), kpnp_conn_id_of(cid),
		kpnp_mspan_of((uint8_t *)out + sizeof head - 1u, 40u), &len);
	out[sizeof head - 1u + len] = '\0';
}

kpnp_result ch_accept(ch *h)
{
	char line[64];
	kpnp_result r = ch_word(h, 100u);

	ch_accept_line(h->cid, line);
	if (r == KPNP_OK) {
		r = ch_answer(h, KPNP_AIN_CLIENT_CONNECT, line);
	}
	return r == KPNP_OK && h->aout != KPNP_AOUT_KPNP ? KPNP_E_STATE : r;
}

kpnp_span ch_stream_dg(ch *h, uint64_t type, const void *body, size_t n)
{
	static kpnp_dg g;
	uint8_t framed[1200];
	size_t len = kpnp_dg_frame(framed, type, body, n);

	kpnp_dg_start(&g, h->cid, h->seq++);
	kpnp_dg_stream(&g, 0u, h->off, framed, len);
	h->off += len;
	return kpnp_dg_span(&g);
}

kpnp_result ch_send(ch *h, uint64_t type, const void *body, size_t n)
{
	return ch_dgram(h, ch_stream_dg(h, type, body, n));
}

kpnp_result ch_send_hello(ch *h)
{
	uint8_t body[64];
	size_t len = 0u;
	kpnp_hello m;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.offered_count = 1u;
	m.offered[0] = kpnp_proto_ver_of(1u);
	if (kpnp_hello_write(&m, KPNP_FROM_SERVER, kpnp_mspan_of(body, sizeof body), &len) != KPNP_OK) {
		return KPNP_E_INVALID;
	}
	return ch_send(h, KPNP_MSG_HELLO, body, len);
}

kpnp_result ch_send_close(ch *h, uint64_t reason, const char *text)
{
	kpnp_dg g;

	kpnp_dg_start(&g, h->cid, h->seq++);
	kpnp_dg_close(&g, reason, text, strlen(text));
	return ch_dgram(h, kpnp_dg_span(&g));
}

kpnp_result ch_send_level(ch *h, uint64_t serial, const char *game, const char *map, const char *title)
{
	uint8_t body[512];
	size_t len = 0u;
	kpnp_level m;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.serial = kpnp_level_serial_of(serial);
	m.tick_usec = 100000u;
	m.player = kpnp_entity_of(1u);
	m.map = kpnp_span_of(map, strlen(map));
	m.title = kpnp_span_of(title, strlen(title));
	m.move_id = kpnp_span_of(CH_MOVE_ID, sizeof CH_MOVE_ID - 1u);
	m.game.len = (uint8_t)strlen(game);
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length beside it, no zero needed */
	memcpy(m.game.text, game, m.game.len);
	m.movement.len = (uint8_t)(sizeof CH_MOVEMENT - 1u);
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length beside it, no zero needed */
	memcpy(m.movement.text, CH_MOVEMENT, sizeof CH_MOVEMENT - 1u);
	if (kpnp_level_write(&m, kpnp_mspan_of(body, sizeof body), &len) != KPNP_OK) {
		return KPNP_E_INVALID;
	}
	return ch_send(h, KPNP_MSG_LEVEL, body, len);
}

kpnp_result ch_send_class(ch *h, uint32_t id, uint64_t kind, const char *name, const kpnp_fielddef *f, size_t n)
{
	uint8_t body[1024];
	size_t len = 0u;
	kpnp_classdef d;

	memset(&d, 0, sizeof d);
	d.size = (uint32_t)sizeof d;
	d.id = kpnp_class_id_of(id);
	d.kind = kind;
	d.fields = f;
	d.field_count = n;
	d.name.len = (uint8_t)strlen(name);
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length beside it, no zero needed */
	memcpy(d.name.text, name, d.name.len);
	if (kpnp_classdef_write(&d, kpnp_mspan_of(body, sizeof body), &len) != KPNP_OK) {
		return KPNP_E_INVALID;
	}
	return ch_send(h, KPNP_MSG_CLASSDEF, body, len);
}

kpnp_result ch_send_ready(ch *h, uint64_t serial)
{
	uint8_t body[10];
	size_t len = 0u;

	(void)kpnp_varint_encode(serial, kpnp_mspan_of(body, sizeof body), &len);
	return ch_send(h, KPNP_MSG_READY, body, len);
}

kpnp_result ch_signon(ch *h, uint64_t serial)
{
	kpnp_result r = ch_send_level(h, serial, "main", "m1", "Level");

	if (r == KPNP_OK) {
		r = ch_send_class(h, 1u, KPNP_KIND_PLAYER, "kp.player", NULL, 0u);
	}
	if (r == KPNP_OK) {
		r = ch_send_class(h, 2u, KPNP_KIND_INPUT, "kp.input", NULL, 0u);
	}
	if (r == KPNP_OK) {
		r = ch_send_ready(h, serial);
	}
	return r;
}

kpnp_result ch_bind_min(ch *h)
{
	kpnp_class_bind b[2];

	memset(b, 0, sizeof b);
	b[0].size = b[1].size = (uint32_t)sizeof b[0];
	b[0].kind = KPNP_KIND_PLAYER;
	b[0].class_name = "kp.player";
	b[1].kind = KPNP_KIND_INPUT;
	return kpnp_client_bind(h->c, b, 2u);
}

kpnp_result ch_connected(ch *h)
{
	kpnp_result r = ch_accept(h);

	if (r == KPNP_OK) {
		r = ch_send_hello(h);
	}
	if (r == KPNP_OK) {
		r = ch_next(h);
	}
	if (r == KPNP_OK && h->ev.kind != KPNP_CEV_CONNECTED) {
		r = KPNP_E_STATE;
	}
	return r;
}

kpnp_result ch_dgram(ch *h, kpnp_span d)
{
	return kpnp_client_datagram(h->c, d, h->now);
}

kpnp_result ch_poll(ch *h, sh_out *out)
{
	kpnp_outgoing o;
	kpnp_result r;

	memset(&o, 0, sizeof o);
	o.size = (uint32_t)sizeof o;
	o.buf = kpnp_mspan_of(out->b, sizeof out->b);
	r = kpnp_client_poll(h->c, h->now, &o);
	out->n = o.len;
	return r;
}

size_t ch_poll_all(ch *h)
{
	sh_out o;
	size_t n = 0u;

	while (n < 64u && ch_poll(h, &o) == KPNP_OK) {
		n++;
	}
	return n;
}

kpnp_result ch_next(ch *h)
{
	kpnp_result r;

	do {
		h->ev.size = (uint32_t)sizeof h->ev;
		r = kpnp_client_next_event(h->c, &h->ev);
	} while (r == KPNP_OK && h->ev.kind == KPNP_CEV_DIAGNOSTIC && !h->diags);
	return r;
}

size_t ch_drain(ch *h, uint32_t kind)
{
	size_t n = 0u;

	while (ch_next(h) == KPNP_OK) {
		n += kind == 0u || h->ev.kind == kind ? 1u : 0u;
	}
	return n;
}

/* The messages of the client's datagram o: a walk started after its header; false when it is no datagram. */
static bool walk_begin(const sh_out *o, kpnp_frame_iter *it)
{
	kpnp_header hd;
	size_t len = 0u;

	memset(&hd, 0, sizeof hd);
	hd.size = (uint32_t)sizeof hd;
	if (kpnp_header_decode(kpnp_span_of(o->b, o->n), false, &hd, &len) != KPNP_OK) {
		return false;
	}
	memset(it, 0, sizeof *it);
	it->size = (uint32_t)sizeof *it;
	return kpnp_frame_begin(it, kpnp_span_of(o->b + len, o->n - len)) == KPNP_OK;
}

bool ch_first_stream(const sh_out *o, uint64_t *stream, uint64_t *off, uint64_t *first_type)
{
	kpnp_frame_iter it;
	kpnp_msg_view m;

	if (!walk_begin(o, &it)) {
		return false;
	}
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	while (kpnp_frame_next(&it, &m) == KPNP_OK) {
		kpnp_stream st;
		kpnp_msg_view first;
		size_t used = 0u;

		memset(&st, 0, sizeof st);
		st.size = (uint32_t)sizeof st;
		if (m.type.v != KPNP_MSG_STREAM || kpnp_stream_read(m.body, KPNP_FROM_CLIENT, &st) != KPNP_OK) {
			continue;
		}
		memset(&first, 0, sizeof first);
		first.size = (uint32_t)sizeof first;
		*stream = st.stream.v;
		*off = st.offset.v;
		*first_type = kpnp_frame_stream_next(st.data, 65536u, &first, &used) == KPNP_OK ? first.type.v : 0u;
		return true;
	}
	return false;
}

bool ch_close_reason(const sh_out *o, uint64_t *reason)
{
	kpnp_frame_iter it;
	kpnp_msg_view m;

	if (!walk_begin(o, &it)) {
		return false;
	}
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	while (kpnp_frame_next(&it, &m) == KPNP_OK) {
		kpnp_close cl;

		memset(&cl, 0, sizeof cl);
		cl.size = (uint32_t)sizeof cl;
		if (m.type.v == KPNP_MSG_CLOSE && kpnp_close_read(m.body, &cl) == KPNP_OK) {
			*reason = cl.reason.v;
			return true;
		}
	}
	return false;
}

void ch_at(ch *h, uint64_t us)
{
	h->now = kpnp_time_of(h->now.v + us);
}
