/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The client's snapshots (8.3): the INPUT that acknowledges the newest when no INPUT has named it. The rows of a
   snapshot it holds are read in kpnp_client_read.c. */

#include "base/kpnp_arith.h"
#include "conn/kpnp_session_input.h"
#include "conn/kpnp_session_snap_rx.h"
#include "endpoint/kpnp_client_impl.h"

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

/* The longest a hold may last at a link with this snapshot interval and round trip: KPNP_CLI_ACK_HOLD_US, or less where
   the server's next snapshot leaves less room. The server picks the base of a snapshot from the acknowledgements that
   have reached it, and builds one every interval. An acknowledgement sent as soon as the snapshot is complete reaches
   it a round trip after the snapshot left; its phase is how far past the latest build that is, and the slack is what
   remains to the next build. A hold may take the slack less a margin (what the round trip is known to vary by, at least
   an eighth of the interval: rtt less least, the least of a recent window) but at most KPNP_CLI_ACK_HOLD_US, and
   nothing when no more than the margin is left. At a round trip of an interval or more an acknowledgement just past a
   build (a phase below an eighth of the interval) is sent at once as well, so that a little earlier may make that
   build. The round trip is read modulo the interval, so the rule holds at every build the acknowledgement can make. It
   is an estimate: where the round trip varies by more than the margin a hold may still cost a base, and on a link that
   does not vary the margin gives up rides that would have made it (a round trip of 80 ms at an interval of 100 ms sends
   six of ten acknowledgements alone). Without the interval (0) the full hold stands. So it does at a round trip of two
   intervals or more: every base the server can use is then two snapshots old or more, and a base one snapshot newer
   saves little against a datagram for the acknowledgement alone, so the whole hold stands whatever the phase (8.3). */
kpnp_dur_us kpnp_cli_hold_room(kpnp_dur_us interval, kpnp_dur_us rtt, kpnp_dur_us least)
{
	uint64_t eighth = interval.v / 8u;
	uint64_t margin = rtt.v > least.v ? rtt.v - least.v : 0u;
	uint64_t phase;
	uint64_t slack;

	if (interval.v == 0u || rtt.v / 2u >= interval.v) {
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

/* 8.3: end cut to KPNP_CLI_ACK_HOLD_US after the oldest snapshot no INPUT has named became complete, so that a poll
   that comes late holds no longer than the rule allows. */
static void hold_cap(const kpnp_client *c, kpnp_time_us *end)
{
	kpnp_time_us cap;

	if (c->ack_open && kpnp_time_add(c->ack_from, kpnp_dur_of(KPNP_CLI_ACK_HOLD_US), &cap) &&
	    kpnp_time_lt(cap, *end)) {
		*end = cap;
	}
}

/* Whether the acknowledgement waits for a command INPUT at now: the next command is soon (hold_end), no snapshot with
   no base is wanted (the server waits for that INPUT), the newest snapshot has a base, and the hold, started at
   the first poll that found it due with a command soon and ending at most KPNP_CLI_ACK_HOLD_US after the snapshot
   became complete (hold_cap), is not over. */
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
		hold_cap(c, &end);
		if (!kpnp_time_lt(now, end)) {
			return false;
		}
		c->ack_end = end;
		c->ack_held = true;
	}
	return kpnp_time_lt(now, c->ack_end);
}

kpnp_time_us kpnp_cli_snap_wake(const kpnp_client *c)
{
	kpnp_snap_num newest = kpnp_snap_num_of(0u);

	if (c->ack_held) {
		return kpnp_time_lt(c->now, c->ack_end) ? c->ack_end : kpnp_time_never();
	}
	/* a snapshot became complete since the latest poll judged the acknowledgement: a poll judges it now */
	if (c->state == KPNP_CLI_KPNP && c->connected && !kpnp_endpump_closing(&c->conn) && ack_due(c->conn.sess) &&
	    kpnp_session_snap_rx_newest(c->conn.sess, &newest) && newest.v != c->ack_polled.v) {
		return c->now;
	}
	return kpnp_time_never();
}

void kpnp_cli_snap_poll(kpnp_client *c, kpnp_time_us now)
{
	kpnp_session_send_room room;

	if (c->state != KPNP_CLI_KPNP || !c->connected || kpnp_endpump_closing(&c->conn) || !ack_due(c->conn.sess)) {
		c->ack_held = false;
		c->ack_open = false;
		return; /* no INPUT queued names a newer snapshot than it, or none is held */
	}
	(void)kpnp_session_snap_rx_newest(c->conn.sess, &c->ack_polled);
	if (ack_waits(c, now)) {
		return; /* 8.3: the next command INPUT names it */
	}
	kpnp_endpump_send_room(&c->conn, now, &room);
	if (kpnp_session_input_ack(c->conn.sess, &room, now) == KPNP_OK) {
		c->ack_held = false;
		c->ack_open = false;
		kpnp_cli_drain(c); /* the INPUT into delivery, for this poll's datagram */
	}
}
