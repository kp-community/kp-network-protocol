/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of the events area of a session (conn/kpnp_session_events.h), both receive paths. The first byte
   of the input chooses the path (bit 0: 0 a client's EVENT, 1 a server's CEVENT); the rest is the body after the
   serial, which is the current level's. The level declares a mod's classes: "MYMOD_boom" (kind 3: MYMOD_n of
   encoding 0, MYMOD_who an entity, MYMOD_blob bytes of at most 1400), "MYMOD_quiet" (kind 3, MYMOD_n, which the
   client does not bind), "MYMOD_say" (kind 5, rate 4: MYMOD_n, MYMOD_blob) and "MYMOD_many" (kind 5, rate 100:
   MYMOD_n). A model of 9.1 and 9.5 written here from the RFC alone (varints and bit strings of 6.1) decides whether
   the body is valid and which records it holds; then, on a pair of sessions joined in memory and made afresh:

     - the session takes the body when the model finds it valid, and else reports a protocol error (EVENT_BAD or
       CEVENT_BAD) and gives no record;
     - a client gives one KPNP_SESEV_EVENT a record of MYMOD_boom, in order, its bytes where the model found
       them, with the body's tick and the record's "cmd" (0: none), and steps over MYMOD_quiet;
     - a server gives, once a second has passed (the wait of a CEVENT whose command never comes), the records its
       allowance keeps of a fresh connection, in order: of each class the first four seconds' worth of its rate,
       each with its bytes and the body's "after".

   The same entry point is linked into the libFuzzer binary fuzz_events (clang-fuzz) and into the smoke test every
   preset runs (fuzz_smoke_main.c). A broken rule aborts, which the fuzzer reports as a crash. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_events"
#include "base/kpnp_names.h"
#include "conn/kpnp_session_events.h"
#include "fuzz_check.h"
#include "kpnp/arena.h"
#include "kpnp/diag.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_session_pair.h"

#define MAX_INPUT 4096u
#define MAX_RECORDS (MAX_INPUT / 2u)
#define CLASSES 8u
#define PLAYER 1u
#define BOOM 3u
#define USERCMD 4u
#define SAY 5u
#define MANY 6u
#define QUIET 7u
#define BLOB_MAX 1400u
#define ENTITIES 2048u
#define T0 UINT64_C(1000000)
#define SEC UINT64_C(1000000)

/* ---- the model ---- */

typedef struct model_reader {
	const uint8_t *p;
	size_t n;
	size_t at;
} model_reader;

/* 6.1: a varint; false when malformed or cut short. */
static bool model_varint(model_reader *r, uint64_t *v)
{
	uint64_t x = 0u;
	size_t i;

	for (i = 0u; i < 10u; i++) {
		uint8_t b;

		if (r->at >= r->n) {
			return false;
		}
		b = r->p[r->at++];
		if (i == 9u && b > 1u) {
			return false;
		}
		x |= (uint64_t)(b & 0x7Fu) << (7u * i);
		if ((b & 0x80u) == 0u) {
			if (i > 0u && b == 0u) {
				return false;
			}
			*v = x;
			return true;
		}
	}
	return false;
}

/* 6.1: a bit string of which only bits 0 to 63 can be set here; *beyond when a later bit is. */
static bool model_bits(model_reader *r, uint64_t *bits, bool *beyond)
{
	size_t i;

	*bits = 0u;
	*beyond = false;
	for (i = 0u; i < 37u; i++) {
		uint8_t b;

		if (r->at >= r->n) {
			return false;
		}
		b = r->p[r->at++];
		if (i < 9u) {
			*bits |= (uint64_t)(b & 0x7Fu) << (7u * i);
		} else if ((b & 0x7Fu) != 0u) {
			*beyond = true;
		}
		if ((b & 0x80u) == 0u) {
			return i == 0u || b != 0u;
		}
	}
	return false;
}

/* One record as the model reads it: where it lies in the body, its class and "cmd". */
typedef struct model_record {
	size_t at;
	size_t n;
	uint32_t cls;
	uint64_t cmd;
} model_record;

typedef struct model_body {
	uint64_t head;
	size_t count;
	model_record rec[MAX_RECORDS];
} model_body;

/* 7.3: the value of field f of class cls: a number, an entity below ENTITIES, or a run of at most BLOB_MAX. */
static bool model_value(model_reader *r, uint32_t cls, size_t f)
{
	uint64_t v = 0u;
	bool blob = (cls == BOOM && f == 2u) || (cls == SAY && f == 1u);

	if (!model_varint(r, &v)) {
		return false;
	}
	if (blob) {
		if (v > BLOB_MAX || v > r->n - r->at) {
			return false;
		}
		r->at += (size_t)v;
		return true;
	}
	return !(cls == BOOM && f == 1u && v >= ENTITIES);
}

