/* SPDX-License-Identifier: GPL-2.0-or-later */
/* kpnp-peer's client role (peer.h, peer_roles.h): the engine of a client over the library's public interface,
   bound to the classes of its profile (--classes) and stating the limits of its command line. It asks the server
   for a challenge, sends the connect request with the connect word (4.1), gives the server's answer to the library
   (4.3), enters each level it is sent, fetches the files of the manifest in-band, hands every snapshot it completes
   to the judge, and connects again after a close with reason 6 (11.3). It can record the run as a demo. With
   connection_only it judges the connection alone and binds no class, so that any KPNP server can be its peer. Time
   is the caller's: peer_cli_step is given a clock.

   Files are judged by progress: a file asked for passes when it is done, or when, at the end of the connection, its
   transfer is still moving. Moving is both of: stream 1, which carries the files, never went without delivering
   bytes for longer than the stall limit since the level's first file was asked for, the end included (a transfer
   that stops for longer fails, also when it resumed), and its bytes since then are at least 1/FILE_PACE_SHARE of
   what the stated rate allows over that time less the other bytes received meanwhile (the snapshots, events and
   every head). The stall limit is FILE_STALL_US, or the time FILE_STALL_DGRAMS datagrams of the stated mtu take at
   the stated rate when that is longer. When other traffic fills the rate, the pace test asks for nothing and only
   the stall limit judges; the pace test also takes the server to send at the stated rate, so a client of a server
   that sends slower states a rate no higher. Over the run, files done and files moving at the end must reach
   --files. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kpnp/diag.h"
#include "kpnp_malloc_alloc.h"
#include "kpnp_os_random.h"
#include "kpnp_test_files.h"
#include "kpnp_test_oob.h"
#include "peer_roles.h"

#define REQ_BYTES 640u
#define DG_BYTES 2048u
#define DEMO_TAKE_BYTES 4096u
#define DEMO_READ_BYTES 4096u
#define POLLS_MAX 64u
#define DATAGRAMS_MAX 64u
#define RESEND_US UINT64_C(250000)
#define CONNECT_TRIES 4u /* connect requests sent with one challenge before asking for a new one (4.4) */
#define FILE_STALL_US UINT64_C(3000000)
#define FILE_STALL_DGRAMS 8u
#define FILE_PACE_SHARE 4u

typedef enum cli_state { CS_CHALLENGE = 0, CS_CONNECT, CS_LIVE, CS_OVER } cli_state;

struct peer_cli {
	const peer_opts *o;
	peer_log *l;
	uint32_t index;
	peer_udp *udp;
	kpnp_addr server;
	kpnp_allocator alloc;
	kpnp_random rnd;
	kpnp_limits lim;
	kpnp_proto_ver ver;
	kpnp_client *c;
	peer_judge *judge;
	cli_state state;
	uint64_t now;
	uint64_t t0;
	uint64_t resend_at;
	uint32_t connect_tries;
	uint8_t req[REQ_BYTES];
	size_t req_n;
	bool started;
	bool closed;
	bool finishing;
	bool clean;
	uint32_t levels;      /* levels entered (kpnp_client_enter taken), over the run */
	uint32_t levels_conn; /* levels entered on this connection */
	uint32_t snaps;       /* snapshots completed, over the run */
	uint32_t snap_mark;   /* snaps when the last level was entered */
	bool snap_wait;       /* a level was entered on this connection: a snapshot must follow it */
	uint32_t files_done;
	uint32_t files_wanted_lv; /* files asked for on the current level */
	uint32_t files_done_lv;   /* and done */
	uint64_t file_since;      /* when the level's first file was asked for */
	uint64_t file_recv_since; /* the connection's bytes received then */
	uint64_t file_s1_since;   /* and its stream 1 bytes delivered */
	uint64_t file_s1_seen;    /* the most stream 1 bytes delivered seen since */
	uint64_t file_moved;      /* when a transfer last moved: a file asked for, stream 1 bytes, or a file done */
	uint64_t file_gap;        /* the longest time the transfer did not move, since the level's first file */
	char file_why[160];       /* why the files failed at the end of the last connection, empty when they did not */
	uint32_t reconnects;
	uint32_t bad;
	char why[160];
	FILE *demo;
	bool recording;
	bool recorded;
	uint8_t dg[DG_BYTES];
	uint8_t oob[DG_BYTES];
	uint8_t chunk[PEER_FILE_CHUNK];
};

static void note(peer_cli *c, const char *what, const char *detail)
{
	peer_log_event(c->l, c->started ? c->now - c->t0 : 0u, "client", c->index, what, detail);
}

