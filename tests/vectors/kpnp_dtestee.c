/* SPDX-License-Identifier: GPL-2.0-or-later */
/* kpnp-dtestee: the delivery layer behind the delivery pipe of vectors/README.md. It links kpnp_internal, because the
   layer has no public interface yet, and is an adapter and no more: one handler for each op, which maps the request to
   a call of conn/kpnp_delivery.h and the answer to the pipe's words, and no rule of its own. An op whose handler is not
   written answers "unsupported", which a driver counts as pending. */

#include <string.h>

#include "conn/kpnp_delivery.h"
#include "kpnp/codec.h"
#include "kpnp_test_stats.h"
#include "testee.h"
#include "testee_io.h"

#ifndef TV_DRAFT
#error "TV_DRAFT is the draft the vectors name in their README: tests/cmake/xvectors.cmake defines it"
#endif

/* The connection the pipe holds: what `open` creates and every other op reaches. */
struct tv_ctx {
	kpnp_delivery *delivery;
	kpnp_reg_from side;
	kpnp_arena arena;
	int arena_ready;
};

/* The bytes of the streams as the datagrams carried them, by offset, the first copy of each byte kept as 6.4 keeps
   it: what `recv` reports as delivered is the part between D before the datagram and D after it, D as the library
   gives it. The library hands up messages, not bytes, so this is the testee's own record, for the answer only. */
#define MIRROR_BYTES (4u << 20)
static uint8_t mirror[2][MIRROR_BYTES];
static uint8_t mirror_held[2][MIRROR_BYTES / 8u];

#define ARENA_BYTES (8u << 20)
static uint8_t arena_block[ARENA_BYTES];

/* What `open` gives a connection: the choices of the testee where the layer leaves a size to its caller. */
#define SEND_QUEUE_BYTES 65536u
#define DIRECT_QUEUE_BYTES 16384u
#define HISTORY_DATAGRAMS 256u
#define KEEPALIVE_US 1000000u
#define IDLE_US 30000000u
#define CLOSE_GAP_US 50000u

/* The literal and answer code of the codec testee asks the context for the level serial of a vector; the delivery
   layer has none. */
uint64_t tv_level(const tv_ctx *c)
{
	(void)c;
	return 0u;
}

static int op_hello(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome)
{
	static const uint8_t name[] = "kpnp-dtestee";
	static const uint8_t draft[] = TV_DRAFT;

	(void)c;
	(void)r;
	(void)outcome;
	tv_put_str(o, "testee", kpnp_span_of(name, sizeof name - 1u));
	tv_put_str(o, "draft", kpnp_span_of(draft, sizeof draft - 1u));
	return TV_OK;
}

/* ---- open (the receive path) ---- */

/* The default of the HELLO parameter of this name (4.5), from the registry. */
static uint64_t hello_default(const char *name)
{
	size_t i;

	for (i = 0; i < kpnp_reg_param_count(); i++) {
		const kpnp_reg_param *p = kpnp_reg_param_at(i);

		if (strcmp(p->name, name) == 0) {
			return p->def;
		}
	}
	return 0u;
}

/* One HELLO value of the request, "own/<name>" or "peer/<name>"; the parameter's default when it is left out. */
static uint64_t hello_value(const tv_req *r, const char *who, const char *name)
{
	uint64_t v;

	return tv_get_uf(r, &v, "%s/%s", who, name) ? v : hello_default(name);
}

static kpnp_delivery_limits limits_of(const tv_req *r, const char *who)
{
	kpnp_delivery_limits l;

	l.mtu = (uint32_t)hello_value(r, who, "mtu");
	l.rate = kpnp_rate_of(hello_value(r, who, "rate"));
	l.window = hello_value(r, who, "window");
	l.max_message = hello_value(r, who, "max_message");
	l.ack_delay = kpnp_dur_of(hello_value(r, who, "ack_delay") * 1000u);
	return l;
}

/* Whether the request has a "peer/..." path: `peer = none` is its absence. */
static bool has_peer(const tv_req *r)
{
	size_t i;

	for (i = 0; i < r->nparams; i++) {
		if (strncmp(r->params[i].path, "peer/", 5) == 0) {
			return true;
		}
	}
	return false;
}