/* The fields of each class of the level. */
static size_t model_fields(uint32_t cls)
{
	switch (cls) {
	case BOOM:
		return 3u;
	case SAY:
		return 2u;
	case QUIET:
	case MANY:
		return 1u;
	default:
		return 0u;
	}
}

/* 9.1, 9.5: the class and head of a record of an EVENT (cevent false) or a CEVENT, and its "cmd" when it has one;
   *cls is 0 when the class is not declared or not of the kind. */
static bool model_head(model_reader *r, bool cevent, uint64_t *cls, uint64_t *bits, uint64_t *cmd)
{
	bool beyond = false;
	size_t n;

	if (!model_varint(r, cls)) {
		return false;
	}
	if (cevent ? (*cls != SAY && *cls != MANY) : (*cls != BOOM && *cls != QUIET)) {
		return false; /* not declared, or not of the kind */
	}
	n = model_fields((uint32_t)*cls);
	if (!model_bits(r, bits, &beyond) || beyond || (*bits & 1u) != 0u || (cevent && (*bits & 2u) != 0u) ||
	    (*bits >> (2u + n)) != 0u) {
		return false;
	}
	return (*bits & 2u) == 0u || model_varint(r, cmd);
}

/* 9.1, 9.5: one record of an EVENT (cevent false) or a CEVENT. */
static bool model_record_read(model_reader *r, bool cevent, model_record *out)
{
	uint64_t cls = 0u;
	uint64_t bits = 0u;
	size_t f;

	out->at = r->at;
	out->cmd = 0u;
	if (!model_head(r, cevent, &cls, &bits, &out->cmd)) {
		return false;
	}
	for (f = 0u; f < model_fields((uint32_t)cls); f++) {
		if (((bits >> (2u + f)) & 1u) != 0u && !model_value(r, (uint32_t)cls, f)) {
			return false;
		}
	}
	out->cls = (uint32_t)cls;
	out->n = r->at - out->at;
	return true;
}

/* The body after the serial; false when it breaks a rule. */
static bool model_read(kpnp_span body, bool cevent, model_body *m)
{
	model_reader r = {body.p, body.n, 0u};

	m->count = 0u;
	if (!model_varint(&r, &m->head)) {
		return false;
	}
	while (r.at < r.n) {
		if (m->count == MAX_RECORDS || !model_record_read(&r, cevent, &m->rec[m->count])) {
			return false;
		}
		m->count++;
	}
	return true;
}

/* ---- the sessions ---- */

static kpnp_test_session_pair g_pair;
static kpnp_test_pair_level g_level;
static uint8_t g_cls_mem[KPNP_A2_ARENA_BYTES];
static kpnp_arena g_cls_arena;
static kpnp_a2 g_a2;
static kpnp_fielddef g_fields[CLASSES][3];
static kpnp_classdef g_def[CLASSES];
static const kpnp_class *g_cls[CLASSES];
static kpnp_rec_ctx g_ctx;
static uint8_t g_block_mem[16384];
static kpnp_arena g_block;
static kpnp_session_class_bind g_bind;
static bool g_ready;

static const kpnp_class *class_of(void *user, kpnp_class_id id)
{
	(void)user;
	return id.v < CLASSES ? g_cls[id.v] : NULL;
}

static kpnp_result start_of(void *user, uint32_t start, kpnp_entity e, kpnp_class_id want, kpnp_class_id *cls,
	const kpnp_wval **row)
{
	(void)user;
	(void)start;
	(void)e;
	(void)want;
	(void)cls;
	(void)row;
	return KPNP_EMPTY;
}

static kpnp_fielddef field(const char *name, uint64_t form, uint64_t enc, uint64_t param)
{
	kpnp_fielddef f;

	memset(&f, 0, sizeof f);
	f.size = (uint32_t)sizeof f;
	f.form = form;
	f.enc = enc;
	f.param = param;
	CHECK(kpnp_name_from_cstr(name, &f.name) == KPNP_OK);
	return f;
}