static void fault(peer_cli *c, const char *what, int64_t code)
{
	char detail[96];

	(void)snprintf(detail, sizeof detail, "%s (%lld)", what, (long long)code);
	if (c->bad++ == 0u) {
		(void)snprintf(c->why, sizeof c->why, "%s", detail);
	}
	note(c, "fault", detail);
}

/* ---- the demo ---- */

/* One take into buf, or, when the first waiting record needs more room, into a block of its size. */
static kpnp_result demo_take_one(peer_cli *c, uint8_t *buf, size_t cap)
{
	size_t len = 0u;
	kpnp_result r = kpnp_client_demo_take(c->c, kpnp_mspan_of(buf, cap), &len);
	uint8_t *big;

	if (r == KPNP_E_BUFFER) {
		big = malloc(len);
		r = big != NULL ? kpnp_client_demo_take(c->c, kpnp_mspan_of(big, len), &len) : KPNP_E_NOMEM;
		if (r == KPNP_OK && fwrite(big, 1u, len, c->demo) != len) {
			r = KPNP_E_INVALID;
		}
		free(big);
		return r;
	}
	if (r == KPNP_OK && fwrite(buf, 1u, len, c->demo) != len) {
		r = KPNP_E_INVALID;
	}
	return r;
}

/* Every byte waiting written to the file. KPNP_E_NOMEM (the recording ended without its record of kind 5) is a
   fault, as is a file that cannot be written. */
static void demo_take(peer_cli *c)
{
	uint8_t buf[DEMO_TAKE_BYTES];
	kpnp_result r = KPNP_OK;

	while (r == KPNP_OK && c->recorded && c->demo != NULL) {
		r = demo_take_one(c, buf, sizeof buf);
	}
	if (r == KPNP_E_NOMEM) {
		fault(c, "the recording ended without its last record", (int64_t)r);
	} else if (r == KPNP_E_INVALID) {
		fault(c, "the demo file could not be written", 0);
	} else if (r != KPNP_OK && r != KPNP_EMPTY) {
		fault(c, "kpnp_client_demo_take", (int64_t)r);
	}
}

static void demo_start(peer_cli *c)
{
	kpnp_result r;

	if (c->o->demo == NULL || c->recorded || c->index != 0u) {
		return;
	}
	c->demo = fopen(c->o->demo, "wb");
	r = c->demo != NULL ? kpnp_client_demo_start(c->c, 0u, kpnp_time_of(c->now)) : KPNP_E_STATE;
	c->recorded = r == KPNP_OK;
	c->recording = c->recorded;
	if (r != KPNP_OK) {
		fault(c, "the demo did not start", (int64_t)r);
	}
}

/* The recording ended (stopped here while the connection lasts; the library ends it with the connection), its last
   bytes taken and the file closed, before the client that holds them is closed or destroyed. */
static void demo_finish(peer_cli *c)
{
	if (c->recording) {
		c->recording = false;
		if (!c->closed && kpnp_client_demo_stop(c->c) != KPNP_OK) {
			fault(c, "kpnp_client_demo_stop", 0);
		}
	}
	demo_take(c);
	if (c->demo != NULL) {
		if (fclose(c->demo) != 0) {
			fault(c, "the demo file could not be closed", 0);
		}
		c->demo = NULL;
	}
}

/* ---- events ---- */

/* The level's first file asked for: where its progress is measured from. */
static void files_begin(peer_cli *c)
{
	kpnp_conn_stats st;

	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	(void)kpnp_client_conn_stats(c->c, &st); /* left zero when it fails */
	c->file_since = c->now;
	c->file_recv_since = st.bytes_received;
	c->file_s1_since = st.stream1_delivered;
	c->file_s1_seen = st.stream1_delivered;
	c->file_gap = 0u;
}

static void file_want(peer_cli *c, const kpnp_client_event *ev)
{
	kpnp_file_answer a;
	kpnp_result r;

	memset(&a, 0, sizeof a);
	a.size = (uint32_t)sizeof a;
	a.entry = ev->u.file_want.entry;
	a.serial = ev->u.file_want.serial;
	a.answer = KPNP_FILE_FETCH;
	r = kpnp_client_file_answer(c->c, &a);
	if (r != KPNP_OK) {
		fault(c, "kpnp_client_file_answer", (int64_t)r);
		return;
	}
	if (c->files_wanted_lv++ == 0u) {
		files_begin(c);
	}
	c->file_moved = c->now;
}

/* Stream 1 delivered s1 bytes in all, more than seen: the transfer moved now, and the time since it last moved is a
   gap. */
