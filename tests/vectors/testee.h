/* SPDX-License-Identifier: GPL-2.0-or-later */
/* kpnp-testee: libkpnp as a testee of the vector driver (vectors/README.md, the pipe protocol). It links kpnp only and
   includes public headers only. One file for each vector area, tests/vectors/testee_<area>.c, which lists its vectors'
   kinds and types in a table of routes (tv_<area>_routes); kpnp_testee.c joins the tables. A route whose decode or
   encode is NULL answers "unsupported" for that operation. */

#ifndef KPNP_TESTEE_H
#define KPNP_TESTEE_H

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "kpnp/codec.h"

/* The forms of a literal. */
enum tv_form { TV_NONE, TV_UINT, TV_SINT, TV_HEX, TV_STR, TV_F32, TV_SET, TV_SYM };

/* One literal: u (TV_UINT, TV_F32), s (TV_SINT), bytes (TV_HEX, TV_STR, TV_SYM), bits (TV_SET). */
typedef struct tv_lit {
	enum tv_form form;
	uint64_t u;
	int64_t s;
	uint8_t *bytes;
	size_t n;
	kpnp_bits bits;
} tv_lit;

typedef struct tv_param {
	char *path;
	tv_lit lit;
} tv_param;

typedef struct tv_out tv_out; /* collects "path = literal" lines */
typedef struct tv_ctx tv_ctx; /* limits, level and the record half's context */
struct tv_rec;                /* the record half's state: defined by testee_rec.h */

/* One request: the op, then the words of the op line (kind, type, from=, in=), then its parameters. A word that is
   absent is NULL. For `declare <TYPE>` the TYPE is in kind. */
typedef struct tv_req {
	const char *op;
	const char *kind;
	const char *type;
	const char *from;
	const char *in;
	const tv_param *params;
	size_t nparams;
	tv_ctx *ctx; /* the context the request runs in */
} tv_req;


/* What a handler returns. TV_REJECT sets *outcome to the outcome ("discard", "close 1", "wait", "skip", "ignore");
   TV_ERROR sets it to the text of the error; TV_UNSUPPORTED is pending. TV_LINE (the delivery testee) sets *outcome
   to the whole status line of the answer, "discard", "close 1" or "open", and the answer's paths follow it as they
   do after "ok". */
enum tv_status { TV_OK, TV_REJECT, TV_UNSUPPORTED, TV_ERROR, TV_LINE };

typedef int (*tv_fn)(const tv_req *r, tv_out *o, const char **outcome);

/* The vectors of kind and type (NULL: every type of the kind) and what decodes and encodes them. A table of routes ends
   with a route whose kind is NULL. */
typedef struct tv_route {
	const char *kind;
	const char *type;
	tv_fn decode;
	tv_fn encode;
} tv_route;

/* The route of a kind and type, or NULL. */
const tv_route *tv_route_find(const char *kind, const char *type);

/* The number of elements of an array. */
#define TV_COUNT(a) (sizeof(a) / sizeof((a)[0]))

/* Whether bit i of a bit string is set. */
static inline bool tv_bit(const kpnp_bits *b, size_t i)
{
	return i < KPNP_BITS_WORDS * KPNP_BITS_WORD_BITS &&
	       ((b->w[i / KPNP_BITS_WORD_BITS] >> (i % KPNP_BITS_WORD_BITS)) & 1u) != 0u;
}

/* A versioned struct, zeroed with its size member set. */
#define TV_INIT(p)                                                                                                     \
	do {                                                                                                               \
		memset((p), 0, sizeof *(p));                                                                                   \
		(p)->size = (uint32_t)sizeof *(p);                                                                             \
	} while (0)

/* ---- requests ---- */

/* The parameter with this path, or NULL; tv_findf takes a printf-style path. */
const tv_param *tv_find(const tv_req *r, const char *path);
const tv_param *tv_findf(const tv_req *r, const char *fmt, ...);
/* The unsigned value of a parameter: false when it is absent or not an unsigned number. */
bool tv_get_u(const tv_req *r, const char *path, uint64_t *v);
bool tv_get_uf(const tv_req *r, uint64_t *v, const char *fmt, ...);
/* The bytes of a parameter that is hex or str: false when it is absent or of another form. */
bool tv_get_bytes(const tv_req *r, const char *path, kpnp_span *s);
bool tv_get_bytesf(const tv_req *r, kpnp_span *s, const char *fmt, ...);
/* The "bytes" parameter of a decode: TV_OK, or TV_ERROR with *outcome set. */
int tv_need_bytes(const tv_req *r, kpnp_span *s, const char **outcome);
/* The body of a decode that begins with a level serial (6.5): its bytes, the serial and what follows it. With
   current_only a serial that is not the current level's is the outcome "ignore" (TV_REJECT). */
int tv_level_body_read(const tv_req *r, bool current_only, kpnp_span *body, kpnp_level_serial *level,
                       kpnp_span *rest, const char **outcome);

/* ---- answers ---- */

