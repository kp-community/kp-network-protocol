/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A small decoder for datagrams (5.1, 6.2, 6.4), written from the RFC and never calling the code under test. The
   delivery simulator's oracle and trace and the endpoint simulator read datagrams with it. */

#ifndef SIM_DG_H
#define SIM_DG_H

#include <stddef.h>
#include <stdint.h>

typedef struct sim_dg {
	const uint8_t *p;
	size_t n;
	uint8_t flags;
	uint32_t conn;
	uint16_t seq;
	int has_ack;
	uint16_t ack;
	uint32_t bits;
	uint8_t delay;
	size_t pos;
} sim_dg;

typedef struct sim_msg {
	uint64_t type;
	const uint8_t *body;
	size_t len;
} sim_msg;

/* 1 when the header is whole, else 0. */
int sim_dg_open(sim_dg *d, const uint8_t *p, size_t n);
/* 1 and the next message, 0 at the end, -1 when a type or length is malformed or a body passes the end. */
int sim_dg_next(sim_dg *d, sim_msg *m);
/* The type and length of a message that begins at *pos of p[0, n): 1 and *pos moved past them, or 0 when the
   bytes end first or are malformed. */
int sim_msg_head(const uint8_t *p, size_t n, size_t *pos, uint64_t *type, uint64_t *len);
/* A STREAM message's stream, offset and bytes; 0 when its body is malformed. */
int sim_stream_body(const sim_msg *m, uint64_t *stream, uint64_t *off, const uint8_t **data, size_t *n);
/* The length of a CLOSE message's text (the body after its reason); 0 when the reason is malformed. */
int sim_close_text(const sim_msg *m, size_t *text_len);
/* Writes a varint into out (at most 10 bytes) and returns its length. */
size_t sim_varint_put(uint8_t *out, uint64_t v);

#endif /* SIM_DG_H */
