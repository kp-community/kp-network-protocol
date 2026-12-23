/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.client_level: the client's level (7.1, 7.2, 11.1): the caller's bindings and when they may be given, LEVEL
   and its texts, the classes a level declares and the fields of each, READY and ENTER, the protocol errors of the
   sign-on, and a level the client's memory cannot hold. The server is played by hand (client_harness.h). */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "client_harness.h"
#include "endpoint/kpnp_client_impl.h"
#include "kpnp/codec/control.h"
#include "kpnp/codec/decl.h"
#include "kpnp_test_dgram.h"

static ch g;

/* A client of the harness's configuration, connected. */
static void connected(void)
{
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
}

/* Whether span s holds the text t. */
static bool span_is(kpnp_span s, const char *t)
{
	size_t n = strlen(t);

	return s.n == n && (n == 0u || memcmp(s.p, t, n) == 0);
}

static bool name_is(const kpnp_name *a, const char *t)
{
	return span_is(kpnp_span_of(a->text, a->len), t);
}

/* A field of form 0 (encoding 0, param 0, no flag) named name. */
static kpnp_fielddef field(const char *name)
{
	kpnp_fielddef f;

	memset(&f, 0, sizeof f);
	f.size = (uint32_t)sizeof f;
	f.name.len = (uint8_t)strlen(name);
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length beside it, no zero needed */
	memcpy(f.name.text, name, f.name.len);
	return f;
}

/* A binding of kind (class_name NULL: any name) with the n members of f in a row of row bytes. */
static kpnp_class_bind binding(uint64_t kind, const char *class_name, const kpnp_field_bind *f, size_t n, size_t row)
{
	kpnp_class_bind b;

	memset(&b, 0, sizeof b);
	b.size = (uint32_t)sizeof b;
	b.kind = kind;
	b.class_name = class_name;
	b.row_size = row;
	b.fields = f;
	b.field_count = n;
	return b;
}

/* A U32 member named name at offset 0 (ctype KPNP_CT_U32), or a BYTES member of capacity 8 when bytes. */
static kpnp_field_bind member(const char *name, bool bytes)
{
	kpnp_field_bind f;

	memset(&f, 0, sizeof f);
	f.size = (uint32_t)sizeof f;
	f.ctype = bytes ? KPNP_CT_BYTES : KPNP_CT_U32;
	f.name = name;
	f.count = 1u;
	f.capacity = bytes ? 8u : 0u;
	return f;
}

static kpnp_result bind_one(kpnp_class_bind b)
{
	return kpnp_client_bind(g.c, &b, 1u);
}

/* The next event is of kind. */
static bool next_is(uint32_t kind)
{
	return ch_next(&g) == KPNP_OK && g.ev.kind == kind;
}

/* After the connection was closed for a fault: its CLOSE given, five seconds on, the events up to the CLOSED one
   taken; whether it came with cause and reason 1, and how many events were before it. */
static bool closed_with(uint32_t cause, size_t *before)
{
	(void)ch_poll_all(&g);
	ch_at(&g, CH_S5);
	(void)ch_poll_all(&g);
	*before = 0u;
	while (ch_next(&g) == KPNP_OK) {
		if (g.ev.kind == KPNP_CEV_CLOSED) {
			return g.ev.u.closed.cause == cause && g.ev.u.closed.reason.v == KPNP_CLOSE_PROTOCOL;
		}
		(*before)++;
	}
	return false;
}

/* The body of a LEVEL of serial with these texts (game "main", tick 100 ms, player 1, movement CH_MOVEMENT) into
   out (512 bytes); its length, 0 when the writer refuses it. */
static size_t level_body(uint64_t serial, const char *map, const char *title, const char *move_id, uint8_t *out)
{
	size_t len = 0u;
	kpnp_level m;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.serial = kpnp_level_serial_of(serial);
	m.tick_usec = 100000u;
	m.player = kpnp_entity_of(1u);
	m.map = kpnp_span_of(map, strlen(map));
	m.title = kpnp_span_of(title, strlen(title));
	m.move_id = kpnp_span_of(move_id, strlen(move_id));
	m.game.len = 4u;
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length beside it, no zero needed */
	memcpy(m.game.text, "main", 4u);
	m.movement.len = (uint8_t)(sizeof CH_MOVEMENT - 1u);
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length beside it, no zero needed */
	memcpy(m.movement.text, CH_MOVEMENT, sizeof CH_MOVEMENT - 1u);
	return kpnp_level_write(&m, kpnp_mspan_of(out, 512u), &len) == KPNP_OK ? len : 0u;
}

/* The body of a CLASSDEF of class id, kind and name with the n fields of f into out (512 bytes); its length. */
static size_t class_body(uint32_t id, uint64_t kind, const char *name, const kpnp_fielddef *f, size_t n, uint8_t *out)
{
	size_t len = 0u;
	kpnp_classdef d;

	memset(&d, 0, sizeof d);
	d.size = (uint32_t)sizeof d;
	d.id = kpnp_class_id_of(id);
	d.kind = kind;
	d.fields = f;
	d.field_count = n;
	d.name.len = (uint8_t)strlen(name);
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length beside it, no zero needed */
	memcpy(d.name.text, name, d.name.len);
	return kpnp_classdef_write(&d, kpnp_mspan_of(out, 512u), &len) == KPNP_OK ? len : 0u;
}