static void declare(uint32_t id, uint64_t kind, uint64_t rate, const char *name, size_t n)
{
	kpnp_classdef *d = &g_def[id];

	memset(d, 0, sizeof *d);
	d->size = (uint32_t)sizeof *d;
	d->id = kpnp_class_id_of(id);
	d->kind = kind;
	d->rate = rate;
	d->fields = g_fields[id];
	d->field_count = n;
	CHECK(kpnp_name_from_cstr(name, &d->name) == KPNP_OK);
	CHECK(kpnp_class_compile(d, &g_a2.env, &g_cls_arena, &g_cls[id]) == KPNP_OK);
}

static void ready(void)
{
	kpnp_arena_config a = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_cls_mem, sizeof g_cls_mem), NULL);
	kpnp_arena_config b = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_block_mem, sizeof g_block_mem), NULL);

	if (g_ready) {
		return;
	}
	kpnp_test_arena_start(&g_cls_arena);
	CHECK(kpnp_arena_init(&g_cls_arena, &a) == KPNP_OK);
	kpnp_test_arena_start(&g_block);
	CHECK(kpnp_arena_init(&g_block, &b) == KPNP_OK);
	kpnp_a2_init(&g_a2);
	g_fields[BOOM][0] = field("MYMOD_n", 0u, 0u, 0u);
	g_fields[BOOM][1] = field("MYMOD_who", 0u, 5u, 0u);
	g_fields[BOOM][2] = field("MYMOD_blob", 2u, 0u, BLOB_MAX);
	declare(BOOM, KPNP_KIND_EVENT, 0u, "MYMOD_boom", 3u);
	g_fields[SAY][0] = field("MYMOD_n", 0u, 0u, 0u);
	g_fields[SAY][1] = field("MYMOD_blob", 2u, 0u, BLOB_MAX);
	declare(SAY, KPNP_KIND_CLIENT_EVENT, 4u, "MYMOD_say", 2u);
	g_fields[MANY][0] = field("MYMOD_n", 0u, 0u, 0u);
	declare(MANY, KPNP_KIND_CLIENT_EVENT, 100u, "MYMOD_many", 1u);
	g_fields[QUIET][0] = field("MYMOD_n", 0u, 0u, 0u);
	declare(QUIET, KPNP_KIND_EVENT, 0u, "MYMOD_quiet", 1u);
	CHECK(kpnp_class_compile(&g_a2.def[USERCMD], &g_a2.env, &g_cls_arena, &g_cls[USERCMD]) == KPNP_OK);
	memset(&g_ctx, 0, sizeof g_ctx);
	g_ctx.size = (uint32_t)sizeof g_ctx;
	g_ctx.max_entities = ENTITIES;
	g_ctx.class_of = class_of;
	g_ctx.start_of = start_of;
	g_ctx.input_class = g_cls[USERCMD];
	memset(&g_bind, 0, sizeof g_bind);
	g_bind.kind = KPNP_KIND_EVENT;
	CHECK(kpnp_name_from_cstr("MYMOD_boom", &g_bind.class_name) == KPNP_OK);
	g_ready = true;
}

/* A fresh pair at the client's READY of level 1, the server given its classes and block. */
static void pair_open(void)
{
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);

	c.own.max_entities = ENTITIES;
	CHECK(kpnp_test_session_pair_connect(&g_pair, &c, &s, kpnp_time_of(T0)) == KPNP_OK);
	CHECK(kpnp_session_set_binds(g_pair.client.s, &g_bind, 1u) == KPNP_OK);
	kpnp_test_pair_level_init(&g_level, 1u, "main");
	CHECK(kpnp_test_pair_level_class(&g_level, PLAYER, KPNP_KIND_PLAYER, "kp.player") == KPNP_OK);
	CHECK(kpnp_test_pair_level_classdef(&g_level, &g_a2.def[USERCMD]) == KPNP_OK);
	CHECK(kpnp_test_pair_level_classdef(&g_level, &g_def[BOOM]) == KPNP_OK);
	CHECK(kpnp_test_pair_level_classdef(&g_level, &g_def[SAY]) == KPNP_OK);
	CHECK(kpnp_test_pair_level_classdef(&g_level, &g_def[MANY]) == KPNP_OK);
	CHECK(kpnp_test_pair_level_classdef(&g_level, &g_def[QUIET]) == KPNP_OK);
	kpnp_arena_reset(&g_block);
	CHECK(kpnp_session_set_level_ctx(g_pair.server.s, &g_ctx, &g_a2.env) == KPNP_OK);
	CHECK(kpnp_session_level_block(g_pair.server.s, &g_block) == KPNP_OK);
	CHECK(kpnp_session_send_level(g_pair.server.s, &g_level.set, UINT64_MAX, g_pair.now, NULL) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
}