static void files_moved(peer_cli *c, uint64_t s1)
{
	uint64_t gap = c->now > c->file_moved ? c->now - c->file_moved : 0u;

	c->file_gap = gap > c->file_gap ? gap : c->file_gap;
	c->file_s1_seen = s1;
	c->file_moved = c->now;
}

/* While a file of the level is not done: when stream 1 delivered more, the transfer moved. */
static void files_watch(peer_cli *c)
{
	kpnp_conn_stats st;

	if (c->c == NULL || c->closed || c->files_done_lv >= c->files_wanted_lv) {
		return;
	}
	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	if (kpnp_client_conn_stats(c->c, &st) == KPNP_OK && st.stream1_delivered > c->file_s1_seen) {
		files_moved(c, st.stream1_delivered);
	}
}

/* 12.3: the bytes of a file of the peer's own server are those its seed gives. */
static void file_data(peer_cli *c, const kpnp_client_event *ev)
{
	const kpnp_span d = ev->u.file_data.data;

	if (c->o->files == 0u || c->o->connection_only) {
		return;
	}
	if (d.n > sizeof c->chunk) {
		fault(c, "a FILEDATA of more than 16384 bytes", (int64_t)d.n);
		return;
	}
	kpnp_test_file_bytes(peer_file_seed(c->o->judge_seed), ev->u.file_data.entry.v, ev->u.file_data.offset.v,
		c->chunk, d.n);
	if (d.n != 0u && memcmp(d.p, c->chunk, d.n) != 0) {
		fault(c, "file bytes differ from the seed's", (int64_t)ev->u.file_data.entry.v);
	}
}

static void client_diag(peer_cli *c, const kpnp_client_event *ev)
{
	const kpnp_diag_info *d = kpnp_diag_info_of(ev->u.diagnostic.diag);

	note(c, "diag", d != NULL ? "diagnostic" : "unknown diagnostic");
	if (d != NULL && (d->kind == KPNP_DIAGK_PROTOCOL || d->kind == KPNP_DIAGK_ENDED)) {
		fault(c, "a diagnostic that ends the connection", (int64_t)d->diag);
	}
}

/* A snapshot must have followed the level entered last on this connection. */
static void check_level_snapshots(peer_cli *c, const char *what)
{
	if (c->snap_wait && c->snaps == c->snap_mark) {
		fault(c, what, (int64_t)c->levels);
	}
}

/* 11.1: a level is counted when it is entered. */
static void level_ready(peer_cli *c, const kpnp_client_event *ev)
{
	if (kpnp_client_enter(c->c, ev->u.ready.serial) != KPNP_OK) {
		fault(c, "kpnp_client_enter", 0);
		return;
	}
	check_level_snapshots(c, "a level was left with no snapshot");
	c->levels++;
	c->levels_conn++;
	c->snap_mark = c->snaps;
	c->snap_wait = true;
}

static void snapshot(peer_cli *c, const kpnp_client_event *ev)
{
	c->snaps++;
	if (!c->o->connection_only) {
		peer_judge_snapshot(c->judge, c->c, ev->u.snapshot.number, ev->u.snapshot.base,
			ev->u.snapshot.tick);
	}
}

static void reconnect(peer_cli *c);

/* a - b, or 0 when b is larger. */
static uint64_t less(uint64_t a, uint64_t b)
{
	return a > b ? a - b : 0u;
}

/* At the end of a connection: the level's files not done must still be moving (see the head of this file), else
   file_why says why. end is the connection's statistics at its end, NULL when there are none. */
static void files_judge(peer_cli *c, const kpnp_conn_stats *end)
{
	uint64_t received = end != NULL ? end->bytes_received : 0u;
	uint64_t bytes;
	uint64_t still;
	uint64_t ms = less(c->now, c->file_since) / 1000u;
	uint64_t left;
	/* FILE_STALL_DGRAMS datagrams of the mtu at the rate (a rate of at least 1, an mtu of 16 bits): it fits */
	uint64_t limit = (uint64_t)FILE_STALL_DGRAMS * c->lim.mtu * 1000000u / (c->lim.rate.v != 0u ? c->lim.rate.v : 1u);

	memset(c->file_why, 0, sizeof c->file_why);
	if (c->files_done_lv >= c->files_wanted_lv) {
		return;
	}
	if (end != NULL && end->stream1_delivered > c->file_s1_seen) {
		files_moved(c, end->stream1_delivered);
	}
	bytes = less(c->file_s1_seen, c->file_s1_since);
	still = less(c->now, c->file_moved);
	still = still > c->file_gap ? still : c->file_gap;
	limit = limit > FILE_STALL_US ? limit : FILE_STALL_US;
	/* what the rate allowed less the other bytes: the rate (32 bits) times ms (at most 37 bits) fits */
	left = less(c->lim.rate.v * ms / 1000u, less(less(received, c->file_recv_since), bytes));
	if (still > limit) {
		(void)snprintf(c->file_why, sizeof c->file_why,
			"a file stopped making progress: no bytes for %llu ms, the limit is %llu ms",
			(unsigned long long)(still / 1000u), (unsigned long long)(limit / 1000u));
	} else if (bytes * FILE_PACE_SHARE < left) {
		(void)snprintf(c->file_why, sizeof c->file_why,
			"a file fell behind the rate: %llu bytes in %llu ms, where the rate left %llu and 1/%u is needed",
			(unsigned long long)bytes, (unsigned long long)ms, (unsigned long long)left, FILE_PACE_SHARE);
	}
}

