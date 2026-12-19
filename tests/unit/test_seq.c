/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.seqnum: the receive window and the send record of Section 5.3 (src/base/kpnp_seq.h). */

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "acutest.h"
#include "base/kpnp_seq.h"
#include "kpnp_test_rand.h"

/* A window that has received the given wire sequences, in order. */
static void receive_all(kpnp_rx_window *w, const uint16_t *seqs, size_t n)
{
	size_t i;

	kpnp_rx_init(w);
	for (i = 0; i < n; i++) {
		kpnp_rx_record(w, kpnp_seq16_of(seqs[i]));
	}
}

static kpnp_rx_class classify(const kpnp_rx_window *w, uint16_t s)
{
	return kpnp_rx_classify(w, kpnp_seq16_of(s));
}

static void rx_first_accepted(void)
{
	kpnp_rx_window w;
	kpnp_seq16 ack;
	uint32_t bits;

	kpnp_rx_init(&w);
	TEST_CHECK(classify(&w, 0) == KPNP_RX_NEWER);
	TEST_CHECK(classify(&w, 40000) == KPNP_RX_NEWER);
	kpnp_rx_ack_fields(&w, &ack, &bits);
	TEST_CHECK(ack.v == 0u && bits == 0u);
	kpnp_rx_record(&w, kpnp_seq16_of(40000));
	kpnp_rx_ack_fields(&w, &ack, &bits);
	TEST_CHECK(ack.v == 40000u && bits == 0u);
	TEST_CHECK(classify(&w, 40000) == KPNP_RX_DUPLICATE);
}

static void rx_classify_table(void)
{
	/* 5.3, REQ-ACK-002: H = 100, with 0 to 99 received, so every sequence up to 32 older is a duplicate; here only
	   99 is received, and the others are older or too old */
	static const struct {
		uint16_t s;
		kpnp_rx_class expect;
	} at100[] = {
		{ 101, KPNP_RX_NEWER }, { 100, KPNP_RX_DUPLICATE }, { 99, KPNP_RX_DUPLICATE }, { 98, KPNP_RX_OLDER },
		{ 68, KPNP_RX_OLDER }, { 67, KPNP_RX_TOO_OLD }, { 0, KPNP_RX_TOO_OLD },
		{ 100 + 32767, KPNP_RX_NEWER }, { 100 + 32768, KPNP_RX_TOO_OLD },
	};
	/* across the wrap: H = 5, with 4 received; 65535 is 6 older, 65509 is 32 older, 65508 is 33 older */
	static const struct {
		uint16_t s;
		kpnp_rx_class expect;
	} at5[] = {
		{ 6, KPNP_RX_NEWER }, { 5, KPNP_RX_DUPLICATE }, { 4, KPNP_RX_DUPLICATE }, { 65535, KPNP_RX_OLDER },
		{ 65509, KPNP_RX_OLDER }, { 65508, KPNP_RX_TOO_OLD }, { 65504, KPNP_RX_TOO_OLD },
	};
	kpnp_rx_window w;
	size_t i;

	kpnp_rx_init(&w);
	kpnp_rx_record(&w, kpnp_seq16_of(99));
	kpnp_rx_record(&w, kpnp_seq16_of(100));
	for (i = 0; i < sizeof at100 / sizeof at100[0]; i++) {
		TEST_CHECK_(classify(&w, at100[i].s) == at100[i].expect, "H=100: %u", (unsigned)at100[i].s);
	}
	kpnp_rx_init(&w);
	kpnp_rx_record(&w, kpnp_seq16_of(4));
	kpnp_rx_record(&w, kpnp_seq16_of(5));
	for (i = 0; i < sizeof at5 / sizeof at5[0]; i++) {
		TEST_CHECK_(classify(&w, at5[i].s) == at5[i].expect, "H=5: %u", (unsigned)at5[i].s);
	}
}

static void ack_fields_a2(void)
{
	/* the datagram of Appendix A.2: sequences 0, 1, 3 and 4 received */
	static const uint16_t seqs[] = { 0, 1, 3, 4 };
	kpnp_rx_window w;
	kpnp_seq16 ack;
	uint32_t bits;

	receive_all(&w, seqs, sizeof seqs / sizeof seqs[0]);
	kpnp_rx_ack_fields(&w, &ack, &bits);
	TEST_CHECK(ack.v == 4u);
	TEST_CHECK_(bits == 0x0000000Du, "bits %08x", (unsigned)bits);
	TEST_CHECK(classify(&w, 2) == KPNP_RX_OLDER);
	kpnp_rx_record(&w, kpnp_seq16_of(2));
	kpnp_rx_ack_fields(&w, &ack, &bits);
	TEST_CHECK_(bits == 0x0000000Fu, "bits %08x", (unsigned)bits);
	/* recording a duplicate or a too old sequence changes nothing */
	kpnp_rx_record(&w, kpnp_seq16_of(2));
	kpnp_rx_record(&w, kpnp_seq16_of(4));
	kpnp_rx_ack_fields(&w, &ack, &bits);
	TEST_CHECK(ack.v == 4u && bits == 0x0000000Fu);
}

