/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The client's snapshots (8.1, 8.3): the rows of one it holds, read through the bindings, and the INPUT that
   acknowledges the newest when no INPUT has named it. */

#include <string.h>

#include "base/kpnp_arith.h"
#include "codec/kpnp_bind.h"
#include "codec/kpnp_rowpack.h"
#include "conn/kpnp_session_decl.h"
#include "conn/kpnp_session_input.h"
#include "conn/kpnp_session_snap_rx.h"
#include "endpoint/kpnp_client_impl.h"
#include "endpoint/kpnp_endargs.h"

/* ---- reading a snapshot ---- */

/* 8.1: before any row is written, every class among the snapshot's rows, the player's included when its row is
   given, whose binding's rows are larger than out->row_stride: KPNP_E_INVALID. */
static kpnp_result read_strides(const kpnp_client *c, const kpnp_snapdec_snap *snap, const kpnp_rows_out *out)
{
	size_t i;

	for (i = out->player_row != NULL ? 0u : 1u; i <= snap->count; i++) {
		kpnp_snapdec_row row;
		size_t size = 0u;

		if (kpnp_snapdec_row_at(snap, i, &row) != KPNP_OK) {
			return KPNP_E_STATE;
		}
		if (kpnp_session_decl_binding(c->conn.sess, row.cls, &size) != NULL && size > out->row_stride) {
			return KPNP_E_INVALID;
		}
	}
	return KPNP_OK;
}

/* The caller's row of entry i of the snapshot (0: the player's), NULL for none: entity i - 1 lies at
   (i - 1) * row_stride in out->rows, which holds capacity rows; i - 1 is below count, which is at most capacity, so
   the offset stays in the caller's array. */
static void *read_dst(const kpnp_rows_out *out, size_t i)
{
	if (i == 0u) {
		return out->player_row;
	}
	return out->rows != NULL ? (uint8_t *)out->rows + (i - 1u) * out->row_stride : NULL;
}

/* 8.1, 16: entry i of the snapshot into the caller's row through the class's binding, its "event" put back (zero
   for an entity the snapshot carried no record of). An entity of a class with no binding: its class reported, its
   row zeroed. KPNP_E_CANNOT_HOLD: a value its member cannot hold. */
static kpnp_result read_row(const kpnp_client *c, const kpnp_snapdec_snap *snap, size_t i, kpnp_rows_out *out)
{
	kpnp_wval wire[KPNP_CLASS_MAX_FIELDS];
	uint8_t none = 0u; /* a row of no bytes: the binding holds no member, and writes nothing */
	const kpnp_rec_ctx *ctx = kpnp_session_decl_rec_ctx(c->conn.sess);
	const kpnp_class *cls;
	const kpnp_binding *b;
	kpnp_snapdec_row row;
	size_t size = 0u;
	size_t kept;
	void *dst = read_dst(out, i);

	if (ctx == NULL || kpnp_snapdec_row_at(snap, i, &row) != KPNP_OK) {
		return KPNP_E_STATE;
	}
	if (i != 0u) {
		out->entities[i - 1u] = row.entity;
		out->class_of[i - 1u] = row.cls;
	}
	b = kpnp_session_decl_binding(c->conn.sess, row.cls, &size);
	if (b == NULL || dst == NULL) {
		if (i != 0u && dst != NULL) {
			memset(dst, 0, out->row_stride);
		}
		return KPNP_OK;
	}
	cls = ctx->class_of(ctx->user, row.cls);
	if (cls == NULL || kpnp_rowpack_unpack(cls, row.packed, wire) != KPNP_OK) {
		return KPNP_E_STATE; /* a row the decoder holds is of a class of the level */
	}
	kept = kpnp_rowpack_kept_out(cls);
	if (kept != KPNP_ROWPACK_NONE) {
		wire[kept].v = row.event;
	}
	return kpnp_bind_to_row(b, wire, size != 0u ? dst : &none);
}

