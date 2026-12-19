/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.sha256: the incremental SHA-256 of 12.1, 12.4 and 12.5. Where each expected digest comes from:
     nist_examples      "abc" and the 448-bit message: NIST, "Examples with Intermediate Values", SHA-256 (also
                        FIPS 180-2 Appendix B.1 and B.2); one million "a": FIPS 180-2 Appendix B.3.
     shavs_short        NIST SHAVS test vectors, SHA256ShortMsg: Len = 0 (the empty message) and Len = 8 (d3).
     rfc6234_test4      RFC 6234 section 8.5, TEST4: the 64 characters "01234567" x 8, repeated 10 times.
     block_edges_nist   NIST, "SHA-2 Additional Examples", SHA-256 #3 to #6: 55, 56, 57 and 64 zero bytes.
     block_edges        63, 65, 119 and 120 bytes "a": digests from Python's hashlib, a separate implementation.
   The other cases compare the library with itself (one shot against pieces). The lengths over 2^32 bits are in
   unit.sha256_long. */

#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_sha256.h"
#include "kpnp_test_rand.h"
#include "kpnp_test_sha256.h"

static kpnp_span text_span(const char *s)
{
	return kpnp_span_of(s, strlen(s));
}

static int one_shot_is(kpnp_span s, const char *hex)
{
	kpnp_sha256 got = kpnp_sha256_of(s);
	kpnp_sha256 want = kpnp_test_digest(hex);

	return kpnp_sha256_eq(&got, &want);
}

static const char k_msg_448[] = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
static const char k_msg_896[] =
	"abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu";
static const char k_test4[] = "0123456701234567012345670123456701234567012345670123456701234567";