static void rx_jump(void)
{
	static const uint16_t seqs[] = { 10, 11, 12 };
	kpnp_rx_window w;
	kpnp_seq16 ack;
	uint32_t bits;

	receive_all(&w, seqs, sizeof seqs / sizeof seqs[0]);
	kpnp_rx_ack_fields(&w, &ack, &bits);
	TEST_CHECK(bits == 0x3u);
	/* 40 ahead: the old window is gone, and the old highest is more than 32 older */
	kpnp_rx_record(&w, kpnp_seq16_of(52));
	kpnp_rx_ack_fields(&w, &ack, &bits);
	TEST_CHECK(ack.v == 52u && bits == 0u);
	TEST_CHECK(classify(&w, 12) == KPNP_RX_TOO_OLD);
	/* exactly 32 ahead: the old highest is the last bit */
	kpnp_rx_record(&w, kpnp_seq16_of(84));
	kpnp_rx_ack_fields(&w, &ack, &bits);
	TEST_CHECK_(bits == 0x80000000u, "bits %08x", (unsigned)bits);
	/* 33 ahead: out of the window */
	kpnp_rx_record(&w, kpnp_seq16_of(117));
	kpnp_rx_ack_fields(&w, &ack, &bits);
	TEST_CHECK(bits == 0u);
	/* across the wrap: 3 is 9 newer than 65530, which becomes bit 8 */
	kpnp_rx_init(&w);
	kpnp_rx_record(&w, kpnp_seq16_of(65530));
	kpnp_rx_record(&w, kpnp_seq16_of(3));
	kpnp_rx_ack_fields(&w, &ack, &bits);
	TEST_CHECK(ack.v == 3u && bits == (1u << 8));
	TEST_CHECK(classify(&w, 65530) == KPNP_RX_DUPLICATE);
	TEST_CHECK(classify(&w, 65531) == KPNP_RX_OLDER);
	TEST_CHECK(classify(&w, 65507) == KPNP_RX_OLDER);
	TEST_CHECK(classify(&w, 65506) == KPNP_RX_TOO_OLD);
}

/* The number taken, or UINT64_MAX when take refused (a test value never taken below the top). */
static uint64_t take(kpnp_tx_state *t)
{
	kpnp_seq s = kpnp_seq_of(UINT64_MAX);

	return kpnp_tx_take(t, &s) ? s.v : UINT64_MAX;
}

static void tx_nothing_sent(void)
{
	kpnp_tx_state t;
	kpnp_seq acked;
	uint32_t a;

	kpnp_tx_init(&t);
	for (a = 0; a < 65536u; a += 257u) {
		TEST_CHECK(!kpnp_tx_ack_usable(&t, kpnp_seq16_of((uint16_t)a), NULL));
	}
	TEST_CHECK(!kpnp_tx_ack_usable(&t, kpnp_seq16_of(0), &acked));
	TEST_CHECK(!kpnp_tx_ack_usable(&t, kpnp_seq16_of(65535), &acked));
	/* once a datagram is sent, 0 is usable (datagrams are numbered from zero, 5.1) */
	TEST_CHECK(take(&t) == 0u);
	TEST_CHECK(take(&t) == 1u);
	TEST_CHECK(kpnp_tx_ack_usable(&t, kpnp_seq16_of(0), &acked) && acked.v == 0u);
	TEST_CHECK(kpnp_tx_ack_usable(&t, kpnp_seq16_of(1), &acked) && acked.v == 1u);
	TEST_CHECK(!kpnp_tx_ack_usable(&t, kpnp_seq16_of(2), &acked));
}

/* Takes numbers until the last one sent is last. */
static void send_up_to(kpnp_tx_state *t, uint64_t last)
{
	uint64_t s;

	do {
		s = take(t);
	} while (s < last);
}