static bool side_of(const tv_req *r, kpnp_reg_from *side)
{
	const tv_param *p = tv_find(r, "side");

	if (p == NULL || p->lit.form != TV_SYM || p->lit.n != 6u) {
		return false;
	}
	if (memcmp(p->lit.bytes, "client", 6u) == 0) {
		*side = KPNP_FROM_CLIENT;
		return true;
	}
	if (memcmp(p->lit.bytes, "server", 6u) == 0) {
		*side = KPNP_FROM_SERVER;
		return true;
	}
	return false;
}

static kpnp_delivery_config config_of(const tv_req *r, kpnp_reg_from side, uint64_t conn)
{
	kpnp_delivery_config cfg;

	memset(&cfg, 0, sizeof cfg);
	cfg.side = side;
	cfg.conn = kpnp_conn_id_of((uint32_t)conn);
	cfg.own = limits_of(r, "own");
	cfg.send_queue[0] = SEND_QUEUE_BYTES;
	cfg.send_queue[1] = SEND_QUEUE_BYTES;
	cfg.direct_queue = DIRECT_QUEUE_BYTES;
	cfg.history = HISTORY_DATAGRAMS;
	cfg.pacing.keepalive = kpnp_dur_of(KEEPALIVE_US);
	cfg.pacing.idle = kpnp_dur_of(IDLE_US);
	cfg.pacing.close_gap = kpnp_dur_of(CLOSE_GAP_US);
	return cfg;
}

/* The arena of the connection, empty. */
static bool arena_fresh(tv_ctx *c)
{
	kpnp_arena_config ac;

	if (c->arena_ready == 0) {
		memset(&c->arena, 0, sizeof c->arena);
		c->arena.size = (uint32_t)sizeof c->arena;
		memset(&ac, 0, sizeof ac);
		ac.size = (uint32_t)sizeof ac;
		ac.first = kpnp_mspan_of(arena_block, sizeof arena_block);
		if (kpnp_arena_init(&c->arena, &ac) != KPNP_OK) {
			return false;
		}
		c->arena_ready = 1;
	}
	kpnp_arena_reset(&c->arena);
	return true;
}

/* open: a new connection on a side; `peer = none` leaves the limits of 4.5 before the peer's HELLO. */
static int op_open(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_reg_from side = KPNP_FROM_NONE;
	uint64_t conn = 0u;
	uint64_t now = 0u;
	kpnp_delivery_config cfg;
	kpnp_delivery_limits peer;
	kpnp_result res;

	(void)o;
	if (!side_of(r, &side) || !tv_get_u(r, "conn", &conn) || !tv_get_u(r, "now", &now)) {
		return tv_errf(outcome, "open: side, conn and now");
	}
	if (!arena_fresh(c)) {
		return tv_errf(outcome, "open: no arena");
	}
	cfg = config_of(r, side, conn);
	c->delivery = NULL;
	res = kpnp_delivery_create(&c->arena, &cfg, kpnp_time_of(now), &c->delivery);
	if (res != KPNP_OK) {
		return tv_errf(outcome, "open: %s", kpnp_result_name(res));
	}
	c->side = side;
	memset(mirror, 0, sizeof mirror);
	memset(mirror_held, 0, sizeof mirror_held);
	if (!has_peer(r)) {
		return TV_OK;
	}
	peer = limits_of(r, "peer");
	res = kpnp_delivery_peer_hello(c->delivery, &peer, kpnp_time_of(now));
	return res == KPNP_OK || res == KPNP_E_NOT_IMPLEMENTED ? TV_OK : tv_errf(outcome, "open: %s", kpnp_result_name(res));
}

/* ---- recv (the receive path) ---- */

/* Keeps the bytes of one STREAM message that are not held yet (6.4: bytes held already are taken without effect). */
static void mirror_bytes(uint32_t s, uint64_t off, kpnp_span data)
{
	size_t i;

	for (i = 0u; i < data.n; i++) {
		size_t at = (size_t)off + i;
		uint8_t bit = (uint8_t)(1u << (at % 8u));

		if ((mirror_held[s][at / 8u] & bit) == 0u) {
			mirror_held[s][at / 8u] = (uint8_t)(mirror_held[s][at / 8u] | bit);
			mirror[s][at] = data.p[i];
		}
	}
}

