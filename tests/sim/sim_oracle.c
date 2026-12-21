/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The oracles of the simulator (sim_oracle.h): the rules of Sections 2, 4.5, 5.1 to 5.6 and 6.2 to 6.5, checked
   on the datagrams the sides send and receive. Nothing here calls the library. */

#include "sim_oracle.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MILLION INT64_C(1000000)
#define PRE_HELLO_MTU 576u
#define PRE_HELLO_RATE UINT64_C(25000)
#define PRE_HELLO_OFFSET UINT64_C(4096)
#define PRE_HELLO_BODY UINT64_C(4096)
#define LOWEST_RATE UINT64_C(2500)          /* 4.5: a rate below it is read as it */
#define DEFAULT_ACK_DELAY_US UINT64_C(25000)
#define ACK_BITS 32u
#define ACK_DELAY_CAP 255u
#define OLDEST_RECEIVABLE 32u               /* 5.3: a sequence older than H by more is discarded */
#define OLDEST_ACKNOWLEDGED UINT64_C(16384) /* 5.3: an acknowledgement of a sequence older by more is ignored */
#define LATE_DATAGRAMS 16u
#define KEEPALIVE_US UINT64_C(1000000)
#define KEEPALIVE_SLACK_US UINT64_C(1000)
#define RESEND_ADVISORY_US UINT64_C(10000000)
#define CLOSE_REPEAT_US UINT64_C(5000000)
#define CLOSE_TEXT_LIMIT 255u
#define CLOSE_KEPT 512u
#define SEQ_SPACE 65536u
#define FLAG_FIXED_MASK 0xE0u               /* bits 5 to 7 */
#define FLAG_FIXED 0x40u                    /* bit 6 one; bit 5 (sealed) and bit 7 zero */
#define FLAG_RESERVED 0x1Eu
#define TYPE_PAD 0u
#define TYPE_STREAM 1u
#define TYPE_CLOSE 7u
#define FIRST_CAP 16u
#define FAIL_TEXT 240u
#define CARRIED_COMPACT 1024u

/* Who may send a core type, and where it travels (6.5). */
#define FROM_CLIENT 1u
#define FROM_SERVER 2u
#define FROM_EITHER 3u
#define IN_D 1u
#define IN_S0 2u
#define IN_S1 4u

typedef struct sim_core {
	uint8_t type;
	uint8_t from;
	uint8_t in;
} sim_core;

/* The table of 6.5. Every odd type from 1 to 41 is in it. */
static const sim_core CORE[] = {
	{0u, FROM_EITHER, IN_D},          /* PAD */
	{1u, FROM_EITHER, IN_D},          /* STREAM */
	{2u, FROM_SERVER, IN_D | IN_S0},  /* EVENT */
	{3u, FROM_SERVER, IN_D},          /* SNAP */
	{5u, FROM_CLIENT, IN_D},          /* INPUT */
	{7u, FROM_EITHER, IN_D},          /* CLOSE */
	{9u, FROM_EITHER, IN_S0},         /* HELLO */
	{11u, FROM_SERVER, IN_S0},        /* LEVEL */
	{13u, FROM_SERVER, IN_S0},        /* CLASSDEF */
	{15u, FROM_SERVER, IN_S0},        /* TABLEDEF */
	{17u, FROM_SERVER, IN_S0},        /* TABLESET */
	{19u, FROM_SERVER, IN_S0},        /* BASELINE */
	{21u, FROM_SERVER, IN_S0},        /* MANIFEST */
	{23u, FROM_SERVER, IN_S0},        /* READY */
	{25u, FROM_CLIENT, IN_S0},        /* ENTER */
	{27u, FROM_SERVER, IN_D | IN_S0}, /* LEGACY */
	{29u, FROM_CLIENT, IN_S0},        /* COMMAND */
	{31u, FROM_CLIENT, IN_S0},        /* USERINFO */
	{33u, FROM_CLIENT, IN_S0},        /* FILEREQ */
	{35u, FROM_SERVER, IN_S1},        /* FILEDATA */
	{37u, FROM_EITHER, IN_S0},        /* PARAM */
	{39u, FROM_SERVER, IN_D | IN_S0}, /* GAMEDATA */
	{41u, FROM_CLIENT, IN_D | IN_S0}  /* CEVENT */
};

typedef struct sim_range {
	uint64_t a, b; /* [a, b) */
} sim_range;

typedef struct sim_ranges {
	sim_range *v;
	size_t n, cap;
} sim_ranges;

typedef struct sim_bytes {
	uint8_t *p;
	size_t n, cap;
} sim_bytes;

/* A message an application queued: the offset of its first byte in the stream, its type and the length of its
   body. */
typedef struct sim_start {
	uint64_t at, type, body;
} sim_start;

typedef struct sim_starts {
	sim_start *v;
	size_t n, cap;
} sim_starts;

/* Stream bytes [a, b) that the datagram numbered dg (counted from zero, not wrapped) carried. */
typedef struct sim_carried {
	uint64_t dg;
	uint32_t stream;
	uint64_t a, b;
} sim_carried;

typedef struct sim_pending {
	uint16_t seq;
	uint64_t deadline;
	uint32_t since;
} sim_pending;

typedef struct sim_seg {
	uint64_t t, rate, mtu;
} sim_seg;

typedef struct sim_rec {
	uint64_t t;
	uint32_t len;
} sim_rec;

/* A number of bytes as whole bytes and millionths, 0 <= micro < 1000000: the rate sweep's unit, so that rate
   times time never needs more than 64 bits. */
typedef struct sim_amount {
	int64_t whole;
	int64_t micro;
} sim_amount;

/* The sender's oldest unacknowledged byte of a stream, for 5.4's advisory. */
typedef struct sim_oldest {
	uint64_t sent_end;       /* one past the highest offset sent */
	uint64_t u;              /* the lowest offset not seen acknowledged */
	uint64_t since;          /* when u last moved or the byte at u was last sent */
	int noted;
} sim_oldest;

