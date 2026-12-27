/* SPDX-License-Identifier: GPL-2.0-or-later */
/* api.stats: the connection statistics and the diagnostic table of kpnp/diag.h, and the pull functions of
   kpnp/kpnp.h on real endpoints. The input rule for a struct the caller gives to be filled (an older caller, a
   newer one, a size below the first version, a size that is not a multiple of 8, NULL), through the pull
   functions and through the library's own fill; the layout rule of kpnp_conn_stats; the table of diagnostic
   codes. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "api_test.h"
#include "base/kpnp_diag.h"
#include "kpnp_test_count.h"
#include "kpnp/codec/negotiate.h"
#include "kpnp/kpnp.h"

static const kpnp_conn_id C1 = {1u};
static const kpnp_conn_id C0 = {0u};

/* ---- the layout rule ---- */

/* After the head, every member of kpnp_conn_stats is 8 bytes wide and starts on a multiple of 8. (Not _Alignof: a
   64-bit member of a 32-bit target may align to 4 while the layout is the same.) */
#define EIGHT(member) \
	do { \
		TEST_CHECK(offsetof(kpnp_conn_stats, member) % 8u == 0u); \
		TEST_CHECK(sizeof(((kpnp_conn_stats *)0)->member) == 8u); \
	} while (0)

static void stats_members_are_eight_bytes(void)
{
	EIGHT(opened); EIGHT(age); EIGHT(datagrams_sent); EIGHT(datagrams_received); EIGHT(datagrams_discarded);
	EIGHT(bytes_sent); EIGHT(bytes_received); EIGHT(empty_sent); EIGHT(lost_by_count); EIGHT(lost_by_time);
	EIGHT(stream0_sent); EIGHT(stream0_resent); EIGHT(stream0_delivered); EIGHT(stream1_sent);
	EIGHT(stream1_resent); EIGHT(stream1_delivered); EIGHT(stream_held_max); EIGHT(reorder_max);
	EIGHT(rtt_latest); EIGHT(rtt_min); EIGHT(rtt_max); EIGHT(rtt_smoothed); EIGHT(rtt_sum); EIGHT(rtt_samples);
	EIGHT(peer_ack_delay_max); EIGHT(paced); EIGHT(window_stalled); EIGHT(direct_dropped);
	EIGHT(direct_to_stream); EIGHT(diagnostics); EIGHT(snaps_sent); EIGHT(snaps_dropped); EIGHT(snaps_received);
	EIGHT(snaps_incomplete); EIGHT(levels); EIGHT(level); EIGHT(events_dropped); EIGHT(entities_held);
	EIGHT(events_peak);
	TEST_CHECK(offsetof(kpnp_conn_stats, opened) == 8u);
	TEST_CHECK(sizeof(kpnp_conn_stats) % 8u == 0u);
}

/* The sizes of the wide-event structs on a 32-bit and a 64-bit target: the same members at the same places, the
   pointers and size_t at their width (the layout proof shows there is no padding; this pins what it gives). */
static void struct_sizes(void)
{
	const int wide = sizeof(void *) == 8u;

	TEST_ASSERT(sizeof(void *) == 4u || wide);
	TEST_CHECK(sizeof(kpnp_conn_stats) == 320u);
	TEST_CHECK(sizeof(kpnp_conn_summary) == (wide ? 88u : 56u));
	TEST_CHECK(sizeof(kpnp_ev_closed) == (wide ? 48u : 32u));
	TEST_CHECK(sizeof(kpnp_ev_diag) == (wide ? 40u : 32u));
	TEST_CHECK(sizeof(kpnp_diag_info) == (wide ? 80u : 48u));
}

/* ---- the pull functions ---- */

#define T1 kpnp_time_of(1000000u)

/* The first size of kpnp_conn_stats, which every later library accepts: its members up to events_dropped. */
#define FIRST ((uint32_t)offsetof(kpnp_conn_stats, entities_held))

/* A real server with a level begun and one connection accepted at T1 from 127.0.0.1, pending; its id in *c. NULL
   when any step fails. */