static void nist_examples(void)
{
	kpnp_sha256 want = kpnp_test_digest("cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
	kpnp_sha256_ctx c;
	kpnp_sha256 got;
	uint8_t chunk[1000];
	unsigned i;

	TEST_CHECK(one_shot_is(text_span("abc"),
		"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
	TEST_CHECK(one_shot_is(text_span(k_msg_448),
		"248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));

	/* one million "a", fed as 1000 updates of 1000 bytes */
	memset(chunk, 'a', sizeof chunk);
	kpnp_sha256_init(&c);
	for (i = 0; i < 1000u; i++) {
		kpnp_sha256_update(&c, kpnp_span_of(chunk, sizeof chunk));
	}
	got = kpnp_sha256_final(&c);
	TEST_CHECK(kpnp_sha256_eq(&got, &want));
}

static void shavs_short(void)
{
	static const uint8_t d3 = 0xD3u;

	TEST_CHECK(one_shot_is(kpnp_span_of(NULL, 0),
		"e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
	TEST_CHECK(one_shot_is(kpnp_span_of(&d3, 1),
		"28969cdfa74a12c82f3bad960b0b000aca2ac329deea5c2328ebc6f2ba9802c1"));
}

static void rfc6234_test4(void)
{
	kpnp_sha256 want = kpnp_test_digest("594847328451bdfa85056225462cc1d867d877fb388df0ce35f25ab5562bfbb5");
	kpnp_sha256_ctx c;
	kpnp_sha256 got;
	unsigned i;

	kpnp_sha256_init(&c);
	for (i = 0; i < 10u; i++) {
		kpnp_sha256_update(&c, text_span(k_test4));
	}
	got = kpnp_sha256_final(&c);
	TEST_CHECK(kpnp_sha256_eq(&got, &want));
}

/* The digest of s fed to one context in two updates, cut at `cut`. */
static kpnp_sha256 hash_two_parts(kpnp_span s, size_t cut)
{
	kpnp_sha256_ctx c;

	kpnp_sha256_init(&c);
	kpnp_sha256_update(&c, kpnp_span_of(s.p, cut));
	kpnp_sha256_update(&c, kpnp_span_of(s.p + cut, s.n - cut));
	return kpnp_sha256_final(&c);
}

/* The digest of s fed in pieces of `step` bytes (the last one shorter). */
static kpnp_sha256 hash_pieces(kpnp_span s, size_t step)
{
	kpnp_sha256_ctx c;
	size_t at = 0;

	kpnp_sha256_init(&c);
	while (at < s.n) {
		size_t n = s.n - at < step ? s.n - at : step;

		kpnp_sha256_update(&c, kpnp_span_of(s.p + at, n));
		at += n;
	}
	return kpnp_sha256_final(&c);
}

static void split_points(void)
{
	kpnp_span s = text_span(k_msg_896);
	kpnp_sha256 whole = kpnp_sha256_of(s);
	uint8_t msg[1000];
	unsigned cut;
	unsigned step;
	size_t i;

	/* every split of the 896-bit message into two updates, ends included, equals one shot */
	for (cut = 0; cut <= s.n; cut++) {
		kpnp_sha256 d = hash_two_parts(s, cut);

		if (!TEST_CHECK(kpnp_sha256_eq(&d, &whole))) {
			TEST_MSG("cut at %u", cut);
			break;
		}
	}

	/* pieces of 1 to 129 bytes of a 1000-byte message equal one shot */
	for (i = 0; i < sizeof msg; i++) {
		msg[i] = (uint8_t)(i * 7u + 3u);
	}
	whole = kpnp_sha256_of(kpnp_span_of(msg, sizeof msg));
	for (step = 1; step <= 129; step++) {
		kpnp_sha256 d = hash_pieces(kpnp_span_of(msg, sizeof msg), step);

		if (!TEST_CHECK(kpnp_sha256_eq(&d, &whole))) {
			TEST_MSG("step %u", step);
			break;
		}
	}
}

struct edge_case {
	unsigned len;
	const char *hex;
};

/* Messages of `fill` bytes at the given lengths, one shot and byte by byte, against the expected digests. */
static void check_edges(uint8_t fill, const struct edge_case *cases, size_t count)
{
	uint8_t msg[120];
	size_t k;

	memset(msg, fill, sizeof msg);
	for (k = 0; k < count; k++) {
		kpnp_span s = kpnp_span_of(msg, cases[k].len);
		kpnp_sha256 want = kpnp_test_digest(cases[k].hex);
		kpnp_sha256 whole = kpnp_sha256_of(s);
		kpnp_sha256 bytewise = hash_pieces(s, 1);

		if (!TEST_CHECK(kpnp_sha256_eq(&whole, &want) && kpnp_sha256_eq(&bytewise, &want))) {
			TEST_MSG("length %u", cases[k].len);
		}
	}
}

static void block_edges_nist(void)
{
	static const struct edge_case k_cases[] = {
		{ 55, "02779466cdec163811d078815c633f21901413081449002f24aa3e80f0b88ef7" },
		{ 56, "d4817aa5497628e7c77e6b606107042bbba3130888c5f47a375e6179be789fbb" },
		{ 57, "65a16cb7861335d5ace3c60718b5052e44660726da4cd13bb745381b235a1785" },
		{ 64, "f5a5fd42d16a20302798ef6ed309979b43003d2320d9f0e8ea9831a92759fb4b" }
	};

	check_edges(0x00u, k_cases, sizeof k_cases / sizeof k_cases[0]);
}

static void block_edges(void)
{
	static const struct edge_case k_cases[] = {
		{ 63, "7d3e74a05d7db15bce4ad9ec0658ea98e3f06eeecf16b4c6fff2da457ddc2f34" },
		{ 65, "635361c48bb9eab14198e76ea8ab7f1a41685d6ad62aa9146d301d4f17eb0ae0" },
		{ 119, "31eba51c313a5c08226adf18d4a359cfdfd8d2e816b13f4af952f7ea6584dcfb" },
		{ 120, "2f3d335432c70b580af0e8e1b3674a7c020d683aa5f73aaaedfdc55af904c21c" }
	};

	check_edges((uint8_t)'a', k_cases, sizeof k_cases / sizeof k_cases[0]);
}

/* Random messages cut at random places give the digest of the one-shot call. */
static void random_splits(void)
{
	kpnp_test_rand r = kpnp_test_rand_seed(UINT64_C(0x5A256));
	uint8_t msg[700];
	unsigned round;

	for (round = 0; round < 2000u; round++) {
		kpnp_sha256_ctx c;
		kpnp_sha256 whole;
		kpnp_sha256 got;
		uint64_t draw = kpnp_test_rand_next(&r);
		unsigned len = (unsigned)(draw % (sizeof msg + 1u));
		size_t at = 0;
		size_t i;

		for (i = 0; i < len; i++) {
			draw = kpnp_test_rand_next(&r);
			msg[i] = (uint8_t)draw;
		}
		whole = kpnp_sha256_of(kpnp_span_of(msg, len));
		kpnp_sha256_init(&c);
		while (at < len) {
			size_t n;

			draw = kpnp_test_rand_next(&r);
			n = (size_t)(draw % 150u);
			if (n > len - at) {
				n = len - at;
			}
			kpnp_sha256_update(&c, kpnp_span_of(msg + at, n));
			at += n;
		}
		got = kpnp_sha256_final(&c);
		if (!TEST_CHECK(kpnp_sha256_eq(&got, &whole))) {
			TEST_MSG("round %u, length %u", round, len);
			return;
		}
	}
}

/* An empty update, with or without a pointer, changes nothing; a spent context starts again with init. */
static void empty_and_reuse(void)
{
	kpnp_sha256 abc = kpnp_sha256_of(text_span("abc"));
	kpnp_sha256 empty = kpnp_sha256_of(kpnp_span_of(NULL, 0));
	kpnp_sha256_ctx c;
	kpnp_sha256 d;

	kpnp_sha256_init(&c);
	kpnp_sha256_update(&c, kpnp_span_of(NULL, 0));
	kpnp_sha256_update(&c, text_span("ab"));
	kpnp_sha256_update(&c, kpnp_span_of(NULL, 0));
	kpnp_sha256_update(&c, text_span("c"));
	d = kpnp_sha256_final(&c);
	TEST_CHECK(kpnp_sha256_eq(&d, &abc));

	kpnp_sha256_init(&c);
	d = kpnp_sha256_final(&c);
	TEST_CHECK(kpnp_sha256_eq(&d, &empty));
}

/* kpnp_sha256_hex: 64 lower-case digits, most significant nibble first, then a zero. */
static void hex_form(void)
{
	static const char abc_hex[] = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
	static const char every_digit[] = "0f1e2d3c4b5a69788796a5b4c3d2e1f00f1e2d3c4b5a69788796a5b4c3d2e1f0";
	kpnp_sha256 d = kpnp_sha256_of(text_span("abc"));
	char out[KPNP_SHA256_HEX_SIZE];
	size_t i;

	memset(out, 'x', sizeof out);
	kpnp_sha256_hex(&d, out);
	TEST_CHECK(memcmp(out, abc_hex, sizeof abc_hex) == 0);

	/* every digit in both nibbles: 0x0f, 0x1e ... 0xf0, twice */
	for (i = 0; i < sizeof d.b; i++) {
		d.b[i] = (uint8_t)((i % 16u) << 4 | (15u - i % 16u));
	}
	memset(out, 'x', sizeof out);
	kpnp_sha256_hex(&d, out);
	TEST_CHECK(memcmp(out, every_digit, sizeof every_digit) == 0);
}

TEST_LIST = {
	{ "nist_examples", nist_examples },
	{ "shavs_short", shavs_short },
	{ "rfc6234_test4", rfc6234_test4 },
	{ "split_points", split_points },
	{ "block_edges_nist", block_edges_nist },
	{ "block_edges", block_edges },
	{ "random_splits", random_splits },
	{ "empty_and_reuse", empty_and_reuse },
	{ "hex_form", hex_form },
	{ NULL, NULL }
};
