/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The client endpoint (kpnp/kpnp.h): create and destroy, the sizes a configuration selects, the connection's
   objects, and the calls of the later stages, which check their arguments, size members and pads and then return
   KPNP_E_NOT_IMPLEMENTED without looking at the client. The rest is in the files kpnp_client_impl.h names. */

#include <string.h>

#include "base/kpnp_arith.h"
#include "base/kpnp_diag.h"
#include "endpoint/kpnp_client_impl.h"
#include "endpoint/kpnp_endargs.h"

/* A budget of 0: stream 0's send queue gets this much beyond what the connection needs. */
#define S0_DEFAULT ((size_t)65536u)
/* The least stream 0 queue: a console command, the user information and a PARAM, with room to spare. */
#define S0_MIN ((size_t)8192u)
/* 4.1: the one version this library implements. */
#define VERSION_IMPLEMENTED 1u

/* ---- the configuration ---- */

/* 4.1: 1 to KPNP_CONNECT_VERSIONS_MAX versions, each one this library implements. A version listed twice is
   refused by the connect word's writer (versions_judge). */
static bool versions_ok(const kpnp_proto_ver *v, size_t n)
{
	size_t i;

	if (v == NULL || n == 0u || n > KPNP_CONNECT_VERSIONS_MAX) {
		return false;
	}
	for (i = 0u; i < n; i++) {
		if (v[i].v != VERSION_IMPLEMENTED) {
			return false;
		}
	}
	return true;
}

static kpnp_result check_config(const kpnp_client_config *cfg)
{
	kpnp_result r = kpnp_check_size(cfg->size, sizeof *cfg, sizeof *cfg);

	if (r == KPNP_OK) {
		r = kpnp_args_limits(cfg->limits, KPNP_ARGS_CLIENT);
	}
	if (r == KPNP_OK) {
		r = kpnp_args_ports(cfg->alloc, cfg->random, true);
	}
	if (r == KPNP_OK) {
		r = kpnp_args_arena(cfg->limits, cfg->level_arena_budget);
	}
	if (r == KPNP_OK) {
		r = kpnp_args_ext_offers(cfg->ext, cfg->ext_count);
	}
	if (r != KPNP_OK) {
		return r;
	}
	if (!kpnp_arg_pad_zero(&cfg->pad, sizeof cfg->pad) || !versions_ok(cfg->versions, cfg->version_count) ||
	    (cfg->software != NULL && !kpnp_arg_text(cfg->software, 0u, KPNP_SOFTWARE_MAX))) {
		return KPNP_E_INVALID;
	}
	return KPNP_OK;
}

/* What a configuration gives: the offer (its extensions still the caller's), the connect word and the sizes. */
typedef struct judged {
	kpnp_cli_offer offer;
	kpnp_delivery_limits own_d;
	uint8_t word[KPNP_WORD_MAX];
	size_t word_n;
	size_t conn_budget;
	size_t s0;
} judged;

/* 4.5: the parameter state of the connection: the client's offer and chosen, the version of the accepting answer
   (for the probe at create, the preferred one). */
static void params_config(const kpnp_cli_offer *o, kpnp_proto_ver chosen, kpnp_params_config *out)
{
	memset(out, 0, sizeof *out);
	out->side = KPNP_FROM_CLIENT;
	out->own = o->own;
	memcpy(out->offered, o->versions.v, sizeof out->offered);
	out->offered_count = o->versions.count;
	out->chosen = chosen;
	out->software = o->software;
	out->ext = o->ext;
	out->ext_count = o->ext_n;
}