typedef struct sim_oside {
	/* the side as a sender */
	uint64_t sent;           /* datagrams sent: the number of the next one */
	uint16_t last_seq;
	uint64_t last_send;
	uint64_t empty_sent;     /* datagrams sent with no message */
	int peer_known;
	sim_seg *segs;           /* the peer's mtu and rate as this side knew them, by time */
	size_t nsegs, capsegs;
	sim_rec *recs;           /* every datagram with a message */
	size_t nrecs, caprecs;
	sim_bytes queued[2];     /* the bytes its application queued on each stream it sends */
	sim_starts starts[2];    /* where each of those messages begins */
	sim_carried *carried;    /* the stream bytes of its datagrams that can still be acknowledged, by datagram */
	size_t ncarried, capcarried, carried_head;
	sim_ranges acked[2];     /* the stream bytes it has seen acknowledged */
	sim_oldest oldest[2];
	uint64_t hello_end;      /* the offset after the first message of stream 0; 0 until it is whole */
	int hello_sent;
	int closed_sent;
	uint8_t close_body[CLOSE_KEPT];
	size_t close_len;
	uint64_t close_first;
	int late_time;           /* a time past SIM_MAX_TIME_US was reported */
	/* the side as a receiver */
	uint64_t received;       /* datagrams received (Section 2) */
	int got_close;
	int fault;               /* it received a protocol error (the oracle's reading) */
	char fault_text[FAIL_TEXT - 64u];
	int ended;
	sim_ranges got[2];       /* what it has received of the peer's streams */
	uint64_t parsed[2];      /* how far the messages of the peer's streams have been read for faults */
	uint64_t cursor[2];      /* how far its application has read the peer's streams */
	sim_pending *pend;
	size_t npend, cappend;
	uint8_t *seen;           /* sequences received, SEQ_SPACE of them */
	int have_high;
	uint16_t high;
	uint64_t high_at;
} sim_oside;

struct sim_oracle {
	sim_oracle_cfg cfg;
	sim_oside s[2];
	size_t breaches;
	size_t advisories;
	int oom;
	char first[FAIL_TEXT];
	char first_advisory[FAIL_TEXT];
};

/* What a datagram sent holds: how many messages, and its first CLOSE. */
typedef struct sim_walk {
	size_t count;
	int has_close;
	sim_msg close;
} sim_walk;

/* ---- failures, advisories and storage ---- */

static void keep_first(char *first, uint32_t side, uint64_t t, const char *fmt, va_list ap)
{
	char text[FAIL_TEXT - 64u];

	if (first[0] != '\0') {
		return;
	}
	vsnprintf(text, sizeof text, fmt, ap);
	snprintf(first, FAIL_TEXT, "t=%" PRIu64 " %s: %s", t, side == SIM_CLIENT ? "client" : "server", text);
}

static void failf(sim_oracle *o, uint32_t side, uint64_t t, const char *fmt, ...)
{
	va_list ap;

	o->breaches++;
	va_start(ap, fmt);
	keep_first(o->first, side, t, fmt, ap);
	va_end(ap);
}

static void advise(sim_oracle *o, uint32_t side, uint64_t t, const char *fmt, ...)
{
	va_list ap;

	o->advisories++;
	va_start(ap, fmt);
	keep_first(o->first_advisory, side, t, fmt, ap);
	va_end(ap);
}

/* The array p of n elements of size elem and room for cap, with room for one more: p itself when it has it, else a
   larger copy; NULL when memory is out (p is then still valid). */
static void *with_room(void *p, size_t n, size_t *cap, size_t elem)
{
	void *q;
	size_t want;

	if (n < *cap) {
		return p;
	}
	want = *cap == 0u ? FIRST_CAP : *cap * 2u;
	q = realloc(p, want * elem);
	if (q != NULL) {
		*cap = want;
	}
	return q;
}

static int bytes_append(sim_bytes *b, const uint8_t *p, size_t n)
{
	uint8_t *q;
	size_t want = b->n + n;

	if (want > b->cap) {
		size_t cap = b->cap == 0u ? 256u : b->cap;

		while (cap < want) {
			cap *= 2u;
		}
		q = realloc(b->p, cap);
		if (q == NULL) {
			return 0;
		}
		b->p = q;
		b->cap = cap;
	}
	if (n != 0u) {
		memcpy(b->p + b->n, p, n);
	}
	b->n = want;
	return 1;
}

/* Adds [a, b) to a set of ranges, merging what touches it. */
static int ranges_add(sim_ranges *r, uint64_t a, uint64_t b)
{
	size_t i = 0u;
	size_t j;
	uint64_t lo = a;
	uint64_t hi = b;

	while (i < r->n && r->v[i].b < a) {
		i++;
	}
	j = i;
	while (j < r->n && r->v[j].a <= hi) {
		lo = r->v[j].a < lo ? r->v[j].a : lo;
		hi = r->v[j].b > hi ? r->v[j].b : hi;
		j++;
	}
	if (j == i) {
		sim_range *grown = with_room(r->v, r->n, &r->cap, sizeof *r->v);

		if (grown == NULL) {
			return 0;
		}
		r->v = grown;
		memmove(&r->v[i + 1u], &r->v[i], (r->n - i) * sizeof *r->v);
		r->n++;
	} else {
		memmove(&r->v[i + 1u], &r->v[j], (r->n - j) * sizeof *r->v);
		r->n -= j - i - 1u;
	}
	r->v[i].a = lo;
	r->v[i].b = hi;
	return 1;
}

/* The count of contiguous bytes from offset 0. */
static uint64_t ranges_from_zero(const sim_ranges *r)
{
	return r->n != 0u && r->v[0].a == 0u ? r->v[0].b : 0u;
}

/* ---- the types of 6.3 and 6.5 ---- */

static const sim_core *core_of(uint64_t type)
{
	size_t i;

	for (i = 0u; i < sizeof CORE / sizeof CORE[0]; i++) {
		if (CORE[i].type == type) {
			return &CORE[i];
		}
	}
	return NULL;
}

/* 6.3: an odd type that neither this document nor an active extension defines (the simulator runs none). */
static int odd_undefined(uint64_t type)
{
	return (type & 1u) != 0u && core_of(type) == NULL;
}

/* What makes a message from side, in place (IN_D, IN_S0 or IN_S1), a protocol error at its receiver (6.3, 6.5):
   the reason, or NULL when it is read or skipped. */
static const char *type_fault(uint64_t type, uint32_t from, unsigned in)
{
	const sim_core *c = core_of(type);

	if (c == NULL) {
		return (type & 1u) != 0u ? "an odd type no rule defines (6.3)" : NULL;
	}
	if ((c->from & (from == SIM_CLIENT ? FROM_CLIENT : FROM_SERVER)) == 0u) {
		return "a core type from the wrong side (6.5)";
	}
	return (c->in & in) == 0u ? "a core type in the wrong place (6.5)" : NULL;
}