/* A PARAM body of the server's with rate r into out (at least 32 bytes); its length. */
static size_t param_body(uint64_t r, uint8_t *out)
{
	kpnp_param m;
	size_t len = 0u;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.present = UINT64_C(1) << 3;
	m.rate = kpnp_rate_of(r);
	(void)kpnp_param_write(&m, KPNP_FROM_SERVER, kpnp_mspan_of(out, 32u), &len);
	return len;
}

/* The played server's next datagram: the n framed bytes on stream 0 at its offset. */
static kpnp_span stream_dg(const uint8_t *framed, size_t n)
{
	static kpnp_dg d;

	kpnp_dg_start(&d, g.cid, g.seq++);
	kpnp_dg_stream(&d, 0u, g.off, framed, n);
	g.off += n;
	return kpnp_dg_span(&d);
}

/* n bytes of c and a zero into out. */
static const char *filled(char *out, size_t n, char c)
{
	memset(out, c, n);
	out[n] = '\0';
	return out;
}

/* ---- bindings ---- */

/* 7.2: bindings are given before the connect word; later KPNP_E_STATE, and KPNP_E_CLOSED once the attempt ended. */
static void bind_after_word_state(void)
{
	kpnp_class_bind any = binding(KPNP_KIND_ENTITY, NULL, NULL, 0u, 0u);

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_CHECK(ch_bind_min(&g) == KPNP_OK && g.c->bind_n == 2u);
	TEST_CHECK(kpnp_client_bind(g.c, NULL, 0u) == KPNP_OK); /* nothing to bind */
	TEST_ASSERT(ch_word(&g, 100u) == KPNP_OK);
	TEST_CHECK(bind_one(any) == KPNP_E_STATE);
	TEST_CHECK(kpnp_client_close(g.c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "") == KPNP_OK);
	TEST_CHECK(bind_one(any) == KPNP_E_CLOSED); /* the CLOSED event is queued */
	TEST_CHECK(next_is(KPNP_CEV_CLOSED));
	TEST_CHECK(bind_one(any) == KPNP_E_CLOSED);
	TEST_CHECK(g.c->bind_n == 2u);
	TEST_CHECK(ch_destroy(&g));
}

/* kpnp/kpnp.h: a kind and class name is bound once, and a kind for any name once; another name or another kind
   is another binding. */
static void bind_repeat_invalid(void)
{
	kpnp_class_bind two[2];

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_CHECK(bind_one(binding(KPNP_KIND_PLAYER, "kp.player", NULL, 0u, 0u)) == KPNP_OK);
	TEST_CHECK(bind_one(binding(KPNP_KIND_PLAYER, "kp.player", NULL, 0u, 0u)) == KPNP_E_INVALID);
	TEST_CHECK(bind_one(binding(KPNP_KIND_PLAYER, NULL, NULL, 0u, 0u)) == KPNP_OK);
	TEST_CHECK(bind_one(binding(KPNP_KIND_PLAYER, NULL, NULL, 0u, 0u)) == KPNP_E_INVALID);
	two[0] = binding(KPNP_KIND_ENTITY, "my.thing", NULL, 0u, 0u);
	two[1] = two[0];
	TEST_CHECK(kpnp_client_bind(g.c, two, 2u) == KPNP_E_INVALID); /* twice in one call */
	TEST_CHECK(bind_one(binding(KPNP_KIND_PLAYER, "kp.other", NULL, 0u, 0u)) == KPNP_OK);
	TEST_CHECK(bind_one(binding(KPNP_KIND_EVENT, "kp.player", NULL, 0u, 0u)) == KPNP_OK);
	TEST_CHECK(g.c->bind_n == 4u);
	TEST_CHECK(ch_destroy(&g));
}

/* kpnp/kpnp.h: a call binds all it is given or nothing, the allocator's refusal included, and leaves no memory
   behind. */
static void bind_atomic(void)
{
	kpnp_field_bind f = member("Count", false);
	kpnp_class_bind two[2];

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_CHECK(bind_one(binding(KPNP_KIND_PLAYER, "kp.player", &f, 1u, 4u)) == KPNP_OK);
	two[0] = binding(KPNP_KIND_ENTITY, NULL, &f, 1u, 4u);
	two[1] = binding(KPNP_KIND_PLAYER, "kp.player", NULL, 0u, 0u); /* bound before */
	TEST_CHECK(kpnp_client_bind(g.c, two, 2u) == KPNP_E_INVALID);
	TEST_CHECK(g.c->bind_n == 1u);
	TEST_CHECK(bind_one(binding(KPNP_KIND_ENTITY, "two words", NULL, 0u, 0u)) == KPNP_E_INVALID); /* a name */
	TEST_CHECK(kpnp_client_bind(g.c, NULL, 1u) == KPNP_E_INVALID);
	kpnp_test_alloc_fail_next(ch_alloc());
	TEST_CHECK(kpnp_client_bind(g.c, two, 1u) == KPNP_E_NOMEM);
	TEST_CHECK(g.c->bind_n == 1u);
	TEST_CHECK(kpnp_client_bind(g.c, two, 1u) == KPNP_OK); /* the first of the refused call was not kept */
	TEST_CHECK(g.c->bind_n == 2u && g.c->binds[1].kind == KPNP_KIND_ENTITY && g.c->binds[1].any_name);
	TEST_CHECK(g.c->binds[0].count == 1u && name_is(&g.c->binds[0].elems[0].name, "Count"));
	TEST_CHECK(ch_destroy(&g));
}