/* How the connection ended: ours, or the peer's with reason 0 (the server going down) or 6 (it restarts), is clean. */
static void client_closed(peer_cli *c, const kpnp_ev_closed *e)
{
	char detail[96];
	bool restart = e->cause == KPNP_CAUSE_PEER && e->reason.v == KPNP_CLOSE_RESTART;

	(void)snprintf(detail, sizeof detail, "cause %u reason %llu by_peer %u", e->cause,
		(unsigned long long)e->reason.v, e->by_peer);
	note(c, "closed", detail);
	files_judge(c, e->summary != NULL ? e->summary->stats : NULL);
	c->clean = e->cause == KPNP_CAUSE_CALLER || (e->cause == KPNP_CAUSE_PEER && (e->reason.v == 0u || restart));
	c->closed = true;
	demo_finish(c);
	if (restart && c->o->restart && !c->finishing) {
		reconnect(c);
	} else if (!c->clean) {
		fault(c, "the connection ended in a fault", (int64_t)e->cause);
	}
}

static void client_event(peer_cli *c, const kpnp_client_event *ev)
{
	switch (ev->kind) {
	case KPNP_CEV_CONNECTED:
		note(c, "connected", "");
		demo_start(c);
		break;
	case KPNP_CEV_LEVEL:
		c->files_wanted_lv = 0u;
		c->files_done_lv = 0u;
		break;
	case KPNP_CEV_READY:
		level_ready(c, ev);
		break;
	case KPNP_CEV_FILE_WANT:
		file_want(c, ev);
		break;
	case KPNP_CEV_FILE_DATA:
		file_data(c, ev);
		break;
	case KPNP_CEV_FILE_DONE:
		c->files_done++;
		c->files_done_lv++;
		c->file_moved = c->now;
		break;
	case KPNP_CEV_FILE_FAILED:
		fault(c, "a file failed", (int64_t)ev->u.file_failed.entry.v);
		break;
	case KPNP_CEV_SNAPSHOT:
		snapshot(c, ev);
		break;
	case KPNP_CEV_DIAGNOSTIC:
		client_diag(c, ev);
		break;
	case KPNP_CEV_CLOSED:
		client_closed(c, &ev->u.closed);
		break;
	default:
		break;
	}
}

static void events(peer_cli *c)
{
	kpnp_client_event ev;

	while (c->c != NULL && !c->closed) {
		memset(&ev, 0, sizeof ev);
		ev.size = (uint32_t)sizeof ev;
		if (kpnp_client_next_event(c->c, &ev) != KPNP_OK) {
			return;
		}
		client_event(c, &ev);
	}
}

/* ---- the connect exchange (4.1 to 4.3), in the packets of kpnp_test_oob ---- */

/* The request of protocol 32 with the connect word, when the library gives one, before its line feed. */
static void build_request(peer_cli *c, int32_t challenge)
{
	char userinfo[32];
	kpnp_oob_connect_args q;
	kpnp_word w;
	size_t n;

	(void)snprintf(userinfo, sizeof userinfo, "\\name\\peer%u", c->index);
	memset(&q, 0, sizeof q);
	q.qport = 5678u + c->index;
	q.challenge = challenge;
	q.userinfo = userinfo;
	memset(&w, 0, sizeof w);
	w.size = (uint32_t)sizeof w;
	n = kpnp_oob_connect(c->req, sizeof c->req, &q);
	q.word = &w;
	c->req_n = n != 0u && kpnp_client_connect_word(c->c, n, &w) == KPNP_OK ?
		kpnp_oob_connect(c->req, sizeof c->req, &q) : 0u;
	if (c->req_n == 0u) {
		fault(c, "the connect request", 0);
	}
}