/* ---- creation ---- */

static int side_init(sim_oside *s)
{
	memset(s, 0, sizeof *s);
	s->seen = calloc(SEQ_SPACE, 1u);
	s->segs = with_room(NULL, 0u, &s->capsegs, sizeof *s->segs);
	if (s->seen == NULL || s->segs == NULL) {
		return 0;
	}
	s->segs[0].t = 0u;
	s->segs[0].rate = PRE_HELLO_RATE;
	s->segs[0].mtu = PRE_HELLO_MTU;
	s->nsegs = 1u;
	return 1;
}

static void side_free(sim_oside *s)
{
	uint32_t k;

	for (k = 0u; k < 2u; k++) {
		free(s->queued[k].p);
		free(s->starts[k].v);
		free(s->acked[k].v);
		free(s->got[k].v);
	}
	free(s->segs);
	free(s->recs);
	free(s->carried);
	free(s->pend);
	free(s->seen);
}

sim_oracle *sim_oracle_new(const sim_oracle_cfg *cfg)
{
	sim_oracle *o = calloc(1u, sizeof *o);

	if (o == NULL) {
		return NULL;
	}
	o->cfg = *cfg;
	if (!side_init(&o->s[0]) || !side_init(&o->s[1])) {
		sim_oracle_free(o);
		return NULL;
	}
	return o;
}

void sim_oracle_free(sim_oracle *o)
{
	if (o == NULL) {
		return;
	}
	side_free(&o->s[0]);
	side_free(&o->s[1]);
	free(o);
}

size_t sim_oracle_breaches(const sim_oracle *o)
{
	return o->breaches + (o->oom ? 1u : 0u);
}

const char *sim_oracle_first(const sim_oracle *o)
{
	if (o->first[0] != '\0') {
		return o->first;
	}
	return o->oom ? "the oracle ran out of memory" : NULL;
}

size_t sim_oracle_advisories(const sim_oracle *o)
{
	return o->advisories;
}

const char *sim_oracle_first_advisory(const sim_oracle *o)
{
	return o->first_advisory[0] != '\0' ? o->first_advisory : NULL;
}

/* ---- what the applications queued, and what they were handed ---- */

void sim_oracle_queued(sim_oracle *o, uint32_t side, uint32_t stream, const sim_msg *m)
{
	sim_oside *s = &o->s[side];
	sim_bytes *q = &s->queued[stream & 1u];
	sim_starts *st = &s->starts[stream & 1u];
	sim_start *grown = with_room(st->v, st->n, &st->cap, sizeof *st->v);
	uint8_t head[2u * 10u];
	size_t h = sim_varint_put(head, m->type);

	h += sim_varint_put(head + h, m->len);
	if (grown == NULL) {
		o->oom = 1;
		return;
	}
	st->v = grown;
	if (!bytes_append(q, head, h) || !bytes_append(q, m->body, m->len)) {
		o->oom = 1;
		return;
	}
	st->v[st->n].at = q->n - h - m->len;
	st->v[st->n].type = m->type;
	st->v[st->n].body = m->len;
	st->n++;
	if (stream == 0u && s->hello_end == 0u) {
		s->hello_end = q->n;
	}
}

/* The message the queued bytes hold at offset at (framed as in a datagram, so read with the same reader): 1, the
   message and the offset after it, or 0 when there is none. */
static int queued_at(const sim_bytes *q, uint64_t at, sim_msg *m, uint64_t *end)
{
	sim_dg frame;

	if (at >= q->n) {
		return 0;
	}
	memset(&frame, 0, sizeof frame);
	frame.p = q->p;
	frame.n = q->n;
	frame.pos = (size_t)at;
	if (sim_dg_next(&frame, m) != 1) {
		return 0;
	}
	*end = frame.pos;
	return 1;
}

void sim_oracle_message(sim_oracle *o, uint32_t side, uint64_t t, uint32_t stream, const sim_msg *m)
{
	uint64_t *cursor = &o->s[side].cursor[stream & 1u];
	sim_msg want;
	uint64_t end;

	if (!queued_at(&o->s[1u - side].queued[stream & 1u], *cursor, &want, &end)) {
		failf(o, side, t, "stream %u delivered a message that was never queued", (unsigned)stream);
		return;
	}
	if (want.type != m->type || want.len != m->len || (m->len != 0u && memcmp(want.body, m->body, m->len) != 0)) {
		failf(o, side, t, "stream %u delivered message type %" PRIu64 " of %zu bytes that is not the next one queued",
			(unsigned)stream, m->type, m->len);
		return;
	}
	*cursor = end;
}

/* ---- limits ---- */

/* From t on the side obeys this mtu and rate; a rate below 2500 is read as 2500 (4.5, 4.6), and one above 4.5's
   largest, a protocol error at the receiver, is taken as that largest. */
static void push_segment(sim_oracle *o, uint32_t side, uint64_t t, uint64_t mtu, uint64_t rate)
{
	sim_oside *s = &o->s[side];
	sim_seg *grown = with_room(s->segs, s->nsegs, &s->capsegs, sizeof *s->segs);

	if (grown == NULL) {
		o->oom = 1;
		return;
	}
	s->segs = grown;
	s->segs[s->nsegs].t = t;
	s->segs[s->nsegs].rate = rate < LOWEST_RATE ? LOWEST_RATE : rate > SIM_MAX_RATE ? SIM_MAX_RATE : rate;
	s->segs[s->nsegs].mtu = mtu;
	s->nsegs++;
}

void sim_oracle_peer_hello(sim_oracle *o, uint32_t side, uint64_t t, uint32_t mtu, uint64_t rate)
{
	o->s[side].peer_known = 1;
	push_segment(o, side, t, mtu, rate);
}

void sim_oracle_peer_rate(sim_oracle *o, uint32_t side, uint64_t t, uint64_t rate)
{
	const sim_oside *s = &o->s[side];

	push_segment(o, side, t, s->segs[s->nsegs - 1u].mtu, rate);
}

/* The segment in force at t. */
static const sim_seg *seg_at(const sim_oside *s, uint64_t t)
{
	size_t i = s->nsegs;

	while (i > 1u && s->segs[i - 1u].t > t) {
		i--;
	}
	return &s->segs[i - 1u];
}

/* ---- acknowledgements owed ---- */

static uint64_t own_ack_delay(const sim_oracle *o, uint32_t side)
{
	return o->s[side].hello_sent ? o->cfg.ack_delay_us[side] : DEFAULT_ACK_DELAY_US;
}