/* 4.1: the versions, and the word that lists them; KPNP_E_INVALID for one listed twice. */
static kpnp_result versions_judge(const kpnp_client_config *cfg, judged *j)
{
	kpnp_versions *v = &j->offer.versions;
	size_t i;

	memset(v, 0, sizeof *v);
	v->size = (uint32_t)sizeof *v;
	v->count = (uint32_t)cfg->version_count;
	for (i = 0u; i < cfg->version_count; i++) {
		v->v[i] = cfg->versions[i];
	}
	if (kpnp_connect_word_write(v, kpnp_mspan_of(j->word, sizeof j->word), &j->word_n) != KPNP_OK) {
		return KPNP_E_INVALID;
	}
	return KPNP_OK;
}

/* Every check of a configuration, before anything is allocated: the arguments, the versions (4.1), the extension
   names (4.7), what the parameter state would refuse, and the sizes. */
static kpnp_result config_judge(const kpnp_client_config *cfg, kpnp_param_ext *ext, judged *j)
{
	kpnp_params_config probe;
	size_t fixed;
	kpnp_result r = check_config(cfg);

	memset(j, 0, sizeof *j);
	if (r == KPNP_OK) {
		r = versions_judge(cfg, j);
	}
	if (r == KPNP_OK) {
		r = kpnp_endpump_exts_read(cfg->ext, cfg->ext_count, ext);
	}
	if (r != KPNP_OK) {
		return r;
	}
	kpnp_endpump_own_limits(cfg->limits, &j->offer.own, &j->own_d);
	j->offer.ext = ext;
	j->offer.ext_n = cfg->ext_count;
	j->offer.software = cfg->software != NULL ? kpnp_span_of(cfg->software, strlen(cfg->software))
	                                          : kpnp_span_of(NULL, 0u);
	params_config(&j->offer, j->offer.versions.v[0], &probe);
	r = kpnp_params_config_check(&probe);
	if (r != KPNP_OK) {
		return r;
	}
	fixed = kpnp_endpump_conn_fixed(KPNP_FROM_CLIENT, &j->own_d, &probe);
	j->conn_budget = cfg->conn_arena_budget != 0u ? cfg->conn_arena_budget : kpnp_size_add(fixed, S0_DEFAULT);
	if (j->conn_budget < kpnp_size_add(fixed, S0_MIN)) {
		return KPNP_E_INVALID;
	}
	j->s0 = j->conn_budget - fixed;
	return KPNP_OK;
}

kpnp_result kpnp_cli_open(kpnp_client *c, kpnp_conn_id cid, kpnp_proto_ver chosen)
{
	/* 4.8: a client's peer is never in its process as far as delivery knows: the rate always applies */
	kpnp_delivery_config dc = kpnp_endpump_delivery_config(KPNP_FROM_CLIENT, cid, &c->own_d, c->s0_queue, false);
	kpnp_params_config pc;
	kpnp_result r;

	params_config(&c->offer, chosen, &pc);
	r = kpnp_endpump_open(&c->conn, &c->conn_arena, &c->level_arena, &dc, &pc, c->now);
	if (r == KPNP_OK) {
		/* the HELLO into stream 0, for the next poll: the session takes its bindings with nothing waiting */
		kpnp_cli_drain(c);
		r = kpnp_session_set_binds(c->conn.sess, c->binds, c->bind_n);
	}
	if (r != KPNP_OK) {
		kpnp_arena_reset(&c->conn_arena);
		kpnp_arena_reset(&c->level_arena);
		memset(&c->conn, 0, sizeof c->conn);
	}
	return r;
}

/* ---- create ---- */

/* Where each part of the block lies. */
typedef struct block_plan {
	kpnp_endmem_layout l;
	size_t ring;
	kpnp_endoffers_in in; /* the configuration's offers */
	kpnp_endoffers offers;
} block_plan;

static void block_plan_of(const kpnp_client_config *cfg, const kpnp_param_ext *ext, block_plan *p)
{
	memset(p, 0, sizeof *p);
	(void)kpnp_endmem_place(&p->l, 1u, sizeof(kpnp_client), _Alignof(kpnp_client));
	p->ring = kpnp_endmem_place(&p->l, KPNP_CLI_RING, sizeof(kpnp_cli_event), _Alignof(kpnp_cli_event));
	p->in.ext = ext;
	p->in.n = cfg->ext_count;
	p->in.software = cfg->software;
	kpnp_endpump_offers_place(&p->l, &p->in, &p->offers);
}