/* The challenge, returned as it came: a signed integer, as protocol 32 reads it. */
static void got_challenge(peer_cli *c, kpnp_span d)
{
	int32_t v = 0;

	if (c->state != CS_CHALLENGE || !kpnp_oob_parse_challenge(d, &v)) {
		return;
	}
	build_request(c, v);
	if (c->req_n != 0u) {
		c->state = CS_CONNECT;
		c->connect_tries = 0u;
		c->resend_at = c->now;
	}
}

/* The server's line, given to the library as its engine reads it. */
static void answer(peer_cli *c, const kpnp_answer_in *in)
{
	kpnp_answer_out out;
	kpnp_result r;

	memset(&out, 0, sizeof out);
	out.size = (uint32_t)sizeof out;
	r = kpnp_client_answer(c->c, in, kpnp_time_of(c->now), &out);
	if (r != KPNP_OK || out.kind == KPNP_AOUT_IGNORED) {
		return;
	}
	if (out.kind == KPNP_AOUT_KPNP) {
		c->state = CS_LIVE;
		note(c, "accepted", "");
	} else {
		fault(c, "the server did not accept the connection", (int64_t)out.kind);
		c->state = CS_OVER;
	}
}

static void oob(peer_cli *c, kpnp_span d)
{
	char line[DG_BYTES];
	kpnp_answer_in in;

	memset(&in, 0, sizeof in);
	in.size = (uint32_t)sizeof in;
	if (c->state == CS_CHALLENGE) {
		got_challenge(c, d);
	} else if (c->state == CS_CONNECT && kpnp_oob_parse_answer(d, line, sizeof line, &in)) {
		answer(c, &in);
	}
}

/* 4.4: the challenge request until a challenge comes, then the connect request, and after CONNECT_TRIES of those
   with no answer the challenge request again. */
static void resend(peer_cli *c)
{
	size_t n;

	if (c->now < c->resend_at) {
		return;
	}
	c->resend_at = c->now + RESEND_US;
	if (c->state == CS_CONNECT && c->connect_tries++ >= CONNECT_TRIES) {
		c->state = CS_CHALLENGE;
	}
	if (c->state == CS_CHALLENGE) {
		n = kpnp_oob_getchallenge(c->oob, sizeof c->oob);
		(void)peer_udp_send(c->udp, &c->server, kpnp_span_of(c->oob, n));
	} else if (c->state == CS_CONNECT) {
		(void)peer_udp_send(c->udp, &c->server, kpnp_span_of(c->req, c->req_n));
	}
}

/* ---- the object ---- */

static void limits_init(kpnp_limits *l, const peer_opts *o)
{
	memset(l, 0, sizeof *l);
	l->size = (uint32_t)sizeof *l;
	l->mtu = 1200u;
	l->rate = kpnp_rate_of(o->rate != 0u ? o->rate : 1000000u);
	l->window = 65536u;
	l->max_message = 65536u;
	l->max_table_bytes = 65536u;
	l->max_manifest = 4096u;
	l->max_entities = o->max_entities;
	l->max_classes = o->max_classes;
	l->max_tables = 64u;
	l->max_table_entries = 65536u;
	l->ack_delay = kpnp_dur_of_ms(25u);
	l->history = o->history;
	l->max_parts = o->max_parts;
}

/* A new library client, bound to the profile's classes unless only the connection is judged, that starts from the
   challenge. */
static bool client_new(peer_cli *c)
{
	const peer_classes *pc = peer_classes_of(c->o->classes);
	kpnp_client_config cfg;

	memset(&cfg, 0, sizeof cfg);
	cfg.size = (uint32_t)sizeof cfg;
	cfg.limits = &c->lim;
	cfg.alloc = &c->alloc;
	cfg.random = &c->rnd;
	cfg.software = "kpnp-peer";
	cfg.versions = &c->ver;
	cfg.version_count = 1u;
	/* the recording starts at CONNECTED, when the server's level may already be current (13) */
	cfg.keep_table_values = c->o->demo != NULL && c->index == 0u ? 1u : 0u;
	if (kpnp_client_create(&cfg, &c->c) != KPNP_OK ||
		(!c->o->connection_only && kpnp_client_bind(c->c, pc->cbind, pc->class_count) != KPNP_OK)) {
		return false;
	}
	c->state = CS_CHALLENGE;
	c->closed = false;
	c->resend_at = c->now;
	c->req_n = 0u;
	return true;
}

