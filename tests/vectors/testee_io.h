/* SPDX-License-Identifier: GPL-2.0-or-later */
/* What the testee's loop (kpnp_testee.c) takes from the literal and answer code (testee_lit.c). */

#ifndef KPNP_TESTEE_IO_H
#define KPNP_TESTEE_IO_H

#include "testee.h"

/* Reads one literal of vectors/README.md; false when the text is not one. The bytes of the literal are allocated. */
bool tv_lit_parse(const char *text, tv_lit *l);
void tv_lit_free(tv_lit *l);

/* The pipe: reads each request from standard input and answers it on standard output, flushed, until the input ends.
   run serves one request. */
typedef int (*tv_run_fn)(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome);
int tv_pipe_serve(tv_ctx *c, tv_run_fn run);

/* The answer's lines, collected. */
tv_out *tv_out_open(void);
void tv_out_close(tv_out *o);
void tv_out_clear(tv_out *o);
const char *tv_out_text(const tv_out *o, size_t *n);

#endif /* KPNP_TESTEE_IO_H */