static kpnp_server *server_pending(kpnp_conn_id *c)
{
	static const char request[] = "\xff\xff\xff\xff" "connect 32 1234 5678 \"\\name\\x\" kpnp=1\n";
	kpnp_server *s = api_real_server();
	kpnp_level_desc lv;
	kpnp_connect_req req;
	kpnp_connect_ans ans;
	kpnp_addr from;

	memset(&lv, 0, sizeof lv);
	lv.size = SZ(lv);
	lv.flags = KPNP_LEVEL_OPEN;
	lv.tick_len = kpnp_dur_of(100000u);
	lv.game = "main";
	lv.map = "test";
	lv.title = "Test";
	lv.movement = "kp.pmove";
	memset(&from, 0, sizeof from);
	from.size = SZ(from);
	from.family = KPNP_AF_IPV4;
	from.ip[0] = 127u;
	from.ip[3] = 1u;
	from.port = 27910u;
	memset(&req, 0, sizeof req);
	req.size = SZ(req);
	req.request = kpnp_span_of(request, sizeof request - 1u);
	req.from = &from;
	memset(&ans, 0, sizeof ans);
	ans.size = SZ(ans);
	if (s == NULL || kpnp_server_level_begin(s, &lv) != KPNP_OK || kpnp_server_connect(s, &req, T1, &ans) != KPNP_OK ||
	    ans.kind != KPNP_ANS_ACCEPT) {
		return NULL;
	}
	*c = ans.conn;
	return s;
}

/* A real client whose accepting answer was read at T1: its connection is open, nothing received. NULL when any
   step fails. */
static kpnp_client *client_accepted(void)
{
	static const char head[] = "client_connect";
	char line[64];
	size_t len = 0u;
	kpnp_answer_in in;
	kpnp_answer_out out;
	kpnp_client *c = api_real_client();

	memcpy(line, head, sizeof head - 1u);
	if (c == NULL || kpnp_accept_write(kpnp_proto_ver_of(1u), kpnp_conn_id_of(0x1234abcdu),
		kpnp_mspan_of((uint8_t *)line + sizeof head - 1u, sizeof line - sizeof head), &len) != KPNP_OK) {
		return NULL;
	}
	line[sizeof head - 1u + len] = '\0';
	memset(&in, 0, sizeof in);
	in.size = SZ(in);
	in.kind = KPNP_AIN_CLIENT_CONNECT;
	in.line = line;
	memset(&out, 0, sizeof out);
	out.size = SZ(out);
	if (kpnp_client_answer(c, &in, T1, &out) != KPNP_OK || out.kind != KPNP_AOUT_KPNP) {
		return NULL;
	}
	return c;
}

/* The arguments, then the state: a dead id is KPNP_E_CLOSED, a client before its accepting answer KPNP_E_STATE. */
static void pull_checks_arguments(void)
{
	kpnp_conn_stats st;
	kpnp_server *s = api_real_server();
	kpnp_client *c = api_real_client();

	TEST_ASSERT(s != NULL && c != NULL);
	memset(&st, 0, sizeof st);
	st.size = SZ(st);
	EXPECT(kpnp_server_conn_stats(NULL, C1, &st), KPNP_E_INVALID);
	EXPECT(kpnp_server_conn_stats(s, C1, NULL), KPNP_E_INVALID);
	EXPECT(kpnp_server_conn_stats(s, C0, &st), KPNP_E_INVALID);
	EXPECT(kpnp_client_conn_stats(NULL, &st), KPNP_E_INVALID);
	EXPECT(kpnp_client_conn_stats(c, NULL), KPNP_E_INVALID);
	EXPECT(kpnp_server_conn_stats(s, C1, &st), KPNP_E_CLOSED);
	EXPECT(kpnp_client_conn_stats(c, &st), KPNP_E_STATE);
	api_real_server_end();
	api_real_client_end();
}

/* A size the input rule refuses is KPNP_E_STRUCT_SIZE and the struct is left as it was, on a connection that has
   statistics to give. */
static void pull_refuses_sizes(void)
{
	kpnp_conn_stats st;
	const uint32_t bad[] = {0u, 4u, 8u, FIRST - 8u, FIRST + 4u, SZ(st) + 8u, SZ(st) + 1u, SZ(st) - 4u, 0xFFFFFFF8u};
	kpnp_conn_id id = C0;
	kpnp_server *s = server_pending(&id);
	kpnp_client *c = client_accepted();
	size_t i;

	TEST_ASSERT(s != NULL && c != NULL);
	for (i = 0u; i < COUNT_OF(bad); i++) {
		unsigned char before[sizeof st];

		memset(&st, 0xA5, sizeof st);
		st.size = bad[i];
		memcpy(before, &st, sizeof st);
		EXPECT(kpnp_server_conn_stats(s, id, &st), KPNP_E_STRUCT_SIZE);
		EXPECT(kpnp_client_conn_stats(c, &st), KPNP_E_STRUCT_SIZE);
		TEST_CHECK(memcmp(before, &st, sizeof st) == 0);
	}
	api_real_server_end();
	api_real_client_end();
}