/* A send record whose last sent datagram is the given one, reached by taking every number up to it. */
static kpnp_tx_state sent_up_to(uint64_t last)
{
	kpnp_tx_state t;

	kpnp_tx_init(&t);
	send_up_to(&t, last);
	return t;
}

static bool usable(uint64_t last, uint16_t ack)
{
	kpnp_tx_state t = sent_up_to(last);

	return kpnp_tx_ack_usable(&t, kpnp_seq16_of(ack), NULL);
}

static void tx_ack_usable(void)
{
	kpnp_tx_state t;
	kpnp_seq acked;

	/* 5.3, REQ-ACK-003: last sent 20000 */
	TEST_CHECK(usable(20000, 20000));
	TEST_CHECK(usable(20000, 3616));
	TEST_CHECK(!usable(20000, 3615));
	TEST_CHECK(!usable(20000, 20001));
	/* last sent 1000: 1001 is not sent; 50152 is 16384 older by the 16-bit distance, below sequence zero */
	TEST_CHECK(!usable(1000, 1001));
	TEST_CHECK(!usable(1000, 50152));
	TEST_CHECK(usable(1000, 0));
	/* last sent 5: 65535 would be sequence -1 */
	TEST_CHECK(!usable(5, 65535));
	TEST_CHECK(usable(5, 0));
	/* across the wrap: last sent 70000, whose wire value is 4464 */
	TEST_CHECK(usable(70000, 4464));
	TEST_CHECK(usable(70000, 65535));
	TEST_CHECK(!usable(70000, 4465));
	t = sent_up_to(70000);
	TEST_CHECK(kpnp_tx_ack_usable(&t, kpnp_seq16_of(65535), &acked) && acked.v == 65535u);
	TEST_CHECK(kpnp_tx_ack_usable(&t, kpnp_seq16_of(4464), &acked) && acked.v == 70000u);
}

/* Every wire value against one send record: usable exactly when it is at most 16384 older than the last sent
   (by the 16-bit distance) and not below sequence zero; acked is then the last sent less that distance. */
static bool sweep_acks(const kpnp_tx_state *t, uint64_t last)
{
	uint32_t a;

	for (a = 0; a < 65536u; a++) {
		uint64_t back = ((uint64_t)(last & 0xFFFFu) + 65536u - a) & 0xFFFFu;
		bool want = back <= KPNP_ACK_RANGE_MAX && back <= last;
		kpnp_seq acked = kpnp_seq_of(0);
		bool got = kpnp_tx_ack_usable(t, kpnp_seq16_of((uint16_t)a), &acked);

		if (got != want || (got && acked.v != last - back)) {
			TEST_MSG("last sent %llu, ack %u: usable %d", (unsigned long long)last, (unsigned)a, (int)got);
			return false;
		}
	}
	return true;
}

/* 5.3, REQ-ACK-003: the edges of the acknowledgement range, near zero, near 16384 and across the wraps. */
static void tx_ack_sweep(void)
{
	static const uint64_t lasts[] = {
		0, 1, 5, 1000, 16383, 16384, 16385, 20000, 65535, 65536, 65537, 70000, 81919, 81920, 81921, 131072,
	};
	kpnp_tx_state t;
	size_t i;

	kpnp_tx_init(&t);
	for (i = 0; i < sizeof lasts / sizeof lasts[0]; i++) {
		send_up_to(&t, lasts[i]);
		TEST_CHECK_(sweep_acks(&t, lasts[i]), "last sent %llu", (unsigned long long)lasts[i]);
	}
}

static void tx_take_counts(void)
{
	kpnp_tx_state t;
	kpnp_seq acked;
	uint32_t i;
	bool in_order = true;

	kpnp_tx_init(&t);
	for (i = 0; i < 70000u && in_order; i++) {
		in_order = take(&t) == i;
	}
	TEST_CHECK(in_order);
	TEST_CHECK(kpnp_tx_ack_usable(&t, kpnp_seq16_of(69999u & 0xFFFFu), &acked) && acked.v == 69999u);
	TEST_CHECK(take(&t) == 70000u);
}