/* 7.2: a class is judged against the binding that names its kind and name before the one of its kind for any
   name, whatever their order. */
static void bind_named_before_any_name(void)
{
	kpnp_fielddef fd = field("Count");
	kpnp_field_bind as_bytes = member("Count", true);
	kpnp_field_bind as_u32 = member("Count", false);
	kpnp_class_bind two[2];

	two[0] = binding(KPNP_KIND_PLAYER, NULL, &as_bytes, 1u, 12u); /* cannot hold a form 0 field */
	two[1] = binding(KPNP_KIND_PLAYER, "kp.player", &as_u32, 1u, 4u);
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(kpnp_client_bind(g.c, two, 2u) == KPNP_OK);
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
	TEST_CHECK(ch_send_level(&g, 1u, "main", "m1", "Level") == KPNP_OK);
	TEST_CHECK(ch_send_class(&g, 1u, KPNP_KIND_PLAYER, "kp.player", &fd, 1u) == KPNP_OK);
	TEST_CHECK(ch_send_class(&g, 3u, KPNP_KIND_PLAYER, "kp.other", &fd, 1u) == KPNP_OK);
	TEST_CHECK(next_is(KPNP_CEV_LEVEL));
	TEST_CHECK(next_is(KPNP_CEV_CLASS) && g.ev.u.cls.id.v == 1u && g.ev.u.cls.bound == 1u); /* the named one */
	TEST_CHECK(next_is(KPNP_CEV_CLASS) && g.ev.u.cls.id.v == 3u && g.ev.u.cls.bound == 0u); /* the any-name one */
	TEST_CHECK(ch_destroy(&g));
}

/* ---- LEVEL ---- */

/* 7.1: the texts of each LEVEL are the event's own: two levels waiting in the ring keep theirs. */
static void level_text_copied_across_two_levels(void)
{
	connected();
	TEST_CHECK(ch_send_level(&g, 1u, "main", "m1", "First") == KPNP_OK);
	TEST_CHECK(ch_send_level(&g, 2u, "main", "base2", "The second level") == KPNP_OK);
	TEST_ASSERT(next_is(KPNP_CEV_LEVEL)); /* the session holds the second level's texts by now */
	TEST_CHECK(g.ev.u.level.serial.v == 1u && g.ev.u.level.tick_len.v == 100000u && g.ev.u.level.flags == 0u);
	TEST_CHECK(span_is(g.ev.u.level.map, "m1") && span_is(g.ev.u.level.title, "First"));
	TEST_CHECK(span_is(g.ev.u.level.move_id, CH_MOVE_ID) && g.ev.u.level.player.v == 1u);
	TEST_CHECK(span_is(kpnp_span_of(g.ev.u.level.game.text, g.ev.u.level.game.len), "main"));
	TEST_CHECK(name_is(&g.ev.u.level.movement, CH_MOVEMENT));
	TEST_ASSERT(next_is(KPNP_CEV_LEVEL));
	TEST_CHECK(g.ev.u.level.serial.v == 2u);
	TEST_CHECK(span_is(g.ev.u.level.map, "base2") && span_is(g.ev.u.level.title, "The second level"));
	TEST_CHECK(ch_destroy(&g));
}

/* 7.1: the longest texts a LEVEL carries (map 63, title 255, movement identifier 64 bytes), each whole in the
   event and none over another. */
static void level_longest_texts(void)
{
	static char map[KPNP_MAP_MAX + 1u];
	static char title[KPNP_TITLE_MAX + 1u];
	static char move_id[KPNP_MOVE_ID_MAX + 1u];
	uint8_t body[512];
	size_t n;

	connected();
	n = level_body(1u, filled(map, KPNP_MAP_MAX, 'm'), filled(title, KPNP_TITLE_MAX, 't'),
		filled(move_id, KPNP_MOVE_ID_MAX, 'v'), body);
	TEST_ASSERT(n != 0u);
	TEST_CHECK(ch_send(&g, KPNP_MSG_LEVEL, body, n) == KPNP_OK);
	TEST_ASSERT(next_is(KPNP_CEV_LEVEL));
	TEST_CHECK(span_is(g.ev.u.level.map, map) && span_is(g.ev.u.level.title, title));
	TEST_CHECK(span_is(g.ev.u.level.move_id, move_id));
	TEST_CHECK(ch_destroy(&g));
}