/* A caller's struct inside a larger buffer: the size it names is filled, the canary after it untouched, the pad
   zero; a pending connection gives zeros with its opened, an open client its opened too. */
static void pull_fills_size_and_canary(void)
{
	union {
		kpnp_conn_stats st;
		unsigned char bytes[sizeof(kpnp_conn_stats) + 8u];
	} buf;
	kpnp_conn_id id = C0;
	kpnp_server *s = server_pending(&id);
	kpnp_client *c = client_accepted();
	size_t i;

	TEST_ASSERT(s != NULL && c != NULL);
	memset(&buf, 0xC5, sizeof buf);
	buf.st.size = SZ(buf.st);
	EXPECT(kpnp_server_conn_stats(s, id, &buf.st), KPNP_OK);
	TEST_CHECK(buf.st.size == sizeof buf.st && buf.st.pad == 0u);
	TEST_CHECK(kpnp_time_eq(buf.st.opened, T1) && buf.st.datagrams_received == 0u && buf.st.diagnostics == 0u);
	for (i = sizeof buf.st; i < sizeof buf.bytes; i++) {
		TEST_CHECK(buf.bytes[i] == 0xC5u);
	}
	memset(&buf, 0xC5, sizeof buf);
	buf.st.size = SZ(buf.st);
	EXPECT(kpnp_client_conn_stats(c, &buf.st), KPNP_OK);
	TEST_CHECK(buf.st.size == sizeof buf.st && buf.st.pad == 0u);
	TEST_CHECK(kpnp_time_eq(buf.st.opened, T1) && buf.st.datagrams_received == 0u && buf.st.levels == 0u);
	for (i = sizeof buf.st; i < sizeof buf.bytes; i++) {
		TEST_CHECK(buf.bytes[i] == 0xC5u);
	}
	api_real_server_end();
	api_real_client_end();
}

/* A caller built with an older struct: the first size (304) and the one between (312) are accepted by both pull
   functions, which write that many bytes and none after; a size below the first (296) is refused. */
static void pull_accepts_older_sizes(void)
{
	const uint32_t good[] = {FIRST, FIRST + 8u};
	union {
		kpnp_conn_stats st;
		unsigned char bytes[sizeof(kpnp_conn_stats) + 8u];
	} buf;
	kpnp_conn_id id = C0;
	kpnp_server *s = server_pending(&id);
	kpnp_client *c = client_accepted();
	size_t i;
	size_t k;

	TEST_ASSERT(s != NULL && c != NULL);
	TEST_CHECK(FIRST == 304u);
	for (i = 0u; i < COUNT_OF(good); i++) {
		memset(&buf, 0xC5, sizeof buf);
		buf.st.size = good[i];
		EXPECT(kpnp_server_conn_stats(s, id, &buf.st), KPNP_OK);
		TEST_CHECK(buf.st.size == good[i] && buf.st.pad == 0u && kpnp_time_eq(buf.st.opened, T1));
		for (k = good[i]; k < sizeof buf.bytes; k++) {
			TEST_CHECK_(buf.bytes[k] == 0xC5u, "size %u: byte %u untouched", (unsigned)good[i], (unsigned)k);
		}
		memset(&buf, 0xC5, sizeof buf);
		buf.st.size = good[i];
		EXPECT(kpnp_client_conn_stats(c, &buf.st), KPNP_OK);
		TEST_CHECK(buf.st.size == good[i] && buf.st.pad == 0u && kpnp_time_eq(buf.st.opened, T1));
		for (k = good[i]; k < sizeof buf.bytes; k++) {
			TEST_CHECK_(buf.bytes[k] == 0xC5u, "size %u: byte %u untouched", (unsigned)good[i], (unsigned)k);
		}
	}
	memset(&buf, 0xC5, sizeof buf);
	buf.st.size = FIRST - 8u;
	EXPECT(kpnp_server_conn_stats(s, id, &buf.st), KPNP_E_STRUCT_SIZE);
	EXPECT(kpnp_client_conn_stats(c, &buf.st), KPNP_E_STRUCT_SIZE);
	api_real_server_end();
	api_real_client_end();
}

/* ---- the input rule, through the library's own fill ---- */

/* The library's statistics, each byte its own index plus one, so that a prefix is told from a canary. */
static void make_source(kpnp_conn_stats *src)
{
	unsigned char *b = (unsigned char *)src;
	size_t i;

	for (i = 0u; i < sizeof *src; i++) {
		b[i] = (unsigned char)(i + 1u);
	}
	src->size = SZ(*src);
}