static int covers(uint16_t ack, uint32_t bits, uint16_t seq)
{
	uint16_t d = (uint16_t)(ack - seq);

	if (d == 0u) {
		return 1;
	}
	return d <= ACK_BITS && ((bits >> (d - 1u)) & 1u) != 0u;
}

/* 5.3: a datagram owed an acknowledgement is acknowledged by its deadline. dg is the datagram the side sends at t,
   or NULL to check the deadlines that have passed by t. A deadline equal to t is kept: the side's own datagram at
   the time of the sixteenth arrival comes after it in the simulator's queue, as it would in the side. */
static void check_owed(sim_oracle *o, uint32_t side, uint64_t t, const sim_dg *dg)
{
	sim_oside *s = &o->s[side];
	size_t i = 0u;

	while (i < s->npend) {
		sim_pending *q = &s->pend[i];
		int done = dg != NULL && dg->has_ack && covers(dg->ack, dg->bits, q->seq);

		if (done && t > q->deadline) {
			failf(o, side, t, "datagram %u was acknowledged late: due at %" PRIu64 " (5.3)", (unsigned)q->seq, q->deadline);
		} else if (!done && q->deadline < t) {
			failf(o, side, t, "datagram %u was not acknowledged by %" PRIu64 " (5.3)", (unsigned)q->seq, q->deadline);
			done = 1;
		}
		if (done) {
			*q = s->pend[--s->npend];
		} else {
			i++;
		}
	}
}

/* The side may send nothing more that acknowledges (5.6): what fell due before t is checked, the rest is dropped. */
static void drop_owed(sim_oracle *o, uint32_t side, uint64_t t)
{
	check_owed(o, side, t, NULL);
	o->s[side].npend = 0u;
}

/* A datagram was received: each acknowledgement owed falls due at once when this is the sixteenth since it. */
static void age_pending(sim_oside *s, uint64_t t)
{
	size_t i;

	for (i = 0u; i < s->npend; i++) {
		s->pend[i].since++;
		if (s->pend[i].since == LATE_DATAGRAMS && t < s->pend[i].deadline) {
			s->pend[i].deadline = t;
		}
	}
}

/* A datagram that asks for acknowledgement: it falls due at the ack_delay or at the sixteenth after it. */
static void note_pending(sim_oracle *o, uint32_t side, uint64_t t, uint16_t seq)
{
	sim_oside *s = &o->s[side];
	sim_pending *grown = with_room(s->pend, s->npend, &s->cappend, sizeof *s->pend);

	if (grown == NULL) {
		o->oom = 1;
		return;
	}
	s->pend = grown;
	s->pend[s->npend].seq = seq;
	s->pend[s->npend].deadline = t + own_ack_delay(o, side);
	s->pend[s->npend].since = 0u;
	s->npend++;
}

/* ---- arrivals ---- */

/* A sequence newer than h, 5.3: the distance lies from 1 to 32767. */
static int seq_newer(uint16_t s, uint16_t h)
{
	uint16_t d = (uint16_t)(s - h);

	return d >= 1u && d <= 32767u;
}

/* 5.3: a sequence received before, or more than 32 older than the highest, is discarded. */
static int seq_fresh(const sim_oside *r, uint16_t seq)
{
	uint16_t back;

	if (!r->have_high || seq_newer(seq, r->high)) {
		return 1;
	}
	back = (uint16_t)(r->high - seq);
	return back != 0u && back <= OLDEST_RECEIVABLE && r->seen[seq] == 0u;
}

/* Section 2's "received": the checks of 5.1 (bits 5 to 7, the identifier), 6.2 (the framing) and 5.3 (the
   sequence), on a side whose connection is open; one that has closed, given up, received CLOSE or found a
   protocol error discards every datagram (5.6). */
static int is_received(const sim_oracle *o, const sim_oside *r, const sim_dg *head)
{
	sim_dg dg = *head;
	sim_msg m;
	int more;

	if (r->ended || r->closed_sent || r->got_close || r->fault) {
		return 0;
	}
	if ((dg.flags & FLAG_FIXED_MASK) != FLAG_FIXED || dg.conn != o->cfg.conn) {
		return 0;
	}
	do {
		more = sim_dg_next(&dg, &m);
	} while (more == 1);
	return more == 0 && seq_fresh(r, dg.seq);
}

/* The sequence s becomes the highest received; the marks of the sequences it passes are cleared. */
static void mark_received(sim_oside *r, uint16_t seq, uint64_t t)
{
	if (!r->have_high || seq_newer(seq, r->high)) {
		uint16_t q = r->high;

		while (r->have_high && q != seq) {
			q++;
			r->seen[q] = 0u;
		}
		r->have_high = 1;
		r->high = seq;
		r->high_at = t;
	}
	r->seen[seq] = 1u;
}

/* The stream bytes carried by the datagram numbered dg are acknowledged. */
static void acknowledge_number(sim_oracle *o, sim_oside *s, uint64_t dg)
{
	size_t lo = s->carried_head;
	size_t hi = s->ncarried;

	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2u;

		if (s->carried[mid].dg < dg) {
			lo = mid + 1u;
		} else {
			hi = mid;
		}
	}
	for (; lo < s->ncarried && s->carried[lo].dg == dg; lo++) {
		const sim_carried *c = &s->carried[lo];

		if (!ranges_add(&s->acked[c->stream], c->a, c->b)) {
			o->oom = 1;
		}
	}
}

/* 5.3: an acknowledgement of a sequence not sent, or of one more than 16384 older than the last sent, is ignored. */
static void acknowledge_seq(sim_oracle *o, sim_oside *s, uint16_t seq)
{
	uint64_t last;
	uint64_t back;

	if (s->sent == 0u) {
		return;
	}
	last = s->sent - 1u;
	back = (uint16_t)((uint16_t)last - seq);
	if (back <= OLDEST_ACKNOWLEDGED && back <= last) {
		acknowledge_number(o, s, last - back);
	}
}

/* The acknowledgement fields of a datagram received at t: what the receiving side has now seen acknowledged. */
static void note_acks(sim_oracle *o, sim_oside *s, uint64_t t, const sim_dg *dg)
{
	unsigned n;
	uint32_t k;

	if (!dg->has_ack) {
		return;
	}
	acknowledge_seq(o, s, dg->ack);
	for (n = 0u; n < ACK_BITS; n++) {
		if (((dg->bits >> n) & 1u) != 0u) {
			acknowledge_seq(o, s, (uint16_t)(dg->ack - 1u - n));
		}
	}
	for (k = 0u; k < 2u; k++) {
		uint64_t u = ranges_from_zero(&s->acked[k]);

		if (u != s->oldest[k].u) {
			s->oldest[k].u = u;
			s->oldest[k].since = t;
			s->oldest[k].noted = 0;
		}
	}
}