/* Keeps the bytes of the STREAM messages of a datagram at their offsets, for the answer's "delivered". Bytes of a
   STREAM message after a fault or a CLOSE are kept as well; the library did not read them, so D never reaches them. */
static void mirror_datagram(const tv_ctx *c, kpnp_span dg)
{
	kpnp_header h;
	size_t header_len = 0u;
	kpnp_frame_iter it;
	kpnp_msg_view m;
	kpnp_reg_from peer = c->side == KPNP_FROM_CLIENT ? KPNP_FROM_SERVER : KPNP_FROM_CLIENT;

	TV_INIT(&h);
	TV_INIT(&it);
	TV_INIT(&m);
	if (kpnp_header_decode(dg, false, &h, &header_len) != KPNP_OK ||
		kpnp_frame_begin(&it, kpnp_span_of(dg.p + header_len, dg.n - header_len)) != KPNP_OK) {
		return;
	}
	while (kpnp_frame_next(&it, &m) == KPNP_OK) {
		kpnp_stream sm;

		memset(&sm, 0, sizeof sm);
		sm.size = (uint32_t)sizeof sm;
		if (m.type.v == KPNP_MSG_STREAM && kpnp_stream_read(m.body, peer, &sm) == KPNP_OK && sm.stream.v < 2u &&
			sm.offset.v <= MIRROR_BYTES && sm.data.n <= MIRROR_BYTES - sm.offset.v && sm.data.n > 0u) {
			mirror_bytes((uint32_t)sm.stream.v, sm.offset.v, sm.data);
		}
	}
}

/* The messages handed up after a datagram, as msg/<i>/... */
static int answer_messages(tv_ctx *c, tv_out *o)
{
	static const char *const place_name[] = {"", "D", "S0", "", "S1"};
	kpnp_delivery_msg m;
	unsigned i = 0u;
	kpnp_result res;

	while ((res = kpnp_delivery_next(c->delivery, &m)) == KPNP_OK) {
		tv_put_uintf(o, m.type.v, "msg/%u/type", i);
		tv_put_strf(o, kpnp_span_of(place_name[m.place], strlen(place_name[m.place])), "msg/%u/place", i);
		tv_put_hexf(o, m.body, "msg/%u/body", i);
		i++;
	}
	return res == KPNP_EMPTY ? TV_OK : TV_ERROR;
}

/* The bytes each stream delivered with this datagram: from D before it to D after it. */
static int answer_delivered(const tv_ctx *c, const uint64_t before[2], tv_out *o, const char **outcome)
{
	uint32_t s;

	for (s = 0u; s < 2u; s++) {
		uint64_t after = kpnp_delivery_delivered(c->delivery, kpnp_stream_id_of(s)).v;

		if (after > MIRROR_BYTES) {
			return tv_errf(outcome, "recv: the testee's record of a stream is full");
		}
		if (after > before[s]) {
			tv_put_hexf(o, kpnp_span_of(&mirror[s][before[s]], (size_t)(after - before[s])), "delivered/%u",
				(unsigned)s);
		}
	}
	return TV_OK;
}

/* recv: a datagram arrived. `ok` for a datagram received (the peer's CLOSE included), `discard`, or `close 1`. */
static int op_recv(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome)
{
	uint64_t now = 0u;
	uint64_t before[2];
	kpnp_span dg;
	kpnp_result res;
	int status;

	if (c->delivery == NULL || !tv_get_u(r, "now", &now) || !tv_get_bytes(r, "bytes", &dg)) {
		return tv_errf(outcome, "recv: an open connection, now and bytes");
	}
	before[0] = kpnp_delivery_delivered(c->delivery, kpnp_stream_id_of(0u)).v;
	before[1] = kpnp_delivery_delivered(c->delivery, kpnp_stream_id_of(1u)).v;
	res = kpnp_delivery_datagram(c->delivery, dg, kpnp_time_of(now));
	if (res == KPNP_DISCARDED || res == KPNP_E_CLOSED) {
		*outcome = "discard";
		return TV_LINE;
	}
	if (res != KPNP_OK && res != KPNP_E_PROTOCOL) {
		return tv_errf(outcome, "recv: %s", kpnp_result_name(res));
	}
	mirror_datagram(c, dg);
	if (answer_messages(c, o) != TV_OK) {
		return tv_errf(outcome, "recv: the messages could not be taken");
	}
	status = answer_delivered(c, before, o, outcome);
	if (status != TV_OK) {
		return status;
	}
	if (res == KPNP_E_PROTOCOL) {
		*outcome = "close 1";
		return TV_LINE;
	}
	return TV_OK;
}