/* A caller built with the first struct: the prefix is filled, a canary after it is untouched. */
static void fill_older_caller(void)
{
	const size_t v1 = FIRST;
	union {
		kpnp_conn_stats st;
		unsigned char bytes[sizeof(kpnp_conn_stats) + 8u];
	} buf;
	kpnp_conn_stats src;
	size_t i;

	make_source(&src);
	memset(&buf, 0xC5, sizeof buf);
	buf.st.size = (uint32_t)v1;
	TEST_CHECK(kpnp_stats_fill(&buf.st, &src) == KPNP_OK);
	TEST_CHECK(buf.st.size == v1);
	TEST_CHECK(buf.st.pad == 0u);
	TEST_CHECK(memcmp(buf.bytes + 8, (const unsigned char *)&src + 8, v1 - 8u) == 0);
	for (i = v1; i < sizeof buf.bytes; i++) {
		TEST_CHECK(buf.bytes[i] == 0xC5u);
	}
}

/* A caller of the library's own size gets every member. */
static void fill_current_caller(void)
{
	kpnp_conn_stats src;
	kpnp_conn_stats out;

	make_source(&src);
	memset(&out, 0xC5, sizeof out);
	out.size = SZ(out);
	TEST_CHECK(kpnp_stats_fill(&out, &src) == KPNP_OK);
	TEST_CHECK(out.size == sizeof out);
	TEST_CHECK(out.pad == 0u);
	TEST_CHECK(memcmp((const unsigned char *)&out + 8, (const unsigned char *)&src + 8, sizeof out - 8u) == 0);
}

/* A newer caller (size above the library's own), a size below the first version, a size that is not a multiple of
   8: KPNP_E_STRUCT_SIZE, and the struct untouched. */
static void fill_refuses_sizes(void)
{
	const size_t v1 = FIRST;
	union {
		kpnp_conn_stats st;
		unsigned char bytes[sizeof(kpnp_conn_stats) + 16u];
	} buf;
	unsigned char before[sizeof buf];
	kpnp_conn_stats src;
	const uint32_t bad[] = {0u, 8u, (uint32_t)v1 - 8u, (uint32_t)v1 + 4u, (uint32_t)v1 + 1u, SZ(src) + 8u,
	                        SZ(src) + 1u, SZ(src) + 16u};
	size_t i;

	make_source(&src);
	for (i = 0u; i < COUNT_OF(bad); i++) {
		memset(&buf, 0xC5, sizeof buf);
		buf.st.size = bad[i];
		memcpy(before, buf.bytes, sizeof buf);
		TEST_CHECK(kpnp_stats_fill(&buf.st, &src) == KPNP_E_STRUCT_SIZE);
		TEST_CHECK_(memcmp(before, buf.bytes, sizeof buf) == 0, "size %u left the struct as it was",
		            (unsigned)bad[i]);
	}
}

/* The size a pull function accepts: from the first size to the library's own, a multiple of 8, and the check is the
   same one. */
static void stats_check_is_the_input_rule(void)
{
	TEST_CHECK(kpnp_stats_check(SZ(kpnp_conn_stats)) == KPNP_OK);
	TEST_CHECK(kpnp_stats_check(FIRST) == KPNP_OK);
	TEST_CHECK(kpnp_stats_check(FIRST + 8u) == KPNP_OK);
	TEST_CHECK(kpnp_stats_check(FIRST - 8u) == KPNP_E_STRUCT_SIZE);
	TEST_CHECK(kpnp_stats_check(FIRST + 4u) == KPNP_E_STRUCT_SIZE);
	TEST_CHECK(kpnp_stats_check(SZ(kpnp_conn_stats) + 8u) == KPNP_E_STRUCT_SIZE);
	TEST_CHECK(kpnp_stats_check(0u) == KPNP_E_STRUCT_SIZE);
	TEST_CHECK(kpnp_stats_size_ok(24u, 16u, 32u) == KPNP_OK);
	TEST_CHECK(kpnp_stats_size_ok(16u, 16u, 32u) == KPNP_OK);
	TEST_CHECK(kpnp_stats_size_ok(32u, 16u, 32u) == KPNP_OK);
	TEST_CHECK(kpnp_stats_size_ok(20u, 16u, 32u) == KPNP_E_STRUCT_SIZE);
	TEST_CHECK(kpnp_stats_size_ok(8u, 16u, 32u) == KPNP_E_STRUCT_SIZE);
	TEST_CHECK(kpnp_stats_size_ok(40u, 16u, 32u) == KPNP_E_STRUCT_SIZE);
}

