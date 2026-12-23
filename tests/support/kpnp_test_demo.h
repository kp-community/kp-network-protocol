/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A demo file written by hand for tests (13), from the codec alone, and read back for asserts. Not part of the
   library. A record is written whole or not at all: a write that does not fit sets failed, and every later write is
   skipped. */

#ifndef KPNP_TEST_DEMO_H
#define KPNP_TEST_DEMO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kpnp/codec/control.h"
#include "kpnp/codec/demofmt.h"
#include "kpnp/codec/frame.h"
#include "kpnp/types.h"

typedef struct kpnp_test_demo {
	uint8_t *buf;
	size_t cap;
	size_t len;
	bool failed; /* a write did not fit: every later write is skipped */
} kpnp_test_demo;

typedef struct kpnp_test_msg {
	kpnp_msg_type type;
	kpnp_span body;
} kpnp_test_msg;

/* The file starts with the signature, in buf of cap bytes. */
void kpnp_test_demo_init(kpnp_test_demo *d, uint8_t *buf, size_t cap);

/* One record of kind, at time_us after the one before, with body as given. */
void kpnp_test_demo_record(kpnp_test_demo *d, uint64_t kind, uint64_t time_us, kpnp_span body);

/* The records of kind 1 and 2 (time 0): the bodies of the client's and the server's HELLO. */
void kpnp_test_demo_hellos(kpnp_test_demo *d, const kpnp_hello *client, const kpnp_hello *server);

/* One record of kind (3 or 4) whose body is the n messages of m, framed (6.2). */
void kpnp_test_demo_msgs(kpnp_test_demo *d, uint64_t kind, uint64_t time_us, const kpnp_test_msg *m, size_t n);

/* The record of kind 5. */
void kpnp_test_demo_end(kpnp_test_demo *d, uint64_t time_us);

/* The whole records of a file, kind 5 included, in the order of the file (kpnp_demo_next); 0 for a file that does
   not start with the signature. */
size_t kpnp_test_demo_count(kpnp_span file);

/* Record i of a file (the first is 0): false when the file does not hold it. */
bool kpnp_test_demo_at(kpnp_span file, size_t i, kpnp_demo_record *out);

/* The whole messages of the body of r, at most cap of them, a message longer than max_message not read (6.2): how
   many were read. Their bodies point into r's. */
size_t kpnp_test_demo_msgs_of(const kpnp_demo_record *r, uint64_t max_message, kpnp_test_msg *out, size_t cap);

#endif /* KPNP_TEST_DEMO_H */