/* The receiver finds a protocol error: it reads no further and closes (Section 2, 5.6). */
static void fault(sim_oside *r, const char *why, uint64_t value)
{
	if (!r->fault) {
		r->fault = 1;
		snprintf(r->fault_text, sizeof r->fault_text, "%s (%" PRIu64 ")", why, value);
	}
}

/* 6.2, 6.3, 6.5: the messages of the peer's stream that the bytes delivered now reach, each checked as soon as its
   type and length are delivered. */
static void read_stream(sim_oracle *o, uint32_t side, uint32_t stream)
{
	sim_oside *r = &o->s[side];
	const sim_bytes *q = &o->s[1u - side].queued[stream];
	uint64_t d = ranges_from_zero(&r->got[stream]);
	size_t limit = (size_t)(d < q->n ? d : q->n);

	while (!r->fault && r->parsed[stream] < limit) {
		size_t pos = (size_t)r->parsed[stream];
		uint64_t type, len;
		const char *why;

		if (!sim_msg_head(q->p, limit, &pos, &type, &len)) {
			return;
		}
		why = type_fault(type, 1u - side, stream == 0u ? IN_S0 : IN_S1);
		if (why != NULL) {
			fault(r, why, type);
		} else if (len > o->cfg.max_message[side]) {
			fault(r, "a message in a stream longer than max_message (6.2)", len);
		}
		r->parsed[stream] = pos + len;
	}
}

/* 6.4: a STREAM message received; a protocol error is recorded as the side's fault. */
static void receive_stream(sim_oracle *o, uint32_t side, const sim_msg *m)
{
	sim_oside *r = &o->s[side];
	uint64_t stream, off;
	const uint8_t *data;
	size_t n;

	if (!sim_stream_body(m, &stream, &off, &data, &n)) {
		fault(r, "a malformed STREAM message (6.4)", 0u);
	} else if (stream > 1u || (stream == 1u && side == SIM_SERVER)) {
		fault(r, "a STREAM message for a stream the peer does not send (6.4)", stream);
	} else if (n != 0u && off > UINT64_MAX - n) {
		fault(r, "a STREAM message past offset 2^64 - 1 (6.4)", off);
	} else if (n != 0u && off + n > ranges_from_zero(&r->got[stream]) + o->cfg.window[side]) {
		fault(r, "a stream byte at D + W or beyond (6.4)", off + n - 1u);
	} else if (n != 0u) {
		if (!ranges_add(&r->got[stream], off, off + n)) {
			o->oom = 1;
		}
		read_stream(o, side, (uint32_t)stream);
	}
}

/* The messages of a datagram received, in order, up to its CLOSE (the messages after it are ignored, 5.6) or its
   first protocol error (which ends the reading in the same way). Returns whether the datagram asks for
   acknowledgement. */
static int read_received(sim_oracle *o, uint32_t side, sim_dg *dg)
{
	sim_oside *r = &o->s[side];
	sim_msg m;
	int asks = 0;

	while (!r->got_close && !r->fault && sim_dg_next(dg, &m) == 1) {
		const char *why;

		if (m.type == TYPE_STREAM) {
			asks = 1;
			receive_stream(o, side, &m);
		} else if (m.type == TYPE_CLOSE) {
			r->got_close = 1;
		} else if ((why = type_fault(m.type, 1u - side, IN_D)) != NULL) {
			fault(r, why, m.type);
		}
	}
	return asks;
}

/* What the side did with the arrival against what Sections 2, 5.1, 5.3 and 5.6 say it must do. */
static void check_took(sim_oracle *o, const sim_wire *w, sim_took took, int received)
{
	if (took == SIM_TOOK_RECEIVED && !received) {
		failf(o, w->side, w->t, "took a datagram that 5.1, 5.3 or 5.6 has it discard");
	} else if (took == SIM_TOOK_DISCARDED && received) {
		failf(o, w->side, w->t, "discarded a datagram that is received as Section 2 defines it");
	}
}

void sim_oracle_arrived(sim_oracle *o, const sim_wire *w, sim_took took)
{
	sim_oside *r = &o->s[w->side];
	sim_dg dg;
	int received = sim_dg_open(&dg, w->p, w->n) && is_received(o, r, &dg);
	int asks;

	check_took(o, w, took, received);
	if (!received) {
		return;
	}
	r->received++;
	mark_received(r, dg.seq, w->t);
	note_acks(o, r, w->t, &dg);
	asks = read_received(o, w->side, &dg);
	if (r->got_close || r->fault) {
		drop_owed(o, w->side, w->t);
		return;
	}
	age_pending(r, w->t);
	if (asks) {
		note_pending(o, w->side, w->t, dg.seq);
	}
}

/* ---- the checks on a datagram sent ---- */

/* 5.3: the acknowledgement fields are exactly what the side has received. */
static void check_ack_fields(sim_oracle *o, const sim_wire *w, const sim_dg *dg)
{
	sim_oside *s = &o->s[w->side];
	uint32_t want = 0u;
	uint64_t ms;
	unsigned n;

	if (s->received != 0u && !dg->has_ack) {
		failf(o, w->side, w->t, "a datagram after one was received has no acknowledgement fields (5.3)");
		return;
	}
	if (!dg->has_ack) {
		return;
	}
	if (!s->have_high || dg->ack != s->high) {
		failf(o, w->side, w->t, "ack is %u, not the highest sequence received (5.3)", (unsigned)dg->ack);
		return;
	}
	for (n = 0u; n < ACK_BITS; n++) {
		want |= (uint32_t)s->seen[(uint16_t)(dg->ack - 1u - n)] << n;
	}
	if (dg->bits != want) {
		failf(o, w->side, w->t, "ack bits are %08" PRIx32 ", the datagrams received make %08" PRIx32 " (5.3)", dg->bits,
			want);
	}
	ms = (w->t - s->high_at) / 1000u;
	ms = ms > ACK_DELAY_CAP ? ACK_DELAY_CAP : ms;
	if (dg->delay != ms) {
		failf(o, w->side, w->t, "ack delay is %u ms, the time since the datagram arrived is %u ms (5.3)",
			(unsigned)dg->delay, (unsigned)ms);
	}
}

