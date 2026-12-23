/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Client 0's chain of the first level for the second codec (esim_repl.h, "dump 1"), written as
   <build>/xcodec/repl/snapenc-esim-<scenario>.txt in the form tests/xcodec/xcodec_repl.py reads: the profile's
   TABLEDEF and CLASSDEF bodies, the BASELINE bodies the client holds, each snapshot the client completed with the
   SNAP bodies that carried it (taken from the datagrams that reached the client), and what the client holds of it
   as "expect" lines. "event" is not compared ("?"): the client holds what each snapshot carried. */

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "codec/kpnp_rowpack.h"
#include "conn/kpnp_session_decl.h"
#include "conn/kpnp_session_snap_rx.h"
#include "endpoint/kpnp_client_impl.h"
#include "esim_repl.h"
#include "kpnp/codec/decl.h"
#include "kpnp/codec/payload.h"
#include "sim_dg.h"

#define DECL_BYTES 8192u
#define KEPT ESIM_REPL_DUMP_KEPT

static void put_hex(FILE *f, const uint8_t *p, size_t n)
{
	size_t i;

	if (n == 0u) {
		fputc('-', f);
	}
	for (i = 0u; i < n; i++) {
		fprintf(f, "%02x", (unsigned)p[i]);
	}
}

static void put_decl(FILE *f, const char *what, const uint8_t *body, size_t n)
{
	fprintf(f, "%s ", what);
	put_hex(f, body, n);
	fputc('\n', f);
}