/* The connection that ended must have entered a level and had a snapshot after it; then a new client. */
static void reconnect(peer_cli *c)
{
	if (c->levels_conn == 0u) {
		fault(c, "a connection entered no level", (int64_t)c->reconnects);
	}
	check_level_snapshots(c, "a connection ended with no snapshot after its last level");
	c->levels_conn = 0u;
	c->snap_wait = false;
	kpnp_client_destroy(c->c);
	c->c = NULL;
	c->reconnects++;
	note(c, "reconnect", "after reason 6");
	if (!client_new(c)) {
		fault(c, "a new client", 0);
		c->state = CS_OVER;
	}
}

peer_cli *peer_cli_open(const peer_opts *o, peer_log *l, uint32_t index, uint16_t port)
{
	peer_cli *c = calloc(1u, sizeof *c);

	if (c == NULL) {
		return NULL;
	}
	c->o = o;
	c->l = l;
	c->index = index;
	c->server.size = (uint32_t)sizeof c->server;
	c->server.family = KPNP_AF_IPV4;
	c->server.ip[0] = 127u;
	c->server.ip[3] = 1u;
	c->server.port = port;
	kpnp_malloc_alloc_init(&c->alloc);
	kpnp_os_random_init(&c->rnd);
	limits_init(&c->lim, o);
	c->ver = kpnp_proto_ver_of(1u);
	c->judge = peer_judge_create(o);
	if (c->judge == NULL || !peer_udp_open(&c->udp, 0u) || !client_new(c)) {
		peer_cli_close(c);
		return NULL;
	}
	return c;
}

/* What arrived: only from the server's address and port, as the library asks of an engine (5.2). */
static void receive(peer_cli *c, uint64_t wait_us)
{
	kpnp_addr from;
	size_t n = 0u;
	uint32_t k;

	for (k = 0u; k < DATAGRAMS_MAX && c->state != CS_OVER; k++) {
		kpnp_span d;

		memset(&from, 0, sizeof from);
		from.size = (uint32_t)sizeof from;
		if (peer_udp_recv(c->udp, &from, kpnp_mspan_of(c->dg, sizeof c->dg), &n, k == 0u ? wait_us : 0u) != 1) {
			return;
		}
		d = kpnp_span_of(c->dg, n);
		if (from.port != c->server.port) {
			continue;
		}
		if (kpnp_oob_is(d)) {
			oob(c, d);
		} else if (c->state == CS_LIVE) {
			(void)kpnp_client_datagram(c->c, d, kpnp_time_of(c->now));
		}
	}
}

static void poll_all(peer_cli *c)
{
	uint32_t k;

	for (k = 0u; k < POLLS_MAX && c->state == CS_LIVE && c->c != NULL; k++) {
		kpnp_outgoing out;

		memset(&out, 0, sizeof out);
		out.size = (uint32_t)sizeof out;
		out.buf = kpnp_mspan_of(c->dg, sizeof c->dg);
		if (kpnp_client_poll(c->c, kpnp_time_of(c->now), &out) != KPNP_OK) {
			return;
		}
		(void)peer_udp_send(c->udp, &c->server, kpnp_span_of(c->dg, out.len));
	}
}

void peer_cli_step(peer_cli *c, uint64_t now_us, uint64_t wait_us)
{
	c->now = now_us;
	if (!c->started) {
		c->started = true;
		c->t0 = now_us;
		c->resend_at = now_us;
	}
	if (c->state == CS_OVER) {
		return;
	}
	resend(c);
	receive(c, wait_us);
	events(c);
	poll_all(c);
	demo_take(c);
	events(c);
	files_watch(c);
	if (c->closed && c->state != CS_CHALLENGE && c->state != CS_CONNECT) {
		c->state = CS_OVER;
	}
}

void peer_cli_finish(peer_cli *c)
{
	if (c->state == CS_OVER || c->finishing) {
		return;
	}
	c->finishing = true;
	if (c->state != CS_LIVE) {
		fault(c, "the run ended before the connection was made", 0);
		c->state = CS_OVER;
		return;
	}
	demo_finish(c);
	if (kpnp_client_close(c->c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "") != KPNP_OK) {
		fault(c, "kpnp_client_close", 0);
		c->state = CS_OVER;
	}
}

bool peer_cli_over(const peer_cli *c)
{
	return c->state == CS_OVER;
}