static void client_init(kpnp_client *c, const kpnp_client_config *cfg, const judged *j, const block_plan *p)
{
	kpnp_endmem_init(&c->mem, cfg->alloc);
	c->block = p->l;
	c->offer = j->offer;
	c->own_d = j->own_d;
	memcpy(c->word, j->word, j->word_n);
	c->word_n = j->word_n;
	c->state = KPNP_CLI_NEW;
	c->conn_budget = j->conn_budget;
	c->s0_queue = j->s0;
	c->ev = kpnp_endmem_at(c, p->ring);
	c->ring.cap = KPNP_CLI_RING;
	c->ring.reserve = 1u; /* the CLOSED event's */
}

/* The connection's block with its fixed arena, and the level arena; on failure none of them is held. */
static kpnp_result client_arenas(kpnp_client *c, size_t level_budget)
{
	kpnp_endmem_layout l = {c->conn_budget};
	kpnp_result r;

	c->conn_block = kpnp_endmem_block(&c->mem.alloc, &l);
	if (c->conn_block == NULL) {
		return KPNP_E_NOMEM;
	}
	r = kpnp_endmem_arena_fixed(&c->conn_arena, kpnp_mspan_of(c->conn_block, c->conn_budget));
	if (r == KPNP_OK) {
		r = kpnp_endmem_arena(&c->mem, &c->level_arena, level_budget);
		if (r != KPNP_OK) {
			kpnp_arena_release(&c->conn_arena);
		}
	}
	if (r != KPNP_OK) {
		kpnp_endmem_free(&c->mem.alloc, c->conn_block, &l);
		c->conn_block = NULL;
	}
	return r;
}

/* 4.1 */
kpnp_result kpnp_client_create(const kpnp_client_config *cfg, kpnp_client **out)
{
	kpnp_param_ext ext[KPNP_PARAMS_MAX_EXT];
	block_plan plan;
	kpnp_client *c;
	kpnp_result r;
	judged j;

	if (out == NULL) {
		return KPNP_E_INVALID;
	}
	*out = NULL;
	if (cfg == NULL) {
		return KPNP_E_INVALID;
	}
	r = config_judge(cfg, ext, &j);
	if (r != KPNP_OK) {
		return r;
	}
	block_plan_of(cfg, ext, &plan);
	c = kpnp_endmem_block(cfg->alloc, &plan.l);
	if (c == NULL) {
		return KPNP_E_NOMEM;
	}
	client_init(c, cfg, &j, &plan);
	c->offer.software = kpnp_endpump_offers_copy(c, &plan.offers, &plan.in, &c->offer.ext);
	r = client_arenas(c, kpnp_endpump_level_budget(cfg->limits, (size_t)cfg->limits->max_classes,
		cfg->level_arena_budget));
	if (r != KPNP_OK) {
		kpnp_endmem_free(cfg->alloc, c, &plan.l);
		return r;
	}
	*out = c;
	return KPNP_OK;
}

/* Library interface; no section of the RFC applies. */
void kpnp_client_destroy(kpnp_client *c)
{
	kpnp_allocator alloc;
	kpnp_endmem_layout block;
	kpnp_endmem_layout conn;

	if (c == NULL) {
		return;
	}
	kpnp_arena_release(&c->conn_arena);
	kpnp_arena_release(&c->level_arena);
	kpnp_cli_binds_free(c);
	alloc = c->mem.alloc;
	block = c->block;
	conn.total = c->conn_budget;
	kpnp_endmem_free(&alloc, c->conn_block, &conn);
	kpnp_endmem_free(&alloc, c, &block);
}

/* ---- the calls of the later stages ---- */

