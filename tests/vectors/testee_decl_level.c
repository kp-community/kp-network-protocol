/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The area decl-level: bodies of LEVEL and MANIFEST (Sections 7.1 and 12.1). */

#include "testee.h"

#define ENTRIES_MAX 64u

static int decode_level(const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_span in;
	kpnp_level m;
	kpnp_result res;
	int st = tv_need_bytes(r, &in, outcome);

	if (st != TV_OK) {
		return st;
	}
	TV_INIT(&m);
	res = kpnp_level_read(in, tv_limit(r->ctx, "max_entities"), &m);
	if (res != KPNP_OK) {
		return tv_status(res, KPNP_AT_BODY, outcome);
	}
	tv_put_uint(o, "serial", m.serial.v);
	tv_put_uint(o, "flags", m.flags);
	tv_put_uint(o, "tick_usec", m.tick_usec);
	tv_put_uint(o, "player", m.player.v);
	tv_put_str(o, "game", kpnp_gamedir_span(&m.game));
	tv_put_str(o, "map", m.map);
	tv_put_str(o, "title", m.title);
	tv_put_str(o, "movement", kpnp_name_span(&m.movement));
	tv_put_hex(o, "move_id", m.move_id);
	return TV_OK;
}

static int decode_manifest(const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_span in;
	kpnp_manifest_iter it;
	kpnp_manifest_item e;
	kpnp_result res;
	unsigned i = 0;
	int st = tv_need_bytes(r, &in, outcome);

	if (st != TV_OK) {
		return st;
	}
	TV_INIT(&it);
	res = kpnp_manifest_begin(&it, in);
	while (res == KPNP_OK) {
		TV_INIT(&e);
		res = kpnp_manifest_next(&it, &e);
		if (res != KPNP_OK) {
			break;
		}
		tv_put_strf(o, kpnp_manifest_path_span(&e.path), "entries/%u/path", i);
		tv_put_uintf(o, e.file_size, "entries/%u/size", i);
		tv_put_hexf(o, kpnp_span_of(e.hash.b, sizeof e.hash.b), "entries/%u/hash", i);
		tv_put_uintf(o, e.flags, "entries/%u/flags", i);
		i++;
	}
	if (res == KPNP_EMPTY) {
		tv_put_uint(o, "count", i);
		res = KPNP_OK;
	}
	return tv_status(res, KPNP_AT_BODY, outcome);
}

/* A name or directory made by hand: the text and its length, which the caller has checked against the bound. */
static bool text_fits(kpnp_span s, size_t bound)
{
	return s.n <= bound && (s.n == 0u || s.p != NULL);
}

/* The members of a LEVEL that the request gives as numbers. */
static bool level_numbers(const tv_req *r, kpnp_level *m)
{
	uint64_t player;

	if (!tv_get_u(r, "serial", &m->serial.v) || !tv_get_u(r, "flags", &m->flags) ||
	    !tv_get_u(r, "tick_usec", &m->tick_usec) || !tv_get_u(r, "player", &player) || player > UINT32_MAX) {
		return false;
	}
	m->player.v = (uint32_t)player;
	return true;
}

/* The members that are text: game and movement are checked strings, which are built here from their bytes. */
static bool level_texts(const tv_req *r, kpnp_level *m)
{
	kpnp_span game = {NULL, 0};
	kpnp_span movement = {NULL, 0};

	if (!tv_get_bytes(r, "game", &game) || !tv_get_bytes(r, "map", &m->map) || !tv_get_bytes(r, "title", &m->title) ||
	    !tv_get_bytes(r, "movement", &movement) || !tv_get_bytes(r, "move_id", &m->move_id) ||
	    !text_fits(game, KPNP_GAMEDIR_MAX) || !text_fits(movement, KPNP_NAME_MAX)) {
		return false;
	}
	m->game.len = (uint8_t)game.n;
	if (game.n > 0) {
		memcpy(m->game.text, game.p, game.n);
	}
	m->movement.len = (uint8_t)movement.n;
	if (movement.n > 0) {
		memcpy(m->movement.text, movement.p, movement.n);
	}
	return true;
}

static int encode_level(const tv_req *r, tv_out *o, const char **outcome)
{
	uint8_t buf[512];
	kpnp_level m;
	size_t len = 0;

	TV_INIT(&m);
	if (!level_numbers(r, &m) || !level_texts(r, &m)) {
		return tv_errf(outcome, "a LEVEL is serial, flags, tick_usec, player, game, map, title, movement, move_id");
	}
	return tv_answer_bytes(kpnp_level_write(&m, kpnp_mspan_of(buf, sizeof buf), &len), buf, &len, o, outcome);
}

/* One entry of a MANIFEST from entries/<i>/...; false when a member is missing or too long. */
static bool item_of(const tv_req *r, unsigned i, kpnp_manifest_item *e)
{
	kpnp_span path = {NULL, 0};
	kpnp_span hash = {NULL, 0};

	TV_INIT(e);
	if (!tv_get_bytesf(r, &path, "entries/%u/path", i) || !tv_get_uf(r, &e->file_size, "entries/%u/size", i) ||
	    !tv_get_bytesf(r, &hash, "entries/%u/hash", i) || !tv_get_uf(r, &e->flags, "entries/%u/flags", i) ||
	    hash.n != sizeof e->hash.b || path.n > KPNP_PATH_MAX) {
		return false;
	}
	memcpy(e->hash.b, hash.p, hash.n);
	e->path.len = (uint8_t)path.n;
	if (path.n > 0) {
		memcpy(e->path.text, path.p, path.n);
	}
	return true;
}

static int encode_manifest(const tv_req *r, tv_out *o, const char **outcome)
{
	uint8_t buf[ENTRIES_MAX * 200u];
	kpnp_manifest_item items[ENTRIES_MAX];
	size_t n;
	size_t len = 0;

	for (n = 0; n < ENTRIES_MAX && tv_findf(r, "entries/%u/path", (unsigned)n) != NULL; n++) {
		if (!item_of(r, (unsigned)n, &items[n])) {
			return tv_errf(outcome, "entries/%u is a path, a size, a 32-byte hash and flags", (unsigned)n);
		}
	}
	return tv_answer_bytes(kpnp_manifest_write(items, n, kpnp_mspan_of(buf, sizeof buf), &len), buf, &len, o, outcome);
}

const tv_route tv_decl_level_routes[] = {
	{"body", "LEVEL", decode_level, encode_level},
	{"body", "MANIFEST", decode_manifest, encode_manifest},
	{NULL, NULL, NULL, NULL},
};