/* The connection's own rules: a clean end, levels entered, files done, the restart, a snapshot after each level. */
static const char *connection_why(const peer_cli *c)
{
	if (!c->clean) {
		return "the connection did not end cleanly";
	}
	if (c->levels_conn == 0u) {
		return "a level was not entered";
	}
	if (c->o->level_change && !c->o->restart && c->levels_conn < 2u) {
		return "the second level was not entered";
	}
	if (c->file_why[0] != '\0') {
		return c->file_why;
	}
	if (c->files_done + less(c->files_wanted_lv, c->files_done_lv) < c->o->files) {
		return "files were not all done";
	}
	if (c->o->restart && c->reconnects == 0u) {
		return "the client did not connect again";
	}
	if (c->snap_wait && c->snaps == c->snap_mark) {
		return "no snapshot after the last level was entered";
	}
	return NULL;
}

bool peer_cli_ok(const peer_cli *c, const char **why)
{
	const char *conn_why = connection_why(c);

	*why = c->why;
	if (c->bad != 0u) {
		return false;
	}
	if (conn_why != NULL) {
		*why = conn_why;
		return false;
	}
	if (!c->o->connection_only && !peer_judge_ok(c->judge, why)) {
		return false;
	}
	*why = "";
	return true;
}

/* The files' figures, in the log. */
static void files_note(peer_cli *c)
{
	char detail[96];

	(void)snprintf(detail, sizeof detail, "%u done, %u of the last level's %u done, %llu bytes on it", c->files_done,
		c->files_done_lv, c->files_wanted_lv, (unsigned long long)less(c->file_s1_seen, c->file_s1_since));
	note(c, "files", detail);
}

void peer_cli_close(peer_cli *c)
{
	char detail[160];

	if (c == NULL) {
		return;
	}
	if (peer_udp_cut(c->udp) != 0u) {
		(void)snprintf(detail, sizeof detail, "%llu datagrams longer than the buffer dropped",
			(unsigned long long)peer_udp_cut(c->udp));
		note(c, "cut", detail);
	}
	if (c->files_wanted_lv != 0u) {
		files_note(c);
	}
	if (!c->o->connection_only) {
		uint64_t held = 0u;
		uint64_t wait = 0u;
		uint64_t again = 0u;

		peer_judge_stats(c->judge, &held, &wait, &again);
		(void)snprintf(detail, sizeof detail, "held %llu rows, longest wait %llu snapshots, shown again %llu",
			(unsigned long long)held, (unsigned long long)wait, (unsigned long long)again);
		note(c, "judge", detail);
		if (peer_classes_of(c->o->classes)->fresh_old_origin) {
			uint64_t f[5];

			peer_judge_fresh_stats(c->judge, f);
			(void)snprintf(detail, sizeof detail,
				"fresh old origins: the base's %llu, the world's %llu (a class change %llu); beam rows %llu, "
				"returned %llu",
				(unsigned long long)f[0], (unsigned long long)f[1], (unsigned long long)f[2],
				(unsigned long long)f[3], (unsigned long long)f[4]);
			note(c, "fresh", detail);
		}
	}
	if (c->demo != NULL) {
		(void)fclose(c->demo);
	}
	kpnp_client_destroy(c->c);
	peer_judge_destroy(c->judge);
	peer_udp_close(c->udp);
	free(c);
}

/* ---- the demo played back ---- */

/* One event of the player: a snapshot judged, the end checked (13: cause DEMO, close_diag 0 at a record of kind 5,
   by_peer 0). */
static kpnp_result replay_event(kpnp_demo_player *p, peer_judge *j, bool *ended, const char **why)
{
	kpnp_client_event ev;
	kpnp_result r;

	memset(&ev, 0, sizeof ev);
	ev.size = (uint32_t)sizeof ev;
	r = kpnp_demo_player_next_event(p, &ev);
	if (r != KPNP_OK) {
		return r;
	}
	if (ev.kind == KPNP_CEV_SNAPSHOT) {
		peer_judge_snapshot(j, kpnp_demo_player_client(p), ev.u.snapshot.number, ev.u.snapshot.base,
			ev.u.snapshot.tick);
	} else if (ev.kind == KPNP_CEV_CLOSED) {
		*ended = true;
		if (ev.u.closed.cause != KPNP_CAUSE_DEMO || ev.u.closed.by_peer != 0u || ev.u.closed.summary == NULL ||
			ev.u.closed.summary->close_diag != 0u) {
			*why = "play did not end at the record of kind 5";
		}
	}
	return KPNP_OK;
}

/* The file read in pieces and fed as the player takes it, so that its partial takes are used. */
typedef struct replay_in {
	FILE *f;
	uint8_t b[DEMO_READ_BYTES];
	size_t have;
	size_t off;
	bool eof;
	bool fin;
} replay_in;