/* 9.5: the row may be NULL (a class whose row size is 0); the library checks that against the class. */
static kpnp_result check_cevent_out(const kpnp_cevent_out *e)
{
	kpnp_result r = kpnp_check_size(e->size, sizeof *e, sizeof *e);

	if (r != KPNP_OK) {
		return r;
	}
	if (!kpnp_arg_class(e->cls) || !kpnp_arg_flag(e->reliable) || !kpnp_arg_pad_zero(&e->pad, sizeof e->pad)) {
		return KPNP_E_INVALID;
	}
	return KPNP_OK;
}

/* 10: the row may be NULL (an input class whose row size is 0); the library checks that against the class. */
kpnp_result kpnp_client_command(kpnp_client *c, const void *cmd_row, kpnp_time_us now, kpnp_cmd_num *num)
{
	(void)cmd_row;
	(void)now;
	if (c == NULL || num == NULL) {
		return KPNP_E_INVALID;
	}
	return KPNP_E_NOT_IMPLEMENTED;
}

/* 9.5 */
kpnp_result kpnp_client_cevent(kpnp_client *c, const kpnp_cevent_out *e)
{
	if (c == NULL || e == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(check_cevent_out(e));
}

/* 12.2, 12.3 */
kpnp_result kpnp_client_file_answer(kpnp_client *c, const kpnp_file_answer *a)
{
	if (c == NULL || a == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(kpnp_args_file_answer(a));
}

/* 12.4 */
kpnp_result kpnp_client_file_bytes(kpnp_client *c, const kpnp_file_chunk *b)
{
	if (c == NULL || b == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(kpnp_args_file_chunk(b));
}

/* 12.4 */
kpnp_result kpnp_client_file_done(kpnp_client *c, const kpnp_file_ref *f)
{
	if (c == NULL || f == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(kpnp_args_file_ref(f));
}

/* 12.4 */
kpnp_result kpnp_client_file_fail(kpnp_client *c, const kpnp_file_ref *f)
{
	if (c == NULL || f == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(kpnp_args_file_ref(f));
}

/* Library interface; no section of the RFC applies. */
kpnp_result kpnp_client_conn_stats(const kpnp_client *c, kpnp_conn_stats *out)
{
	kpnp_result r;

	if (c == NULL || out == NULL) {
		return KPNP_E_INVALID;
	}
	r = kpnp_stats_check(out->size);
	if (r != KPNP_OK) {
		return r;
	}
	switch (c->state) {
	case KPNP_CLI_KPNP:
		return kpnp_endpump_stats(&c->conn, c->answered, out);
	case KPNP_CLI_ENDED:
		return kpnp_endpump_stats_frozen(&c->sum, out); /* as the CLOSED event's summary gives them */
	case KPNP_CLI_OVER:
		return KPNP_E_CLOSED;
	default:
		return KPNP_E_STATE; /* before the accepting answer there is no connection */
	}
}

/* 8.1 */
kpnp_result kpnp_client_snapshot_read(const kpnp_client *c, kpnp_snap_num n, kpnp_rows_out *out)
{
	if (c == NULL || out == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(kpnp_args_snapshot_read(n, out));
}

/* 13 */
kpnp_result kpnp_client_demo_start(kpnp_client *c)
{
	return c == NULL ? KPNP_E_INVALID : KPNP_E_NOT_IMPLEMENTED;
}

/* 13 */
kpnp_result kpnp_client_demo_take(kpnp_client *c, kpnp_mspan buf, size_t *len)
{
	if (c == NULL || len == NULL || !kpnp_mspan_valid(buf)) {
		return KPNP_E_INVALID;
	}
	return KPNP_E_NOT_IMPLEMENTED;
}

/* 13 */
kpnp_result kpnp_client_demo_stop(kpnp_client *c)
{
	return c == NULL ? KPNP_E_INVALID : KPNP_E_NOT_IMPLEMENTED;
}