/* 7.1: two LEVELs in one datagram: each event keeps its own texts. */
static void level_two_in_one_datagram(void)
{
	uint8_t framed[1200];
	uint8_t body[512];
	size_t at = 0u;
	size_t n;

	connected();
	n = level_body(1u, "m1", "First", "a", body);
	at += kpnp_dg_frame(framed + at, KPNP_MSG_LEVEL, body, n);
	n = level_body(2u, "base2", "Second", "bb", body);
	at += kpnp_dg_frame(framed + at, KPNP_MSG_LEVEL, body, n);
	TEST_CHECK(ch_dgram(&g, stream_dg(framed, at)) == KPNP_OK);
	TEST_ASSERT(next_is(KPNP_CEV_LEVEL));
	TEST_CHECK(span_is(g.ev.u.level.map, "m1") && span_is(g.ev.u.level.title, "First"));
	TEST_CHECK(span_is(g.ev.u.level.move_id, "a"));
	TEST_ASSERT(next_is(KPNP_CEV_LEVEL));
	TEST_CHECK(span_is(g.ev.u.level.map, "base2") && span_is(g.ev.u.level.title, "Second"));
	TEST_CHECK(span_is(g.ev.u.level.move_id, "bb"));
	TEST_CHECK(ch_destroy(&g));
}

/* 7.1, REQ-LEVEL-006: a LEVEL drops the classes of the level before; their numbers and names are free again. */
static void level_resets_classes(void)
{
	kpnp_fielddef f = field("Count");
	kpnp_field_info info;

	connected();
	TEST_CHECK(ch_send_level(&g, 1u, "main", "m1", "Level") == KPNP_OK);
	TEST_CHECK(ch_send_class(&g, 1u, KPNP_KIND_PLAYER, "kp.player", &f, 1u) == KPNP_OK);
	memset(&info, 0, sizeof info);
	info.size = (uint32_t)sizeof info;
	TEST_CHECK(kpnp_client_class_field(g.c, kpnp_class_id_of(1u), 0u, &info) == KPNP_OK);
	TEST_CHECK(name_is(&info.name, "Count") && info.bound == 0u); /* no binding */
	TEST_CHECK(ch_send_level(&g, 2u, "main", "m2", "Level") == KPNP_OK);
	TEST_CHECK(kpnp_client_class_field(g.c, kpnp_class_id_of(1u), 0u, &info) == KPNP_E_STATE);
	TEST_CHECK(ch_send_class(&g, 1u, KPNP_KIND_PLAYER, "kp.player", NULL, 0u) == KPNP_OK);
	TEST_CHECK(kpnp_client_class_field(g.c, kpnp_class_id_of(1u), 0u, &info) == KPNP_EMPTY); /* no field now */
	TEST_CHECK(next_is(KPNP_CEV_LEVEL) && next_is(KPNP_CEV_CLASS) && g.ev.u.cls.field_count == 1u);
	TEST_CHECK(next_is(KPNP_CEV_LEVEL) && g.ev.u.level.serial.v == 2u);
	TEST_CHECK(next_is(KPNP_CEV_CLASS) && g.ev.u.cls.id.v == 1u && g.ev.u.cls.field_count == 0u);
	TEST_CHECK(ch_destroy(&g));
}

/* 7.1, REQ-LEVEL-007: the first serial is 1: a first LEVEL of serial 2 closes the connection. */
static void level_serial_skip_proto(void)
{
	size_t before = 0u;

	connected();
	TEST_CHECK(ch_send_level(&g, 2u, "main", "m1", "Level") == KPNP_E_PROTOCOL);
	TEST_CHECK(closed_with(KPNP_CAUSE_PROTOCOL, &before) && before == 0u);
	TEST_CHECK(ch_destroy(&g));
}

/* 7.1, REQ-LEVEL-014: every LEVEL has the game directory of the first. */
static void level_gamedir_proto(void)
{
	size_t before = 0u;

	connected();
	TEST_CHECK(ch_send_level(&g, 1u, "main", "m1", "Level") == KPNP_OK);
	TEST_CHECK(ch_send_level(&g, 2u, "other", "m1", "Level") == KPNP_E_PROTOCOL);
	TEST_CHECK(closed_with(KPNP_CAUSE_PROTOCOL, &before) && before == 1u); /* the first LEVEL */
	TEST_CHECK(ch_destroy(&g));
}

/* ---- CLASS ---- */

/* 7.2: kpnp_client_class_field lists a class's fields as declared, and which of them the binding holds; past the
   last field KPNP_EMPTY; a class not declared, or no level, KPNP_E_STATE; once the attempt is over KPNP_E_CLOSED,
   but not while the CLOSED event waits. */