/* The next piece when the last is used up; false when the file cannot be read. */
static bool replay_read(replay_in *in)
{
	if (in->off < in->have || in->eof) {
		return true;
	}
	in->have = fread(in->b, 1u, sizeof in->b, in->f);
	in->off = 0u;
	in->eof = feof(in->f) != 0;
	return ferror(in->f) == 0;
}

/* The next piece fed and play run on: false when the file cannot be read, the player refused it, or nothing moved
   and no piece is left to read. */
static bool replay_step(kpnp_demo_player *p, peer_judge *j, replay_in *in, bool *ended, const char **why)
{
	size_t taken = 0u;
	bool took = false;

	if (!replay_read(in)) {
		*why = "the demo cannot be read";
		return false;
	}
	if (in->off < in->have &&
		kpnp_demo_player_feed(p, kpnp_span_of(in->b + in->off, in->have - in->off), &taken) != KPNP_OK) {
		*why = "the player refused the file";
		return false;
	}
	in->off += taken;
	if (in->off >= in->have && in->eof && !in->fin) {
		in->fin = kpnp_demo_player_finish(p) == KPNP_OK;
	}
	while (!*ended && replay_event(p, j, ended, why) == KPNP_OK) {
		took = true;
	}
	/* nothing moved and no piece is left to read: play is stuck */
	return took || taken != 0u || (in->off >= in->have && !in->eof);
}

static bool replay_play(kpnp_demo_player *p, peer_judge *j, replay_in *in, const char **why)
{
	bool ended = false;

	while (!ended && **why == '\0') {
		if (!replay_step(p, j, in, &ended, why)) {
			break;
		}
	}
	return ended && **why == '\0';
}

/* A player over the file with the client's limits and the profile's classes; false with the reason in *why. */
static bool replay_file(const peer_opts *o, peer_judge *j, FILE *f, const char **why)
{
	const peer_classes *pc = peer_classes_of(o->classes);
	kpnp_limits lim;
	kpnp_allocator alloc;
	kpnp_demo_player_config cfg;
	kpnp_demo_player *p = NULL;
	replay_in *in = calloc(1u, sizeof *in);
	bool ok = false;

	kpnp_malloc_alloc_init(&alloc);
	limits_init(&lim, o);
	/* a player sends nothing: the members both sides send stay zero */
	lim.mtu = 0u;
	lim.rate = kpnp_rate_of(0u);
	lim.window = 0u;
	lim.max_message = 0u;
	lim.ack_delay = kpnp_dur_of(0u);
	memset(&cfg, 0, sizeof cfg);
	cfg.size = (uint32_t)sizeof cfg;
	cfg.limits = &lim;
	cfg.alloc = &alloc;
	if (in == NULL || kpnp_demo_player_create(&cfg, &p) != KPNP_OK ||
		kpnp_demo_player_bind(p, pc->cbind, pc->class_count) != KPNP_OK) {
		*why = "the demo player cannot start";
	} else {
		in->f = f;
		ok = replay_play(p, j, in, why);
		if (!ok && **why == '\0') {
			*why = "play ended before the record of kind 5";
		}
	}
	kpnp_demo_player_destroy(p);
	free(in);
	return ok;
}

bool peer_cli_replay(const peer_opts *o, const char **why)
{
	peer_judge *j = peer_judge_create(o);
	FILE *f = fopen(o->demo, "rb");
	bool ok = false;

	*why = "";
	if (j == NULL || f == NULL) {
		*why = "the demo cannot be read";
	} else {
		ok = replay_file(o, j, f, why) && peer_judge_ok(j, why);
	}
	if (f != NULL) {
		(void)fclose(f);
	}
	peer_judge_destroy(j);
	return ok;
}

/* ---- the command ---- */

int peer_connect(const peer_opts *o, peer_log *l)
{
	peer_cli *c = peer_cli_open(o, l, 0u, o->port);
	const char *why = "";
	uint64_t start = peer_clock_us();
	uint64_t end = start + (uint64_t)o->seconds * UINT64_C(1000000);
	bool ok;

	if (c == NULL) {
		return 3;
	}
	while (!peer_cli_over(c) && peer_clock_us() < end + UINT64_C(2000000)) {
		if (peer_clock_us() >= end) {
			peer_cli_finish(c);
		}
		peer_cli_step(c, peer_clock_us(), 1000u);
	}
	if (!peer_cli_over(c)) {
		why = "the client did not end in time";
		ok = false;
	} else {
		ok = peer_cli_ok(c, &why);
	}
	peer_log_event(l, peer_clock_us() - start, "client", 0u, ok ? "pass" : "fail", why);
	peer_cli_close(c);
	return ok ? 0 : 1;
}
