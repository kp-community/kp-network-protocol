/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.payload_misc: the bodies of LEGACY, GAMEDATA, FILEREQ and FILEDATA (Sections 9.2, 9.3 and 12.3, kpnp/codec/
   payload.h). The bytes are those of Appendix A.2 and the edges its text names, typed here. The items of a GAMEDATA
   body and the messages of a LEGACY body are not read by these functions: the body is the serial and the rest. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "kpnp/codec/payload.h"
#include "kpnp_test_guard.h"

/* A.2: a LEGACY body: level 1 and one print message (number 12, level 2, "hi", a line feed, a zero byte) */
static const uint8_t g_legacy[7] = { 0x01, 0x0C, 0x02, 0x68, 0x69, 0x0A, 0x00 };

/* A.2: a GAMEDATA body: level 1, two byte items, a position item and a direction item */
static const uint8_t g_gamedata[14] = { 0x01, 0x01, 0x08, 0x01, 0x14, 0x06, 0x80, 0xA6, 0x1D, 0x0F, 0xC0, 0x01, 0x07, 0x05 };

/* A.2: a FILEREQ body: level 1, entry 0, offset 0 */
static const uint8_t g_filereq[3] = { 0x01, 0x00, 0x00 };

static kpnp_filereq fresh_req(void)
{
	kpnp_filereq m;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	return m;
}

static kpnp_filedata fresh_data(void)
{
	kpnp_filedata m;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	return m;
}

/* A body read as a serial and a rest, then written from them, is the same bytes. */
static bool serial_body_roundtrips(const uint8_t *body, size_t n, uint64_t level, size_t rest_n)
{
	kpnp_level_serial l;
	kpnp_span rest;
	uint8_t out[64];
	size_t len = 99u;

	memset(out, KPNP_TEST_GUARD, sizeof out);
	if (kpnp_serial_body_read(kpnp_span_of(body, n), &l, &rest) != KPNP_OK || l.v != level || rest.n != rest_n ||
	    (rest_n != 0u && rest.p != body + (n - rest_n))) {
		return false;
	}
	return kpnp_serial_body_write(l, rest, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK && len == n &&
	       memcmp(out, body, n) == 0 && out[n] == KPNP_TEST_GUARD;
}

/* 9.2: level 1 and the print message, uninterpreted. */
static void a2_legacy(void)
{
	TEST_CHECK(serial_body_roundtrips(g_legacy, sizeof g_legacy, 1u, 6u));
}

/* 9.3: level 1 and the items, uninterpreted. */
static void a2_gamedata(void)
{
	TEST_CHECK(serial_body_roundtrips(g_gamedata, sizeof g_gamedata, 1u, 13u));
}

/* 9.2, REQ-LEGACY-007: a body of the serial alone is valid; a serial of two bytes and one of ten bytes read whole,\n   and serial 0 is read like any other. */
static void legacy_serial_alone(void)
{
	static const uint8_t one[] = { 0x01 };
	static const uint8_t two[] = { 0xAC, 0x02 };
	static const uint8_t ten[] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01 };
	static const uint8_t zero[] = { 0x00, 0x05 };

	TEST_CHECK(serial_body_roundtrips(one, sizeof one, 1u, 0u));
	TEST_CHECK(serial_body_roundtrips(two, sizeof two, 300u, 0u));
	TEST_CHECK(serial_body_roundtrips(ten, sizeof ten, UINT64_MAX, 0u));
	TEST_CHECK(serial_body_roundtrips(zero, sizeof zero, 0u, 1u));
}

/* 6.1: a body with no serial, a serial cut short or one not in its shortest form is refused, and the results stay
   as they were. */
static void serial_body_refusals(void)
{
	static const uint8_t cut[] = { 0x80 };
	static const uint8_t not_shortest[] = { 0x80, 0x00, 0x01 };
	kpnp_level_serial l = kpnp_level_serial_of(77u);
	kpnp_span rest = kpnp_span_of(g_legacy, 3u);

	TEST_CHECK(kpnp_serial_body_read(kpnp_span_of(NULL, 0u), &l, &rest) == KPNP_E_SHORT);
	TEST_CHECK(kpnp_serial_body_read(kpnp_span_of(cut, sizeof cut), &l, &rest) == KPNP_E_SHORT);
	TEST_CHECK(kpnp_serial_body_read(kpnp_span_of(not_shortest, sizeof not_shortest), &l, &rest) == KPNP_E_MALFORMED);
	TEST_CHECK(l.v == 77u && rest.p == g_legacy && rest.n == 3u);
}