void tv_put_uint(tv_out *o, const char *path, uint64_t v);
void tv_put_sint(tv_out *o, const char *path, int64_t v);
void tv_put_hex(tv_out *o, const char *path, kpnp_span s);
void tv_put_str(tv_out *o, const char *path, kpnp_span s);
void tv_put_f32(tv_out *o, const char *path, uint32_t bits);
void tv_put_set(tv_out *o, const char *path, const kpnp_bits *b);
void tv_put_sym(tv_out *o, const char *path, const char *word);
void tv_put_none(tv_out *o, const char *path);
/* The same, with a printf-style path after the value. */
void tv_put_uintf(tv_out *o, uint64_t v, const char *fmt, ...);
void tv_put_sintf(tv_out *o, int64_t v, const char *fmt, ...);
void tv_put_hexf(tv_out *o, kpnp_span s, const char *fmt, ...);
void tv_put_strf(tv_out *o, kpnp_span s, const char *fmt, ...);
void tv_put_f32f(tv_out *o, uint32_t bits, const char *fmt, ...);
void tv_put_symf(tv_out *o, const char *word, const char *fmt, ...);
void tv_put_nonef(tv_out *o, const char *fmt, ...);
/* The path put before every path of the answer from now on, with a slash ("entities/0"); TV_ERROR (with *outcome set) when
   it would not fit, and then there is none. tv_out_prefix_clear takes it off. */
int tv_out_prefix(tv_out *o, const char **outcome, const char *fmt, ...);
void tv_out_prefix_clear(tv_out *o);

/* ---- results ---- */

/* A decode result as a handler status: KPNP_E_NOT_IMPLEMENTED is TV_UNSUPPORTED; a fault of the peer is the outcome
   kpnp_codec_outcome gives for `at` (KPNP_AT_*), TV_REJECT; a result that is not a fault is TV_OK; any other error is
   TV_ERROR with the name of the result. */
int tv_status(kpnp_result r, uint32_t at, const char **outcome);
/* An encode result: TV_OK for a result that is not an error, TV_UNSUPPORTED for KPNP_E_NOT_IMPLEMENTED, else
   TV_ERROR with the name of the result. */
int tv_enc_status(kpnp_result r, const char **outcome);
/* The end of an encode: the status of res, and when it is KPNP_OK the answer "bytes" of the *len bytes at buf. (len is
   a pointer so that a call can set it in the same expression that gives res.) */
int tv_answer_bytes(kpnp_result res, const uint8_t *buf, const size_t *len, tv_out *o,
                    const char **outcome);
/* TV_ERROR with a formatted text (kept until the next call). */
int tv_errf(const char **outcome, const char *fmt, ...);

/* The encode of a kind whose vectors carry their own bytes: the answer is the error "nothing to encode". */
int tv_encode_nothing(const tv_req *r, tv_out *o, const char **outcome);

/* A buffer of the testee's own: its size is *cap. One handler call uses it at a time. */
uint8_t *tv_scratch(size_t *cap);

/* The side of a request ("from=client" or "from=server"); false when it names none. */
bool tv_from(const tv_req *r, kpnp_reg_from *from);

/* ---- the context ---- */

kpnp_arena *tv_arena(tv_ctx *c);
uint64_t tv_level(const tv_ctx *c);
/* A client limit by the name of its HELLO parameter ("max_entities"): the value set by `limits`, else the RFC's
   default. 0 for a name that is none. */
uint64_t tv_limit(const tv_ctx *c, const char *name);
/* The record half's state, or NULL until it sets one. */
struct tv_rec *tv_rec(tv_ctx *c);
void tv_rec_set(tv_ctx *c, struct tv_rec *rec);
const kpnp_rec_ctx *tv_rec_ctx(tv_ctx *c);
const kpnp_table_env *tv_class_env(tv_ctx *c);
/* The record half's hooks: `declare <TYPE>`, `start`, and the reset that follows an emptied arena. */
int tv_ctx_declare(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome);
int tv_ctx_start(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome);

/* ---- two areas that cooperate: a datagram is a header (testee_header.c) and a run of messages (testee_frame.c) ---- */

/* Decodes the run of messages of a datagram: messages/<i>/type, body, rule. A message that must be refused is a
   protocol error: the answer is TV_REJECT "close 1". */
int tv_msgs_decode(const tv_req *r, tv_out *o, kpnp_span run, const char **outcome);
/* Writes the messages that the request lists (messages/<i>/type and body) at buf; *len is their length. */
int tv_msgs_encode(const tv_req *r, uint8_t *buf, size_t cap, size_t *len, const char **outcome);

/* ---- the tables of routes, one for each area ---- */

extern const tv_route tv_prim_routes[];
extern const tv_route tv_header_routes[];
extern const tv_route tv_frame_routes[];
extern const tv_route tv_connect_routes[];
extern const tv_route tv_stuffed_routes[];
extern const tv_route tv_gamebytes_routes[];
extern const tv_route tv_demo_routes[];
extern const tv_route tv_control_routes[];
extern const tv_route tv_decl_level_routes[];
extern const tv_route tv_payload_misc_routes[];
/* testee_rec_none.c until the record half exists */
extern const tv_route tv_record_routes[];
extern const tv_route tv_decl_class_routes[];
extern const tv_route tv_payload_routes[];

#endif /* KPNP_TESTEE_H */
