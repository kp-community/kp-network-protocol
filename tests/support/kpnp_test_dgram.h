/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Datagram builders for the tests of the delivery layer: a header written byte by byte (so that a test can write
   flags and identifiers 5.1 forbids) and the messages of 6.2 after it, a STREAM message built from its varints (so
   that a test can name any stream) and a CLOSE. The bytes are written here and not by the library's encoders, so a
   test that feeds them to the library does not share a fault with it. Not part of the library. */

#ifndef KPNP_TEST_DGRAM_H
#define KPNP_TEST_DGRAM_H

#include <stddef.h>
#include <stdint.h>

#include "kpnp/types.h"

#define KPNP_DG_MAX 4096u

typedef struct kpnp_dg {
	uint8_t flags;       /* bit 0 is set by kpnp_dg_acking; bit 6 is set at start */
	uint32_t conn;
	uint16_t seq;
	uint16_t ack;
	uint32_t ack_bits;
	uint32_t ack_delay_ms;
	uint8_t msgs[KPNP_DG_MAX];
	size_t msgs_n;
	uint8_t out[KPNP_DG_MAX + 16u]; /* the whole datagram, built by kpnp_dg_span */
} kpnp_dg;

/* A datagram of the connection conn with sequence seq, flags 0x40 (bit 6 one, the rest zero) and no message. */
void kpnp_dg_start(kpnp_dg *g, uint32_t conn, uint16_t seq);

/* Sets the acknowledgement flag and its three fields. */
void kpnp_dg_acking(kpnp_dg *g, uint16_t ack, uint32_t bits, uint32_t delay_ms);

/* The first byte as a test wants it, whatever 5.1 says. */
void kpnp_dg_flags(kpnp_dg *g, uint8_t flags);

/* Appends a message: the type and the length as varints, then the body. */
void kpnp_dg_msg(kpnp_dg *g, uint64_t type, const void *body, size_t n);

/* Appends a STREAM message: stream and offset as varints, then the bytes. */
void kpnp_dg_stream(kpnp_dg *g, uint64_t stream, uint64_t off, const void *data, size_t n);

/* Appends a CLOSE message: the reason as a varint, then the text. */
void kpnp_dg_close(kpnp_dg *g, uint64_t reason, const void *text, size_t n);

/* Appends bytes as they are, to write what 6.2 does not allow. */
void kpnp_dg_raw(kpnp_dg *g, const void *bytes, size_t n);

/* The datagram's bytes: the header and the messages. Valid until the next call that changes g. */
kpnp_span kpnp_dg_span(kpnp_dg *g);

/* The bytes of one message, type and length and body, as a stream carries it: into out, which holds room enough;
   the number of bytes written. */
size_t kpnp_dg_frame(uint8_t *out, uint64_t type, const void *body, size_t n);

#endif /* KPNP_TEST_DGRAM_H */