static void class_field_bound_empty_state(void)
{
	kpnp_fielddef fd[2];
	kpnp_field_bind f = member("Count", false);
	kpnp_field_info info;

	fd[0] = field("Count");
	fd[1] = field("Other");
	fd[1].flags = KPNP_FIELD_EXACT;
	memset(&info, 0, sizeof info);
	info.size = (uint32_t)sizeof info;
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_CHECK(kpnp_client_class_field(g.c, kpnp_class_id_of(1u), 0u, &info) == KPNP_E_STATE); /* no level */
	TEST_ASSERT(bind_one(binding(KPNP_KIND_PLAYER, "kp.player", &f, 1u, 4u)) == KPNP_OK);
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
	TEST_CHECK(ch_send_level(&g, 1u, "main", "m1", "Level") == KPNP_OK);
	TEST_CHECK(ch_send_class(&g, 1u, KPNP_KIND_PLAYER, "kp.player", fd, 2u) == KPNP_OK);
	TEST_CHECK(next_is(KPNP_CEV_LEVEL) && next_is(KPNP_CEV_CLASS));
	TEST_CHECK(g.ev.u.cls.id.v == 1u && g.ev.u.cls.kind == KPNP_KIND_PLAYER && g.ev.u.cls.field_count == 2u);
	TEST_CHECK(g.ev.u.cls.bound == 1u && name_is(&g.ev.u.cls.name, "kp.player"));
	TEST_CHECK(kpnp_client_class_field(g.c, kpnp_class_id_of(1u), 0u, &info) == KPNP_OK);
	TEST_CHECK(info.size == (uint32_t)sizeof info && info.bound == 1u && info.form == 0u);
	TEST_CHECK(name_is(&info.name, "Count"));
	TEST_CHECK(kpnp_client_class_field(g.c, kpnp_class_id_of(1u), 1u, &info) == KPNP_OK);
	TEST_CHECK(info.bound == 0u && info.flags == KPNP_FIELD_EXACT && name_is(&info.name, "Other")); /* no member */
	TEST_CHECK(kpnp_client_class_field(g.c, kpnp_class_id_of(1u), 2u, &info) == KPNP_EMPTY);
	TEST_CHECK(kpnp_client_class_field(g.c, kpnp_class_id_of(7u), 0u, &info) == KPNP_E_STATE);
	TEST_CHECK(kpnp_client_close(g.c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "") == KPNP_OK);
	ch_at(&g, CH_S5);
	(void)ch_poll_all(&g); /* the CLOSED event is queued */
	TEST_CHECK(kpnp_client_class_field(g.c, kpnp_class_id_of(1u), 0u, &info) == KPNP_OK);
	TEST_CHECK(next_is(KPNP_CEV_CLOSED));
	TEST_CHECK(kpnp_client_class_field(g.c, kpnp_class_id_of(1u), 0u, &info) == KPNP_E_CLOSED);
	TEST_CHECK(ch_destroy(&g));
}