/* ---- the diagnostic table ---- */

/* Every code with what the table must give it: the kinds, results and sections of the design, the count-only codes
   (the network's and the sender's normal life) among them. Naming each row keeps a change from passing unseen. */
#define CODE(c, kind, result, section, req) {(c), #c, (kind), (result), (section), (req)}

static const struct {
	uint32_t code;
	const char *name;
	uint32_t kind;
	kpnp_result result;
	const char *section;
	const char *req;
} codes[] = {
	CODE(KPNP_DIAG_SHORT_HEADER, KPNP_DIAGK_DISCARD, KPNP_DISCARDED, "5.1", "REQ-HDR-005"),
	CODE(KPNP_DIAG_BAD_FLAGS, KPNP_DIAGK_DISCARD, KPNP_DISCARDED, "5.1", "REQ-HDR-006"),
	CODE(KPNP_DIAG_SEALED, KPNP_DIAGK_DISCARD, KPNP_DISCARDED, "5.1", "REQ-HDR-007"),
	CODE(KPNP_DIAG_WRONG_CONN, KPNP_DIAGK_DISCARD, KPNP_DISCARDED, "5.1", "REQ-HDR-008"),
	CODE(KPNP_DIAG_BAD_FRAMING, KPNP_DIAGK_DISCARD, KPNP_DISCARDED, "6.2", "REQ-FRAME-002"),
	CODE(KPNP_DIAG_DUPLICATE, KPNP_DIAGK_COUNT_ONLY, KPNP_DISCARDED, "5.3", "REQ-ACK-002"),
	CODE(KPNP_DIAG_TOO_OLD, KPNP_DIAGK_COUNT_ONLY, KPNP_DISCARDED, "5.3", "REQ-ACK-002"),
	CODE(KPNP_DIAG_AFTER_CLOSE, KPNP_DIAGK_COUNT_ONLY, KPNP_DISCARDED, "5.6", "REQ-CLOSE-008"),
	CODE(KPNP_DIAG_DIRECT_EXPIRED, KPNP_DIAGK_COUNT_ONLY, KPNP_OK, "5.5", ""),
	CODE(KPNP_DIAG_ACK_IGNORED, KPNP_DIAGK_SURVIVED, KPNP_OK, "5.3", "REQ-ACK-003"),
	CODE(KPNP_DIAG_RTT_NO_SAMPLE, KPNP_DIAGK_COUNT_ONLY, KPNP_OK, "5.3", ""),
	CODE(KPNP_DIAG_STREAM_UNKNOWN, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "6.4", "REQ-STREAM-010"),
	CODE(KPNP_DIAG_STREAM_WINDOW, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "6.4", "REQ-STREAM-008"),
	CODE(KPNP_DIAG_STREAM_END, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "6.4", "REQ-STREAM-013"),
	CODE(KPNP_DIAG_STREAM_MAX_MESSAGE, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "6.2", "REQ-FRAME-004"),
	CODE(KPNP_DIAG_STREAM_MALFORMED, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "6.1", "REQ-INT-005"),
	CODE(KPNP_DIAG_WRONG_SIDE, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "6.5", "REQ-MSG-004"),
	CODE(KPNP_DIAG_WRONG_PLACE, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "6.5", "REQ-MSG-005"),
	CODE(KPNP_DIAG_UNKNOWN_TYPE, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "6.3", "REQ-UNKNOWN-002"),
	CODE(KPNP_DIAG_GIVEN_UP_ACKS, KPNP_DIAGK_ENDED, KPNP_E_CLOSED, "5.3", "REQ-ACK-004"),
	CODE(KPNP_DIAG_GIVEN_UP_SILENCE, KPNP_DIAGK_ENDED, KPNP_E_CLOSED, "5.6", "REQ-CLOSE-002"),
	CODE(KPNP_DIAG_CANNOT_HOLD_CLASS, KPNP_DIAGK_SURVIVED, KPNP_E_CANNOT_HOLD, "5.6", ""),
	CODE(KPNP_DIAG_CANNOT_HOLD_VALUE, KPNP_DIAGK_SURVIVED, KPNP_E_CANNOT_HOLD, "5.6", ""),
	CODE(KPNP_DIAG_HELLO_FIRST, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "4.5", "REQ-HELLO-017"),
	CODE(KPNP_DIAG_HELLO_SECOND, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "4.5", "REQ-HELLO-019"),
	CODE(KPNP_DIAG_HELLO_SIZE, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "4.5", "REQ-HELLO-018"),
	CODE(KPNP_DIAG_HELLO_OFFERED, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "4.5", "REQ-HELLO-007"),
	CODE(KPNP_DIAG_HELLO_BAD, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "4.5", "REQ-HELLO-005"),
	CODE(KPNP_DIAG_EXT_BAD, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "4.7", "REQ-EXT-006"),
	CODE(KPNP_DIAG_PARAM_BAD, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "4.6", "REQ-PARAM-008"),
	CODE(KPNP_DIAG_HTTP_URLS, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "12.4", "REQ-HTTP-009"),
	CODE(KPNP_DIAG_LEVEL_SERIAL, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "7.1", "REQ-LEVEL-007"),
	CODE(KPNP_DIAG_LEVEL_GAMEDIR, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "7.1", "REQ-LEVEL-014"),
	CODE(KPNP_DIAG_LEVEL_BAD, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "7.1", "REQ-LEVEL-008"),
	CODE(KPNP_DIAG_CLASS_BAD, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "7.2", "REQ-CLASS-006"),
	CODE(KPNP_DIAG_READY_CLASSES, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "7.2", "REQ-CLASS-018"),
	CODE(KPNP_DIAG_ENTER_EARLY, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "11.1", "REQ-SIGNON-007"),
	CODE(KPNP_DIAG_CONTROL_BAD, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "10", "REQ-INPUT-005"),
	CODE(KPNP_DIAG_MANIFEST_BAD, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "12.1", "REQ-MANIFEST-002"),
	CODE(KPNP_DIAG_STALE_LEVEL, KPNP_DIAGK_COUNT_ONLY, KPNP_OK, "6.5", "REQ-MSG-002"),
	CODE(KPNP_DIAG_STALE_SIGNON, KPNP_DIAGK_COUNT_ONLY, KPNP_OK, "11.1", "REQ-SIGNON-005"),
	CODE(KPNP_DIAG_FORBIDDEN_CMD, KPNP_DIAGK_SURVIVED, KPNP_OK, "10", ""),
	CODE(KPNP_DIAG_PORT_MOVED, KPNP_DIAGK_SURVIVED, KPNP_OK, "5.2", "REQ-DEMUX-003"),
	CODE(KPNP_DIAG_CONNECT_TIMEOUT, KPNP_DIAGK_ENDED, KPNP_E_CLOSED, "4.4", "REQ-XLOSS-003"),
	CODE(KPNP_DIAG_COMMAND_RATE, KPNP_DIAGK_SURVIVED, KPNP_OK, "10", "REQ-INPUT-007"),
	CODE(KPNP_DIAG_PENDING_TIMEOUT, KPNP_DIAGK_ENDED, KPNP_E_CLOSED, "4.4", "REQ-XLOSS-002"),
	CODE(KPNP_DIAG_OWN_FAULT, KPNP_DIAGK_ENDED, KPNP_E_CLOSED, "5.6", ""),
	CODE(KPNP_DIAG_SNAP_BAD, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "8.2", "REQ-RECORD-002"),
	CODE(KPNP_DIAG_SNAP_PARTS, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "8.4", "REQ-PART-010"),
	CODE(KPNP_DIAG_SNAP_NO_BASE, KPNP_DIAGK_COUNT_ONLY, KPNP_OK, "8.3", "REQ-BASE-004"),
	CODE(KPNP_DIAG_SNAP_DROPPED, KPNP_DIAGK_COUNT_ONLY, KPNP_OK, "8.4", "REQ-PART-004"),
	CODE(KPNP_DIAG_SNAP_NO_ROOM, KPNP_DIAGK_SURVIVED, KPNP_OK, "8.3", ""),
	CODE(KPNP_DIAG_INPUT_BAD, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "10", "REQ-INPUT-009"),
	CODE(KPNP_DIAG_INPUT_OLD, KPNP_DIAGK_COUNT_ONLY, KPNP_OK, "8.3", "REQ-BASE-005"),
	CODE(KPNP_DIAG_ACK_AHEAD, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "8.3", "REQ-BASE-002"),
	CODE(KPNP_DIAG_EVENT_BAD, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "9.1", "REQ-EVENT-004"),
	CODE(KPNP_DIAG_CEVENT_BAD, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "9.5", "REQ-CEVENT-005"),
	CODE(KPNP_DIAG_CEVENT_RATE, KPNP_DIAGK_SURVIVED, KPNP_OK, "9.5", "REQ-CEVENT-008"),
	CODE(KPNP_DIAG_TABLE_BAD, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "7.5", "REQ-TABLE-008"),
	CODE(KPNP_DIAG_BASELINE_BAD, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "8.5", "REQ-BASELINE-004"),
	CODE(KPNP_DIAG_DECL_LIMIT, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "7.6", "REQ-LIMIT-007"),
	CODE(KPNP_DIAG_UNIT_REFUSED, KPNP_DIAGK_SURVIVED, KPNP_E_INVALID, "9.2", "REQ-LEGACY-001"),
	CODE(KPNP_DIAG_NOT_ENTERED, KPNP_DIAGK_COUNT_ONLY, KPNP_OK, "11.1", "REQ-SIGNON-002"),
	CODE(KPNP_DIAG_BASE_EVICTED, KPNP_DIAGK_COUNT_ONLY, KPNP_OK, "8.3", ""),
	CODE(KPNP_DIAG_FILEREQ_BAD, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "12.3", "REQ-FETCH-006"),
	CODE(KPNP_DIAG_FILEDATA_BAD, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "12.3", "REQ-FETCH-008"),
	CODE(KPNP_DIAG_FILEDATA_STALE, KPNP_DIAGK_COUNT_ONLY, KPNP_OK, "12.3", "REQ-FETCH-002"),
	CODE(KPNP_DIAG_DEMO_CUT, KPNP_DIAGK_ENDED, KPNP_E_CLOSED, "13", "REQ-DEMO-003"),
	CODE(KPNP_DIAG_DEMO_BROKEN, KPNP_DIAGK_ENDED, KPNP_E_CLOSED, "13", "REQ-DEMO-008"),
	CODE(KPNP_DIAG_DEMO_REFUSED, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "13", "REQ-DEMO-011"),
	CODE(KPNP_DIAG_DEMO_EXT, KPNP_DIAGK_ENDED, KPNP_E_CLOSED, "13", ""),
	CODE(KPNP_DIAG_DEMO_LIMIT, KPNP_DIAGK_ENDED, KPNP_E_LIMIT, "13", ""),
	CODE(KPNP_DIAG_DEMO_DGRAM, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "13", "REQ-DEMO-002"),
	CODE(KPNP_DIAG_DEMO_ORDER, KPNP_DIAGK_PROTOCOL, KPNP_E_PROTOCOL, "13", "REQ-DEMO-011"),
};