/* Takes every action of s: the diagnostic of its protocol error, 0 for none. */
static uint32_t actions(kpnp_session *s)
{
	kpnp_session_action a;
	uint32_t proto = 0u;

	while (kpnp_session_next_action(s, &a) == KPNP_OK) {
		if (a.kind == KPNP_SACT_PROTO_ERROR) {
			proto = a.diag;
		}
	}
	return proto;
}

/* 9.1: the client's events against the model's records of MYMOD_boom. */
static void check_client(kpnp_span body, const model_body *m, bool valid)
{
	kpnp_session *s = g_pair.client.s;
	kpnp_result r = kpnp_session_recv(s, KPNP_PLACE_D, kpnp_msg_type_of(KPNP_MSG_EVENT), body, g_pair.now);
	kpnp_session_event v;
	kpnp_session_event_info info;
	size_t k = 0u;

	CHECK(r == (valid ? KPNP_OK : KPNP_E_PROTOCOL));
	CHECK(actions(s) == (valid ? 0u : KPNP_DIAG_EVENT_BAD));
	while (kpnp_session_next_event(s, &v) == KPNP_OK) {
		CHECK(valid && v.kind == KPNP_SESEV_EVENT && kpnp_session_events_info(s, &info));
		while (k < m->count && m->rec[k].cls != BOOM) {
			k++; /* stepped over */
		}
		CHECK(k < m->count && v.class_id.v == BOOM && v.record.p == body.p + 1u + m->rec[k].at &&
		      v.record.n == m->rec[k].n);
		CHECK(info.tick.v == m->head && info.predicted.v == m->rec[k].cmd);
		k++;
	}
	while (k < m->count && m->rec[k].cls != BOOM) {
		k++;
	}
	CHECK(!valid || k == m->count);
}

/* The server's CEVENT events of s against the model's records the allowances keep (*next the next to give). */
static void server_events(kpnp_span body, const model_body *m, size_t *next, size_t *kept)
{
	kpnp_session *s = g_pair.server.s;
	kpnp_session_event v;

	while (kpnp_session_next_event(s, &v) == KPNP_OK) {
		const model_record *x;

		CHECK(v.kind == KPNP_SESEV_CEVENT);
		/* of each class the first 4 x its rate are kept */
		while (*next < m->count && kept[m->rec[*next].cls] >= (m->rec[*next].cls == SAY ? 16u : 400u)) {
			(*next)++;
		}
		CHECK(*next < m->count);
		x = &m->rec[*next];
		CHECK(v.class_id.v == x->cls && v.after.v == m->head && v.record.n == x->n &&
		      memcmp(v.record.p, body.p + 1u + x->at, x->n) == 0);
		kept[x->cls]++;
		(*next)++;
	}
}

/* 9.5, 10: the server's records once its wait of one second is over. */
static void check_server(kpnp_span body, const model_body *m, bool valid)
{
	kpnp_session *s = g_pair.server.s;
	kpnp_result r = kpnp_session_recv(s, KPNP_PLACE_S0, kpnp_msg_type_of(KPNP_MSG_CEVENT), body, g_pair.now);
	size_t kept[CLASSES] = {0u};
	size_t next = 0u;
	size_t k;

	CHECK(r == (valid ? KPNP_OK : KPNP_E_PROTOCOL));
	CHECK(valid || actions(s) == KPNP_DIAG_CEVENT_BAD);
	if (!valid) {
		return;
	}
	(void)actions(s); /* a discard counted */
	server_events(body, m, &next, kept);
	CHECK(kpnp_session_tick(s, kpnp_time_of(g_pair.now.v + SEC)) == KPNP_OK);
	(void)actions(s);
	server_events(body, m, &next, kept);
	for (k = next; k < m->count; k++) {
		CHECK(kept[m->rec[k].cls] >= (m->rec[k].cls == SAY ? 16u : 400u)); /* none left that the allowance keeps */
	}
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static model_body m;
	static uint8_t msg[MAX_INPUT];
	bool cevent;
	bool valid;
	kpnp_span body;

	if (size == 0u || size > MAX_INPUT) {
		return 0;
	}
	ready();
	cevent = (data[0] & 1u) != 0u;
	msg[0] = 1u; /* the serial of level 1 */
	memcpy(msg + 1u, data + 1u, size - 1u);
	body = kpnp_span_of(msg, size);
	valid = model_read(kpnp_span_of(msg + 1u, size - 1u), cevent, &m);
	pair_open();
	if (cevent) {
		check_server(body, &m, valid);
	} else {
		check_client(body, &m, valid);
	}
	return 0;
}