/* 6.4 and 4.5: no byte at U + W or beyond, U the lowest offset the side has not seen acknowledged and W the peer's
   window; none at 4096 or beyond before the peer's HELLO. */
static void check_window(sim_oracle *o, const sim_wire *w, uint32_t stream, uint64_t off, size_t n)
{
	const sim_oside *s = &o->s[w->side];
	uint64_t limit = PRE_HELLO_OFFSET;

	if (s->peer_known) {
		limit = ranges_from_zero(&s->acked[stream]) + o->cfg.window[1u - w->side];
	}
	if (off + n > limit) {
		failf(o, w->side, w->t, "stream %u byte %" PRIu64 " passes the limit %" PRIu64 " (4.5, 6.4)", (unsigned)stream,
			off + n - 1u, limit);
	}
}

/* Each message that begins in [off, off + n): 6.3, no odd type that no rule defines; 6.2 and 4.5, a body no longer
   than the peer's max_message, or 4096 before the peer's HELLO. */
static void check_message_starts(sim_oracle *o, const sim_wire *w, uint32_t stream, uint64_t off, size_t n)
{
	const sim_oside *s = &o->s[w->side];
	const sim_starts *st = &s->starts[stream];
	uint64_t limit = s->peer_known ? o->cfg.max_message[1u - w->side] : PRE_HELLO_BODY;
	size_t lo = 0u;
	size_t hi = st->n;

	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2u;

		if (st->v[mid].at < off) {
			lo = mid + 1u;
		} else {
			hi = mid;
		}
	}
	for (; lo < st->n && st->v[lo].at < off + n; lo++) {
		if (odd_undefined(st->v[lo].type)) {
			failf(o, w->side, w->t, "stream %u sends type %" PRIu64 ", an odd type no rule defines (6.3)",
				(unsigned)stream, st->v[lo].type);
		}
		if (st->v[lo].body > limit) {
			failf(o, w->side, w->t, "stream %u sends a message body of %" PRIu64 " bytes, above the limit %" PRIu64
				" (4.5, 6.2)", (unsigned)stream, st->v[lo].body, limit);
		}
	}
}

/* Records of datagrams more than 16384 older than the newest can never be acknowledged (5.3): they are dropped. */
static void compact_carried(sim_oside *s)
{
	while (s->carried_head < s->ncarried && s->carried[s->carried_head].dg + OLDEST_ACKNOWLEDGED < s->sent) {
		s->carried_head++;
	}
	if (s->carried_head >= CARRIED_COMPACT && s->carried_head * 2u >= s->ncarried) {
		memmove(s->carried, s->carried + s->carried_head, (s->ncarried - s->carried_head) * sizeof *s->carried);
		s->ncarried -= s->carried_head;
		s->carried_head = 0u;
	}
}

/* The datagram being sent at t carries [off, off + n) of a stream. */
static void record_carried(sim_oracle *o, const sim_wire *w, uint32_t stream, uint64_t off, size_t n)
{
	sim_oside *s = &o->s[w->side];
	sim_oldest *old = &s->oldest[stream];
	sim_carried *grown;
	sim_carried *c;

	if (off <= old->u && old->u < off + n) {
		old->since = w->t;
		old->noted = 0;
	}
	old->sent_end = off + n > old->sent_end ? off + n : old->sent_end;
	compact_carried(s);
	grown = with_room(s->carried, s->ncarried, &s->capcarried, sizeof *s->carried);
	if (grown == NULL) {
		o->oom = 1;
		return;
	}
	s->carried = grown;
	c = &s->carried[s->ncarried++];
	c->dg = s->sent;
	c->stream = stream;
	c->a = off;
	c->b = off + n;
}

static void check_stream_message(sim_oracle *o, const sim_wire *w, const sim_msg *m)
{
	sim_oside *s = &o->s[w->side];
	const sim_bytes *q;
	uint64_t stream, off;
	const uint8_t *data;
	size_t n;

	if (!sim_stream_body(m, &stream, &off, &data, &n)) {
		failf(o, w->side, w->t, "a STREAM message with a malformed body (6.4)");
		return;
	}
	if (stream > 1u || (stream == 1u && w->side != SIM_SERVER)) {
		failf(o, w->side, w->t, "a STREAM message for stream %u, which this side does not send (6.4)", (unsigned)stream);
		return;
	}
	if (n == 0u) {
		return;
	}
	q = &s->queued[stream];
	if (off > q->n || n > q->n - off || memcmp(q->p + off, data, n) != 0) {
		failf(o, w->side, w->t, "stream %u bytes at %" PRIu64 " are not what the application queued (6.4)",
			(unsigned)stream, off);
		return;
	}
	check_window(o, w, (uint32_t)stream, off, n);
	check_message_starts(o, w, (uint32_t)stream, off, n);
	if (stream == 0u && !s->hello_sent && s->hello_end != 0u && off + n >= s->hello_end && off < s->hello_end) {
		s->hello_sent = 1;
	}
	record_carried(o, w, (uint32_t)stream, off, n);
}

/* 5.6: a CLOSE and what may follow it. */
static void check_close(sim_oracle *o, const sim_wire *w, const sim_walk *walk)
{
	sim_oside *s = &o->s[w->side];
	const sim_msg *close = &walk->close;
	size_t text;

	if (!walk->has_close) {
		if (s->closed_sent) {
			failf(o, w->side, w->t, "a datagram after CLOSE that is not a repeat of it (5.6)");
		}
		return;
	}
	if (!s->closed_sent) {
		s->closed_sent = 1;
		s->close_first = w->t;
		s->close_len = close->len;
		memcpy(s->close_body, close->body, close->len < CLOSE_KEPT ? close->len : CLOSE_KEPT);
		if (!sim_close_text(close, &text)) {
			failf(o, w->side, w->t, "a CLOSE whose reason is not a well-formed varint (5.6, 6.1)");
		} else if (text > CLOSE_TEXT_LIMIT) {
			failf(o, w->side, w->t, "a CLOSE text of %zu bytes, longer than 255 (5.6)", text);
		}
		return;
	}
	if (walk->count != 1u || close->len != s->close_len
		|| memcmp(close->body, s->close_body, close->len < CLOSE_KEPT ? close->len : CLOSE_KEPT) != 0) {
		failf(o, w->side, w->t, "a repeat of CLOSE that carries more or other than the first (5.6)");
	}
	if (w->t > s->close_first + CLOSE_REPEAT_US) {
		failf(o, w->side, w->t, "a CLOSE repeated more than five seconds after the first (5.6)");
	}
}