static bool span_is(kpnp_span s, const char *text)
{
	return s.n == strlen(text) && (s.n == 0u || memcmp(s.p, text, s.n) == 0);
}

static void diag_count_is_the_last_code(void)
{
	TEST_CHECK(kpnp_diag_count() == COUNT_OF(codes));
	TEST_CHECK(kpnp_diag_count() == KPNP_DIAG_DEMO_ORDER);
	TEST_CHECK(kpnp_diag_count() == KPNP_DIAG_LAST);
}

/* Each code from 1 to the count has info whose name is its enum name, with a section, text and kind. */
static void diag_info_of_every_code(void)
{
	size_t i;

	for (i = 0u; i < COUNT_OF(codes); i++) {
		const kpnp_diag_info *info = kpnp_diag_info_of(codes[i].code);

		TEST_ASSERT_(info != NULL, "%s", codes[i].name);
		TEST_CHECK_(codes[i].code == i + 1u, "%s runs on from the code before", codes[i].name);
		TEST_CHECK_(info->size == sizeof *info, "%s: size", codes[i].name);
		TEST_CHECK_(info->diag == codes[i].code, "%s: diag", codes[i].name);
		TEST_CHECK_(span_is(info->name, codes[i].name), "%s: name", codes[i].name);
		TEST_CHECK_(info->section.n >= 1u, "%s: section", codes[i].name);
		TEST_CHECK_(info->text.n > 0u, "%s: text", codes[i].name);
		TEST_CHECK_(info->req.n == 0u || (info->req.n > 4u && memcmp(info->req.p, "REQ-", 4) == 0),
		            "%s: req", codes[i].name);
		TEST_CHECK_(info->kind >= KPNP_DIAGK_DISCARD && info->kind <= KPNP_DIAGK_COUNT_ONLY, "%s: kind",
		            codes[i].name);
		TEST_CHECK_(kpnp_diag_info_of(codes[i].code) == info, "%s: the same info each time", codes[i].name);
	}
}

