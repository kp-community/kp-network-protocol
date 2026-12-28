/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The client inside a demo player (kpnp_client_play.h, 13): it opens its connection from the two HELLO records,
   takes the messages of the records through the pump's per-message step, and ends play with its one
   KPNP_CEV_CLOSED. It has no peer: nothing is polled, so nothing is sent, and the time it is given is the
   recording's own, which never falls.

   Limits (13, 4.5). The connection opens with each client limit the lower of the record of kind 1's and the
   player's own, so every structure is sized, and every check made, within what the player took at create. A limit
   the player holds lower is played under while the refusal of a record beyond it can be told from that of a broken
   file: "max_message" (the player's own framing check), "max_classes" (KPNP_DIAG_DECL_LIMIT at a CLASSDEF),
   "max_tables" and "max_table_entries" (KPNP_DIAG_DECL_LIMIT at a TABLEDEF) and "max_table_bytes"
   (KPNP_DIAG_DECL_LIMIT at a TABLESET). Such a refusal ends play with KPNP_DIAG_DEMO_LIMIT; so does a message or a
   TABLEDEF beyond both the player's figure and the recording's own (a broken file), since one refusal is not told
   from the other. Any other limit above the player's ("max_entities", "max_manifest", "max_parts", "history")
   refuses the file at its record of kind 1: its refusal shares a diagnostic with a broken record, or ("history") a
   base further back than the player keeps is dropped, not refused. */

#include "endpoint/kpnp_client_play.h"

#include <string.h>

#include "base/kpnp_diag.h"
#include "base/kpnp_names.h"
#include "conn/kpnp_session.h"
#include "endpoint/kpnp_client_impl.h"
#include "endpoint/kpnp_endpump.h"
#include "kpnp/codec/control.h"
#include "kpnp/codec/frame.h"

/* The limits of the record of kind 1 the player holds lower (kpnp_client.play_lowered). */
#define LOW_MESSAGE 1u
#define LOW_CLASSES 2u
#define LOW_TABLE_BYTES 4u
#define LOW_TABLES 8u
#define LOW_TABLE_ENTRIES 16u

/* ---- the end ---- */

/* The time of the recording, for the events from now on and for the connection's own clock. */
static void set_time(kpnp_client *c, kpnp_time_us now)
{
	c->now = now;
	c->play_time = kpnp_dur_of(now.v);
}

/* The connection's one KPNP_CEV_CLOSED, ended as cause and diag say. A close of this side's own gives reason 1; a
   demo's end gives reason 0. */
static void push_end(kpnp_client *c, uint32_t cause, uint32_t diag, kpnp_time_us now)
{
	kpnp_endclose end;

	memset(&end, 0, sizeof end);
	end.cause = cause;
	end.reason = kpnp_close_reason_of(cause == (uint32_t)KPNP_CAUSE_DEMO ? 0u : KPNP_CLOSE_PROTOCOL);
	end.diag = diag;
	end.when = now;
	kpnp_cli_push_closed(c, &end);
}

/* 5.6: the delivery has closed (a protocol error it was told of, or a fault of this side's own): that end is the
   play's, at once, as it is when this side's CLOSE datagrams have been given, which a player never gives. cause and
   diag stand in when there is no delivery or it has not ended. */
static void end_by_delivery(kpnp_client *c, uint32_t cause, uint32_t diag, kpnp_time_us now)
{
	kpnp_delivery_end_info e;
	kpnp_endclose end;

	if (c->state == KPNP_CLI_KPNP && kpnp_delivery_end(c->conn.d, &e) == KPNP_OK) {
		kpnp_endpump_end_of(&c->conn, &e, &end);
		kpnp_cli_push_closed(c, &end);
		return;
	}
	push_end(c, cause, diag, now);
}

/* 13, 6.5: a protocol error of the recording's: the connection closes with reason 1 and the table's text, as it
   would for the same message from a server, and play ends there. type: the message that broke the rule, or NULL. */
static void protocol_end(kpnp_client *c, uint32_t diag, const kpnp_msg_type *type, kpnp_time_us now)
{
	const kpnp_diag_info *i = kpnp_diag_info_of(diag);

	if (c->state == KPNP_CLI_KPNP) {
		(void)kpnp_delivery_protocol_error(c->conn.d, diag, type, i != NULL ? i->text : kpnp_span_of(NULL, 0u), now);
	}
	end_by_delivery(c, KPNP_CAUSE_PROTOCOL, diag, now);
}

/* 13: a CLOSE in a record of kind 4 is the peer's close: its reason (as a client reports it) and text. */
static void peer_close(kpnp_client *c, kpnp_span body, kpnp_time_us now)
{
	kpnp_close cl;
	kpnp_endclose end;

	memset(&cl, 0, sizeof cl);
	cl.size = (uint32_t)sizeof cl;
	(void)kpnp_close_read(body, &cl); /* never refuses a body */
	memset(&end, 0, sizeof end);
	end.cause = KPNP_CAUSE_PEER;
	end.reason = kpnp_session_map_peer_close(c->conn.sess, cl.reason);
	end.text = kpnp_close_text_shown(cl.text);
	end.when = now;
	kpnp_cli_push_closed(c, &end);
}

/* 13: a play that ends without a message to blame. A diagnostic the table calls a protocol error is a refused file
   or record (cause PROTOCOL); any other, and 0, is the demo's own end (cause DEMO). */
void kpnp_cli_play_end(kpnp_client *c, uint32_t diag, kpnp_time_us now)
{
	const kpnp_diag_info *i = kpnp_diag_info_of(diag);

	if (c->state == KPNP_CLI_ENDED || c->state == KPNP_CLI_OVER) {
		return;
	}
	set_time(c, now);
	kpnp_cli_check_end(c); /* the diagnostics found so far come first */
	if (c->state == KPNP_CLI_ENDED) {
		return; /* the check found the connection's own end and queued its one KPNP_CEV_CLOSED */
	}
	if (i != NULL && i->kind == KPNP_DIAGK_PROTOCOL) {
		protocol_end(c, diag, NULL, now);
	} else {
		push_end(c, KPNP_CAUSE_DEMO, diag, now);
	}
}

/* ---- the connection's start ---- */

/* Whether name is the one extension the library implements (12.4). */
static bool ext_known(kpnp_span name)
{
	return kpnp_span_eq(name, kpnp_span_of(KPNP_HASHFETCH_EXT, sizeof KPNP_HASHFETCH_EXT - 1u));
}

/* Whether the player's list names an extension with a block (needs_block 1) called name. */
static bool lists_block(const kpnp_client *c, kpnp_span name)
{
	size_t i;

	for (i = 0u; i < c->offer.ext_n; i++) {
		if (c->offer.ext[i].needs_block && kpnp_span_eq(kpnp_ext_name_span(&c->offer.ext[i].name), name)) {
			return true;
		}
	}
	return false;
}

/* 4.7, 13: every extension the server's HELLO activates is one the library implements, one the player's list names
   with a block, or one with a base of 0, which numbers nothing and so has no message a reader could fail to skip.
   One the library lacks that has any other base may hold a type the reader cannot skip, and the file is not played. */
static bool exts_playable(const kpnp_client *c, const kpnp_hello *sh)
{
	size_t i;

	for (i = 0u; i < sh->ext_count; i++) {
		kpnp_ext_view v;

		memset(&v, 0, sizeof v);
		v.size = (uint32_t)sizeof v;
		if (kpnp_hello_ext(sh, i, &v) != KPNP_OK || (v.base != 0u && !ext_known(v.name) && !lists_block(c, v.name))) {
			return false;
		}
	}
	return true;
}

/* The base the server's HELLO gives the extension called name; 0 when it lists none of that name or gives it none. */
static uint64_t server_base(const kpnp_hello *sh, kpnp_span name)
{
	size_t i;

	for (i = 0u; i < sh->ext_count; i++) {
		kpnp_ext_view v;

		memset(&v, 0, sizeof v);
		v.size = (uint32_t)sizeof v;
		if (kpnp_hello_ext(sh, i, &v) == KPNP_OK && kpnp_span_eq(v.name, name)) {
			return v.base;
		}
	}
	return 0u;
}

/* Whether the server's HELLO lists name. */
static bool server_lists(const kpnp_hello *sh, kpnp_span name)
{
	size_t i;

	for (i = 0u; i < sh->ext_count; i++) {
		kpnp_ext_view v;

		memset(&v, 0, sizeof v);
		v.size = (uint32_t)sizeof v;
		if (kpnp_hello_ext(sh, i, &v) == KPNP_OK && kpnp_span_eq(v.name, name)) {
			return true;
		}
	}
	return false;
}

/* 13, 4.5: the client limits of the record of kind 1 that the player cannot hold lower (see Limits above) are
   within those it holds. */
static bool limits_within(const kpnp_param_limits *cap, const kpnp_hello *h)
{
	return h->max_entities <= cap->max_entities && h->max_manifest <= cap->max_manifest &&
	       h->history <= cap->history && h->max_parts <= cap->max_parts;
}

/* 13, 4.5: the recorded client's limits o lowered to the player's own where they are above them (the player's
   message figure is its own max_message, kpnp_cli_player_create), the ones lowered remembered; *max_message is
   the "max_message" a record of kind 3 is read by. The others are within the player's (limits_within). */
static void lower_limits(kpnp_client *c, kpnp_param_limits *o, uint64_t *max_message)
{
	const kpnp_param_limits *cap = &c->offer.own;

	c->play_lowered = 0u;
	if (o->max_message > cap->max_message) {
		o->max_message = cap->max_message;
		c->play_lowered |= LOW_MESSAGE;
	}
	if (o->max_classes > cap->max_classes) {
		o->max_classes = cap->max_classes;
		c->play_lowered |= LOW_CLASSES;
	}
	if (o->max_table_bytes > cap->max_table_bytes) {
		o->max_table_bytes = cap->max_table_bytes;
		c->play_lowered |= LOW_TABLE_BYTES;
	}
	if (o->max_tables > cap->max_tables) {
		o->max_tables = cap->max_tables;
		c->play_lowered |= LOW_TABLES;
	}
	if (o->max_table_entries > cap->max_table_entries) {
		o->max_table_entries = cap->max_table_entries;
		c->play_lowered |= LOW_TABLE_ENTRIES;
	}
	*max_message = o->max_message;
}

/* The limits a recorded client stated, as its parameter state takes them (each in the range the HELLO reader
   judged; lower_limits brings the client limits within the player's own). */
static void own_of(const kpnp_hello *h, kpnp_param_limits *o)
{
	memset(o, 0, sizeof *o);
	o->mtu = (uint32_t)h->mtu;
	o->rate = h->rate;
	o->window = h->window;
	o->max_message = h->max_message;
	o->max_table_bytes = h->max_table_bytes;
	o->max_manifest = h->max_manifest;
	o->snap_interval = kpnp_dur_of(h->snap_usec);
	o->ack_delay = kpnp_dur_of(h->ack_delay * 1000u);
	o->max_entities = (uint32_t)h->max_entities;
	o->max_classes = (uint32_t)h->max_classes;
	o->max_tables = (uint32_t)h->max_tables;
	o->max_table_entries = (uint32_t)h->max_table_entries;
	o->history = (uint32_t)h->history;
	o->max_parts = (uint32_t)h->max_parts;
}

/* The extensions the recorded client offered that the server's HELLO lists (listed true) or does not, added to ext
   after its first n while there is room; how many ext then holds. */
static size_t offered_add(const kpnp_hello *ch, const kpnp_hello *sh, bool listed, kpnp_param_ext *ext, size_t n)
{
	size_t i;

	for (i = 0u; i < ch->ext_count && n < KPNP_PARAMS_MAX_EXT; i++) {
		kpnp_ext_view v;

		memset(&v, 0, sizeof v);
		v.size = (uint32_t)sizeof v;
		if (kpnp_hello_ext(ch, i, &v) != KPNP_OK || server_lists(sh, v.name) != listed) {
			continue;
		}
		memset(&ext[n], 0, sizeof ext[n]);
		if (kpnp_ext_name_parse(v.name, &ext[n].name) == KPNP_OK) {
			ext[n].bytes = v.bytes;
			n++;
		}
	}
	return n;
}

/* 4.5, 4.7: every extension the recorded client offered whose name has the syntax of 4.7, into ext (their bytes in
   the HELLO's body), each as needing no block; mark_blocks then marks those the player's list names with a block
   (exts_playable let through only those, those the library implements, which need none, and those at base 0). A
   client may have listed more than the parameter state holds, so those the server's HELLO lists come first and every
   one it activates is in the offer; how many. */
static size_t offered_exts(const kpnp_hello *ch, const kpnp_hello *sh, kpnp_param_ext *ext)
{
	return offered_add(ch, sh, false, ext, offered_add(ch, sh, true, ext, 0u));
}

/* 4.7: the first n offers in ext that the server's HELLO gave a base, and the player's list names with a block, are
   offered as needing one, so that the parameter state keeps the server's base; every other needs none. */
static void mark_blocks(const kpnp_client *c, const kpnp_hello *sh, kpnp_param_ext *ext, size_t n)
{
	size_t i;

	for (i = 0u; i < n; i++) {
		kpnp_span name = kpnp_ext_name_span(&ext[i].name);

		ext[i].needs_block = server_base(sh, name) != 0u && lists_block(c, name);
	}
}

/* 4.1, 4.5: what the recorded client stated: its limits, the versions it offered, its software and the extensions
   it offered. The spans point into its HELLO's body. */
static void offer_of(const kpnp_client *c, const kpnp_hello *ch, const kpnp_hello *sh, kpnp_param_ext *ext,
	kpnp_cli_offer *off)
{
	size_t i;

	memset(off, 0, sizeof *off);
	own_of(ch, &off->own);
	off->versions.size = (uint32_t)sizeof off->versions;
	off->versions.count = ch->offered_count;
	for (i = 0u; i < ch->offered_count && i < KPNP_CONNECT_VERSIONS_MAX; i++) {
		off->versions.v[i] = ch->offered[i];
	}
	off->software = ch->software;
	off->ext = ext;
	off->ext_n = offered_exts(ch, sh, ext);
	mark_blocks(c, sh, ext, off->ext_n);
}

/* Both bodies read: the client's as a client's, the server's as a server's. */
static kpnp_result hellos_read(kpnp_span client_hello, kpnp_span server_hello, kpnp_hello *ch, kpnp_hello *sh)
{
	kpnp_result r;

	memset(ch, 0, sizeof *ch);
	memset(sh, 0, sizeof *sh);
	ch->size = (uint32_t)sizeof *ch;
	sh->size = (uint32_t)sizeof *sh;
	r = kpnp_hello_read(client_hello, KPNP_FROM_CLIENT, ch);
	if (r == KPNP_OK) {
		r = kpnp_hello_read(server_hello, KPNP_FROM_SERVER, sh);
	}
	return r;
}

/* The connection opened as the accepting answer opens a client's: its state, the first datagram (a player has none
   to wait for), the reader's rule for the first LEVEL, and the limits the recorded client had. */
static void connected(kpnp_client *c, kpnp_proto_ver version, const kpnp_cli_offer *off)
{
	c->cid = kpnp_conn_id_of(0u);
	c->version = version;
	c->answered = c->now;
	c->got_dgram = true;
	c->state = KPNP_CLI_KPNP;
	c->offer.own = off->own;
	c->offer.versions = off->versions;
	(void)kpnp_session_set_demo_reader(c->conn.sess); /* a client's session, before any LEVEL */
}

/* 13: the server's HELLO as the first message of stream 0, in the player's datagram number
   KPNP_CLI_PLAY_SEQ_HELLO. */
static kpnp_result give_hello(kpnp_client *c, kpnp_span server_hello)
{
	const kpnp_endsink k = {.f = kpnp_cli_sink, .owner = c, .ring = &c->ring, .store = &c->store, .tap = NULL};
	kpnp_delivery_msg m;
	kpnp_result r;

	memset(&m, 0, sizeof m);
	m.type = kpnp_msg_type_of(KPNP_MSG_HELLO);
	m.place = KPNP_PLACE_S0;
	m.stream = kpnp_stream_id_of(0u);
	m.body = server_hello;
	m.seq = kpnp_seq_of(KPNP_CLI_PLAY_SEQ_HELLO);
	r = kpnp_endpump_give(&c->conn, &m, c->now, &k);
	kpnp_cli_check_end(c);
	if (r != KPNP_OK && c->state == KPNP_CLI_KPNP) {
		end_by_delivery(c, KPNP_CAUSE_FAULT, KPNP_DIAG_OWN_FAULT, c->now);
	}
	return r;
}

/* 4.2, 4.5: the connection, opened as a client opens it on an accepting answer, with the recorded client's offer. A
   refusal is the file's, but for the allocator's. */
static kpnp_result open_with_offer(kpnp_client *c, const kpnp_hello *sh, const kpnp_cli_offer *off)
{
	kpnp_result r = KPNP_E_INVALID; /* a version the library does not implement */

	if (sh->offered[0].v == KPNP_CLI_VERSION_IMPLEMENTED) {
		r = kpnp_cli_open_with(c, kpnp_conn_id_of(0u), sh->offered[0], off);
	}
	if (r == KPNP_OK) {
		connected(c, sh->offered[0], off);
		return KPNP_OK;
	}
	if (r == KPNP_E_NOMEM) {
		push_end(c, KPNP_CAUSE_FAULT, KPNP_DIAG_OWN_FAULT, c->now);
		return r;
	}
	kpnp_cli_play_end(c, KPNP_DIAG_DEMO_REFUSED, c->now);
	return KPNP_E_PROTOCOL;
}

/* 13, 4.5 */
kpnp_result kpnp_cli_play_hello(kpnp_client *c, kpnp_span client_hello, kpnp_span server_hello, kpnp_time_us now,
	uint64_t *max_message)
{
	kpnp_param_ext ext[KPNP_PARAMS_MAX_EXT];
	kpnp_cli_offer off;
	kpnp_hello ch;
	kpnp_hello sh;
	kpnp_result r;

	if (c->state != KPNP_CLI_NEW) {
		return KPNP_E_STATE;
	}
	set_time(c, now); /* CONNECTED, and an end found here, carry the time of the second record */
	if (hellos_read(client_hello, server_hello, &ch, &sh) != KPNP_OK) {
		kpnp_cli_play_end(c, KPNP_DIAG_DEMO_REFUSED, c->now);
		return KPNP_E_PROTOCOL;
	}
	if (!limits_within(&c->offer.own, &ch)) {
		kpnp_cli_play_end(c, KPNP_DIAG_DEMO_LIMIT, c->now);
		return KPNP_E_LIMIT;
	}
	if (!exts_playable(c, &sh)) {
		kpnp_cli_play_end(c, KPNP_DIAG_DEMO_EXT, c->now);
		return KPNP_E_CLOSED;
	}
	offer_of(c, &ch, &sh, ext, &off);
	lower_limits(c, &off.own, max_message);
	r = open_with_offer(c, &sh, &off);
	return r == KPNP_OK ? give_hello(c, server_hello) : r;
}

/* ---- the messages ---- */

/* 13, 6.5: STREAM and PAD are in no record, and neither is a CLOSE of stream 0; a CLOSE of a record of kind 4 is the
   peer's, and play ends there. KPNP_OK: the message goes to the session. */
static kpnp_result record_rule(kpnp_client *c, const kpnp_delivery_msg *m, kpnp_time_us now)
{
	if (m->type.v == KPNP_MSG_CLOSE && m->place == KPNP_PLACE_D) {
		peer_close(c, m->body, now);
		return KPNP_E_CLOSED;
	}
	if (m->type.v == KPNP_MSG_STREAM || m->type.v == KPNP_MSG_PAD || m->type.v == KPNP_MSG_CLOSE) {
		protocol_end(c, KPNP_DIAG_WRONG_PLACE, &m->type, now);
		return KPNP_E_PROTOCOL;
	}
	return KPNP_OK;
}

/* 13, 7.6: the message of type t just refused went beyond a limit the player holds lower (see Limits above): play
   ends there with KPNP_DIAG_DEMO_LIMIT, the refusal's own diagnostic counted and not given as an event. False for
   any other refusal. */
static bool lowered_end(kpnp_client *c, kpnp_msg_type t, kpnp_time_us now)
{
	kpnp_delivery_end_info e;
	uint32_t low = 0u;

	if (kpnp_delivery_end(c->conn.d, &e) != KPNP_OK || e.diag != KPNP_DIAG_DECL_LIMIT) {
		return false;
	}
	if (t.v == KPNP_MSG_CLASSDEF) {
		low = LOW_CLASSES;
	} else if (t.v == KPNP_MSG_TABLESET) {
		low = LOW_TABLE_BYTES;
	} else if (t.v == KPNP_MSG_TABLEDEF) {
		low = LOW_TABLES | LOW_TABLE_ENTRIES; /* either: one refusal for both */
	}
	if ((c->play_lowered & low) == 0u) {
		return false;
	}
	push_end(c, KPNP_CAUSE_DEMO, KPNP_DIAG_DEMO_LIMIT, now);
	return true;
}

/* 13 */
kpnp_result kpnp_cli_play_msg(kpnp_client *c, const kpnp_delivery_msg *m, kpnp_time_us now)
{
	const kpnp_endsink k = {.f = kpnp_cli_sink, .owner = c, .ring = &c->ring, .store = &c->store, .tap = NULL};
	kpnp_result r;

	if (c->state != KPNP_CLI_KPNP) {
		return KPNP_E_CLOSED;
	}
	set_time(c, now);
	r = record_rule(c, m, now);
	if (r != KPNP_OK) {
		return r;
	}
	r = kpnp_endpump_give(&c->conn, m, now, &k);
	if (r == KPNP_E_PROTOCOL && lowered_end(c, m->type, now)) {
		return KPNP_E_LIMIT;
	}
	kpnp_cli_check_end(c); /* the diagnostics it found, as events */
	if (r != KPNP_OK && c->state == KPNP_CLI_KPNP) {
		end_by_delivery(c, KPNP_CAUSE_FAULT, KPNP_DIAG_OWN_FAULT, now);
	}
	return r;
}

/* 13, 6.2 */
kpnp_result kpnp_cli_play_too_long(kpnp_client *c, kpnp_time_us now)
{
	if ((c->play_lowered & LOW_MESSAGE) != 0u) {
		kpnp_cli_play_end(c, KPNP_DIAG_DEMO_LIMIT, now);
		return KPNP_E_LIMIT;
	}
	kpnp_cli_play_end(c, KPNP_DIAG_STREAM_MAX_MESSAGE, now);
	return KPNP_E_PROTOCOL;
}

/* Whether a KPNP_CEV_SNAPSHOT event, or the KPNP_CEV_EVENT of a record, waits untaken in the ring. */
static bool level_bound_waits(const kpnp_client *c)
{
	size_t i;

	for (i = 0u; i < c->ring.n; i++) {
		const kpnp_cli_event *e = &c->ev[(c->ring.head + i) % c->ring.cap];

		if (e->ev.kind == KPNP_CEV_SNAPSHOT || (e->record && e->ev.kind != 0u)) {
			return true;
		}
	}
	return false;
}

/* 13: a snapshot, and the record of an event, is taken before the next record plays, as a live client's is before
   its next datagram: a LEVEL played behind its event would drop it (the record's classes, the snapshot itself), and
   later SNAPs could push the snapshot out of the history. */
bool kpnp_cli_play_room(const kpnp_client *c)
{
	return kpnp_endring_room(&c->ring) >= KPNP_ENDPUMP_STEP && !c->conn.backlog && !level_bound_waits(c);
}