static void check_header(sim_oracle *o, const sim_wire *w, const sim_dg *dg)
{
	sim_oside *s = &o->s[w->side];

	if ((dg->flags & FLAG_FIXED_MASK) != FLAG_FIXED || (dg->flags & FLAG_RESERVED) != 0u) {
		failf(o, w->side, w->t, "flags %02x are not as 5.1 requires", (unsigned)dg->flags);
	}
	if (dg->conn != o->cfg.conn) {
		failf(o, w->side, w->t, "connection identifier %08" PRIx32 " is not the connection's (5.1)", dg->conn);
	}
	if (s->sent != 0u && dg->seq != (uint16_t)(s->last_seq + 1u)) {
		failf(o, w->side, w->t, "sequence %u does not follow %u (5.1)", (unsigned)dg->seq, (unsigned)s->last_seq);
	}
	if (s->sent == 0u && dg->seq != 0u) {
		failf(o, w->side, w->t, "the first sequence is %u, not zero (5.1)", (unsigned)dg->seq);
	}
	s->last_seq = dg->seq;
	check_ack_fields(o, w, dg);
}

static int side_open(const sim_oside *s)
{
	return !s->ended && !s->got_close && !s->closed_sent && !s->fault;
}

/* 5.6's keep-alive is a SHOULD: a gap is an advisory, never a breach. */
static void check_keepalive(sim_oracle *o, uint32_t side, uint64_t t)
{
	const sim_oside *s = &o->s[side];

	if (side_open(s) && t - s->last_send > KEEPALIVE_US + KEEPALIVE_SLACK_US) {
		advise(o, side, t, "no datagram for %" PRIu64 " us on an open connection (5.6)", t - s->last_send);
	}
}

/* 5.4: the oldest unacknowledged stream byte is sent again. The RFC gives no bound an observer can check, so a
   long wait is an advisory, noted once for each wait. */
static void check_resend(sim_oracle *o, uint32_t side, uint64_t t)
{
	sim_oside *s = &o->s[side];
	uint32_t k;

	for (k = 0u; k < 2u && side_open(s); k++) {
		sim_oldest *old = &s->oldest[k];

		if (old->u < old->sent_end && !old->noted && t - old->since > RESEND_ADVISORY_US) {
			old->noted = 1;
			advise(o, side, t, "stream %u byte %" PRIu64 " is unacknowledged and not sent again for %" PRIu64 " us (5.4)",
				(unsigned)k, old->u, t - old->since);
		}
	}
}

static void record_rate(sim_oracle *o, uint32_t side, uint64_t t, size_t n)
{
	sim_oside *s = &o->s[side];
	sim_rec *grown;

	if (!o->cfg.rate_checked[side]) {
		return;
	}
	grown = with_room(s->recs, s->nrecs, &s->caprecs, sizeof *s->recs);
	if (grown == NULL) {
		o->oom = 1;
		return;
	}
	s->recs = grown;
	s->recs[s->nrecs].t = t;
	s->recs[s->nrecs].len = (uint32_t)n;
	s->nrecs++;
}

/* Walks the messages of a datagram sent: the STREAM messages are checked, the types of the others (6.3), and the
   first CLOSE is kept. */
static void walk_sent(sim_oracle *o, const sim_wire *w, sim_dg *dg, sim_walk *out)
{
	sim_msg m;
	int r;

	out->count = 0u;
	out->has_close = 0;
	while ((r = sim_dg_next(dg, &m)) == 1) {
		out->count++;
		if (m.type == TYPE_STREAM) {
			check_stream_message(o, w, &m);
		} else if (m.type == TYPE_CLOSE && !out->has_close) {
			out->close = m;
			out->has_close = 1;
		} else if (odd_undefined(m.type)) {
			failf(o, w->side, w->t, "sends type %" PRIu64 ", an odd type no rule defines (6.3)", m.type);
		}
	}
	if (r < 0) {
		failf(o, w->side, w->t, "the datagram's messages are not framed as 6.2 requires");
	}
}

/* 5.5: a datagram with no message is allowed while they number no more than the datagrams received. */
static void count_sent(sim_oracle *o, const sim_wire *w, size_t messages)
{
	sim_oside *s = &o->s[w->side];

	if (messages != 0u) {
		record_rate(o, w->side, w->t, w->n);
		return;
	}
	s->empty_sent++;
	if (s->empty_sent > s->received) {
		failf(o, w->side, w->t, "more datagrams without a message (%" PRIu64 ") than datagrams received (%" PRIu64
			") (5.5)", s->empty_sent, s->received);
	}
}

void sim_oracle_sent(sim_oracle *o, const sim_wire *w)
{
	sim_oside *s = &o->s[w->side];
	sim_dg dg;
	sim_walk walk;

	if (w->t > SIM_MAX_TIME_US && !s->late_time) {
		s->late_time = 1;
		failf(o, w->side, w->t, "a time past the oracle's range of %" PRIu64 " us", SIM_MAX_TIME_US);
	}
	if (!sim_dg_open(&dg, w->p, w->n)) {
		failf(o, w->side, w->t, "a datagram of %zu bytes has no whole header (5.1)", w->n);
		return;
	}
	if (s->got_close) {
		failf(o, w->side, w->t, "a datagram after a CLOSE was received (5.6)");
	}
	if (w->n > seg_at(s, w->t)->mtu) {
		failf(o, w->side, w->t, "a datagram of %zu bytes passes the peer's mtu %" PRIu64 " (5.5)", w->n,
			seg_at(s, w->t)->mtu);
	}
	check_keepalive(o, w->side, w->t);
	check_resend(o, w->side, w->t);
	check_header(o, w, &dg);
	walk_sent(o, w, &dg, &walk);
	check_close(o, w, &walk);
	check_owed(o, w->side, w->t, &dg);
	if (s->closed_sent) {
		s->npend = 0u;   /* after its CLOSE it sends nothing that could acknowledge (5.6) */
	}
	count_sent(o, w, walk.count);
	s->last_send = w->t;
	s->sent++;
}