static void diag_info_of_unknown_codes(void)
{
	TEST_CHECK(kpnp_diag_info_of(0u) == NULL);
	TEST_CHECK(kpnp_diag_info_of(kpnp_diag_count() + 1u) == NULL);
	TEST_CHECK(kpnp_diag_info_of(UINT32_MAX) == NULL);
}

/* Each row gives the kind, result, section and requirement of the design; a kind goes with its result (a discard
   is KPNP_DISCARDED, a protocol error KPNP_E_PROTOCOL, a connection given up KPNP_E_CLOSED); only a count-only
   code never becomes an event; and only a protocol error and a giving up end the connection. */
static void diag_rows_as_designed(void)
{
	size_t i;

	for (i = 0u; i < COUNT_OF(codes); i++) {
		const kpnp_diag_info *info = kpnp_diag_info_of(codes[i].code);

		TEST_ASSERT_(info != NULL, "%s", codes[i].name);
		TEST_CHECK_(info->kind == codes[i].kind, "%s: kind", codes[i].name);
		TEST_CHECK_(info->code == codes[i].result, "%s: result", codes[i].name);
		TEST_CHECK_(span_is(info->section, codes[i].section), "%s: section", codes[i].name);
		TEST_CHECK_(span_is(info->req, codes[i].req), "%s: req", codes[i].name);
		if (info->kind == KPNP_DIAGK_DISCARD) {
			TEST_CHECK_(info->code == KPNP_DISCARDED, "%s: a discard", codes[i].name);
		} else if (info->kind == KPNP_DIAGK_PROTOCOL) {
			TEST_CHECK_(info->code == KPNP_E_PROTOCOL, "%s: a protocol error", codes[i].name);
		} else if (info->kind == KPNP_DIAGK_ENDED) {
			TEST_CHECK_(info->code == (codes[i].code == KPNP_DIAG_DEMO_LIMIT ? KPNP_E_LIMIT : KPNP_E_CLOSED),
			            "%s: given up", codes[i].name);
		}
		TEST_CHECK_(kpnp_diag_is_event(codes[i].code) == (info->kind != KPNP_DIAGK_COUNT_ONLY), "%s: event",
		            codes[i].name);
		TEST_CHECK_(kpnp_diag_ends(codes[i].code) ==
		                (info->kind == KPNP_DIAGK_PROTOCOL || info->kind == KPNP_DIAGK_ENDED),
		            "%s: ends", codes[i].name);
	}
	TEST_CHECK(!kpnp_diag_is_event(0u));
	TEST_CHECK(!kpnp_diag_is_event(kpnp_diag_count() + 1u));
	TEST_CHECK(!kpnp_diag_ends(0u));
	TEST_CHECK(!kpnp_diag_ends(kpnp_diag_count() + 1u));
}