/* At the top of the 64-bit count. No test can send 2^64 datagrams, so these records are set up directly. */
static void tx_at_top(void)
{
	kpnp_tx_state t;
	kpnp_seq s = kpnp_seq_of(7);
	kpnp_seq acked;

	kpnp_tx_init(&t);
	t.next = kpnp_seq_of(UINT64_MAX - 1u);
	TEST_CHECK(kpnp_tx_take(&t, &s) && s.v == UINT64_MAX - 1u);
	/* the number after it would be 2^64-1, past which the record cannot count: refused, *out untouched */
	s = kpnp_seq_of(7);
	TEST_CHECK(!kpnp_tx_take(&t, &s) && s.v == 7u);
	TEST_CHECK(!kpnp_tx_take(&t, &s) && s.v == 7u);
	/* the record still judges acknowledgements of what was sent */
	TEST_CHECK(kpnp_tx_ack_usable(&t, kpnp_seq_low16(kpnp_seq_of(UINT64_MAX - 1u)), &acked));
	TEST_CHECK(acked.v == UINT64_MAX - 1u);
	TEST_CHECK(!kpnp_tx_ack_usable(&t, kpnp_seq_low16(kpnp_seq_of(UINT64_MAX)), &acked));
}

/* The receive window at the top of the 64-bit count; set up directly for the same reason. The extended highest
   never goes down: a newer sequence past 2^64-1 leaves the window as it is. */
static void rx_at_top(void)
{
	kpnp_rx_window w;
	kpnp_seq16 ack;
	uint32_t bits;

	kpnp_rx_init(&w);
	kpnp_rx_record(&w, kpnp_seq16_of(0xFFF9u));
	w.highest = kpnp_seq_of(UINT64_MAX - 6u); /* wire value 0xFFF9 */
	/* 0xFFFC is three newer and still below the top */
	kpnp_rx_record(&w, kpnp_seq16_of(0xFFFCu));
	kpnp_rx_ack_fields(&w, &ack, &bits);
	TEST_CHECK(ack.v == 0xFFFCu && bits == 0x4u);
	/* 3 is seven newer: past the top, so the window stays */
	TEST_CHECK(classify(&w, 3) == KPNP_RX_NEWER);
	kpnp_rx_record(&w, kpnp_seq16_of(3));
	kpnp_rx_ack_fields(&w, &ack, &bits);
	TEST_CHECK(ack.v == 0xFFFCu && bits == 0x4u);
	/* an older sequence is still recorded */
	kpnp_rx_record(&w, kpnp_seq16_of(0xFFFAu));
	kpnp_rx_ack_fields(&w, &ack, &bits);
	TEST_CHECK(ack.v == 0xFFFCu && bits == 0x6u);
	/* 0xFFFF is the top itself, and still reachable */
	kpnp_rx_record(&w, kpnp_seq16_of(0xFFFFu));
	kpnp_rx_ack_fields(&w, &ack, &bits);
	TEST_CHECK(ack.v == 0xFFFFu && bits == 0x34u);
	kpnp_rx_record(&w, kpnp_seq16_of(0));
	kpnp_rx_ack_fields(&w, &ack, &bits);
	TEST_CHECK(ack.v == 0xFFFFu && bits == 0x34u);
}

/* ---- the property: the window against a plain set of received sequences ---- */

/* Extended sequences a trial may reach; a trial ends when an arrival would pass it. */
#define MODEL_SPAN (UINT64_C(1) << 23)

typedef struct rx_model {
	uint8_t *got;    /* one bit for each extended sequence: received */
	int64_t highest; /* -1 before the first */
} rx_model;

static bool model_has(const rx_model *m, int64_t e)
{
	size_t byte = (size_t)((uint64_t)e >> 3);
	unsigned bit = 1u << ((uint64_t)e & 7u);

	return e >= 0 && (m->got[byte] & bit) != 0u;
}

static void model_set(rx_model *m, int64_t e)
{
	size_t byte = (size_t)((uint64_t)e >> 3);
	unsigned bit = 1u << ((uint64_t)e & 7u);

	m->got[byte] = (uint8_t)(m->got[byte] | bit);
	if (e > m->highest) {
		m->highest = e;
	}
}

static kpnp_rx_class model_classify(const rx_model *m, int64_t e)
{
	if (m->highest < 0 || e > m->highest) {
		return KPNP_RX_NEWER;
	}
	/* more than 32 older is TOO_OLD whether or not it was received: the window no longer knows */
	if (m->highest - e > 32) {
		return KPNP_RX_TOO_OLD;
	}
	return model_has(m, e) ? KPNP_RX_DUPLICATE : KPNP_RX_OLDER;
}

static uint16_t wire_of(int64_t e)
{
	return (uint16_t)((uint64_t)e & 0xFFFFu);
}

/* How a trial's sender behaves: the largest jump forward, and the most it skips (a loss) when it sends on. */
typedef struct sender {
	int64_t front; /* the next sequence it sends in order */
	uint64_t max_jump;
	uint64_t max_step;
} sender;

