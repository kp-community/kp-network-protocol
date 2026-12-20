/* SPDX-License-Identifier: GPL-2.0-or-later */
/* api.codec_usage: the flows of Appendix A.2 written from the caller's side, with the public headers only. A caller
   that reads a sign-on, reads a snapshot through a context, writes an input and an event, drives the writer of the
   declarations and walks a demo should find the declarations of the headers under kpnp/codec/ comfortable to use;
   this program is that caller.

   Each flow calls the codec in the order a caller would and stops, with a message, at the first call that is not
   built yet (KPNP_E_NOT_IMPLEMENTED). A call that is built must give KPNP_OK (KPNP_EMPTY ends a walk) and, where
   A.2 gives the bytes, the bytes of A.2: so the flows get stricter as the codecs land, with no change here. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "api_test.h"
#include "kpnp_test_count.h"
#include "kpnp/codec.h"

/* One call of a flow: the flow ends, with a message, when the call is not built yet. */
#define STEP(call) \
	do { \
		kpnp_result step_ = (call); \
		if (step_ == KPNP_E_NOT_IMPLEMENTED) { \
			TEST_MSG("not built yet, the flow ends: %s", #call); \
			return; \
		} \
		TEST_CHECK_(step_ == KPNP_OK, "%s gave %s", #call, kpnp_result_name(step_)); \
		if (step_ != KPNP_OK) { \
			return; \
		} \
	} while (0)

/* A call that walks: KPNP_OK for an item, KPNP_EMPTY at the end; the result is left in w. */
#define WALK(w, call) \
	do { \
		(w) = (call); \
		if ((w) == KPNP_E_NOT_IMPLEMENTED) { \
			TEST_MSG("not built yet, the flow ends: %s", #call); \
			return; \
		} \
		TEST_CHECK_((w) == KPNP_OK || (w) == KPNP_EMPTY, "%s gave %s", #call, kpnp_result_name(w)); \
	} while (0)

/* ---- the bodies of A.2 ---- */

static const uint8_t level_body[] = {0x01, 0x02, 0xA0, 0x8D, 0x06, 0x01, 0x04, 'm', 'a', 'i', 'n', 0x03, 's', 'r', '1',
                                     0x07, 'S', 'k', 'i', 'd', 'r', 'o', 'w', 0x08, 'k', 'p', '.', 'p', 'm', 'o', 'v',
                                     'e', 0x00};
static const uint8_t manifest_body[] = {
	0x01, 0x0C, 'm', 'a', 'p', 's', '/', 's', 'r', '1', '.', 'b', 's', 'p', 0x87, 0xAD, 0x4B,
	0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F,
	0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F, 0x03};
static const uint8_t tabledef_body[] = {0x01, 0x09, 'k', 'p', '.', 'm', 'o', 'd', 'e', 'l', 's', 0x08, 0x3F};
static const uint8_t tableset_body[] = {0x01, 0x01, 'm', 'o', 'd', 'e', 'l', 's', '/', 'a', 'k', '.', 'm', 'd', '3'};
static const uint8_t classdef_body[] = {
	0x01, 0x01, 0x09, 'k', 'p', '.', 'e', 'n', 't', 'i', 't', 'y', 0x00, 0x08,
	0x08, 'o', 'r', 'i', 'g', 'i', 'n', '.', 'x', 0x00, 0x02, 0x08, 0x00,
	0x08, 'o', 'r', 'i', 'g', 'i', 'n', '.', 'y', 0x00, 0x02, 0x08, 0x00,
	0x08, 'o', 'r', 'i', 'g', 'i', 'n', '.', 'z', 0x00, 0x02, 0x08, 0x00,
	0x08, 'a', 'n', 'g', 'l', 'e', 's', '.', 'y', 0x00, 0x03, 0x10, 0x00,
	0x0A, 'm', 'o', 'd', 'e', 'l', 'i', 'n', 'd', 'e', 'x', 0x00, 0x04, 0x01, 0x00,
	0x05, 'f', 'r', 'a', 'm', 'e', 0x00, 0x00, 0x00, 0x00,
	0x05, 's', 'c', 'a', 'l', 'e', 0x01, 0x00, 0x00, 0x00,
	0x05, 'p', 'a', 'r', 't', 's', 0x02, 0x00, 0x40, 0x00};
static const uint8_t baseline_body[] = {0x05, 0x01, 0x5C, 0xC0, 0x0C, 0x50, 0xC0, 0x01, 0x01};
static const uint8_t snap_body[] = {0x01, 0x01, 0x00, 0x64, 0x01, 0x00, 0x7E, 0x04, 0xC0, 0x0C, 0x50, 0xC0, 0x01,
                                    0x80, 0x80, 0x02, 0x5A, 0x02, 0x03, 0x00, 0x05, 0x86, 0x01, 0x03, 0x08, 0x1F,
                                    0x04, 0xCE, 0x02, 0x02, 0x80, 0x19, 0xA0, 0x01, 0x02, 0x00, 0x00, 0xC0, 0x3F};
static const uint8_t input_body[] = {0x01, 0x03, 0x0C, 0x03, 0x2C, 0x32, 0x01, 0xC8, 0x01,
                                     0x10, 0x80, 0x01, 0x18, 0x00, 0x80, 0x01};
static const uint8_t event_body[] = {0x01, 0x6E, 0x03, 0x1C, 0x01, 0x05, 0x02};
static const uint8_t client_hello[] = {
	0x01, 0x01, 0x01, 0x02, 0x02, 0xB0, 0x09, 0x03, 0x03, 0xA8, 0xC3, 0x01,
	0x0A, 0x16, 0x00, 0x14, 'K', 'P', '_', 'D', 'R', 'A', 'F', 'T', '_', 'H', 'A', 'S', 'H', 'F', 'E', 'T', 'C', 'H',
	'_', '1', 0x0D, 0x07, 'c', 'k', ' ', '1', '.', '2', '3'};
static const uint8_t param_body[] = {0x03, 0x03, 0xD0, 0x86, 0x03, 0x0C, 0x03, 0xD0, 0x86, 0x03};
static const uint8_t close_body[] = {0x06, 'm', 'a', 'p', ' ', 'c', 'h', 'a', 'n', 'g', 'e'};

static kpnp_span body_of(const uint8_t *p, size_t n)
{
	return kpnp_span_of(p, n);
}

#define BODY(a) body_of(a, sizeof a)

static bool same_bytes(kpnp_mspan got, size_t len, const uint8_t *want, size_t want_len)
{
	return len == want_len && memcmp(got.p, want, want_len) == 0;
}

static void set_name(kpnp_name *n, const char *text)
{
	size_t len = strlen(text);

	memset(n, 0, sizeof *n);
	n->len = (uint8_t)len;
	memcpy(n->text, text, len);
}

/* ---- the classes and tables of A.2, hand-written declarations compiled through the public interface ---- */

typedef struct field_spec {
	const char *name;
	uint64_t form;
	uint64_t enc;
	uint64_t param;
	uint64_t flags;
} field_spec;

static const field_spec entity_fields[] = {
	{"origin.x", 0u, 2u, 8u, 0u}, {"origin.y", 0u, 2u, 8u, 0u},    {"origin.z", 0u, 2u, 8u, 0u},
	{"angles.y", 0u, 3u, 16u, 0u}, {"modelindex", 0u, 4u, 1u, 0u}, {"frame", 0u, 0u, 0u, 0u},
	{"scale", 1u, 0u, 0u, 0u},     {"parts", 2u, 0u, 64u, 0u}};
static const field_spec player_fields[] = {
	{"pm.origin.x", 0u, 2u, 8u, KPNP_FIELD_EXACT}, {"pm.origin.y", 0u, 2u, 8u, KPNP_FIELD_EXACT},
	{"pm.origin.z", 0u, 2u, 8u, KPNP_FIELD_EXACT}, {"viewangles.y", 0u, 3u, 16u, 0u},
	{"fov", 0u, 0u, 0u, 0u}};
static const field_spec sound_fields[] = {{"index", 0u, 4u, 2u, 0u},  {"entity", 0u, 5u, 0u, 0u},
                                          {"channel", 0u, 0u, 0u, 0u}, {"volume", 0u, 1u, 255u, 0u},
                                          {"attenuation", 0u, 1u, 64u, 0u}};
static const field_spec usercmd_fields[] = {
	{"msec", 0u, 0u, 0u, 0u}, {"buttons", 0u, 0u, 0u, 0u}, {"angles.y", 0u, 3u, 16u, 0u}, {"forwardmove", 0u, 1u, 0u, 0u}};

/* What the flows share: the arena the classes live in, the tables, the compiled classes (index = class number)
   and the baseline of entity 5. */
typedef struct a2_state {
	uint8_t block[32768];
	kpnp_arena arena;
	kpnp_tabledef table[2];
	kpnp_table_env env;
	const kpnp_class *cls[5];
	kpnp_wval baseline[KPNP_CLASS_MAX_FIELDS];
} a2_state;

static a2_state a2;

static kpnp_result table_of(void *user, kpnp_table_id id, kpnp_tabledef *out)
{
	a2_state *k = (a2_state *)user;

	if (id.v != 1u && id.v != 2u) {
		return KPNP_EMPTY;
	}
	*out = k->table[id.v - 1u];
	return KPNP_OK;
}

static kpnp_result compile_class(uint32_t id, uint64_t kind, const char *name, const field_spec *spec, size_t n)
{
	kpnp_fielddef fields[8];
	kpnp_classdef def;
	size_t i;

	memset(fields, 0, sizeof fields);
	for (i = 0u; i < n; i++) {
		fields[i].size = SZ(fields[i]);
		fields[i].form = spec[i].form;
		fields[i].enc = spec[i].enc;
		fields[i].param = spec[i].param;
		fields[i].flags = spec[i].flags;
		set_name(&fields[i].name, spec[i].name);
	}
	memset(&def, 0, sizeof def);
	def.size = SZ(def);
	def.id = kpnp_class_id_of(id);
	def.kind = kind;
	def.fields = fields;
	def.field_count = n;
	set_name(&def.name, name);
	return kpnp_class_compile(&def, &a2.env, &a2.arena, &a2.cls[id]);
}

/* Compiles classes 1 to 4 of A.2 and fills the baseline of entity 5. Not OK: the first result that was not. */
static kpnp_result a2_setup(void)
{
	kpnp_arena_config cfg;
	kpnp_result r;

	memset(&a2, 0, sizeof a2);
	memset(&cfg, 0, sizeof cfg);
	cfg.size = SZ(cfg);
	cfg.first = kpnp_mspan_of(a2.block, sizeof a2.block);
	a2.arena.size = SZ(a2.arena);
	TEST_CHECK(kpnp_arena_init(&a2.arena, &cfg) == KPNP_OK);
	/* table 1 as the codec reads it when it can, else as A.2 gives it */
	a2.table[0].size = SZ(a2.table[0]);
	r = kpnp_tabledef_read(BODY(tabledef_body), KPNP_CLIENT_LIMIT_MAX, &a2.table[0]);
	if (r != KPNP_OK) {
		memset(&a2.table[0], 0, sizeof a2.table[0]);
		a2.table[0].size = SZ(a2.table[0]);
		a2.table[0].id = kpnp_table_id_of(1u);
		a2.table[0].entries = 8u;
		a2.table[0].length = 63u;
		set_name(&a2.table[0].name, "kp.models");
	}
	a2.table[1].size = SZ(a2.table[1]);
	a2.table[1].id = kpnp_table_id_of(2u);
	a2.table[1].entries = 8u;
	a2.table[1].length = 31u;
	set_name(&a2.table[1].name, "kp.sounds");
	a2.env.size = SZ(a2.env);
	a2.env.user = &a2;
	a2.env.table_of = table_of;
	r = compile_class(1u, KPNP_KIND_ENTITY, "kp.entity", entity_fields, COUNT_OF(entity_fields));
	if (r == KPNP_OK) {
		r = compile_class(2u, KPNP_KIND_PLAYER, "kp.player", player_fields,
		                  COUNT_OF(player_fields));
	}
	if (r == KPNP_OK) {
		r = compile_class(3u, KPNP_KIND_EVENT, "kp.sound", sound_fields, COUNT_OF(sound_fields));
	}
	if (r == KPNP_OK) {
		r = compile_class(4u, KPNP_KIND_INPUT, "kp.usercmd", usercmd_fields,
		                  COUNT_OF(usercmd_fields));
	}
	/* the baseline of A.2: origin 800, 40 and 96, modelindex 1 */
	a2.baseline[0].v = 800u;
	a2.baseline[1].v = 40u;
	a2.baseline[2].v = 96u;
	a2.baseline[4].v = 1u;
	return r;
}

static const kpnp_class *class_of(void *user, kpnp_class_id id)
{
	a2_state *k = (a2_state *)user;

	return id.v >= 1u && id.v <= 4u ? k->cls[id.v] : NULL;
}

/* 8.3: an odd "ref" starts from the entity's baseline; nothing else is in the base of these flows. */
static kpnp_result start_of(void *user, uint32_t start, kpnp_entity e, kpnp_class_id want, kpnp_class_id *cls,
                            const kpnp_wval **row)
{
	a2_state *k = (a2_state *)user;

	if (start == KPNP_START_BASELINE && e.v == 5u && want.v == 1u) {
		*cls = kpnp_class_id_of(1u);
		*row = k->baseline;
		return KPNP_OK;
	}
	return KPNP_EMPTY;
}

static void context(kpnp_rec_ctx *ctx)
{
	memset(ctx, 0, sizeof *ctx);
	ctx->size = SZ(*ctx);
	ctx->max_entities = 2048u;
	ctx->user = &a2;
	ctx->class_of = class_of;
	ctx->start_of = start_of;
}

/* ---- a sign-on read (7.1, 12.1, 7.5, 7.2, 7.6) ---- */

static void sign_on_read(void)
{
	kpnp_level level;
	kpnp_manifest_iter mit;
	kpnp_manifest_item entry;
	kpnp_tabledef table;
	kpnp_tableset tset;
	kpnp_rec_ctx ctx;
	kpnp_record rec;
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	const kpnp_class *cls = NULL;
	uint64_t total = 0u;
	kpnp_result w;

	memset(&level, 0, sizeof level);
	level.size = SZ(level);
	STEP(kpnp_level_read(BODY(level_body), 2048u, &level));
	TEST_CHECK(level.serial.v == 1u && level.tick_usec == 100000u && level.player.v == 1u && level.flags == 2u);

	STEP(kpnp_manifest_tally(&total, BODY(manifest_body), 1048576u));
	memset(&mit, 0, sizeof mit);
	mit.size = SZ(mit);
	STEP(kpnp_manifest_begin(&mit, BODY(manifest_body)));
	memset(&entry, 0, sizeof entry);
	entry.size = SZ(entry);
	WALK(w, kpnp_manifest_next(&mit, &entry));
	TEST_CHECK(w == KPNP_OK && entry.file_size == 1234567u && entry.flags == 3u);
	WALK(w, kpnp_manifest_next(&mit, &entry));
	TEST_CHECK(w == KPNP_EMPTY);

	memset(&table, 0, sizeof table);
	table.size = SZ(table);
	STEP(kpnp_tabledef_read(BODY(tabledef_body), KPNP_CLIENT_LIMIT_MAX, &table));
	TEST_CHECK(table.id.v == 1u && table.entries == 8u && table.length == 63u);
	STEP(a2_setup());
	STEP(kpnp_classdef_read(BODY(classdef_body), &a2.env, &a2.arena, &cls));
	memset(&tset, 0, sizeof tset);
	tset.size = SZ(tset);
	STEP(kpnp_tableset_read(BODY(tableset_body), &a2.env, &tset));
	TEST_CHECK(tset.table.v == 1u && tset.index == 1u && tset.value.n == 13u);

	context(&ctx);
	memset(&rec, 0, sizeof rec);
	rec.size = SZ(rec);
	memset(row, 0, sizeof row);
	STEP(kpnp_baseline_read(BODY(baseline_body), &ctx, &rec, row));
	TEST_CHECK(rec.entity.v == 5u && rec.class_id.v == 1u && row[0].v == 800u && row[4].v == 1u);
	kpnp_arena_release(&a2.arena);
}

/* ---- a snapshot read through a context over a base (8.1, 8.2) ---- */

static void snapshot_read(void)
{
	kpnp_rec_ctx ctx;
	kpnp_snap_head head;
	kpnp_body_iter it;
	kpnp_record rec;
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	kpnp_level_serial level;
	kpnp_span rest;
	kpnp_result w;
	size_t seen = 0u;

	STEP(a2_setup());
	context(&ctx);
	STEP(kpnp_serial_body_read(BODY(snap_body), &level, &rest));
	TEST_CHECK(level.v == 1u && rest.n == sizeof snap_body - 1u);
	memset(&head, 0, sizeof head);
	head.size = SZ(head);
	memset(&it, 0, sizeof it);
	it.size = SZ(it);
	memset(&rec, 0, sizeof rec);
	rec.size = SZ(rec);
	memset(row, 0, sizeof row);
	STEP(kpnp_snap_begin(&it, &head, BODY(snap_body), 32u));
	TEST_CHECK(head.level.v == 1u && head.number.v == 1u && head.base_back.v == 0u && head.tick.v == 100u);
	STEP(kpnp_snap_player(&it, &ctx, &head, &rec, row));
	TEST_CHECK(rec.class_id.v == 2u && row[0].v == 800u && head.vis.n == 2u);
	for (;;) {
		WALK(w, kpnp_snap_next(&it, &ctx, &rec, row));
		if (w != KPNP_OK) {
			break;
		}
		seen++;
	}
	TEST_CHECK_(seen == 2u, "%u entity records", (unsigned)seen);
	kpnp_arena_release(&a2.arena);
}

/* ---- an INPUT written through a body writer (10): three commands, each from the one before ---- */

static void input_write(void)
{
	static const uint64_t cmds[3][4] = {{50u, 1u, 0u, 100u}, {50u, 1u, 64u, 100u}, {50u, 0u, 128u, 100u}};
	uint8_t buf[256];
	kpnp_body_writer bw;
	kpnp_input_head head;
	kpnp_record rec;
	kpnp_wval row[2][KPNP_CLASS_MAX_FIELDS];
	size_t i;
	size_t k;

	STEP(a2_setup());
	memset(&bw, 0, sizeof bw);
	bw.size = SZ(bw);
	STEP(kpnp_body_writer_init(&bw, kpnp_mspan_of(buf, sizeof buf)));
	memset(&head, 0, sizeof head);
	head.size = SZ(head);
	head.level = kpnp_level_serial_of(1u);
	head.snap = kpnp_snap_num_of(3u);
	head.newest = kpnp_cmd_num_of(12u);
	head.count = 3u;
	STEP(kpnp_input_write_head(&bw, &head));
	memset(row, 0, sizeof row);
	for (i = 0u; i < 3u; i++) {
		const kpnp_wval *start = i == 0u ? NULL : row[(i - 1u) % 2u];

		for (k = 0u; k < 4u; k++) {
			row[i % 2u][k].v = cmds[i][k];
		}
		memset(&rec, 0, sizeof rec);
		rec.size = SZ(rec);
		rec.shape = KPNP_SHAPE_COMMAND;
		rec.start = i == 0u ? KPNP_START_ZERO : KPNP_START_PREVIOUS;
		rec.class_id = kpnp_class_id_of(4u);
		STEP(kpnp_record_diff(&rec, a2.cls[4], start, row[i % 2u], &rec.head));
		STEP(kpnp_body_write_record(&bw, &rec, a2.cls[4], start, row[i % 2u]));
	}
	TEST_CHECK(same_bytes(bw.buf, bw.len, input_body, sizeof input_body));
	kpnp_arena_release(&a2.arena);
}

/* ---- an EVENT written from its default row (9.1, 7.4): "kp.sound", volume and attenuation absent ---- */

static void event_write(void)
{
	uint8_t buf[64];
	kpnp_body_writer bw;
	kpnp_event_head head;
	kpnp_record rec;
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	kpnp_wval sent[KPNP_CLASS_MAX_FIELDS];

	STEP(a2_setup());
	/* index 1, entity 5, channel 2; the volume and the attenuation hold their defaults, 255 and 64 */
	memset(&rec, 0, sizeof rec);
	rec.size = SZ(rec);
	rec.shape = KPNP_SHAPE_EVENT;
	rec.class_id = kpnp_class_id_of(3u);
	memset(row, 0, sizeof row);
	row[0].v = 1u;
	row[1].v = 5u;
	row[2].v = 2u;
	row[3].v = 255u;
	row[4].v = 64u;
	STEP(kpnp_record_diff(&rec, a2.cls[3], NULL, row, &rec.head));
	TEST_CHECK(rec.head.w[0] == 0x1Cu);
	memset(sent, 0, sizeof sent);
	STEP(kpnp_record_sent(&rec, a2.cls[3], NULL, row, sent));
	TEST_CHECK(sent[0].v == 1u && sent[3].v == 0u && sent[4].v == 0u);

	memset(&bw, 0, sizeof bw);
	bw.size = SZ(bw);
	STEP(kpnp_body_writer_init(&bw, kpnp_mspan_of(buf, sizeof buf)));
	memset(&head, 0, sizeof head);
	head.size = SZ(head);
	head.level = kpnp_level_serial_of(1u);
	head.tick = kpnp_tick_of(110u);
	STEP(kpnp_event_write_head(&bw, &head));
	STEP(kpnp_body_write_record(&bw, &rec, a2.cls[3], NULL, row));
	TEST_CHECK(same_bytes(bw.buf, bw.len, event_body, sizeof event_body));
	kpnp_arena_release(&a2.arena);
}

/* ---- the declarations of a level in force, written for a sign-on (11.1) ---- */

typedef struct declared {
	kpnp_manifest_item entry;
	kpnp_tabledef table;
	kpnp_tableset value;
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
} declared;

static kpnp_result manifest_at(void *user, size_t i, kpnp_manifest_item *out)
{
	(void)i;
	*out = ((declared *)user)->entry;
	return KPNP_OK;
}

static kpnp_result table_at(void *user, size_t i, kpnp_tabledef *out)
{
	(void)i;
	*out = ((declared *)user)->table;
	return KPNP_OK;
}

static kpnp_result value_at(void *user, size_t i, kpnp_tableset *out)
{
	(void)i;
	*out = ((declared *)user)->value;
	return KPNP_OK;
}

static kpnp_result class_at(void *user, size_t i, const kpnp_class **out)
{
	(void)user;
	(void)i;
	*out = a2.cls[1];
	return KPNP_OK;
}

static kpnp_result baseline_at(void *user, size_t i, kpnp_baseline_item *out)
{
	declared *d = (declared *)user;

	(void)i;
	out->entity = kpnp_entity_of(5u);
	out->cls = a2.cls[1];
	out->row = d->row;
	return KPNP_OK;
}

static void declarations_write(void)
{
	static const char models_value[] = "models/ak.md3";
	uint8_t buf[1400];
	uint8_t framed[1500];
	declared d;
	kpnp_level level;
	kpnp_decl_set set;
	kpnp_decl_cursor cur;
	size_t count = 0u;
	size_t i;

	STEP(a2_setup());
	memset(&d, 0, sizeof d);
	d.entry.size = SZ(d.entry);
	d.entry.file_size = 1234567u;
	d.entry.flags = KPNP_MANIFEST_NEEDED | KPNP_MANIFEST_IN_BAND;
	for (i = 0u; i < sizeof d.entry.hash.b; i++) {
		d.entry.hash.b[i] = (uint8_t)i;
	}
	d.entry.path.len = 12u;
	memcpy(d.entry.path.text, "maps/sr1.bsp", 12u);
	d.table = a2.table[0];
	d.value.size = SZ(d.value);
	d.value.table = kpnp_table_id_of(1u);
	d.value.index = 1u;
	d.value.value = kpnp_span_of(models_value, sizeof models_value - 1u);
	memcpy(d.row, a2.baseline, sizeof d.row);
	memset(&level, 0, sizeof level);
	level.size = SZ(level);
	level.serial = kpnp_level_serial_of(1u);
	level.flags = KPNP_LEVEL_OPEN;
	level.tick_usec = 100000u;
	level.player = kpnp_entity_of(1u);
	level.game.len = 4u;
	memcpy(level.game.text, "main", 4u);
	set_name(&level.movement, "kp.pmove");
	memset(&set, 0, sizeof set);
	set.size = SZ(set);
	set.max_message = 65536u;
	set.max_manifest = 1048576u;
	set.level = &level;
	set.user = &d;
	set.manifest_count = 1u;
	set.table_count = 1u;
	set.value_count = 1u;
	set.class_count = 1u;
	set.baseline_count = 1u;
	set.manifest_at = manifest_at;
	set.table_at = table_at;
	set.value_at = value_at;
	set.class_at = class_at;
	set.baseline_at = baseline_at;
	memset(&cur, 0, sizeof cur);
	cur.size = SZ(cur);
	STEP(kpnp_decl_cursor_init(&cur));
	for (;;) {
		kpnp_msg_type type = kpnp_msg_type_of(0u);
		size_t len = 0u;
		kpnp_result w;

		WALK(w, kpnp_decl_write_next(&set, &cur, &type, kpnp_mspan_of(buf, sizeof buf), &len));
		if (w != KPNP_OK) {
			break;
		}
		count++;
		/* the body is framed as the message of its type */
		STEP(kpnp_frame_write(type, kpnp_span_of(buf, len), kpnp_mspan_of(framed, sizeof framed), &len));
	}
	/* LEVEL, MANIFEST, TABLEDEF, CLASSDEF, TABLESET, BASELINE */
	TEST_CHECK_(count == 6u, "%u messages", (unsigned)count);
	kpnp_arena_release(&a2.arena);
}

/* ---- the control messages: HELLO, PARAM, CLOSE, and the connect word (4.1 to 4.6, 5.6) ---- */

static void control_flows(void)
{
	static const char accepted[] = " kpnp=1 cid=00000001";
	uint8_t buf[128];
	kpnp_hello hello;
	kpnp_ext_view ext;
	kpnp_param_iter pit;
	kpnp_param_view pv;
	kpnp_param pm;
	kpnp_close cm;
	kpnp_versions vers;
	kpnp_versions server;
	kpnp_proto_ver chosen;
	size_t len = 0u;
	size_t params = 0u;
	kpnp_result w;

	memset(&hello, 0, sizeof hello);
	hello.size = SZ(hello);
	STEP(kpnp_hello_read(BODY(client_hello), KPNP_FROM_CLIENT, &hello));
	TEST_CHECK(hello.offered_count == 1u && hello.mtu == 1200u && hello.rate.v == 25000u && hello.ext_count == 1u);
	TEST_CHECK(hello.software.n == 7u);
	memset(&ext, 0, sizeof ext);
	ext.size = SZ(ext);
	STEP(kpnp_hello_ext(&hello, 0u, &ext));
	TEST_CHECK(ext.name_ok == 1u && ext.base == 0u && ext.name.n == 20u);
	/* the same HELLO written back: the extension is given to the writer, and the parameters it sends are named */
	hello.ext = &ext;
	hello.present |= (UINT64_C(1) << 1) | (UINT64_C(1) << 2);
	STEP(kpnp_hello_write(&hello, KPNP_FROM_CLIENT, kpnp_mspan_of(buf, sizeof buf), &len));
	TEST_CHECK(same_bytes(kpnp_mspan_of(buf, sizeof buf), len, client_hello, sizeof client_hello));

	memset(&pit, 0, sizeof pit);
	pit.size = SZ(pit);
	STEP(kpnp_params_begin(&pit, BODY(client_hello)));
	memset(&pv, 0, sizeof pv);
	pv.size = SZ(pv);
	for (;;) {
		WALK(w, kpnp_params_next(&pit, &pv));
		if (w != KPNP_OK) {
			break;
		}
		params++;
	}
	TEST_CHECK_(params == 5u, "%u parameters", (unsigned)params);

	memset(&pm, 0, sizeof pm);
	pm.size = SZ(pm);
	STEP(kpnp_param_read(BODY(param_body), KPNP_FROM_SERVER, &pm));
	TEST_CHECK(pm.rate.v == 50000u && pm.snap_usec == 50000u);
	STEP(kpnp_param_write(&pm, KPNP_FROM_SERVER, kpnp_mspan_of(buf, sizeof buf), &len));
	TEST_CHECK(same_bytes(kpnp_mspan_of(buf, sizeof buf), len, param_body, sizeof param_body));

	memset(&cm, 0, sizeof cm);
	cm.size = SZ(cm);
	STEP(kpnp_close_read(BODY(close_body), &cm));
	TEST_CHECK(cm.reason.v == 6u && kpnp_close_text_shown(cm.text).n == 10u);
	STEP(kpnp_close_write(&cm, kpnp_mspan_of(buf, sizeof buf), &len));
	TEST_CHECK(same_bytes(kpnp_mspan_of(buf, sizeof buf), len, close_body, sizeof close_body));

	memset(&vers, 0, sizeof vers);
	vers.size = SZ(vers);
	vers.count = 1u;
	vers.v[0] = kpnp_proto_ver_of(1u);
	server = vers;
	STEP(kpnp_version_choose(&vers, &server, &chosen));
	TEST_CHECK(chosen.v == 1u);
	STEP(kpnp_accept_write(chosen, kpnp_conn_id_of(1u), kpnp_mspan_of(buf, sizeof buf), &len));
	TEST_CHECK(len == sizeof accepted - 1u && memcmp(buf, accepted, len) == 0);
}

/* ---- a demo written, then walked (13) ---- */

static void demo_flows(void)
{
	uint8_t buf[128];
	size_t len = 0u;
	size_t used = 0u;
	kpnp_demo_iter it;
	kpnp_demo_record rec;
	kpnp_result w;

	STEP(kpnp_demo_signature_write(kpnp_mspan_of(buf, sizeof buf), &len));
	used = len;
	memset(&rec, 0, sizeof rec);
	rec.size = SZ(rec);
	rec.kind = 1u;
	rec.body = BODY(client_hello);
	STEP(kpnp_demo_record_write(&rec, kpnp_mspan_of(buf + used, sizeof buf - used), &len));
	used += len;
	rec.kind = 2u; /* a demo holds a record of kind 2 right after the one of kind 1 (13) */
	STEP(kpnp_demo_record_write(&rec, kpnp_mspan_of(buf + used, sizeof buf - used), &len));
	used += len;
	rec.kind = 5u;
	rec.time_us = 1000000u;
	rec.body = kpnp_span_of(NULL, 0u);
	STEP(kpnp_demo_record_write(&rec, kpnp_mspan_of(buf + used, sizeof buf - used), &len));
	used += len;

	memset(&it, 0, sizeof it);
	it.size = SZ(it);
	STEP(kpnp_demo_begin(&it, kpnp_span_of(buf, used)));
	TEST_CHECK(it.end == KPNP_DEMO_RUNNING);
	memset(&rec, 0, sizeof rec);
	rec.size = SZ(rec);
	WALK(w, kpnp_demo_next(&it, &rec));
	TEST_CHECK(w == KPNP_OK && rec.kind == 1u && rec.time_us == 0u && rec.body.n == sizeof client_hello);
	WALK(w, kpnp_demo_next(&it, &rec));
	TEST_CHECK(w == KPNP_OK && rec.kind == 2u);
	WALK(w, kpnp_demo_next(&it, &rec));
	TEST_CHECK(w == KPNP_OK && rec.kind == 5u && rec.time_us == 1000000u);
	WALK(w, kpnp_demo_next(&it, &rec));
	TEST_CHECK(w == KPNP_EMPTY && it.end == KPNP_DEMO_EOF);
}

/* ---- the results as a codec's caller maps them (3.1) ---- */

static void outcome_flow(void)
{
	/* a body that was cut short in a datagram is discarded, in a stream it is waited for */
	TEST_CHECK(kpnp_codec_outcome(KPNP_E_SHORT, KPNP_AT_DATAGRAM) == KPNP_DISCARDED);
	TEST_CHECK(kpnp_codec_outcome(KPNP_E_SHORT, KPNP_AT_STREAM) == KPNP_WAIT);
	TEST_CHECK(kpnp_codec_outcome(KPNP_E_RANGE, KPNP_AT_BODY) == KPNP_E_PROTOCOL);
}

TEST_LIST = {
	{"sign_on_read", sign_on_read},
	{"snapshot_read", snapshot_read},
	{"input_write", input_write},
	{"event_write", event_write},
	{"declarations_write", declarations_write},
	{"control_flows", control_flows},
	{"demo_flows", demo_flows},
	{"outcome_flow", outcome_flow},
	{NULL, NULL}
};
