/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The game's bytes (kpnp/codec/gamebytes.h): the items of a GAMEDATA body and the stuffed-text splitter. The input
   contract of the splitter is in the header. Until the parts of 9.4 that the RFC leaves open are decided, the
   splitter checks its arguments and returns KPNP_E_NOT_IMPLEMENTED; kpnp_stuffed_begin is complete. The item reader
   and writer check their arguments and return KPNP_E_NOT_IMPLEMENTED until the codec is built. */

#include "base/kpnp_argcheck.h"
#include "kpnp/codec/gamebytes.h"

/* The walk's own size and pad, as every function checks a struct. */
static kpnp_result check_iter(const kpnp_stuffed_iter *it)
{
	kpnp_result r = kpnp_check_size(it->size, sizeof *it, sizeof *it);

	if (r != KPNP_OK) {
		return r;
	}
	return it->pad != 0u ? KPNP_E_INVALID : KPNP_OK;
}

/* 9.4: the walk starts at the first byte. */
kpnp_result kpnp_stuffed_begin(kpnp_stuffed_iter *it, kpnp_span text)
{
	kpnp_result r;

	if (it == NULL || !kpnp_span_valid(text)) {
		return KPNP_E_INVALID;
	}
	r = check_iter(it);
	if (r == KPNP_OK) {
		it->rest = text;
	}
	return r;
}

/* 9.4 */
kpnp_result kpnp_stuffed_next(kpnp_stuffed_iter *it, kpnp_stuffed_cmd *out)
{
	kpnp_result r;

	if (it == NULL || out == NULL) {
		return KPNP_E_INVALID;
	}
	r = check_iter(it);
	if (r == KPNP_OK) {
		r = kpnp_check_size(out->size, sizeof *out, sizeof *out);
	}
	return kpnp_arg_stub(r);
}

/* 9.3: a direction or an angle, which protocol 32 codes in one byte. */
static bool item_is_byte(const kpnp_gamedata_item *g)
{
	return g->kind == KPNP_GD_DIRECTION || g->kind == KPNP_GD_ANGLE;
}

/* 9.3: the members an item of a kind does not use are zero, the pad among them. */
static bool item_unused_zero(const kpnp_gamedata_item *g)
{
	bool num = (g->kind >= KPNP_GD_BYTE && g->kind <= KPNP_GD_LONG) || item_is_byte(g);
	bool pos = g->kind == KPNP_GD_POSITION;

	return (num || g->num == 0) && (pos || (g->pos[0] == 0 && g->pos[1] == 0 && g->pos[2] == 0)) &&
	       (g->kind == KPNP_GD_STRING || (g->text.p == NULL && g->text.n == 0u)) &&
	       (g->kind == KPNP_GD_FLOAT || g->f32 == 0u) && g->pad == 0u;
}

/* 9.3: a kind of the table, a direction or angle that fits a byte, a string without a zero byte, nothing set that
   the kind does not use. */
static kpnp_result check_item(const kpnp_gamedata_item *g)
{
	kpnp_result r = kpnp_check_size(g->size, sizeof *g, sizeof *g);

	if (r != KPNP_OK) {
		return r;
	}
	if (g->kind < KPNP_GD_BYTE || g->kind > KPNP_GD_ANGLE || !kpnp_span_valid(g->text)) {
		return KPNP_E_INVALID;
	}
	if (item_is_byte(g) && (g->num < 0 || g->num > 0xFF)) {
		return KPNP_E_INVALID;
	}
	if (g->text.n != 0u && memchr(g->text.p, 0, g->text.n) != NULL) {
		return KPNP_E_INVALID;
	}
	return item_unused_zero(g) ? KPNP_OK : KPNP_E_INVALID;
}

/* 9.3 */
kpnp_result kpnp_gamedata_read(kpnp_span in, kpnp_gamedata_item *item, size_t *used)
{
	if (item == NULL || used == NULL || !kpnp_span_valid(in)) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(kpnp_check_size(item->size, sizeof *item, sizeof *item));
}

/* 9.3 */
kpnp_result kpnp_gamedata_write(const kpnp_gamedata_item *item, kpnp_mspan out, size_t *len)
{
	if (item == NULL || len == NULL || !kpnp_mspan_valid(out)) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(check_item(item));
}