/* ---- ended (the receive path) ---- */

static const char *cause_word(kpnp_delivery_cause cause)
{
	switch (cause) {
	case KPNP_DCAUSE_PEER:
		return "peer";
	case KPNP_DCAUSE_CALLER:
		return "closed";
	case KPNP_DCAUSE_PROTOCOL:
		return "error";
	default:
		return "timeout";
	}
}

/* ended: `open` while the connection is open, else how it ended. */
static int op_ended(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_delivery_end_info e;

	(void)r;
	if (c->delivery == NULL) {
		return tv_errf(outcome, "ended: no connection");
	}
	if (kpnp_delivery_end(c->delivery, &e) == KPNP_E_STATE) {
		*outcome = "open";
		return TV_LINE;
	}
	tv_put_str(o, "cause", kpnp_span_of(cause_word(e.cause), strlen(cause_word(e.cause))));
	if (e.cause == KPNP_DCAUSE_TIMEOUT) {
		tv_put_none(o, "reason");
	} else {
		tv_put_uint(o, "reason", e.reason.v);
	}
	tv_put_str(o, "text", e.text);
	return TV_OK;
}

/* ---- the send path: send, hello_peer, rate, close, poll ---- */

#define POLL_BUFFER 2048u
/* The wake of a testee with nothing scheduled: an hour after the poll (vectors/README.md, "The delivery pipe"). */
#define IDLE_WAKE_US UINT64_C(3600000000)

/* send: a message for a stream or for the next datagrams. A refusal is `error`, which a vector accepts for a body
   over the peer's max_message. */
static int op_send(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome)
{
	uint64_t type = 0u;
	uint64_t now = 0u;
	uint64_t stream = 0u;
	uint64_t expires = 0u;
	kpnp_span body;
	kpnp_result res;

	(void)o;
	if (c->delivery == NULL || !tv_get_u(r, "now", &now) || !tv_get_u(r, "type", &type) ||
		!tv_get_bytes(r, "body", &body)) {
		return tv_errf(outcome, "send: an open connection, now, type and body");
	}
	if (tv_get_u(r, "stream", &stream)) {
		res = kpnp_delivery_stream(c->delivery, kpnp_stream_id_of((uint32_t)stream), kpnp_msg_type_of(type), body);
	} else {
		expires = tv_get_u(r, "expires", &expires) ? expires : UINT64_MAX;
		res = kpnp_delivery_direct(c->delivery, kpnp_msg_type_of(type), body, kpnp_time_of(expires));
	}
	return res == KPNP_OK ? TV_OK : tv_errf(outcome, "send: %s", kpnp_result_name(res));
}

/* hello_peer: the peer's HELLO values reach the side. */
static int op_hello_peer(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome)
{
	uint64_t now = 0u;
	kpnp_delivery_limits peer;
	kpnp_result res;

	(void)o;
	if (c->delivery == NULL || !tv_get_u(r, "now", &now)) {
		return tv_errf(outcome, "hello_peer: an open connection and now");
	}
	peer = limits_of(r, "peer");
	res = kpnp_delivery_peer_hello(c->delivery, &peer, kpnp_time_of(now));
	return res == KPNP_OK ? TV_OK : tv_errf(outcome, "hello_peer: %s", kpnp_result_name(res));
}

/* rate: the peer's rate changes. */
static int op_rate(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome)
{
	uint64_t now = 0u;
	uint64_t rate = 0u;
	kpnp_result res;

	(void)o;
	if (c->delivery == NULL || !tv_get_u(r, "now", &now) || !tv_get_u(r, "rate", &rate)) {
		return tv_errf(outcome, "rate: an open connection, now and rate");
	}
	res = kpnp_delivery_peer_rate(c->delivery, kpnp_rate_of(rate), kpnp_time_of(now));
	return res == KPNP_OK ? TV_OK : tv_errf(outcome, "rate: %s", kpnp_result_name(res));
}