void esim_repl_dump_open(esim_world *w)
{
#ifdef KPNP_ESIM_DUMP_DIR
	esim_repl *r = w->repl;
	const kpnp_limits *l = &r->peer[0].lim;
	uint8_t body[DECL_BYTES];
	char path[512];
	size_t len = 0u;
	size_t i;

	(void)snprintf(path, sizeof path, "%s/snapenc-esim-%s.txt", KPNP_ESIM_DUMP_DIR, w->sc->name);
	r->dump.f = fopen(path, "w");
	if (r->dump.f == NULL) {
		esim_breach(w, "the dump cannot be written");
		return;
	}
	r->dump.serial = 1u;
	fprintf(r->dump.f, "level 1\nlimits %u %u\n", (unsigned)l->max_entities, (unsigned)l->max_parts);
	for (i = 0u; i < KC_TABLES; i++) {
		if (kpnp_tabledef_write(&r->profile->tdef[i], kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK) {
			put_decl(r->dump.f, "tabledef", body, len);
		}
	}
	for (i = 0u; i < KC_CLASSES; i++) {
		if (kpnp_classdef_write(&r->profile->def[i], kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK) {
			put_decl(r->dump.f, "classdef", body, len);
		}
	}
#else
	(void)w;
#endif
}

void esim_repl_dump_class(esim_world *w, const kpnp_class_desc *c)
{
	esim_repl *r = w->repl;
	kpnp_classdef d;
	uint8_t body[DECL_BYTES];
	size_t len = 0u;
	size_t n = strlen(c->name);

	if (r->dump.f == NULL || r->dump.done || n > KPNP_NAME_MAX) {
		return;
	}
	d = r->profile->def[KC_ENTITY];
	d.id = c->id;
	memset(&d.name, 0, sizeof d.name);
	memcpy(d.name.text, c->name, n);
	d.name.len = (uint8_t)n;
	if (kpnp_classdef_write(&d, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK) {
		put_decl(r->dump.f, "classdef", body, len);
	}
}

void esim_repl_dump_close(esim_world *w)
{
	esim_dump *d = &w->repl->dump;
	uint32_t k;
	uint32_t i;

	if (d->f != NULL && fclose(d->f) != 0) {
		esim_breach(w, "the dump cannot be written");
	}
	d->f = NULL;
	for (k = 0u; k < KEPT; k++) {
		for (i = 0u; i < ESIM_REPL_PARTS; i++) {
			free(d->part[k][i]);
			d->part[k][i] = NULL;
		}
	}
}

/* A SNAP body that reached client 0: kept by its number and part. */
static void keep_part(esim_dump *d, uint64_t max_parts, const uint8_t *b, size_t n)
{
	kpnp_body_iter it;
	kpnp_snap_head h;
	uint64_t k;
	size_t part;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	if (kpnp_snap_begin(&it, &h, kpnp_span_of(b, n), max_parts) != KPNP_OK || h.level.v != d->serial) {
		return;
	}
	if (h.pf / 2u >= ESIM_REPL_PARTS) {
		return;
	}
	k = h.number.v % KEPT;
	part = (size_t)(h.pf / 2u);
	if (d->num[k] != h.number.v) {
		uint32_t i;

		for (i = 0u; i < ESIM_REPL_PARTS; i++) {
			free(d->part[k][i]);
			d->part[k][i] = NULL;
		}
		d->num[k] = h.number.v;
		d->count[k] = 0u;
	}
	if (d->part[k][part] != NULL) {
		return;
	}
	d->part[k][part] = malloc(n == 0u ? 1u : n);
	if (d->part[k][part] != NULL) {
		memcpy(d->part[k][part], b, n);
		d->len[k][part] = n;
		d->count[k] = (h.pf & 1u) != 0u ? part + 1u : d->count[k];
	}
}

void esim_repl_dump_datagram(esim_world *w, const uint8_t *b, size_t n)
{
	esim_dump *d = &w->repl->dump;
	sim_dg dg;
	sim_msg m;

	if (d->done || esim_connless(b, n) || !sim_dg_open(&dg, b, n)) {
		return;
	}
	while (sim_dg_next(&dg, &m) == 1) {
		if (m.type == KPNP_MSG_SNAP) {
			keep_part(d, w->repl->peer[0].lim.max_parts, m.body, m.len);
		}
	}
}

/* The BASELINE bodies of the client's baselines, once, before the first snapshot. */
static void put_baselines(esim_world *w, const kpnp_rec_ctx *ctx)
{
	esim_repl *r = w->repl;
	uint8_t body[DECL_BYTES];
	uint32_t e;

	for (e = 1u; e <= r->cfg->baselines && e < r->edicts; e++) {
		kpnp_class_id cls = kpnp_class_id_of(0u);
		const kpnp_wval *row = NULL;
		const kpnp_class *c;
		kpnp_record rec;
		size_t len = 0u;

		if (ctx->start_of(ctx->user, KPNP_START_BASELINE, kpnp_entity_of(e), kpnp_class_id_of(KC_ENTITY + 1u), &cls,
			&row) != KPNP_OK || row == NULL) {
			continue;
		}
		c = ctx->class_of(ctx->user, cls);
		memset(&rec, 0, sizeof rec);
		rec.size = (uint32_t)sizeof rec;
		rec.shape = KPNP_SHAPE_BASELINE;
		rec.start = KPNP_START_ZERO;
		rec.entity = kpnp_entity_of(e);
		rec.class_id = cls;
		if (c != NULL && kpnp_record_diff(&rec, c, NULL, row, &rec.head) == KPNP_OK &&
			kpnp_baseline_write(&rec, c, row, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK) {
			put_decl(r->dump.f, "baseline", body, len);
		}
	}
}

/* One entry of a held snapshot as an "expect" line: each field's value, "event" as "?". */
static void put_row(FILE *f, uint64_t num, const kpnp_snapdec_row *row, const kpnp_class *c)
{
	kpnp_wval v[KPNP_CLASS_MAX_FIELDS];
	size_t i;

	if (c == NULL || kpnp_rowpack_unpack(c, row->packed, v) != KPNP_OK) {
		return;
	}
	fprintf(f, "expect %" PRIu64 " %u %u", num, (unsigned)row->entity.v, (unsigned)row->cls.v);
	for (i = 0u; i < c->field_count; i++) {
		fputc(' ', f);
		if (!kpnp_rowpack_has_slot(c, i)) {
			fputc('?', f);
		} else if (c->fields[i].form == 2u) {
			put_hex(f, v[i].bytes.p, v[i].bytes.n);
		} else if (c->fields[i].form == 1u) {
			fprintf(f, "%" PRIu64, v[i].v & UINT32_MAX);
		} else {
			fprintf(f, "%" PRIu64, v[i].v);
		}
	}
	fputc('\n', f);
}

void esim_repl_dump_snap(esim_world *w, esim_peer *p, uint64_t num, uint64_t base)
{
	esim_dump *d = &w->repl->dump;
	const kpnp_rec_ctx *ctx = kpnp_session_decl_rec_ctx(p->c->conn.sess);
	kpnp_snapdec_snap s;
	uint64_t k = num % KEPT;
	size_t i;

	if (d->f == NULL || d->done) {
		return;
	}
	if (w->repl->peer[p->index].level != d->serial) {
		d->done = true;
		return;
	}
	if (d->num[k] != num || d->count[k] == 0u || kpnp_session_snap_rx_get(p->c->conn.sess, kpnp_snap_num_of(num), &s)
		!= KPNP_OK) {
		esim_breach(w, "the dump has not the parts of snapshot %" PRIu64, num);
		return;
	}
	if (!d->based) {
		put_baselines(w, ctx);
		d->based = true;
	}
	fprintf(d->f, "snap %" PRIu64 " %" PRIu64, num, base);
	for (i = 0u; i < d->count[k]; i++) {
		fputc(' ', d->f);
		put_hex(d->f, d->part[k][i], d->part[k][i] != NULL ? d->len[k][i] : 0u);
	}
	fputc('\n', d->f);
	for (i = 0u; i <= s.count; i++) {
		kpnp_snapdec_row row;

		if (kpnp_snapdec_row_at(&s, i, &row) == KPNP_OK) {
			put_row(d->f, num, &row, ctx->class_of(ctx->user, row.cls));
		}
	}
}