/* 8.1 */
kpnp_result kpnp_client_snapshot_read(const kpnp_client *c, kpnp_snap_num n, kpnp_rows_out *out)
{
	kpnp_snapdec_snap snap;
	kpnp_snapdec_row player;
	kpnp_result r;
	size_t i;

	if (c == NULL || out == NULL) {
		return KPNP_E_INVALID;
	}
	r = kpnp_args_snapshot_read(n, out);
	if (r != KPNP_OK) {
		return r;
	}
	if (c->state == KPNP_CLI_OVER) {
		return KPNP_E_CLOSED;
	}
	/* 8.3: no connection, a snapshot given up, never complete, or of a level before */
	if (c->conn.sess == NULL || kpnp_session_snap_rx_get(c->conn.sess, n, &snap) != KPNP_OK ||
	    kpnp_snapdec_row_at(&snap, 0u, &player) != KPNP_OK) {
		return KPNP_E_STATE;
	}
	out->player_class = player.cls;
	out->count = snap.count;
	if (snap.count > out->capacity) {
		return KPNP_E_BUFFER;
	}
	r = read_strides(c, &snap, out);
	for (i = 0u; r == KPNP_OK && i <= snap.count; i++) {
		r = read_row(c, &snap, i, out);
	}
	return r;
}

/* ---- acknowledging ---- */

/* Whether a snapshot held complete is newer than the one held when the newest INPUT was queued. */
static bool newer_than_seen(const kpnp_session *sess, kpnp_snap_num newest)
{
	kpnp_snap_num seen = kpnp_snap_num_of(0u);

	return !kpnp_session_input_snap_seen(sess, &seen) || kpnp_snap_num_lt(seen, newest);
}

/* Whether an INPUT is due that only acknowledges: while a snapshot with no base is wanted (8.3, 13), one that
   names none, when the newest INPUT named a snapshot or a snapshot with a base has been completed since it, so that
   a lost INPUT is followed by another while the server goes on with its base; else one that names the newest
   snapshot held, when it is above the one the newest INPUT named. */
static bool ack_due(const kpnp_session *sess)
{
	kpnp_snap_num newest = kpnp_snap_num_of(0u);
	kpnp_snap_num told = kpnp_snap_num_of(0u);
	bool has_told = kpnp_session_input_snap_told(sess, &told);
	bool has_newest = kpnp_session_snap_rx_newest(sess, &newest);

	if (kpnp_session_snap_rx_nobase_wanted(sess)) {
		return has_told || (has_newest && newer_than_seen(sess, newest));
	}
	return has_newest && !(has_told && !kpnp_snap_num_lt(told, newest));
}

/* The longest a hold may last at a link with this snapshot interval and round trip: KPNP_CLI_ACK_HOLD_US, or less
   where the server's next snapshot leaves less room. The server picks the base of a snapshot from the
   acknowledgements that have reached it, and builds one every interval. An acknowledgement sent as soon as the
   snapshot is complete reaches it a round trip after the snapshot left; its phase is how far past the latest build
   that is, and the slack is what remains to the next build. A hold may take the slack less a margin (what the round
   trip is known to vary by, at least an eighth of the interval: rtt less least) but at most
   KPNP_CLI_ACK_HOLD_US, and nothing when no more than the margin is left. At a round trip of an interval or more an
   acknowledgement just past a build (a phase below an eighth of the interval) is sent at once as well, so that a
   little earlier may make that build. The round trip is read modulo the interval, so the rule holds at every build
   the acknowledgement can make. It is an estimate: where the round trip varies by more than the margin a hold may
   still cost a base, and on a link that does not vary the margin gives up rides that would have made it (a round
   trip of 80 ms at an interval of 100 ms sends six of ten acknowledgements alone). Without the interval
   (0) the full hold stands. */
kpnp_dur_us kpnp_cli_hold_room(kpnp_dur_us interval, kpnp_dur_us rtt, kpnp_dur_us least)
{
	uint64_t eighth = interval.v / 8u;
	uint64_t margin = rtt.v > least.v ? rtt.v - least.v : 0u;
	uint64_t phase;
	uint64_t slack;

	if (interval.v == 0u) {
		return kpnp_dur_of(KPNP_CLI_ACK_HOLD_US);
	}
	margin = margin > eighth ? margin : eighth;
	phase = rtt.v % interval.v;
	slack = interval.v - phase;
	if ((rtt.v >= interval.v && phase < eighth) || slack <= margin) {
		return kpnp_dur_of(0u);
	}
	slack -= margin;
	return kpnp_dur_of(slack < KPNP_CLI_ACK_HOLD_US ? slack : KPNP_CLI_ACK_HOLD_US);
}

