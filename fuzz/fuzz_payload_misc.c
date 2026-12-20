/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of the bodies of LEGACY and GAMEDATA (the serial and the rest), FILEREQ and FILEDATA (9.2, 9.3,
   12.3, kpnp_serial_body_read and the file bodies). The first byte of the input chooses the body (the low two bits:
   0 serial and rest, 1 FILEREQ, 2 FILEDATA, 3 the same as 2); the rest is the body.

   The oracle is a small model of the bodies written here: a varint is one to ten bytes, the last without the
   continuation bit, shortest form only, at most 2^64 - 1. The model says how many bytes the fields take and whether
   the reader must answer KPNP_E_SHORT or KPNP_E_MALFORMED; a body the reader takes is written again as the same
   bytes up to the end of its fields (a FILEREQ's trailing bytes are not written); every shorter prefix of the
   fields is cut short, never another body; a FILEDATA with more than 16384 data bytes is KPNP_E_RANGE and the data
   of one read whole is the rest of the body.

   The same entry point is linked into the libFuzzer binary fuzz_payload_misc (clang-fuzz) and into the smoke test
   every preset runs (fuzz_smoke_main.c). A broken rule aborts, which the fuzzer reports as a crash. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_payload_misc"
#include "fuzz_check.h"
#include "kpnp/codec/payload.h"

#define MAX_INPUT 40000u
#define VARINT_BYTES 10u
#define DATA_MAX 16384u

/* The model of a varint at the front of p: its length (1 to 10), 0 when the bytes end inside it, -1 when it is
   not in the shortest form or does not fit 64 bits. *v is its value. */
static int model_varint(const uint8_t *p, size_t n, uint64_t *v)
{
	size_t i;

	*v = 0u;
	for (i = 0u; i < n && i < VARINT_BYTES; i++) {
		unsigned low = p[i] & 0x7Fu;

		if (i == VARINT_BYTES - 1u && low > 1u) {
			return -1;
		}
		*v |= (uint64_t)low << (7u * i);
		if ((p[i] & 0x80u) == 0u) {
			return (i > 0u && low == 0u) ? -1 : (int)(i + 1u);
		}
	}
	return n >= VARINT_BYTES ? -1 : 0;
}

/* The model of count varints at the front of body: how many bytes they take, 0 when cut short, -1 when malformed.
   The first field that is cut or malformed decides. */
static long model_fields(const uint8_t *body, size_t n, unsigned count, uint64_t *vals)
{
	size_t at = 0u;
	unsigned k;

	for (k = 0u; k < count; k++) {
		int len = model_varint(body + at, n - at, &vals[k]);

		if (len <= 0) {
			return len;
		}
		at += (size_t)len;
	}
	return (long)at;
}

/* The result the reader must give for a body whose fields model_fields measured as taken. */
static kpnp_result model_result(long taken)
{
	if (taken > 0) {
		return KPNP_OK;
	}
	return taken == 0 ? KPNP_E_SHORT : KPNP_E_MALFORMED;
}

static void check_serial(const uint8_t *body, size_t n)
{
	kpnp_level_serial l = kpnp_level_serial_of(77u);
	kpnp_span rest = kpnp_span_of(NULL, 0u);
	uint64_t want;
	long taken = model_fields(body, n, 1u, &want);
	kpnp_result r = kpnp_serial_body_read(kpnp_span_of(body, n), &l, &rest);
	static uint8_t out[MAX_INPUT];
	size_t len = 0u;
	size_t k;

	CHECK(r == model_result(taken));
	if (r != KPNP_OK) {
		CHECK(l.v == 77u && rest.n == 0u);
		return;
	}
	CHECK(l.v == want && rest.n == n - (size_t)taken && (rest.n == 0u || rest.p == body + taken));
	CHECK(kpnp_serial_body_write(l, rest, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
	CHECK(len == n && memcmp(out, body, n) == 0);
	CHECK(kpnp_serial_body_write(l, rest, kpnp_mspan_of(out, n - 1u), &len) == KPNP_E_BUFFER && len == 0u);
	for (k = 0u; k < (size_t)taken; k++) {
		CHECK(kpnp_serial_body_read(kpnp_span_of(body, k), &l, &rest) == KPNP_E_SHORT);
	}
}

static void check_filereq(const uint8_t *body, size_t n)
{
	kpnp_filereq m;
	kpnp_filereq again;
	uint64_t want[3];
	long taken = model_fields(body, n, 3u, want);
	kpnp_result r;
	static uint8_t out[3u * VARINT_BYTES];
	size_t len = 0u;
	size_t k;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	r = kpnp_filereq_read(kpnp_span_of(body, n), &m);
	CHECK(r == model_result(taken));
	if (r != KPNP_OK) {
		CHECK(m.serial.v == 0u && m.entry == 0u && m.offset.v == 0u);
		return;
	}
	CHECK(m.serial.v == want[0] && m.entry == want[1] && m.offset.v == want[2] && m.pad == 0u);
	CHECK(kpnp_filereq_write(&m, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
	CHECK(len == (size_t)taken && memcmp(out, body, len) == 0);
	CHECK(kpnp_filereq_write(&m, kpnp_mspan_of(out, len - 1u), &len) == KPNP_E_BUFFER && len == 0u);
	again = m;
	again.entry = ~m.entry;
	CHECK(kpnp_filereq_read(kpnp_span_of(body, (size_t)taken), &again) == KPNP_OK && again.serial.v == m.serial.v &&
	      again.entry == m.entry && again.offset.v == m.offset.v);
	for (k = 0u; k < (size_t)taken; k++) {
		kpnp_filereq cut = m;

		CHECK(kpnp_filereq_read(kpnp_span_of(body, k), &cut) == KPNP_E_SHORT);
	}
}

static void check_filedata(const uint8_t *body, size_t n)
{
	kpnp_filedata m;
	uint64_t want[4];
	long taken = model_fields(body, n, 4u, want);
	kpnp_result r;
	static uint8_t out[MAX_INPUT];
	size_t len = 0u;
	size_t k;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	r = kpnp_filedata_read(kpnp_span_of(body, n), &m);
	if (taken > 0 && n - (size_t)taken > DATA_MAX) {
		CHECK(r == KPNP_E_RANGE && m.data.n == 0u && m.serial.v == 0u);
		return;
	}
	CHECK(r == model_result(taken));
	if (r != KPNP_OK) {
		CHECK(m.serial.v == 0u && m.status == 0u && m.data.n == 0u);
		return;
	}
	CHECK(m.serial.v == want[0] && m.entry == want[1] && m.offset.v == want[2] && m.status == want[3]);
	CHECK(m.data.n == n - (size_t)taken && (m.data.n == 0u || m.data.p == body + taken));
	CHECK(kpnp_filedata_write(&m, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
	CHECK(len == n && memcmp(out, body, n) == 0);
	CHECK(kpnp_filedata_write(&m, kpnp_mspan_of(out, n - 1u), &len) == KPNP_E_BUFFER && len == 0u);
	for (k = 0u; k < (size_t)taken; k++) {
		kpnp_filedata cut = m;

		CHECK(kpnp_filedata_read(kpnp_span_of(body, k), &cut) == KPNP_E_SHORT);
	}
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size == 0u || size > MAX_INPUT) {
		return 0;
	}
	switch (data[0] & 3u) {
	case 0u:
		check_serial(data + 1, size - 1u);
		break;
	case 1u:
		check_filereq(data + 1, size - 1u);
		break;
	default:
		check_filedata(data + 1, size - 1u);
		break;
	}
	return 0;
}