void sim_oracle_ended(sim_oracle *o, uint32_t side, uint64_t t, int protocol_error)
{
	sim_oside *s = &o->s[side];

	if (protocol_error && !s->fault) {
		failf(o, side, t, "closed for a protocol error that the oracle does not find in what it received");
	} else if (!protocol_error && s->fault && !s->ended) {
		failf(o, side, t, "ended, but not for the protocol error it received: %s", s->fault_text);
	}
	drop_owed(o, side, t);
	s->ended = 1;
}

/* ---- the rate rule over the whole run ---- */

static sim_amount amount_of(int64_t whole, int64_t micro)
{
	sim_amount a;

	a.whole = whole + micro / MILLION;
	a.micro = micro % MILLION;
	if (a.micro < 0) {
		a.micro += MILLION;
		a.whole--;
	}
	return a;
}

static sim_amount amount_add(sim_amount a, sim_amount b)
{
	return amount_of(a.whole + b.whole, a.micro + b.micro);
}

static sim_amount amount_sub(sim_amount a, sim_amount b)
{
	return amount_of(a.whole - b.whole, a.micro - b.micro);
}

static int amount_less(sim_amount a, sim_amount b)
{
	return a.whole < b.whole || (a.whole == b.whole && a.micro < b.micro);
}

/* rate bytes a second for dt microseconds, with the product split into seconds and the rest, so that it stays
   inside 64 bits for every rate up to SIM_MAX_RATE and dt up to SIM_MAX_TIME_US. */
static sim_amount rate_times(uint64_t rate, uint64_t dt)
{
	uint64_t secs = dt / (uint64_t)MILLION;
	uint64_t rest = rate * (dt % (uint64_t)MILLION);

	return amount_of((int64_t)(rate * secs + rest / (uint64_t)MILLION), (int64_t)(rest % (uint64_t)MILLION));
}

typedef struct sim_sweep {
	sim_amount *min_g;   /* per segment: the least G over the datagrams sent in it */
	int *has_g;
	sim_amount *cum;     /* the allowance from time zero to the start of each segment */
} sim_sweep;

static uint64_t burst_of(const sim_seg *g)
{
	uint64_t tenth = g->rate / 10u;
	uint64_t two = 2u * g->mtu;

	return tenth > two ? tenth : two;
}

/* The allowance from time zero to t, with the segment index of t. */
static sim_amount allowance(const sim_oside *s, const sim_sweep *w, uint64_t t, size_t *seg)
{
	size_t k = s->nsegs;

	while (k > 1u && s->segs[k - 1u].t > t) {
		k--;
	}
	*seg = k - 1u;
	return amount_add(w->cum[k - 1u], rate_times(s->segs[k - 1u].rate, t - s->segs[k - 1u].t));
}

static int sweep_alloc(const sim_oside *s, sim_sweep *w)
{
	size_t k;

	w->min_g = malloc(s->nsegs * sizeof *w->min_g);
	w->has_g = calloc(s->nsegs, sizeof *w->has_g);
	w->cum = malloc(s->nsegs * sizeof *w->cum);
	if (w->min_g == NULL || w->has_g == NULL || w->cum == NULL) {
		return 0;
	}
	w->cum[0] = amount_of(0, 0);
	for (k = 1u; k < s->nsegs; k++) {
		w->cum[k] = amount_add(w->cum[k - 1u], rate_times(s->segs[k - 1u].rate, s->segs[k].t - s->segs[k - 1u].t));
	}
	return 1;
}

/* Is there a datagram i, sent in segment upto or before it, with F - G above the largest burst of the segments
   from its own to upto? A period within one segment gets that segment's burst; one across a change of rate gets
   the larger burst (5.5). */
static int sweep_violated(const sim_oside *s, const sim_sweep *w, size_t upto, sim_amount f)
{
	uint64_t burst = 0u;
	size_t k = upto + 1u;

	while (k-- > 0u) {
		uint64_t b = burst_of(&s->segs[k]);

		burst = b > burst ? b : burst;
		if (w->has_g[k] && amount_less(amount_of((int64_t)burst, 0), amount_sub(f, w->min_g[k]))) {
			return 1;
		}
	}
	return 0;
}

static void check_rate(sim_oracle *o, uint32_t side)
{
	const sim_oside *s = &o->s[side];
	sim_sweep w;
	int64_t sent = 0;
	size_t j;

	if (!o->cfg.rate_checked[side] || s->nrecs == 0u) {
		return;
	}
	if (!sweep_alloc(s, &w)) {
		o->oom = 1;
	} else {
		for (j = 0u; j < s->nrecs; j++) {
			size_t seg;
			sim_amount c = allowance(s, &w, s->recs[j].t, &seg);
			sim_amount g = amount_sub(amount_of(sent, 0), c);

			if (!w.has_g[seg] || amount_less(g, w.min_g[seg])) {
				w.min_g[seg] = g;
				w.has_g[seg] = 1;
			}
			sent += s->recs[j].len;
			if (sweep_violated(s, &w, seg, amount_sub(amount_of(sent, 0), c))) {
				failf(o, side, s->recs[j].t, "the rate of 5.5 is passed: datagram %zu ends a period that holds more than "
					"rate * T + B", j);
				break;
			}
		}
	}
	free(w.min_g);
	free(w.has_g);
	free(w.cum);
}

/* ---- the end of the run ---- */

/* 6.4: by the end of the run an open side has handed up every message whose bytes it has received from offset
   zero (it reads each message as soon as its bytes are delivered). */
static void check_handed_up(sim_oracle *o, uint32_t side, uint64_t t)
{
	const sim_oside *r = &o->s[side];
	uint32_t k;

	if (!side_open(r)) {
		return;
	}
	for (k = 0u; k < 2u; k++) {
		sim_msg m;
		uint64_t end;

		if (queued_at(&o->s[1u - side].queued[k], r->cursor[k], &m, &end) && end <= ranges_from_zero(&r->got[k])) {
			failf(o, side, t, "stream %u: the message at offset %" PRIu64 " was delivered and never handed up (6.4)",
				(unsigned)k, r->cursor[k]);
		}
	}
}

size_t sim_oracle_finish(sim_oracle *o, uint64_t t)
{
	uint32_t side;

	for (side = 0u; side < 2u; side++) {
		const sim_oside *s = &o->s[side];

		if (s->fault && !s->ended) {
			failf(o, side, t, "did not close for the protocol error it received: %s", s->fault_text);
		}
		check_owed(o, side, t, NULL);
		check_keepalive(o, side, t);
		check_resend(o, side, t);
		check_rate(o, side);
		check_handed_up(o, side, t);
	}
	return sim_oracle_breaches(o);
}
