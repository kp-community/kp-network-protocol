/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The connectionless packets of protocol 32 that carry the connect exchange of KP-RFC 0003 Sections 4.1 to 4.3: the
   four bytes of all ones, then text. The builders write the client's challenge request and connect request and the
   server's challenge and answers, and the parsers read them, so that a program that passes UDP datagrams to the
   library (the peer, a test) needs no other code for them. The bytes are written here, not by the library. A
   challenge is a signed decimal integer, as protocol 32 carries it. Not part of the library. */

#ifndef KPNP_TEST_OOB_H
#define KPNP_TEST_OOB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kpnp/kpnp.h"

#define KPNP_OOB_PREFIX_BYTES 4u

/* Whether d begins with the four bytes of all ones (a connectionless packet, not a KPNP datagram). */
bool kpnp_oob_is(kpnp_span d);
/* Whether d is a connectionless packet whose text begins "connect" (a connect request; 4.1). */
bool kpnp_oob_is_connect(kpnp_span d);
/* Whether d is a connectionless packet whose text begins "getchallenge" (the challenge request; 4.1). */
bool kpnp_oob_is_getchallenge(kpnp_span d);

/* Client side, 4.1: the challenge request "getchallenge" and a line feed. Returns its length; 0 when it does not
   fit in cap. */
size_t kpnp_oob_getchallenge(uint8_t *out, size_t cap);
/* Server side: the challenge "challenge <challenge>", with no line feed, as protocol 32 writes it. Returns its
   length; 0 when it does not fit in cap. */
size_t kpnp_oob_challenge(uint8_t *out, size_t cap, int32_t challenge);
/* Client side: the challenge of the packet d ("challenge", spaces, a signed decimal integer that ends the packet or
   is followed by a space, a line feed or a zero byte) in *challenge. False, with *challenge untouched, for any other
   packet or a number outside int32_t. */
bool kpnp_oob_parse_challenge(kpnp_span d, int32_t *challenge);
/* Server side, 4.1: the protocol number, port value and challenge of the connect request d (`connect <protocol>
   <qport> <challenge> ...`). False, with the outputs untouched, when d is not a connect request or a number does
   not read (protocol and qport unsigned 32-bit, the challenge as kpnp_oob_parse_challenge reads it). */
bool kpnp_oob_parse_connect(kpnp_span d, uint32_t *protocol, uint32_t *qport, int32_t *challenge);

/* Server side, 4.2, 4.3: the packet that carries answer a, written to out (room for cap bytes): ACCEPT is
   "client_connect" and the answer's text, P32 is "client_connect" alone, REFUSE is "print", a line feed and the
   text. Returns its length; 0 for a silent answer, for a kind not known, or when it does not fit. */
size_t kpnp_oob_answer(uint8_t *out, size_t cap, const kpnp_connect_ans *a);

typedef struct kpnp_oob_connect_args {
	uint32_t qport;
	int32_t challenge;
	const char *userinfo; /* NUL-terminated, without the quotes */
	const kpnp_word *word; /* NULL for no word */
} kpnp_oob_connect_args;

/* Client side, 4.1: the connect request `connect 32 <qport> <challenge> "<userinfo>"`, then, when q->word is not
   NULL and holds a word, one space and the word, and a line feed. Returns its length; 0 when it does not fit in cap,
   when with a word it would be longer than KPNP_CONNECT_REQ_MAX (4.1 counts every byte from the first of the four
   of all ones), or when userinfo has a byte the request cannot carry inside double quotes (a double quote, a line
   feed, a byte 0xFF or from 0x80 up). Without a word only cap bounds it. Called with no word it gives the size of
   the request without the word, which is what kpnp_client_connect_word asks for. */
size_t kpnp_oob_connect(uint8_t *out, size_t cap, const kpnp_oob_connect_args *q);

/* Client side, 4.3: the packet d read as the engine hands it to kpnp_client_answer. For "client_connect" first in
   the text, in->kind is KPNP_AIN_CLIENT_CONNECT and the line is the text after the four bytes up to the first line
   feed, zero byte or byte 0xFF; for "print" and a line feed, in->kind is KPNP_AIN_PRINT and the line is the text
   after them up to a zero byte. The line is written to buf (room for cap bytes) with a zero byte after it and
   in->line points at it. False, with in untouched, for any other packet or a line that does not fit. */
bool kpnp_oob_parse_answer(kpnp_span d, char *buf, size_t cap, kpnp_answer_in *in);

#endif /* KPNP_TEST_OOB_H */