/* A TABLEDEF of table id with entries entries, values of up to 16 bytes, from the played server. */
static kpnp_result send_table(uint32_t id, uint64_t entries)
{
	uint8_t body[64];
	size_t len = 0u;
	kpnp_tabledef t;

	memset(&t, 0, sizeof t);
	t.size = (uint32_t)sizeof t;
	t.id = kpnp_table_id_of(id);
	t.entries = entries;
	t.length = 16u;
	t.name.len = 9u;
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length beside it, no zero needed */
	memcpy(t.name.text, "my.models", 9u);
	TEST_ASSERT(kpnp_tabledef_write(&t, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
	return ch_send(&g, KPNP_MSG_TABLEDEF, body, len);
}

/* kpnp/kpnp.h, Classes and Narrow members; 7.3, 7.5, REQ-FORM-005: the client keeps the tables of a level, so a
   CLASSDEF with an index field into a table declared before it is held, bound to a member its entries fit; one
   whose table's entries - 1 does not fit the member (300 entries, a U8) is declared unbound, the connection kept;
   one into a table the level has not declared closes the connection as a protocol error, KPNP_DIAG_CLASS_BAD. */
static void class_index_field_held(void)
{
	kpnp_fielddef fd = field("Model");
	kpnp_field_bind f[2];
	kpnp_class_bind b[2];
	size_t before = 0u;

	f[0] = member("Model", false);
	f[1] = member("Model", false);
	f[1].ctype = KPNP_CT_U8;
	b[0] = binding(KPNP_KIND_PLAYER, "kp.player", &f[0], 1u, 4u);
	b[1] = binding(KPNP_KIND_ENTITY, NULL, &f[1], 1u, 4u);
	fd.enc = 4u; /* an index into table 1 */
	fd.param = 1u;
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(kpnp_client_bind(g.c, b, 2u) == KPNP_OK);
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
	TEST_CHECK(ch_send_level(&g, 1u, "main", "m1", "Level") == KPNP_OK);
	TEST_CHECK(send_table(1u, 4u) == KPNP_OK);
	TEST_CHECK(ch_send_class(&g, 1u, KPNP_KIND_PLAYER, "kp.player", &fd, 1u) == KPNP_OK);
	TEST_CHECK(next_is(KPNP_CEV_LEVEL) && next_is(KPNP_CEV_TABLE));
	TEST_CHECK(g.ev.u.table.id.v == 1u && g.ev.u.table.entries == 4u);
	TEST_CHECK(next_is(KPNP_CEV_CLASS) && g.ev.u.cls.bound == 1u);
	TEST_CHECK(send_table(2u, 300u) == KPNP_OK);
	fd.param = 2u; /* 299 does not fit a U8 */
	TEST_CHECK(ch_send_class(&g, 2u, KPNP_KIND_ENTITY, "my.wide", &fd, 1u) == KPNP_OK);
	TEST_CHECK(next_is(KPNP_CEV_TABLE) && next_is(KPNP_CEV_CLASS) && g.ev.u.cls.bound == 0u);
	TEST_CHECK(!kpnp_endpump_closing(&g.c->conn));
	fd.param = 9u; /* table 9 is not declared */
	TEST_CHECK(ch_send_class(&g, 3u, KPNP_KIND_ENTITY, "my.thing", &fd, 1u) == KPNP_E_PROTOCOL);
	TEST_CHECK(closed_with(KPNP_CAUSE_PROTOCOL, &before));
	TEST_CHECK(g.c->sum.sum.close_diag == KPNP_DIAG_CLASS_BAD);
	TEST_CHECK(ch_destroy(&g));
}

/* kpnp/kpnp.h, Cannot hold, on a client: a class its binding cannot hold (a form 0 field in a BYTES member) is
   declared unbound; the datagram is not refused and the connection stays. */
static void bind_cannot_hold_class_bound0(void)
{
	kpnp_fielddef fd = field("Count");
	kpnp_field_bind f = member("Count", true);
	kpnp_field_info info;

	memset(&info, 0, sizeof info);
	info.size = (uint32_t)sizeof info;
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(bind_one(binding(KPNP_KIND_PLAYER, NULL, &f, 1u, 12u)) == KPNP_OK);
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
	TEST_CHECK(ch_send_level(&g, 1u, "main", "m1", "Level") == KPNP_OK);
	TEST_CHECK(ch_send_class(&g, 1u, KPNP_KIND_PLAYER, "kp.player", &fd, 1u) == KPNP_OK);
	TEST_CHECK(next_is(KPNP_CEV_LEVEL) && next_is(KPNP_CEV_CLASS) && g.ev.u.cls.bound == 0u);
	TEST_CHECK(kpnp_client_class_field(g.c, kpnp_class_id_of(1u), 0u, &info) == KPNP_OK && info.bound == 0u);
	TEST_CHECK(ch_send_class(&g, 2u, KPNP_KIND_INPUT, "kp.input", NULL, 0u) == KPNP_OK);
	TEST_CHECK(ch_send_ready(&g, 1u) == KPNP_OK);
	TEST_CHECK(next_is(KPNP_CEV_CLASS) && next_is(KPNP_CEV_READY));
	TEST_CHECK(g.c->state == KPNP_CLI_KPNP && !kpnp_endpump_closing(&g.c->conn));
	TEST_CHECK(ch_destroy(&g));
}

/* ---- READY and ENTER ---- */

/* 7.2, REQ-CLASS-018: READY of the current level without a class of kind 2, or without the one of kind 4, closes
   the connection; no READY event is given. */
static void ready_without_kind2_kind4_proto(void)
{
	size_t before = 0u;

	connected();
	TEST_CHECK(ch_send_level(&g, 1u, "main", "m1", "Level") == KPNP_OK);
	TEST_CHECK(ch_send_class(&g, 1u, KPNP_KIND_PLAYER, "kp.player", NULL, 0u) == KPNP_OK);
	TEST_CHECK(ch_send_ready(&g, 1u) == KPNP_E_PROTOCOL);
	TEST_CHECK(closed_with(KPNP_CAUSE_PROTOCOL, &before) && before == 2u); /* LEVEL and CLASS */
	TEST_CHECK(ch_destroy(&g));
	connected();
	TEST_CHECK(ch_send_level(&g, 1u, "main", "m1", "Level") == KPNP_OK);
	TEST_CHECK(ch_send_class(&g, 2u, KPNP_KIND_INPUT, "kp.input", NULL, 0u) == KPNP_OK);
	TEST_CHECK(ch_send_ready(&g, 1u) == KPNP_E_PROTOCOL);
	TEST_CHECK(closed_with(KPNP_CAUSE_PROTOCOL, &before) && before == 2u);
	TEST_CHECK(ch_destroy(&g));
}

/* 11.1: READY of another serial is ignored, and so is the current one a second time. */
static void ready_other_serial_ignored(void)
{
	connected();
	TEST_CHECK(ch_send_level(&g, 1u, "main", "m1", "Level") == KPNP_OK);
	TEST_CHECK(ch_send_class(&g, 1u, KPNP_KIND_PLAYER, "kp.player", NULL, 0u) == KPNP_OK);
	TEST_CHECK(ch_send_class(&g, 2u, KPNP_KIND_INPUT, "kp.input", NULL, 0u) == KPNP_OK);
	TEST_CHECK(ch_send_ready(&g, 2u) == KPNP_OK);
	TEST_CHECK(ch_drain(&g, KPNP_CEV_READY) == 0u);
	TEST_CHECK(ch_send_ready(&g, 1u) == KPNP_OK);
	TEST_CHECK(ch_send_ready(&g, 1u) == KPNP_OK);
	TEST_CHECK(next_is(KPNP_CEV_READY) && g.ev.u.ready.serial.v == 1u);
	TEST_CHECK(ch_next(&g) == KPNP_EMPTY);
	TEST_CHECK(g.c->state == KPNP_CLI_KPNP && !kpnp_endpump_closing(&g.c->conn));
	TEST_CHECK(ch_destroy(&g));
}

/* REQ-SIGNON-005: READY before any LEVEL, of serial 0 or 1, is ignored. */
static void ready0_before_level_ignored(void)
{
	connected();
	TEST_CHECK(ch_send_ready(&g, 0u) == KPNP_OK);
	TEST_CHECK(ch_send_ready(&g, 1u) == KPNP_OK);
	TEST_CHECK(ch_next(&g) == KPNP_EMPTY);
	TEST_CHECK(ch_signon(&g, 1u) == KPNP_OK); /* the level that follows signs on as any */
	TEST_CHECK(ch_drain(&g, KPNP_CEV_READY) == 1u);
	TEST_CHECK(ch_destroy(&g));
}

/* 11.1, REQ-SIGNON-003: ENTER only once READY of the level has been read, only with its serial, and once. */
static void enter_before_ready_state(void)
{
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_CHECK(kpnp_client_enter(g.c, kpnp_level_serial_of(1u)) == KPNP_E_STATE); /* no connection */
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
	TEST_CHECK(ch_send_level(&g, 1u, "main", "m1", "Level") == KPNP_OK);
	TEST_CHECK(ch_send_class(&g, 1u, KPNP_KIND_PLAYER, "kp.player", NULL, 0u) == KPNP_OK);
	TEST_CHECK(ch_send_class(&g, 2u, KPNP_KIND_INPUT, "kp.input", NULL, 0u) == KPNP_OK);
	TEST_CHECK(kpnp_client_enter(g.c, kpnp_level_serial_of(1u)) == KPNP_E_STATE); /* before READY */
	TEST_CHECK(ch_send_ready(&g, 1u) == KPNP_OK);
	TEST_CHECK(kpnp_client_enter(g.c, kpnp_level_serial_of(2u)) == KPNP_E_STATE); /* another level */
	TEST_CHECK(kpnp_client_enter(g.c, kpnp_level_serial_of(0u)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_client_enter(g.c, kpnp_level_serial_of(1u)) == KPNP_OK);
	TEST_CHECK(kpnp_client_enter(g.c, kpnp_level_serial_of(1u)) == KPNP_E_STATE); /* sent */
	TEST_CHECK(ch_destroy(&g));
	connected();
	TEST_CHECK(ch_signon(&g, 1u) == KPNP_OK);
	TEST_CHECK(ch_send_level(&g, 2u, "main", "m2", "Level") == KPNP_OK);
	TEST_CHECK(kpnp_client_enter(g.c, kpnp_level_serial_of(1u)) == KPNP_E_STATE); /* the level before */
	TEST_CHECK(ch_destroy(&g));
}

/* Userinfo messages, each as long as fits, until not even an empty one fits stream 0. */
static void fill_stream0(void)
{
	char text[KPNP_USERINFO_MAX + 1u];
	size_t len = KPNP_USERINFO_MAX;
	size_t k;

	for (k = 0u; k < 4096u; k++) {
		if (kpnp_client_userinfo(g.c, filled(text, len, 'u')) == KPNP_OK) {
			continue;
		}
		if (len == 0u) {
			return;
		}
		len /= 2u;
	}
}

/* 11.1: with stream 0 full, ENTER of a level not ready, or of another level, is KPNP_E_STATE, not KPNP_E_BUFFER;
   only the right ENTER waits for room. */
static void enter_stream0_full_state_first(void)
{
	size_t fixed;

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	fixed = g.c->conn_budget - g.c->s0_queue;
	TEST_CHECK(ch_destroy(&g));
	ch_config(&g);
	g.cfg.conn_arena_budget = fixed + 8192u;
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
	TEST_CHECK(ch_send_level(&g, 1u, "main", "m1", "Level") == KPNP_OK);
	TEST_CHECK(ch_send_class(&g, 1u, KPNP_KIND_PLAYER, "kp.player", NULL, 0u) == KPNP_OK);
	TEST_CHECK(ch_send_class(&g, 2u, KPNP_KIND_INPUT, "kp.input", NULL, 0u) == KPNP_OK);
	fill_stream0();
	TEST_CHECK(kpnp_delivery_stream_room(g.c->conn.d, kpnp_stream_id_of(0u)) < 3u); /* below an ENTER */
	TEST_CHECK(kpnp_client_enter(g.c, kpnp_level_serial_of(1u)) == KPNP_E_STATE); /* before READY */
	TEST_CHECK(ch_send_ready(&g, 1u) == KPNP_OK);
	TEST_CHECK(kpnp_client_enter(g.c, kpnp_level_serial_of(2u)) == KPNP_E_STATE);
	TEST_CHECK(kpnp_client_enter(g.c, kpnp_level_serial_of(1u)) == KPNP_E_BUFFER);
	TEST_CHECK(g.c->state == KPNP_CLI_KPNP && !kpnp_endpump_closing(&g.c->conn));
	TEST_CHECK(ch_destroy(&g));
}

/* ---- memory ---- */

/* kpnp/kpnp.h, kpnp_client_datagram: a class the allocator cannot hold closes the connection with reason 1, cause
   KPNP_CAUSE_FAULT, and the datagram that carried it returns KPNP_E_NOMEM. */
static void datagram_level_nomem_closes(void)
{
	kpnp_fielddef f = field("Count");
	size_t before = 0u;

	connected();
	TEST_CHECK(ch_send_level(&g, 1u, "main", "m1", "Level") == KPNP_OK);
	kpnp_test_alloc_fail_next(ch_alloc()); /* the level arena's first chunk */
	TEST_CHECK(ch_send_class(&g, 1u, KPNP_KIND_PLAYER, "kp.player", &f, 1u) == KPNP_E_NOMEM);
	TEST_CHECK(kpnp_endpump_closing(&g.c->conn));
	TEST_CHECK(ch_send_class(&g, 2u, KPNP_KIND_INPUT, "kp.input", NULL, 0u) == KPNP_DISCARDED); /* closing */
	TEST_CHECK(closed_with(KPNP_CAUSE_FAULT, &before) && before == 1u); /* the LEVEL */
	TEST_CHECK(span_is(g.ev.u.closed.text, "client fault") && g.ev.u.closed.by_peer == 0u);
	TEST_CHECK(ch_destroy(&g));
}

#define FIELDS_EACH 40u

/* kpnp/kpnp.h, kpnp_client_datagram: a class that level_arena_budget cannot hold (classes of FIELDS_EACH fields
   one after another in a budget at the floor: the tables, the manifest and the snapshot pool's room) is the same
   outcome as the allocator's refusal. */
static void level_budget_nomem_closes(void)
{
	static kpnp_fielddef fd[FIELDS_EACH];
	char name[16];
	size_t before = 0u;
	kpnp_result r = KPNP_OK;
	size_t i;

	for (i = 0u; i < FIELDS_EACH; i++) {
		name[0] = (char)('A' + i / 100u);
		name[1] = (char)('0' + i / 10u % 10u);
		name[2] = (char)('0' + i % 10u);
		name[3] = '\0';
		fd[i] = field(name);
	}
	ch_config(&g);
	g.lim.max_table_bytes = 256u;
	g.lim.max_manifest = 256u;
	g.cfg.level_arena_budget = 512u + kpnp_endpump_arena_room(&g.lim, KPNP_ROOM_CLIENT);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
	TEST_CHECK(ch_send_level(&g, 1u, "main", "m1", "Level") == KPNP_OK);
	for (i = 0u; i < 200u && r != KPNP_E_NOMEM; i++) { /* classes of 40 fields, until one is refused */
		(void)snprintf(name, sizeof name, "TST_c%u", (unsigned)i);
		r = ch_send_class(&g, (uint32_t)i + 1u, KPNP_KIND_ENTITY, name, fd,
		                  FIELDS_EACH);
	}
	TEST_CHECK_(r == KPNP_E_NOMEM, "r %d after %u", (int)r, (unsigned)i);
	TEST_CHECK(closed_with(KPNP_CAUSE_FAULT, &before) && before == i); /* the LEVEL, and the classes held before the one refused */
	TEST_CHECK(ch_destroy(&g));
}

/* kpnp/kpnp.h, kpnp_client_datagram: a class the allocator cannot hold, found while the caller takes events (it
   waited behind a full ring), is reported by the CLOSED event only; the datagram that carried it returned OK. */
static void backlog_nomem_closed_event_only(void)
{
	kpnp_fielddef f = field("Count");
	uint8_t framed[2048];
	uint8_t body[512];
	size_t before = 0u;
	size_t at = 0u;
	size_t n;
	size_t i;

	connected();
	for (i = 0u; i < 40u; i++) { /* more PARAM events than the ring takes in one go */
		n = param_body(30000u + i, body);
		at += kpnp_dg_frame(framed + at, KPNP_MSG_PARAM, body, n);
	}
	n = level_body(1u, "m1", "Level", "a", body);
	at += kpnp_dg_frame(framed + at, KPNP_MSG_LEVEL, body, n);
	n = class_body(1u, KPNP_KIND_PLAYER, "kp.player", &f, 1u, body);
	at += kpnp_dg_frame(framed + at, KPNP_MSG_CLASSDEF, body, n);
	kpnp_test_alloc_fail_next(ch_alloc()); /* armed for the class, which waits */
	TEST_CHECK(ch_dgram(&g, stream_dg(framed, at)) == KPNP_OK);
	TEST_CHECK(g.c->conn.backlog && !kpnp_endpump_closing(&g.c->conn));
	TEST_CHECK(ch_drain(&g, 0u) == 41u); /* the PARAMs and the LEVEL */
	TEST_CHECK(kpnp_endpump_closing(&g.c->conn));
	TEST_CHECK(closed_with(KPNP_CAUSE_FAULT, &before) && before == 0u);
	TEST_CHECK(ch_destroy(&g));
}

TEST_LIST = {
	{"bind_after_word_state", bind_after_word_state},
	{"bind_repeat_invalid", bind_repeat_invalid},
	{"bind_atomic", bind_atomic},
	{"bind_named_before_any_name", bind_named_before_any_name},
	{"level_text_copied_across_two_levels", level_text_copied_across_two_levels},
	{"level_longest_texts", level_longest_texts},
	{"level_two_in_one_datagram", level_two_in_one_datagram},
	{"level_resets_classes", level_resets_classes},
	{"level_serial_skip_proto", level_serial_skip_proto},
	{"level_gamedir_proto", level_gamedir_proto},
	{"class_field_bound_empty_state", class_field_bound_empty_state},
	{"class_index_field_held", class_index_field_held},
	{"bind_cannot_hold_class_bound0", bind_cannot_hold_class_bound0},
	{"ready_without_kind2_kind4_proto", ready_without_kind2_kind4_proto},
	{"ready_other_serial_ignored", ready_other_serial_ignored},
	{"ready0_before_level_ignored", ready0_before_level_ignored},
	{"enter_before_ready_state", enter_before_ready_state},
	{"enter_stream0_full_state_first", enter_stream0_full_state_first},
	{"datagram_level_nomem_closes", datagram_level_nomem_closes},
	{"level_budget_nomem_closes", level_budget_nomem_closes},
	{"backlog_nomem_closed_event_only", backlog_nomem_closed_event_only},
	{NULL, NULL}
};