/* The limit of this connection's hold (kpnp_cli_hold_room): KPNP_CLI_ACK_HOLD_US without a round trip sample or a
   "snap_usec" from the server. */
static kpnp_dur_us hold_limit(const kpnp_client *c)
{
	kpnp_dur_us rtt = kpnp_dur_of(0u);
	kpnp_dur_us least = kpnp_dur_of(0u);
	kpnp_dur_us interval = kpnp_dur_of(0u);

	if (!kpnp_delivery_rtt(c->conn.d, &rtt, &least) ||
	    !kpnp_params_peer_snap_sent(kpnp_session_params(c->conn.sess), &interval)) {
		return kpnp_dur_of(KPNP_CLI_ACK_HOLD_US);
	}
	return kpnp_cli_hold_room(interval, rtt, least);
}

/* Whether commands flow and the next is due within limit of now, and when a hold that begins now ends: the two
   newest were queued a gap apart (cmd_gap), the newest at cmd_at less than one and a half gaps ago, and it is not
   more than limit to the end of a gap from it. The hold ends when the command is half a gap late, or at limit,
   whichever is first: a player who stops at 250 frames a second waits 6 ms, not the whole hold. A player who has
   stopped, and one who commands slower than limit, are not soon. */
static bool hold_end(const kpnp_client *c, kpnp_time_us now, kpnp_time_us *end)
{
	uint64_t since = kpnp_time_since(now, c->cmd_at).v;
	uint64_t gap = c->cmd_gap.v;
	uint64_t limit;
	uint64_t wait;

	if (gap == 0u || since >= gap + gap / 2u) {
		return false;
	}
	limit = hold_limit(c).v;
	if (since < gap && gap - since > limit) {
		return false;
	}
	wait = gap + gap / 2u - since; /* to the command at half a gap late */
	wait = wait < limit ? wait : limit;
	return wait != 0u && kpnp_time_add(now, kpnp_dur_of(wait), end);
}

/* Whether the newest snapshot held was sent with no base: the server sends whole snapshots until it is
   acknowledged, so it is not held. */
static bool newest_has_no_base(const kpnp_session *sess)
{
	kpnp_snap_num newest = kpnp_snap_num_of(0u);
	kpnp_snapdec_snap snap;

	return kpnp_session_snap_rx_newest(sess, &newest) && kpnp_session_snap_rx_get(sess, newest, &snap) == KPNP_OK &&
	       kpnp_snap_num_is_none(snap.base);
}

/* Whether the acknowledgement waits for a command INPUT at now: the next command is soon (hold_end), no snapshot with
   no base is wanted (the server waits for that INPUT), the newest snapshot has a base, and the hold, started at
   the first poll that found it due with a command soon, is not over. */
static bool ack_waits(kpnp_client *c, kpnp_time_us now)
{
	kpnp_time_us end;

	if (kpnp_session_snap_rx_nobase_wanted(c->conn.sess) || newest_has_no_base(c->conn.sess)) {
		return false;
	}
	if (!c->ack_held) {
		if (!hold_end(c, now, &end)) {
			return false;
		}
		c->ack_end = end;
		c->ack_held = true;
	}
	return kpnp_time_lt(now, c->ack_end);
}

kpnp_time_us kpnp_cli_snap_wake(const kpnp_client *c)
{
	return c->ack_held && kpnp_time_lt(c->now, c->ack_end) ? c->ack_end : kpnp_time_never();
}

void kpnp_cli_snap_poll(kpnp_client *c, kpnp_time_us now)
{
	kpnp_session_send_room room;

	if (c->state != KPNP_CLI_KPNP || !c->connected || kpnp_endpump_closing(&c->conn) || !ack_due(c->conn.sess)) {
		c->ack_held = false;
		return; /* no INPUT queued names a newer snapshot than it, or none is held */
	}
	if (ack_waits(c, now)) {
		return; /* 8.3: the next command INPUT names it */
	}
	kpnp_endpump_send_room(&c->conn, now, &room);
	if (kpnp_session_input_ack(c->conn.sess, &room, now) == KPNP_OK) {
		c->ack_held = false;
		kpnp_cli_drain(c); /* the INPUT into delivery, for this poll's datagram */
	}
}