/* 6.2: a write that does not fit writes nothing and reports 0; one byte of room more is enough. */
static void serial_body_buffer(void)
{
	uint8_t out[16];
	size_t len = 99u;
	kpnp_level_serial l = kpnp_level_serial_of(300u);

	memset(out, KPNP_TEST_GUARD, sizeof out);
	TEST_CHECK(kpnp_serial_body_write(l, kpnp_span_of(g_legacy, 7u), kpnp_mspan_of(out, 8u), &len) == KPNP_E_BUFFER);
	TEST_CHECK(len == 0u && out[0] == KPNP_TEST_GUARD && out[7] == KPNP_TEST_GUARD);
	TEST_CHECK(kpnp_serial_body_write(l, kpnp_span_of(g_legacy, 7u), kpnp_mspan_of(out, 9u), &len) == KPNP_OK);
	TEST_CHECK(len == 9u && out[0] == 0xAC && out[1] == 0x02 && memcmp(out + 2, g_legacy, 7u) == 0);
}

/* 12.3: A.2's request, both ways. */
static void a2_filereq(void)
{
	kpnp_filereq m = fresh_req();
	uint8_t out[16];
	size_t len = 99u;

	memset(out, KPNP_TEST_GUARD, sizeof out);
	TEST_CHECK(kpnp_filereq_read(kpnp_span_of(g_filereq, 3u), &m) == KPNP_OK);
	TEST_CHECK(m.serial.v == 1u && m.entry == 0u && m.offset.v == 0u && m.pad == 0u);
	TEST_CHECK(kpnp_filereq_write(&m, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK && len == 3u &&
	           memcmp(out, g_filereq, 3u) == 0 && out[3] == KPNP_TEST_GUARD);
}

/* 12.3: a FILEREQ is a fixed body: bytes after its three fields are ignored, whatever they are. */
static void filereq_trailing_ignored(void)
{
	static const uint8_t body[] = { 0x02, 0x05, 0x80, 0x20, 0xFF, 0x80, 0x80 };
	kpnp_filereq m = fresh_req();

	TEST_CHECK(kpnp_filereq_read(kpnp_span_of(body, sizeof body), &m) == KPNP_OK);
	TEST_CHECK(m.serial.v == 2u && m.entry == 5u && m.offset.v == 4096u);
}

/* 12.3: a FILEREQ cut inside a field is KPNP_E_SHORT, a malformed field KPNP_E_MALFORMED; the struct stays as it was. */
static void filereq_refusals(void)
{
	static const uint8_t body[] = { 0x01, 0x80, 0x01, 0x05 };
	static const uint8_t bad[] = { 0x01, 0x00, 0x80, 0x00 };
	static const uint8_t cut[3] = { 0x01, 0x05, 0x80 };
	kpnp_filereq m = fresh_req();
	size_t k;

	for (k = 0u; k <= sizeof cut; k++) {
		TEST_CHECK(kpnp_filereq_read(kpnp_span_of(cut, k), &m) == KPNP_E_SHORT);
	}
	TEST_CHECK(kpnp_filereq_read(kpnp_span_of(bad, sizeof bad), &m) == KPNP_E_MALFORMED);
	TEST_CHECK(m.serial.v == 0u && m.entry == 0u && m.offset.v == 0u);
	TEST_CHECK(kpnp_filereq_read(kpnp_span_of(body, sizeof body), &m) == KPNP_OK);
	TEST_CHECK(m.serial.v == 1u && m.entry == 128u && m.offset.v == 5u);
}

/* 12.3: the largest serial (ten bytes) and a multi-byte entry and offset write and read back; a request that does not fit writes nothing. */
static void filereq_roundtrip(void)
{
	kpnp_filereq m = fresh_req();
	uint8_t out[32];
	size_t len = 99u;

	memset(out, KPNP_TEST_GUARD, sizeof out);
	m.serial = kpnp_level_serial_of(UINT64_MAX);
	m.entry = 300u;
	m.offset = kpnp_file_off_of(1u << 20);
	TEST_CHECK(kpnp_filereq_write(&m, kpnp_mspan_of(out, 14u), &len) == KPNP_E_BUFFER && len == 0u &&
	           out[0] == KPNP_TEST_GUARD);
	TEST_CHECK(kpnp_filereq_write(&m, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK && len == 10u + 2u + 3u);
	TEST_CHECK(kpnp_filereq_read(kpnp_span_of(out, len), &m) == KPNP_OK && m.serial.v == UINT64_MAX &&
	           m.entry == 300u && m.offset.v == (1u << 20));
}

/* REQ-MSG-002: the serial is read first and alone, so a body of a stale level can be dropped without reading on:
   what follows it need not be a whole message or item. */
static void open_serial_first(void)
{
	static const uint8_t legacy[] = { 0x02, 0xFF, 0xFF };
	static const uint8_t gamedata[] = { 0x02, 0x63, 0x80 };
	kpnp_level_serial l;
	kpnp_span rest;

	TEST_CHECK(kpnp_serial_body_read(kpnp_span_of(legacy, sizeof legacy), &l, &rest) == KPNP_OK && l.v == 2u &&
	           rest.n == 2u && rest.p == legacy + 1 && rest.p[0] == 0xFF && rest.p[1] == 0xFF);
	TEST_CHECK(kpnp_serial_body_read(kpnp_span_of(gamedata, sizeof gamedata), &l, &rest) == KPNP_OK && l.v == 2u &&
	           rest.n == 2u && rest.p == gamedata + 1);
}
/* 12.3: the fields, the status and the data; the data is the rest of the body. */
static void filedata_read_write(void)
{
	static const uint8_t body[] = { 0x01, 0x03, 0x80, 0x20, 0x00, 0xDE, 0xAD, 0xBE, 0xEF };
	kpnp_filedata m = fresh_data();
	uint8_t out[32];
	size_t len = 99u;

	memset(out, KPNP_TEST_GUARD, sizeof out);
	TEST_CHECK(kpnp_filedata_read(kpnp_span_of(body, sizeof body), &m) == KPNP_OK);
	TEST_CHECK(m.serial.v == 1u && m.entry == 3u && m.offset.v == 4096u && m.status == 0u && m.pad == 0u);
	TEST_CHECK(m.data.n == 4u && m.data.p == body + 5 && m.data.p[0] == 0xDE);
	TEST_CHECK(kpnp_filedata_write(&m, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK && len == sizeof body &&
	           memcmp(out, body, len) == 0 && out[len] == KPNP_TEST_GUARD);
	TEST_CHECK(kpnp_filedata_write(&m, kpnp_mspan_of(out, len - 1u), &len) == KPNP_E_BUFFER && len == 0u);
}

/* 12.3: every status is kept as it came, and status 0 with no data is a FILEDATA. */
static void filedata_status_and_empty(void)
{
	static const uint8_t status7[] = { 0x01, 0x00, 0x00, 0x07 };
	static const uint8_t status1[] = { 0x01, 0x00, 0x00, 0x01, 0x41 };
	static const uint8_t big[] = { 0x01, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01 };
	static const uint8_t empty[] = { 0x01, 0x02, 0x03, 0x00 };
	kpnp_filedata m = fresh_data();
	uint8_t out[16];
	size_t len = 99u;

	TEST_CHECK(kpnp_filedata_read(kpnp_span_of(status7, sizeof status7), &m) == KPNP_OK && m.status == 7u &&
	           m.data.n == 0u);
	TEST_CHECK(kpnp_filedata_write(&m, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK && len == sizeof status7 &&
	           memcmp(out, status7, len) == 0);
	TEST_CHECK(kpnp_filedata_read(kpnp_span_of(status1, sizeof status1), &m) == KPNP_OK && m.status == 1u &&
	           m.data.n == 1u);
	TEST_CHECK(kpnp_filedata_read(kpnp_span_of(big, sizeof big), &m) == KPNP_OK && m.status == UINT64_MAX);
	TEST_CHECK(kpnp_filedata_read(kpnp_span_of(empty, sizeof empty), &m) == KPNP_OK && m.entry == 2u &&
	           m.offset.v == 3u && m.status == 0u && m.data.n == 0u);
	TEST_CHECK(kpnp_filedata_write(&m, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK && len == sizeof empty &&
	           memcmp(out, empty, len) == 0);
}

/* 12.3: a FILEDATA cut inside one of its four fields is KPNP_E_SHORT; the struct stays as it was. */
static void filedata_cut(void)
{
	static const uint8_t body[] = { 0x01, 0x02, 0x80, 0x01, 0x00 };
	kpnp_filedata m = fresh_data();
	size_t k;

	for (k = 0u; k < sizeof body; k++) {
		TEST_CHECK(kpnp_filedata_read(kpnp_span_of(body, k), &m) == KPNP_E_SHORT);
	}
	TEST_CHECK(m.serial.v == 0u && m.status == 0u && m.data.n == 0u);
	TEST_CHECK(kpnp_filedata_read(kpnp_span_of(body, sizeof body), &m) == KPNP_OK && m.offset.v == 128u);
}

/* 12.3, the limit: data of 16384 bytes is a FILEDATA, data of 16385 is KPNP_E_RANGE, in
   both directions. The RFC says "at most 16384 bytes" and nothing of what a reader does past it; the library
   refuses, and the struct stays as it was. */
static void open_filedata_over_max(void)
{
	static uint8_t body[4u + KPNP_FILEDATA_MAX + 1u];
	static uint8_t out[4u + KPNP_FILEDATA_MAX + 8u];
	static uint8_t data[KPNP_FILEDATA_MAX + 1u];
	kpnp_filedata m = fresh_data();
	size_t len = 99u;

	memset(body, 0x5A, sizeof body);
	memset(data, 0xC3, sizeof data);
	body[0] = 0x01;
	body[1] = 0x00;
	body[2] = 0x00;
	body[3] = 0x00;
	TEST_CHECK(kpnp_filedata_read(kpnp_span_of(body, 4u + KPNP_FILEDATA_MAX), &m) == KPNP_OK &&
	           m.data.n == KPNP_FILEDATA_MAX);
	m = fresh_data();
	TEST_CHECK(kpnp_filedata_read(kpnp_span_of(body, 4u + KPNP_FILEDATA_MAX + 1u), &m) == KPNP_E_RANGE);
	TEST_CHECK(m.serial.v == 0u && m.data.n == 0u && m.data.p == NULL);

	m = fresh_data();
	m.serial = kpnp_level_serial_of(1u);
	m.data = kpnp_span_of(data, KPNP_FILEDATA_MAX);
	memset(out, KPNP_TEST_GUARD, sizeof out);
	TEST_CHECK(kpnp_filedata_write(&m, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK &&
	           len == 4u + KPNP_FILEDATA_MAX && out[len] == KPNP_TEST_GUARD);
	m.data = kpnp_span_of(data, KPNP_FILEDATA_MAX + 1u);
	memset(out, KPNP_TEST_GUARD, sizeof out);
	TEST_CHECK(kpnp_filedata_write(&m, kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_RANGE && len == 0u);
	TEST_CHECK(out[0] == KPNP_TEST_GUARD);
}

TEST_LIST = {
	{ "a2_legacy", a2_legacy },
	{ "a2_gamedata", a2_gamedata },
	{ "legacy_serial_alone", legacy_serial_alone },
	{ "serial_body_refusals", serial_body_refusals },
	{ "serial_body_buffer", serial_body_buffer },
	{ "a2_filereq", a2_filereq },
	{ "filereq_trailing_ignored", filereq_trailing_ignored },
	{ "filereq_refusals", filereq_refusals },
	{ "filereq_roundtrip", filereq_roundtrip },
	{ "open_serial_first", open_serial_first },
	{ "filedata_read_write", filedata_read_write },
	{ "filedata_status_and_empty", filedata_status_and_empty },
	{ "filedata_cut", filedata_cut },
	{ "open_filedata_over_max", open_filedata_over_max },
	{ NULL, NULL }
};
