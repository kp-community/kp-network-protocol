/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The rows of a snapshot the client holds (8.1): read through the class bindings into the caller's rows. */

#include <stdbool.h>
#include <string.h>

#include "codec/kpnp_bind.h"
#include "codec/kpnp_rowpack.h"
#include "conn/kpnp_session_decl.h"
#include "conn/kpnp_session_snap_rx.h"
#include "endpoint/kpnp_client_impl.h"
#include "endpoint/kpnp_endargs.h"

/* The class last looked up in a read: rows come in runs of a class, and classes are few. An entry of a class with
   no binding is held too (bind NULL). */
typedef struct read_class {
	const kpnp_rec_ctx *ctx; /* the session's classes, for the unpack: the read's, kept here to spare read_row a
	                            sixth parameter */
	bool valid;
	kpnp_class_id id;
	const kpnp_binding *bind;
	const kpnp_class *cls; /* NULL until a row of the class is unpacked */
	size_t size;           /* the binding's row size */
} read_class;

/* Makes hold the entry of class id: kept when it already is, else looked up. */
static void read_class_get(const kpnp_client *c, read_class *hold, kpnp_class_id id)
{
	if (!hold->valid || !kpnp_class_id_eq(hold->id, id)) {
		hold->valid = true;
		hold->id = id;
		hold->size = 0u;
		hold->cls = NULL;
		hold->bind = kpnp_session_decl_binding(c->conn.sess, id, &hold->size);
	}
}

/* 8.1: before any row is written, every class among the snapshot's rows, the player's included when its row is
   given, whose binding's rows are larger than out->row_stride: KPNP_E_INVALID. */
static kpnp_result read_strides(const kpnp_client *c, const kpnp_snapdec_snap *snap, const kpnp_rows_out *out,
                                read_class *hold)
{
	size_t i;

	for (i = out->player_row != NULL ? 0u : 1u; i <= snap->count; i++) {
		kpnp_snapdec_row row;

		if (kpnp_snapdec_row_at(snap, i, &row) != KPNP_OK) {
			return KPNP_E_STATE;
		}
		read_class_get(c, hold, row.cls);
		if (hold->bind != NULL && hold->size > out->row_stride) {
			return KPNP_E_INVALID;
		}
	}
	return KPNP_OK;
}

/* The caller's row of entry i of the snapshot (0: the player's), NULL for none: entity i - 1 lies at
   (i - 1) * row_stride in out->rows, which holds capacity rows; i - 1 is below count, which is at most capacity, so
   the offset stays in the caller's array. */
static void *read_dst(const kpnp_rows_out *out, size_t i)
{
	if (i == 0u) {
		return out->player_row;
	}
	return out->rows != NULL ? (uint8_t *)out->rows + (i - 1u) * out->row_stride : NULL;
}

/* 8.1, 16: entry i of the snapshot into the caller's row through the class's binding, its "event" put back (zero
   for an entity the snapshot carried no record of). An entity of a class with no binding: its class reported, its
   row zeroed. KPNP_E_CANNOT_HOLD: a value its member cannot hold. */
static kpnp_result read_row(const kpnp_client *c, const kpnp_snapdec_snap *snap, size_t i, kpnp_rows_out *out,
                            read_class *hold)
{
	kpnp_wval wire[KPNP_CLASS_MAX_FIELDS];
	uint8_t none = 0u; /* a row of no bytes: the binding holds no member, and writes nothing */
	kpnp_snapdec_row row;
	size_t kept;
	void *dst = read_dst(out, i);

	if (kpnp_snapdec_row_at(snap, i, &row) != KPNP_OK) {
		return KPNP_E_STATE;
	}
	if (i != 0u) {
		out->entities[i - 1u] = row.entity;
		out->class_of[i - 1u] = row.cls;
	}
	read_class_get(c, hold, row.cls);
	if (hold->bind == NULL || dst == NULL) {
		if (i != 0u && dst != NULL) {
			memset(dst, 0, out->row_stride);
		}
		return KPNP_OK;
	}
	if (hold->cls == NULL) {
		hold->cls = hold->ctx->class_of(hold->ctx->user, row.cls);
	}
	if (hold->cls == NULL || kpnp_rowpack_unpack(hold->cls, row.packed, wire) != KPNP_OK) {
		return KPNP_E_STATE; /* a row the decoder holds is of a class of the level */
	}
	kept = kpnp_rowpack_kept_out(hold->cls);
	if (kept != KPNP_ROWPACK_NONE) {
		wire[kept].v = row.event;
	}
	return kpnp_bind_to_row(hold->bind, wire, hold->size != 0u ? dst : &none);
}

/* 8.1: the rows of the snapshot, the player's first. */
static kpnp_result read_rows(const kpnp_client *c, const kpnp_snapdec_snap *snap, kpnp_rows_out *out)
{
	read_class hold;
	kpnp_result r;
	size_t i;

	memset(&hold, 0, sizeof hold);
	hold.ctx = kpnp_session_decl_rec_ctx(c->conn.sess);
	r = read_strides(c, snap, out, &hold);
	if (r == KPNP_OK && hold.ctx == NULL) {
		return KPNP_E_STATE;
	}
	for (i = 0u; r == KPNP_OK && i <= snap->count; i++) {
		r = read_row(c, snap, i, out, &hold);
	}
	return r;
}

/* 8.1 */
kpnp_result kpnp_client_snapshot_read(const kpnp_client *c, kpnp_snap_num n, kpnp_rows_out *out)
{
	kpnp_snapdec_snap snap;
	kpnp_snapdec_row player;
	kpnp_result r;

	if (c == NULL || out == NULL) {
		return KPNP_E_INVALID;
	}
	r = kpnp_args_snapshot_read(n, out);
	if (r != KPNP_OK) {
		return r;
	}
	if (c->state == KPNP_CLI_OVER) {
		return KPNP_E_CLOSED;
	}
	/* 8.3: no connection, a snapshot given up, never complete, or of a level before */
	if (c->conn.sess == NULL || kpnp_session_snap_rx_get(c->conn.sess, n, &snap) != KPNP_OK ||
	    kpnp_snapdec_row_at(&snap, 0u, &player) != KPNP_OK) {
		return KPNP_E_STATE;
	}
	out->player_class = player.cls;
	out->count = snap.count;
	if (snap.count > out->capacity) {
		return KPNP_E_BUFFER;
	}
	return read_rows(c, &snap, out);
}
