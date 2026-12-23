/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.support_demo: the demo file helper the tests of the recorder and the player share
   (support/kpnp_test_demo.h) against the codec: what it writes is what kpnp_demo_next reads and what it reads is
   what it wrote. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "kpnp/codec/control.h"
#include "kpnp/codec/demofmt.h"
#include "kpnp_test_demo.h"

static kpnp_hello hello_of(kpnp_reg_from from)
{
	kpnp_hello h;

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	h.offered_count = 1u;
	h.offered[0] = kpnp_proto_ver_of(1u);
	h.rate = kpnp_rate_of(25000u);
	h.present = from == KPNP_FROM_CLIENT ? UINT64_C(1) << 3 : UINT64_C(0);
	return h;
}

/* 13: a file of the five kinds in order: the records read back in kind, time and body, and each body of messages
   as the messages written. */
static void write_and_read_back(void)
{
	static uint8_t buf[512];
	const kpnp_hello client = hello_of(KPNP_FROM_CLIENT);
	const kpnp_hello server = hello_of(KPNP_FROM_SERVER);
	static const uint8_t one[] = {1, 2, 3};
	static const uint8_t two[] = {9};
	const kpnp_test_msg msgs[] = {{kpnp_msg_type_of(KPNP_MSG_PARAM), {one, sizeof one}},
	                              {kpnp_msg_type_of(KPNP_MSG_LEVEL), {two, sizeof two}}};
	kpnp_test_demo d;
	kpnp_span file;
	kpnp_demo_record r;
	kpnp_test_msg back[4];

	kpnp_test_demo_init(&d, buf, sizeof buf);
	kpnp_test_demo_hellos(&d, &client, &server);
	kpnp_test_demo_msgs(&d, 3u, 100u, msgs, 2u);
	kpnp_test_demo_msgs(&d, 4u, 0u, msgs, 1u);
	kpnp_test_demo_end(&d, 250u);
	TEST_ASSERT(!d.failed);
	file = kpnp_span_of(d.buf, d.len);
	TEST_CHECK(kpnp_test_demo_count(file) == 5u);
	memset(&r, 0, sizeof r);
	TEST_ASSERT(kpnp_test_demo_at(file, 0u, &r));
	TEST_CHECK(r.kind == 1u && r.time_us == 0u && r.body.n > 0u);
	TEST_ASSERT(kpnp_test_demo_at(file, 1u, &r));
	TEST_CHECK(r.kind == 2u && r.time_us == 0u && r.body.n > 0u);
	TEST_ASSERT(kpnp_test_demo_at(file, 2u, &r));
	TEST_CHECK(r.kind == 3u && r.time_us == 100u);
	TEST_ASSERT(kpnp_test_demo_msgs_of(&r, 1024u, back, 4u) == 2u);
	TEST_CHECK(back[0].type.v == KPNP_MSG_PARAM && back[0].body.n == 3u && memcmp(back[0].body.p, one, 3u) == 0);
	TEST_CHECK(back[1].type.v == KPNP_MSG_LEVEL && back[1].body.n == 1u && back[1].body.p[0] == 9u);
	TEST_CHECK(kpnp_test_demo_msgs_of(&r, 1024u, back, 1u) == 1u); /* at most cap */
	TEST_ASSERT(kpnp_test_demo_at(file, 3u, &r));
	TEST_CHECK(r.kind == 4u && r.time_us == 0u && kpnp_test_demo_msgs_of(&r, 1024u, back, 4u) == 1u);
	TEST_ASSERT(kpnp_test_demo_at(file, 4u, &r));
	TEST_CHECK(r.kind == KPNP_DEMO_KIND_END && r.time_us == 250u && r.body.n == 0u);
	TEST_CHECK(!kpnp_test_demo_at(file, 5u, &r));
}

/* A message longer than max_message is not read, nor any after it; a body that ends inside a message gives the
   whole messages before it. */
static void messages_are_bounded(void)
{
	static uint8_t buf[256];
	static const uint8_t big[40] = {0};
	const kpnp_test_msg msgs[] = {{kpnp_msg_type_of(KPNP_MSG_PARAM), {big, 4u}},
	                              {kpnp_msg_type_of(KPNP_MSG_PARAM), {big, sizeof big}}};
	const kpnp_hello client = hello_of(KPNP_FROM_CLIENT);
	const kpnp_hello server = hello_of(KPNP_FROM_SERVER);
	kpnp_test_demo d;
	kpnp_demo_record r;
	kpnp_test_msg back[2];

	kpnp_test_demo_init(&d, buf, sizeof buf);
	kpnp_test_demo_hellos(&d, &client, &server);
	kpnp_test_demo_msgs(&d, 3u, 0u, msgs, 2u);
	TEST_ASSERT(!d.failed);
	memset(&r, 0, sizeof r);
	TEST_ASSERT(kpnp_test_demo_at(kpnp_span_of(d.buf, d.len), 2u, &r));
	TEST_CHECK(kpnp_test_demo_msgs_of(&r, 16u, back, 2u) == 1u);
	TEST_CHECK(kpnp_test_demo_msgs_of(&r, 64u, back, 2u) == 2u);
	r.body.n -= 1u;
	TEST_CHECK(kpnp_test_demo_msgs_of(&r, 64u, back, 2u) == 1u);
}

/* A write that does not fit sets failed and leaves the bytes written before it; every later write is skipped. */
static void a_write_that_does_not_fit(void)
{
	static uint8_t buf[12];
	static const uint8_t body[8] = {0};
	kpnp_test_demo d;
	size_t len;

	kpnp_test_demo_init(&d, buf, sizeof buf);
	TEST_CHECK(!d.failed && d.len == KPNP_DEMO_SIGNATURE_LEN);
	kpnp_test_demo_record(&d, 4u, 0u, kpnp_span_of(body, sizeof body));
	TEST_CHECK(d.failed && d.len == KPNP_DEMO_SIGNATURE_LEN);
	len = d.len;
	kpnp_test_demo_end(&d, 0u);
	TEST_CHECK(d.failed && d.len == len);
	kpnp_test_demo_init(&d, buf, 4u);
	TEST_CHECK(d.failed && d.len == 0u);
	TEST_CHECK(kpnp_test_demo_count(kpnp_span_of(buf, 4u)) == 0u);
}

TEST_LIST = {
	{"write_and_read_back", write_and_read_back},
	{"messages_are_bounded", messages_are_bounded},
	{"a_write_that_does_not_fit", a_write_that_does_not_fit},
	{NULL, NULL}
};