/* close: the session closes the connection. */
static int op_close(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome)
{
	uint64_t now = 0u;
	uint64_t reason = 0u;
	kpnp_span text = kpnp_span_of(NULL, 0u);
	kpnp_result res;

	(void)o;
	if (c->delivery == NULL || !tv_get_u(r, "now", &now) || !tv_get_u(r, "reason", &reason)) {
		return tv_errf(outcome, "close: an open connection, now and reason");
	}
	if (tv_find(r, "text") != NULL && !tv_get_bytes(r, "text", &text)) {
		return tv_errf(outcome, "close: text");
	}
	res = kpnp_delivery_close(c->delivery, kpnp_close_reason_of(reason), text, kpnp_time_of(now));
	return res == KPNP_OK ? TV_OK : tv_errf(outcome, "close: %s", kpnp_result_name(res));
}

/* poll: the next datagram, if any, and the time of the next wake. */
static int op_poll(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome)
{
	static uint8_t buf[POLL_BUFFER];
	uint64_t now = 0u;
	uint64_t wake;
	size_t len = 0u;
	kpnp_result res;

	if (c->delivery == NULL || !tv_get_u(r, "now", &now)) {
		return tv_errf(outcome, "poll: an open connection and now");
	}
	res = kpnp_delivery_poll(c->delivery, kpnp_time_of(now), kpnp_mspan_of(buf, sizeof buf), &len);
	if (res != KPNP_OK && res != KPNP_EMPTY) {
		return tv_errf(outcome, "poll: %s", kpnp_result_name(res));
	}
	if (res == KPNP_OK) {
		tv_put_hex(o, "bytes", kpnp_span_of(buf, len));
	} else {
		tv_put_none(o, "bytes");
	}
	wake = kpnp_delivery_wake(c->delivery).v;
	tv_put_uint(o, "wake", wake == UINT64_MAX || wake > now + IDLE_WAKE_US ? now + IDLE_WAKE_US : wake);
	return TV_OK;
}

/* stats: the 36 eight-byte members of kpnp_conn_stats, emitted as stats/<member> = <n>. */
#define STAT_ROW(name, is_time) {#name, offsetof(kpnp_conn_stats, name)},

static const struct {
	const char *name;
	size_t offset;
} stats_fields[] = {
	KPNP_TEST_STATS_FIELDS(STAT_ROW)
};

static int op_stats(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_conn_stats st;
	kpnp_result res;
	size_t i;

	(void)r;
	if (c->delivery == NULL) {
		return tv_errf(outcome, "stats: no connection");
	}
	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	res = kpnp_delivery_stats(c->delivery, &st);
	if (res != KPNP_OK) {
		return tv_errf(outcome, "stats: %s", kpnp_result_name(res));
	}
	for (i = 0u; i < TV_COUNT(stats_fields); i++) {
		uint64_t v = 0u;

		memcpy(&v, (const uint8_t *)&st + stats_fields[i].offset, sizeof v);
		tv_put_uintf(o, v, "stats/%s", stats_fields[i].name);
	}
	return TV_OK;
}

/* One handler for each op of the delivery pipe. */
static const struct {
	const char *op;
	tv_run_fn handler;
} ops[] = {
	{"hello", op_hello},
	{"open", op_open},
	{"recv", op_recv},
	{"send", op_send},
	{"hello_peer", op_hello_peer},
	{"rate", op_rate},
	{"close", op_close},
	{"poll", op_poll},
	{"ended", op_ended},
	{"stats", op_stats},
};

static int run(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome)
{
	size_t i;

	for (i = 0; i < TV_COUNT(ops); i++) {
		if (strcmp(ops[i].op, r->op) == 0) {
			return ops[i].handler(c, r, o, outcome);
		}
	}
	return tv_errf(outcome, "unknown op %s", r->op);
}

int main(void)
{
	static tv_ctx ctx;

	return tv_pipe_serve(&ctx, run);
}