/* The codes the session hands to the endpoint as a diagnostic that leaves the connection open never end it: the
   endpoint passes them to delivery, which refuses an ending code (a fault). */
static void session_notes_never_end(void)
{
	static const uint32_t notes[] = {KPNP_DIAG_COMMAND_RATE, KPNP_DIAG_CANNOT_HOLD_CLASS,
	                                 KPNP_DIAG_STALE_LEVEL, KPNP_DIAG_STALE_SIGNON};
	size_t i;

	for (i = 0u; i < COUNT_OF(notes); i++) {
		TEST_CHECK_(kpnp_diag_info_of(notes[i]) != NULL && !kpnp_diag_ends(notes[i]), "code %u", (unsigned)notes[i]);
	}
}

TEST_LIST = {
	{"stats_members_are_eight_bytes", stats_members_are_eight_bytes},
	{"struct_sizes", struct_sizes},
	{"pull_checks_arguments", pull_checks_arguments},
	{"pull_refuses_sizes", pull_refuses_sizes},
	{"pull_fills_size_and_canary", pull_fills_size_and_canary},
	{"pull_accepts_older_sizes", pull_accepts_older_sizes},
	{"fill_older_caller", fill_older_caller},
	{"fill_current_caller", fill_current_caller},
	{"fill_refuses_sizes", fill_refuses_sizes},
	{"stats_check_is_the_input_rule", stats_check_is_the_input_rule},
	{"diag_count_is_the_last_code", diag_count_is_the_last_code},
	{"diag_info_of_every_code", diag_info_of_every_code},
	{"diag_info_of_unknown_codes", diag_info_of_unknown_codes},
	{"session_notes_never_end", session_notes_never_end},
	{"diag_rows_as_designed", diag_rows_as_designed},
	{NULL, NULL}
};