/* The next arrival: mostly the sender's next (after a loss when max_step is above 1), sometimes a jump forward,
   otherwise an old one: a repeat, a late one or one too old. */
static int64_t arrival(sender *snd, const rx_model *m, kpnp_test_rand *rnd)
{
	uint64_t pick = kpnp_test_rand_next(rnd) % 100u;
	uint64_t amount = kpnp_test_rand_next(rnd);
	int64_t e = snd->front;

	if (pick < 60u || m->highest < 0) {
		snd->front += 1 + (int64_t)(amount % snd->max_step);
		return e;
	}
	if (pick < 70u) {
		e = m->highest + 1 + (int64_t)(amount % snd->max_jump);
		snd->front = e + 1;
		return e;
	}
	e = m->highest - (int64_t)(amount % 70u);
	return e < 0 ? 0 : e;
}

/* The ack fields against the model's set. */
static bool fields_match(const rx_model *m, const kpnp_rx_window *w)
{
	kpnp_seq16 ack;
	uint32_t bits;
	uint32_t want = 0u;
	uint32_t n;

	kpnp_rx_ack_fields(w, &ack, &bits);
	for (n = 0; n < 32u; n++) {
		if (model_has(m, m->highest - 1 - (int64_t)n)) {
			want |= UINT32_C(1) << n;
		}
	}
	if (ack.v != wire_of(m->highest) || bits != want) {
		TEST_MSG("ack %u bits %08x, model %u %08x", (unsigned)ack.v, (unsigned)bits,
			(unsigned)wire_of(m->highest), (unsigned)want);
		return false;
	}
	return true;
}

/* One trial of arrivals with loss, repeats, reordering and jumps across the wraps; false at the first
   difference. Every arrival is classified and then recorded once, whatever its class. */
static bool run_order(unsigned trial, kpnp_test_rand *rnd, uint8_t *got)
{
	static const uint64_t jumps[] = { 32767, 40, 5, 100 };
	rx_model m;
	kpnp_rx_window w;
	sender snd;
	uint64_t start = kpnp_test_rand_next(rnd) % 140000u;
	uint32_t n;

	memset(got, 0, (size_t)(MODEL_SPAN / 8u));
	m.got = got;
	m.highest = -1;
	snd.front = (int64_t)start;
	snd.max_jump = jumps[trial % 4u];
	snd.max_step = trial % 2u == 1u ? 3u : 1u;
	kpnp_rx_init(&w);
	for (n = 0; n < 20000u; n++) {
		int64_t e = arrival(&snd, &m, rnd);
		kpnp_rx_class want;
		kpnp_rx_class got_class;

		if ((uint64_t)e >= MODEL_SPAN) {
			return true;
		}
		want = model_classify(&m, e);
		got_class = classify(&w, wire_of(e));
		if (got_class != want) {
			TEST_MSG("trial %u arrival %u: class %d, model %d", trial, (unsigned)n, (int)got_class, (int)want);
			return false;
		}
		kpnp_rx_record(&w, kpnp_seq16_of(wire_of(e)));
		if (want == KPNP_RX_NEWER || want == KPNP_RX_OLDER) {
			model_set(&m, e);
		}
		if (!fields_match(&m, &w)) {
			return false;
		}
	}
	return true;
}

static void rx_model_property(void)
{
	kpnp_test_rand rnd = kpnp_test_rand_seed(UINT64_C(0x5EED0001));
	uint8_t *got = (uint8_t *)malloc((size_t)(MODEL_SPAN / 8u));
	unsigned trial;
	bool ok = true;

	TEST_ASSERT(got != NULL);
	for (trial = 0; trial < 40u && ok; trial++) {
		ok = run_order(trial, &rnd, got);
	}
	TEST_CHECK_(ok, "trial %u differs from the model", trial - 1u);
	free(got);
}

TEST_LIST = {
	{ "rx_first_accepted", rx_first_accepted },
	{ "rx_classify_table", rx_classify_table },
	{ "ack_fields_a2", ack_fields_a2 },
	{ "rx_jump", rx_jump },
	{ "rx_at_top", rx_at_top },
	{ "tx_nothing_sent", tx_nothing_sent },
	{ "tx_ack_usable", tx_ack_usable },
	{ "tx_ack_sweep", tx_ack_sweep },
	{ "tx_take_counts", tx_take_counts },
	{ "tx_at_top", tx_at_top },
	{ "rx_model", rx_model_property },
	{ NULL, NULL }
};
