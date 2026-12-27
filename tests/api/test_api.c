/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.api: the public headers kpnp/kpnp.h, kpnp/ports.h and kpnp/codec.h, against the stubs: the layout
   of every public struct (layout_asserts.h, written by tools/gen_layout_asserts.py), the argument checks (NULL,
   range, size members, pads, arrays of versioned structs, the structs a struct points to) and the event kinds. Every
   function of the later stages whose arguments pass its checks answers API_PASSED (api_test.h); the server's built
   calls give their real result on a real server with no connection (api_real_server), with or without the
   fixture's level begun (real_level), and its create the allocator's failure (the fixture's allocator gives
   nothing). A line that reaches a call of the replication areas with arguments that pass its checks runs on a real
   object and wants that object's real result: KPNP_E_CLOSED from a server for a connection it does not have,
   KPNP_E_STATE for a declaration before a level is begun and from a client that is not connected or holds no
   snapshot, KPNP_OK for tables the fixture's level takes. The demo calls are unit.api_rec's and
   unit.api_demo's, but for kpnp_client_demo_stats before a start and kpnp_demo_player_peek_time on a new player. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "api_test.h"
#include "kpnp_test_count.h"
#include "kpnp/codec.h"
#include "kpnp/kpnp.h"
#include "kpnp/registry.h"
#include "kpnp_malloc_alloc.h"
#include "layout_asserts.h"

#define INVALID(call) EXPECT(call, KPNP_E_INVALID)

/* A connect request as it arrives: the four bytes of all ones, the line, the connect word. */
static const char connect_request[] = "\xff\xff\xff\xff" "connect 32 1234 5678 \"\\name\\x\" kpnp=1\n";

/* ---- fixture: one valid object of every kind, with its size member set ---- */

typedef struct fixture {
	kpnp_limits slim, clim;
	kpnp_allocator alloc;
	kpnp_random rnd;
	kpnp_server_config scfg;
	kpnp_client_config ccfg;
	kpnp_ext_offer ext[2];
	kpnp_proto_ver ver;
	kpnp_addr addr;
	kpnp_connect_req req;
	kpnp_connect_ans ans;
	kpnp_field_bind fbind[2];
	kpnp_field_desc fdesc[2];
	kpnp_class_desc cdesc[2];
	kpnp_class_bind cbind[2];
	kpnp_table_desc tdesc[2];
	kpnp_level_desc level;
	kpnp_class_id cls_of[1];
	uint8_t row[16];
	kpnp_rows rows;
	kpnp_entity visible[1];
	kpnp_view view;
	kpnp_event_out evout;
	kpnp_cevent_out ceout;
	kpnp_game_bytes gb;
	kpnp_param_change param;
	kpnp_field_info finfo;
	kpnp_conn_stats stats;
	kpnp_outgoing outgoing;
	kpnp_addr to;
	kpnp_server_event sev;
	kpnp_client_event cev;
	kpnp_word word;
	kpnp_answer_in ain;
	kpnp_answer_out aout;
	kpnp_entity ents[1];
	kpnp_rows_out rout;
	uint8_t bytes[8];
	kpnp_header header;
	kpnp_msg_view msg;
	kpnp_frame_iter fit;
	kpnp_stuffed_iter sit;
	kpnp_stuffed_cmd scmd;
	kpnp_gamedata_item item;
	kpnp_split_iter split;
} fixture;

static fixture *fx;

static void *alloc_nothing(void *ctx, size_t bytes, size_t align)
{
	(void)ctx;
	(void)bytes;
	(void)align;
	return NULL;
}

static void release_nothing(void *ctx, void *p, size_t bytes)
{
	(void)ctx;
	(void)p;
	(void)bytes;
}

static kpnp_result fill_nothing(void *ctx, kpnp_mspan out)
{
	(void)ctx;
	(void)out;
	return KPNP_OK;
}

/* 4.5: the defaults of the table, which lie in the ranges; a server states the members both sides send and its
   own caps. */
static void init_limits(fixture *v)
{
	kpnp_limits *c = &v->clim;

	c->size = SZ(*c);
	c->mtu = 1200u;
	c->rate = kpnp_rate_of(25000u);
	c->window = 65536u;
	c->max_message = 65536u;
	c->max_table_bytes = 4194304u;
	c->max_manifest = 1048576u;
	c->max_entities = 2048u;
	c->max_classes = 256u;
	c->max_tables = 64u;
	c->max_table_entries = 65536u;
	c->ack_delay = kpnp_dur_of_ms(25u);
	c->history = 32u;
	c->max_parts = 32u;
	v->slim = *c;
	v->slim.max_entities = v->slim.max_classes = v->slim.max_tables = v->slim.max_table_entries = 0u;
	v->slim.history = v->slim.max_parts = 0u;
}

static void init_ports(fixture *v)
{
	v->alloc.size = SZ(v->alloc);
	v->alloc.allocate = alloc_nothing;
	v->alloc.release = release_nothing;
	v->rnd.size = SZ(v->rnd);
	v->rnd.fill = fill_nothing;
}

static void init_configs(fixture *v)
{
	/* the floor of kpnp/kpnp.h holds, beside the tables and the manifest, a server's table values and a client's
	   snapshot pool: the default for the server, whose room for values is large, and 64 KiB for the client */
	size_t sbudget = 0u;
	size_t budget = (size_t)(v->clim.max_table_bytes + v->clim.max_manifest) + 65536u;

	v->ext[0].size = v->ext[1].size = SZ(v->ext[0]);
	v->ext[0].name = "KP_DRAFT_TEST_1";
	v->ext[1].name = "KP_DRAFT_TEST_2";
	v->ext[1].needs_block = 1u;
	v->scfg.size = SZ(v->scfg);
	v->scfg.limits = &v->slim;
	v->scfg.alloc = &v->alloc;
	v->scfg.random = &v->rnd;
	v->scfg.ext = v->ext;
	v->scfg.ext_count = 2u;
	v->scfg.max_connections = 8u;
	v->scfg.level_arena_budget = sbudget;
	v->scfg.software = "test 1.0";
	v->ccfg.size = SZ(v->ccfg);
	v->ccfg.limits = &v->clim;
	v->ccfg.alloc = &v->alloc;
	v->ccfg.random = &v->rnd;
	v->ccfg.level_arena_budget = budget;
	v->ccfg.ext = v->ext;
	v->ccfg.ext_count = 2u;
	v->ver = kpnp_proto_ver_of(1u);
	v->ccfg.versions = &v->ver;
	v->ccfg.version_count = 1u;
}

static void init_connect(fixture *v)
{
	v->addr.size = SZ(v->addr);
	v->addr.family = KPNP_AF_IPV4;
	v->addr.ip[0] = 127u;
	v->addr.ip[3] = 1u;
	v->req.size = SZ(v->req);
	v->req.request = kpnp_span_of(connect_request, sizeof connect_request - 1u);
	v->req.from = &v->addr;
	v->ans.size = SZ(v->ans);
	v->word.size = SZ(v->word);
	v->ain.size = SZ(v->ain);
	v->ain.kind = KPNP_AIN_PRINT;
	v->ain.line = "client_connect";
	v->aout.size = SZ(v->aout);
}

static void init_classes(fixture *v)
{
	size_t i;

	for (i = 0u; i < 2u; i++) {
		v->fbind[i].size = SZ(v->fbind[i]);
		v->fbind[i].ctype = KPNP_CT_U32;
		v->fbind[i].name = i == 0u ? "health" : "armor";
		v->fbind[i].count = 1u;
		v->fbind[i].offset = i * sizeof(uint32_t); /* the two members side by side, apart */
		v->fdesc[i].size = SZ(v->fdesc[i]);
		v->fdesc[i].bind = &v->fbind[i];
		v->cdesc[i].size = SZ(v->cdesc[i]);
		v->cdesc[i].name = i == 0u ? "kp.player" : "kp.usercmd";
		v->cdesc[i].id = kpnp_class_id_of((uint32_t)(i + 1u));
		v->cdesc[i].kind = i == 0u ? KPNP_KIND_PLAYER : KPNP_KIND_INPUT;
		v->cdesc[i].row_size = sizeof v->row;
		v->cdesc[i].fields = v->fdesc;
		v->cdesc[i].field_count = 2u;
		v->cbind[i].size = SZ(v->cbind[i]);
		v->cbind[i].kind = i == 0u ? KPNP_KIND_PLAYER : KPNP_KIND_INPUT;
		v->cbind[i].row_size = sizeof v->row;
		v->cbind[i].fields = v->fbind;
		v->cbind[i].field_count = 2u;
		v->tdesc[i].size = SZ(v->tdesc[i]);
		v->tdesc[i].id = kpnp_table_id_of((uint32_t)(i + 1u));
		v->tdesc[i].name = i == 0u ? "kp.models" : "kp.sounds";
	}
}

static void init_world(fixture *v)
{
	v->level.size = SZ(v->level);
	v->level.flags = KPNP_LEVEL_DEMO | KPNP_LEVEL_OPEN;
	v->level.tick_len = kpnp_dur_of(100000u);
	v->level.game = "main";
	v->level.map = "test";
	v->level.title = "Test";
	v->level.movement = "kp.pmove";
	v->cls_of[0] = kpnp_class_id_of(1u);
	v->rows.size = SZ(v->rows);
	v->rows.count = 1u;
	v->rows.base = v->row;
	v->rows.stride = sizeof v->row;
	v->rows.class_of = v->cls_of;
	v->visible[0] = kpnp_entity_of(1u);
	v->view.size = SZ(v->view);
	v->view.player_class = kpnp_class_id_of(1u);
	v->view.player_row = v->row;
	v->view.visible = v->visible;
	v->view.visible_count = 1u;
	v->evout.size = SZ(v->evout);
	v->evout.cls = kpnp_class_id_of(3u);
	v->evout.tick = kpnp_tick_of(7u);
	v->evout.row = v->row;
	v->ceout.size = SZ(v->ceout);
	v->ceout.cls = kpnp_class_id_of(5u);
	v->ceout.row = v->row;
	v->gb.size = SZ(v->gb);
	v->gb.kind = KPNP_GB_LEGACY;
	v->gb.unit = kpnp_span_of(v->bytes, 2u);
	v->param.size = SZ(v->param);
	v->param.has_rate = 1u;
	v->param.rate = kpnp_rate_of(25000u);
}

static void init_outputs(fixture *v)
{
	v->finfo.size = SZ(v->finfo);
	v->stats.size = SZ(v->stats);
	v->outgoing.size = SZ(v->outgoing);
	v->outgoing.buf = kpnp_mspan_of(v->bytes, sizeof v->bytes);
	v->to.size = SZ(v->to);
	v->sev.size = SZ(v->sev);
	v->cev.size = SZ(v->cev);
	v->rout.size = SZ(v->rout);
	v->rout.entities = v->ents;
	v->rout.class_of = v->cls_of;
	v->rout.rows = v->row;
	v->rout.row_stride = sizeof v->row;
	v->rout.capacity = 1u;
	v->header.size = SZ(v->header);
	v->header.flags = KPNP_HEADER_ACK;
	v->header.ack_bits = 1u;
	v->header.ack_delay_ms = 25u;
	v->msg.size = SZ(v->msg);
	v->fit.size = SZ(v->fit);
	v->sit.size = SZ(v->sit);
	v->scmd.size = SZ(v->scmd);
	v->item.size = SZ(v->item);
	v->item.kind = KPNP_GD_SHORT;
	v->item.num = -2;
	v->split.size = SZ(v->split);
}

static void init_all(fixture *v)
{
	memset(v, 0, sizeof *v);
	init_limits(v);
	init_ports(v);
	init_configs(v);
	init_connect(v);
	init_classes(v);
	init_world(v);
	init_outputs(v);
}

static fixture *fresh(void)
{
	static fixture storage;

	fx = &storage;
	init_all(fx);
	return fx;
}

static kpnp_span good_bytes(const fixture *v)
{
	return kpnp_span_of(v->bytes, 2u);
}

static kpnp_span null_bytes(void)
{
	return kpnp_span_of(NULL, 1u);
}

static const kpnp_conn_id C1 = {1u};
static const kpnp_conn_id C0 = {0u};
static const kpnp_time_us T0 = {0u};
static const kpnp_class_id K1 = {1u};

/* The real server with the fixture's level begun: a connect request is answered, classes are declared. */
static kpnp_server *real_level(const fixture *v)
{
	kpnp_server *s = api_real_server();

	TEST_ASSERT(s != NULL && kpnp_server_level_begin(s, &v->level) == KPNP_OK);
	return s;
}

/* ---- layout_asserts ---- */

/* The proof is the _Static_asserts of layout_asserts.h, made where this file compiles: on every preset, so on
   32-bit and 64-bit targets. A test checks that the file is what the script writes from today's headers. */

/* A new event kind may grow the union of an event struct (kpnp/kpnp.h, "API v1"), but as a visible act: the sizes
   of API v1's event structs on each pointer width, changed only with the revision that adds such a kind. The
   members kpnp_server_event gained after u (KPNP_API_REVISION 2) leave its first size, and u, as they were: u may
   no longer grow, since members follow it. */
#if UINTPTR_MAX == UINT64_MAX
_Static_assert(offsetof(kpnp_server_event, acked) == 64u, "kpnp_server_event: the size of API v1 on a 64-bit target");
_Static_assert(sizeof(kpnp_server_event) == 88u, "kpnp_server_event: the size of KPNP_API_REVISION 2, 64-bit");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_server_event, u) == 48u, "kpnp_server_event: u on a 64-bit target");
_Static_assert(sizeof(kpnp_client_event) == 224u, "kpnp_client_event: the size of API v1 on a 64-bit target");
_Static_assert(sizeof(kpnp_ext_msg_out) == 40u, "kpnp_ext_msg_out: 64-bit");
_Static_assert(sizeof(kpnp_rows) == 48u && offsetof(kpnp_rows, afresh) == 40u, "kpnp_rows: 64-bit, and its first size");
_Static_assert(sizeof(kpnp_demo_player_config) == 56u && offsetof(kpnp_demo_player_config, ext) == 40u,
	"kpnp_demo_player_config: 64-bit, and its first size");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_server_event, u.ext_message) == 32u &&
	KPNP_LAYOUT_SIZE(kpnp_client_event, u.ext_message) == 32u, "the EXT_MESSAGE member: 64-bit");
#else
_Static_assert(offsetof(kpnp_server_event, acked) == 48u, "kpnp_server_event: the size of API v1 on a 32-bit target");
_Static_assert(sizeof(kpnp_server_event) == 72u, "kpnp_server_event: the size of KPNP_API_REVISION 2, 32-bit");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_server_event, u) == 32u, "kpnp_server_event: u on a 32-bit target");
_Static_assert(sizeof(kpnp_client_event) == 208u, "kpnp_client_event: the size of API v1 on a 32-bit target");
_Static_assert(sizeof(kpnp_ext_msg_out) == 28u, "kpnp_ext_msg_out: 32-bit");
_Static_assert(sizeof(kpnp_rows) == 28u && offsetof(kpnp_rows, afresh) == 24u, "kpnp_rows: 32-bit, and its first size");
_Static_assert(sizeof(kpnp_demo_player_config) == 32u && offsetof(kpnp_demo_player_config, ext) == 24u,
	"kpnp_demo_player_config: 32-bit, and its first size");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_server_event, u.ext_message) == 20u &&
	KPNP_LAYOUT_SIZE(kpnp_client_event, u.ext_message) == 20u, "the EXT_MESSAGE member: 32-bit");
#endif

static void layout_asserts(void)
{
	TEST_CHECK(KPNP_LAYOUT_STRUCTS > 0u);
}

/* ---- null_args_invalid ---- */

static void null_server_setup(fixture *v)
{
	kpnp_server *s = api_server();
	kpnp_server *out = s;

	INVALID(kpnp_server_create(NULL, &out));
	TEST_CHECK(out == NULL);
	INVALID(kpnp_server_create(&v->scfg, NULL));
	INVALID(kpnp_server_connect(NULL, &v->req, T0, &v->ans));
	INVALID(kpnp_server_connect(s, NULL, T0, &v->ans));
	INVALID(kpnp_server_connect(s, &v->req, T0, NULL));
	INVALID(kpnp_server_cancel(NULL, C1));
	INVALID(kpnp_server_datagram(NULL, &v->addr, good_bytes(v), T0));
	INVALID(kpnp_server_datagram(s, NULL, good_bytes(v), T0));
	INVALID(kpnp_server_datagram(s, &v->addr, null_bytes(), T0));
	INVALID(kpnp_server_level_begin(NULL, &v->level));
	INVALID(kpnp_server_level_begin(s, NULL));
	INVALID(kpnp_server_classes(NULL, v->cdesc, 2u));
	INVALID(kpnp_server_classes(s, NULL, 1u));
	INVALID(kpnp_server_tables(NULL, v->tdesc, 2u));
	INVALID(kpnp_server_tables(s, NULL, 1u));
	INVALID(kpnp_server_table_set(NULL, v->tdesc[0].id, kpnp_table_ix_of(0u), good_bytes(v)));
	INVALID(kpnp_server_table_set(s, v->tdesc[0].id, kpnp_table_ix_of(0u), null_bytes()));
	INVALID(kpnp_server_baseline(NULL, kpnp_entity_of(1u), v->cdesc[0].id, v->row));
	INVALID(kpnp_server_level(NULL, C1, kpnp_entity_of(1u)));
}

/* The structs a struct points to: a NULL pointer where one is required. */
static void null_pointed_to(fixture *v)
{
	kpnp_server *so;
	kpnp_client *co;

	/* NOLINTNEXTLINE(bugprone-sizeof-expression): the macro keeps the pointer member's own bytes */
	BAD_VALUE_CHECK(v->scfg, alloc, NULL, kpnp_server_create(&v->scfg, &so), KPNP_E_NOMEM);
	/* NOLINTNEXTLINE(bugprone-sizeof-expression): the macro keeps the pointer member's own bytes */
	BAD_VALUE_CHECK(v->scfg, random, NULL, kpnp_server_create(&v->scfg, &so), KPNP_E_NOMEM);
	/* NOLINTNEXTLINE(bugprone-sizeof-expression): the macro keeps the pointer member's own bytes */
	BAD_VALUE_CHECK(v->ccfg, alloc, NULL, kpnp_client_create(&v->ccfg, &co), KPNP_E_NOMEM);
	/* NOLINTNEXTLINE(bugprone-sizeof-expression): the macro keeps the pointer member's own bytes */
	BAD_VALUE_CHECK(v->ccfg, random, NULL, kpnp_client_create(&v->ccfg, &co), KPNP_E_NOMEM);
	/* NOLINTNEXTLINE(bugprone-sizeof-expression): the macro keeps the pointer member's own bytes */
	BAD_VALUE_CHECK(v->req, from, NULL, kpnp_server_connect(real_level(v), &v->req, T0, &v->ans), KPNP_OK);
	TEST_CHECK(v->ans.kind == KPNP_ANS_ACCEPT);
	/* NOLINTNEXTLINE(bugprone-sizeof-expression): the macro keeps the pointer member's own bytes */
	BAD_VALUE_CHECK(v->fdesc[1], bind, NULL, kpnp_server_classes(api_real_server(), v->cdesc, 2u), KPNP_OK);
	api_real_server_end();
}

static void null_server_play(fixture *v)
{
	kpnp_server *s = api_server();
	bool due;

	INVALID(kpnp_server_tick(NULL, kpnp_tick_of(1u), &v->rows));
	INVALID(kpnp_server_tick(s, kpnp_tick_of(1u), NULL));
	INVALID(kpnp_server_snapshot(NULL, C1, &v->view));
	INVALID(kpnp_server_snapshot(s, C1, NULL));
	INVALID(kpnp_server_snapshot_due(NULL, C1, &due));
	INVALID(kpnp_server_snapshot_due(s, C1, NULL));
	INVALID(kpnp_server_conn_stats(NULL, C1, &v->stats));
	INVALID(kpnp_server_conn_stats(s, C1, NULL));
	INVALID(kpnp_server_send_event(NULL, C1, &v->evout));
	INVALID(kpnp_server_send_event(s, C1, NULL));
	INVALID(kpnp_server_game_bytes(NULL, C1, &v->gb));
	INVALID(kpnp_server_game_bytes(s, C1, NULL));
	INVALID(kpnp_server_param(NULL, C1, &v->param));
	INVALID(kpnp_server_param(s, C1, NULL));
	INVALID(kpnp_server_close(NULL, C1, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), ""));
	INVALID(kpnp_server_close(s, C1, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), NULL));
	INVALID(kpnp_server_poll(NULL, C1, T0, &v->outgoing, &v->to));
	INVALID(kpnp_server_poll(s, C1, T0, NULL, &v->to));
	INVALID(kpnp_server_poll(s, C1, T0, &v->outgoing, NULL));
	INVALID(kpnp_server_next_event(NULL, &v->sev));
	INVALID(kpnp_server_next_event(s, NULL));
}

static void null_client_setup(fixture *v)
{
	kpnp_client *c = api_client();
	kpnp_client *out = c;
	kpnp_cmd_num num;

	INVALID(kpnp_client_create(NULL, &out));
	TEST_CHECK(out == NULL);
	INVALID(kpnp_client_create(&v->ccfg, NULL));
	INVALID(kpnp_client_bind(NULL, v->cbind, 2u));
	INVALID(kpnp_client_bind(c, NULL, 1u));
	INVALID(kpnp_client_connect_word(NULL, 100u, &v->word));
	INVALID(kpnp_client_connect_word(c, 100u, NULL));
	INVALID(kpnp_client_answer(NULL, &v->ain, T0, &v->aout));
	INVALID(kpnp_client_answer(c, NULL, T0, &v->aout));
	INVALID(kpnp_client_answer(c, &v->ain, T0, NULL));
	INVALID(kpnp_client_datagram(NULL, good_bytes(v), T0));
	INVALID(kpnp_client_datagram(c, null_bytes(), T0));
	INVALID(kpnp_client_class_field(NULL, K1, 0u, &v->finfo));
	INVALID(kpnp_client_class_field(c, K1, 0u, NULL));
	INVALID(kpnp_client_conn_stats(NULL, &v->stats));
	INVALID(kpnp_client_conn_stats(c, NULL));
	INVALID(kpnp_client_enter(NULL, kpnp_level_serial_of(1u)));
	INVALID(kpnp_client_command(NULL, v->row, T0, &num));
	INVALID(kpnp_client_command(c, v->row, T0, NULL));
	INVALID(kpnp_client_console(NULL, "say hi"));
	INVALID(kpnp_client_console(c, NULL));
	INVALID(kpnp_client_userinfo(NULL, "\\name\\x"));
	INVALID(kpnp_client_userinfo(c, NULL));
	INVALID(kpnp_client_cevent(NULL, &v->ceout));
	INVALID(kpnp_client_cevent(c, NULL));
	INVALID(kpnp_client_param(NULL, &v->param));
	INVALID(kpnp_client_param(c, NULL));
}

static void null_client_play(fixture *v)
{
	kpnp_client *c = api_client();

	INVALID(kpnp_client_close(NULL, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), ""));
	INVALID(kpnp_client_close(c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), NULL));
	INVALID(kpnp_client_snapshot_read(NULL, kpnp_snap_num_of(1u), &v->rout));
	INVALID(kpnp_client_snapshot_read(c, kpnp_snap_num_of(1u), NULL));
	INVALID(kpnp_client_poll(NULL, T0, &v->outgoing));
	INVALID(kpnp_client_poll(c, T0, NULL));
	INVALID(kpnp_client_next_event(NULL, &v->cev));
	INVALID(kpnp_client_next_event(c, NULL));
}

static void null_codec(fixture *v)
{
	kpnp_conn_id cid = C1;
	uint64_t u;
	int64_t i;
	size_t n;
	kpnp_mspan out = kpnp_mspan_of(v->bytes, sizeof v->bytes);
	kpnp_mspan null_out = kpnp_mspan_of(NULL, 1u);

	INVALID(kpnp_varint_decode(good_bytes(v), NULL, &n));
	INVALID(kpnp_varint_decode(good_bytes(v), &u, NULL));
	INVALID(kpnp_varint_decode(null_bytes(), &u, &n));
	INVALID(kpnp_varint_encode(1u, out, NULL));
	INVALID(kpnp_varint_encode(1u, null_out, &n));
	INVALID(kpnp_zigzag_decode(good_bytes(v), NULL, &n));
	INVALID(kpnp_zigzag_decode(null_bytes(), &i, &n));
	INVALID(kpnp_zigzag_encode(-1, out, NULL));
	INVALID(kpnp_zigzag_encode(-1, null_out, &n));
	INVALID(kpnp_header_decode(good_bytes(v), false, NULL, &n));
	INVALID(kpnp_header_decode(good_bytes(v), false, &v->header, NULL));
	INVALID(kpnp_header_decode(null_bytes(), false, &v->header, &n));
	INVALID(kpnp_header_peek(good_bytes(v), NULL));
	INVALID(kpnp_header_peek(null_bytes(), &cid));
	INVALID(kpnp_header_encode(NULL, out, &n));
	INVALID(kpnp_header_encode(&v->header, out, NULL));
	INVALID(kpnp_header_encode(&v->header, null_out, &n));
	INVALID(kpnp_frame_check(good_bytes(v), NULL));
	INVALID(kpnp_frame_check(null_bytes(), &n));
	INVALID(kpnp_frame_begin(NULL, good_bytes(v)));
	INVALID(kpnp_frame_begin(&v->fit, null_bytes()));
	INVALID(kpnp_frame_next(NULL, &v->msg));
	INVALID(kpnp_frame_next(&v->fit, NULL));
	INVALID(kpnp_frame_write(kpnp_msg_type_of(KPNP_MSG_STREAM), good_bytes(v), out, NULL));
	INVALID(kpnp_frame_write(kpnp_msg_type_of(KPNP_MSG_STREAM), null_bytes(), out, &n));
	INVALID(kpnp_frame_write(kpnp_msg_type_of(KPNP_MSG_STREAM), good_bytes(v), null_out, &n));
	INVALID(kpnp_stuffed_begin(NULL, good_bytes(v)));
	INVALID(kpnp_stuffed_begin(&v->sit, null_bytes()));
	INVALID(kpnp_stuffed_next(NULL, &v->scmd));
	INVALID(kpnp_stuffed_next(&v->sit, NULL));
	INVALID(kpnp_gamedata_read(good_bytes(v), NULL, &n));
	INVALID(kpnp_gamedata_read(good_bytes(v), &v->item, NULL));
	INVALID(kpnp_gamedata_read(null_bytes(), &v->item, &n));
	INVALID(kpnp_gamedata_write(NULL, out, &n));
	INVALID(kpnp_gamedata_write(&v->item, out, NULL));
	INVALID(kpnp_gamedata_write(&v->item, null_out, &n));
}

static void null_args_invalid(void)
{
	null_server_setup(fresh());
	null_pointed_to(fresh());
	null_server_play(fresh());
	null_client_setup(fresh());
	null_client_play(fresh());
	null_codec(fresh());
}

/* ---- range_args_invalid ---- */

static void range_connections(fixture *v)
{
	kpnp_server *s = api_server();
	bool due;

	INVALID(kpnp_server_cancel(s, C0));
	INVALID(kpnp_server_level(s, C0, kpnp_entity_of(1u)));
	INVALID(kpnp_server_snapshot(s, C0, &v->view));
	INVALID(kpnp_server_snapshot_due(s, C0, &due));
	INVALID(kpnp_server_conn_stats(s, C0, &v->stats));
	INVALID(kpnp_server_send_event(s, C0, &v->evout));
	INVALID(kpnp_server_game_bytes(s, C0, &v->gb));
	INVALID(kpnp_server_param(s, C0, &v->param));
	INVALID(kpnp_server_close(s, C0, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), ""));
	INVALID(kpnp_server_poll(s, C0, T0, &v->outgoing, &v->to));
	INVALID(kpnp_server_table_set(s, kpnp_table_id_of(0u), kpnp_table_ix_of(0u), good_bytes(v)));
	INVALID(kpnp_server_table_set(s, kpnp_table_id_of(KPNP_TABLE_NUM_MAX + 1u), kpnp_table_ix_of(0u),
	                              good_bytes(v)));
	INVALID(kpnp_server_baseline(s, kpnp_entity_of(1u), kpnp_class_id_of(0u), v->row));
	INVALID(kpnp_client_enter(api_client(), kpnp_level_serial_of(0u)));
	INVALID(kpnp_client_snapshot_read(api_client(), kpnp_snap_num_of(0u), &v->rout));
	INVALID(kpnp_client_class_field(api_client(), kpnp_class_id_of(0u), 0u, &v->finfo));
	INVALID(kpnp_client_class_field(api_client(), kpnp_class_id_of(KPNP_CLASS_NUM_MAX + 1u), 0u, &v->finfo));
}

/* 5.6, 4.7: reasons 0 to 7 and the numbers of an extension's block, from 64; a text of at most
   KPNP_CLOSE_TEXT_MAX bytes. The bounds are this test's own. */
static void range_close(void)
{
	static char longest[KPNP_CLOSE_TEXT_MAX + 2u];
	kpnp_close_reason last = kpnp_close_reason_of(KPNP_CLOSE_CANNOT_HOLD);
	kpnp_close_reason beyond = kpnp_close_reason_of(KPNP_CLOSE_CANNOT_HOLD + 1u);
	kpnp_close_reason core_end = kpnp_close_reason_of(KPNP_EXT_BASE_MIN - 1u);
	kpnp_close_reason ext = kpnp_close_reason_of(KPNP_EXT_BASE_MIN + 3u);

	memset(longest, 'x', sizeof longest);
	longest[KPNP_CLOSE_TEXT_MAX] = '\0';
	EXPECT(kpnp_server_close(api_real_server(), C1, last, longest), KPNP_E_CLOSED);
	EXPECT(kpnp_client_close(api_real_client(), kpnp_close_reason_of(KPNP_CLOSE_PROTOCOL), longest), KPNP_OK);
	EXPECT(kpnp_server_close(api_real_server(), C1, ext, ""), KPNP_E_CLOSED);
	/* before the server's answer no extension is active */
	EXPECT(kpnp_client_close(api_real_client(), ext, ""), KPNP_E_INVALID);
	INVALID(kpnp_server_close(api_server(), C1, beyond, ""));
	INVALID(kpnp_client_close(api_client(), beyond, ""));
	INVALID(kpnp_server_close(api_server(), C1, core_end, ""));
	INVALID(kpnp_client_close(api_client(), core_end, ""));
	longest[KPNP_CLOSE_TEXT_MAX] = 'x';
	longest[KPNP_CLOSE_TEXT_MAX + 1u] = '\0';
	INVALID(kpnp_server_close(api_server(), C1, last, longest));
	INVALID(kpnp_client_close(api_client(), last, longest));
	api_real_server_end();
	api_real_client_end();
}

/* 10: COMMAND at most 1023 bytes, USERINFO at most 511. */
static void range_text(void)
{
	static char text[KPNP_COMMAND_TEXT_MAX + 2u];

	memset(text, 'x', sizeof text);
	text[KPNP_COMMAND_TEXT_MAX] = '\0';
	EXPECT(kpnp_client_console(api_real_client(), text), KPNP_E_STATE);
	text[KPNP_COMMAND_TEXT_MAX] = 'x';
	text[KPNP_COMMAND_TEXT_MAX + 1u] = '\0';
	INVALID(kpnp_client_console(api_client(), text));
	text[KPNP_USERINFO_MAX] = '\0';
	EXPECT(kpnp_client_userinfo(api_real_client(), text), KPNP_E_STATE);
	text[KPNP_USERINFO_MAX] = 'x';
	text[KPNP_USERINFO_MAX + 1u] = '\0';
	INVALID(kpnp_client_userinfo(api_client(), text));
	api_real_client_end();
}

static void range_server_structs(fixture *v)
{
	kpnp_server *s = api_real_server();
	kpnp_server *so;

	BAD_VALUE_CHECK(v->addr, family, 5u, kpnp_server_datagram(s, &v->addr, good_bytes(v), T0), KPNP_NOT_MINE);
	BAD_VALUE_CHECK(v->addr, ip[4], 1u, kpnp_server_datagram(s, &v->addr, good_bytes(v), T0), KPNP_NOT_MINE);
	BAD_VALUE_CHECK(v->addr, scope_id, 1u, kpnp_server_datagram(s, &v->addr, good_bytes(v), T0), KPNP_NOT_MINE);
	/* no level begun: the classes pass their checks and wait for one */
	BAD_VALUE_CHECK(v->cdesc[1], id, kpnp_class_id_of(0u), kpnp_server_classes(s, v->cdesc, 2u), KPNP_E_STATE);
	BAD_VALUE_CHECK(v->cdesc[1], kind, 6u, kpnp_server_classes(s, v->cdesc, 2u), KPNP_E_STATE);
	BAD_VALUE_CHECK(v->cdesc[1], rate, 1u, kpnp_server_classes(s, v->cdesc, 2u), KPNP_E_STATE);
	BAD_VALUE_CHECK(v->cdesc[1], name, NULL, kpnp_server_classes(s, v->cdesc, 2u), KPNP_E_STATE);
	BAD_VALUE_CHECK(v->cdesc[1], field_count, KPNP_CLASS_MAX_FIELDS + 1u, kpnp_server_classes(s, v->cdesc, 2u),
	                KPNP_E_STATE);
	BAD_VALUE_CHECK(v->fbind[1], ctype, KPNP_CT_BYTES + 1u, kpnp_server_classes(s, v->cdesc, 2u), KPNP_E_STATE);
	BAD_VALUE_CHECK(v->tdesc[1], id, kpnp_table_id_of(0u), kpnp_server_tables(s, v->tdesc, 2u), KPNP_E_STATE);
	BAD_VALUE_CHECK(v->level, tick_len, kpnp_dur_of(KPNP_TICK_USEC_MIN - 1u), kpnp_server_level_begin(s, &v->level),
	                KPNP_OK);
	BAD_VALUE_CHECK(v->level, tick_len, kpnp_dur_of(KPNP_TICK_USEC_MAX + 1u), kpnp_server_level_begin(s, &v->level),
	                KPNP_OK);
	BAD_VALUE_CHECK(v->level, game, "", kpnp_server_level_begin(s, &v->level), KPNP_OK);
	BAD_VALUE_CHECK(v->level, movement, NULL, kpnp_server_level_begin(s, &v->level), KPNP_OK);
	BAD_VALUE_CHECK(v->level, move_id, kpnp_span_of(v->bytes, KPNP_MOVE_ID_MAX + 1u),
	                kpnp_server_level_begin(s, &v->level), KPNP_OK);
	BAD_VALUE_CHECK(v->level, vis_bytes, KPNP_MTU_MAX + 1u, kpnp_server_level_begin(s, &v->level), KPNP_OK);
	/* a level begun: the request is answered, each time with the same answer */
	BAD_VALUE_CHECK(v->addr, family, 0u, kpnp_server_connect(s, &v->req, T0, &v->ans), KPNP_OK);
	BAD_VALUE_CHECK(v->addr, ip[15], 1u, kpnp_server_connect(s, &v->req, T0, &v->ans), KPNP_OK);
	BAD_VALUE_CHECK(v->req, request, kpnp_span_of(v->bytes, 2u), kpnp_server_connect(s, &v->req, T0, &v->ans),
	                KPNP_OK);
	BAD_VALUE_CHECK(v->req, request, kpnp_span_of(NULL, 4u), kpnp_server_connect(s, &v->req, T0, &v->ans),
	                KPNP_OK);
	TEST_CHECK(v->ans.kind == KPNP_ANS_ACCEPT);
	BAD_VALUE_CHECK(v->view, player_class, kpnp_class_id_of(0u), kpnp_server_snapshot(s, C1, &v->view),
	                KPNP_E_CLOSED);
	BAD_VALUE_CHECK(v->evout, reliable, 2u, kpnp_server_send_event(s, C1, &v->evout), KPNP_E_CLOSED);
	BAD_VALUE_CHECK(v->gb, kind, KPNP_GB_GAMEDATA + 1u, kpnp_server_game_bytes(s, C1, &v->gb), KPNP_E_CLOSED);
	BAD_VALUE_CHECK(v->gb, reliable, 2u, kpnp_server_game_bytes(s, C1, &v->gb), KPNP_E_CLOSED);
	BAD_VALUE_CHECK(v->ext[1], name, "", kpnp_server_create(&v->scfg, &so), KPNP_E_NOMEM);
	BAD_VALUE_CHECK(v->ext[1], needs_block, 2u, kpnp_server_create(&v->scfg, &so), KPNP_E_NOMEM);
	api_real_server_end();
}

/* 4.6: a PARAM changes something; a server's interval is not zero, and a client's does not pass 1000000
   microseconds. */
static void range_param(fixture *v)
{
	kpnp_server *s = api_real_server();
	kpnp_client *c = api_real_client();

	BAD_VALUE_CHECK(v->param, has_rate, 0u, kpnp_client_param(c, &v->param), KPNP_E_STATE);
	BAD_VALUE_CHECK(v->param, has_rate, 2u, kpnp_server_param(s, C1, &v->param), KPNP_E_CLOSED);
	v->param.has_snap_interval = 1u;
	v->param.snap_interval = kpnp_dur_of(0u);
	EXPECT(kpnp_client_param(c, &v->param), KPNP_E_STATE);
	INVALID(kpnp_server_param(s, C1, &v->param));
	v->param.snap_interval = kpnp_dur_of(KPNP_SNAP_USEC_MAX + 1u);
	INVALID(kpnp_client_param(c, &v->param));
	EXPECT(kpnp_server_param(s, C1, &v->param), KPNP_E_CLOSED); /* B.44: a server's interval is at most 4294967295 */
	v->param.snap_interval = kpnp_dur_of(4294967295u);
	EXPECT(kpnp_server_param(s, C1, &v->param), KPNP_E_CLOSED);
	v->param.snap_interval = kpnp_dur_of(UINT64_C(4294967296));
	INVALID(kpnp_server_param(s, C1, &v->param));
	init_all(v);
	api_real_server_end();
	api_real_client_end();
}

static void range_client_structs(fixture *v)
{
	uint8_t room[KPNP_HEADER_WITH_ACK];
	kpnp_mspan buf = kpnp_mspan_of(room, sizeof room);
	size_t n;

	/* a print that is no refusal: ignored */
	BAD_VALUE_CHECK(v->ain, kind, KPNP_AIN_PRINT + 1u, kpnp_client_answer(api_real_client(), &v->ain, T0, &v->aout),
		KPNP_OK);
	BAD_VALUE_CHECK(v->ain, line, NULL, kpnp_client_answer(api_real_client(), &v->ain, T0, &v->aout), KPNP_OK);
	TEST_CHECK(v->aout.kind == KPNP_AOUT_IGNORED);
	api_real_client_end();
	/* a fresh client for each bind: the bindings of a kind are given once */
	BAD_VALUE_CHECK(v->cbind[1], kind, 0u, kpnp_client_bind(api_real_client_fresh(), v->cbind, 2u), KPNP_OK);
	BAD_VALUE_CHECK(v->fbind[1], count, 0u, kpnp_client_bind(api_real_client_fresh(), v->cbind, 2u), KPNP_OK);
	api_real_client_end();
	BAD_VALUE_CHECK(v->ceout, cls, kpnp_class_id_of(0u), kpnp_client_cevent(api_real_client(), &v->ceout),
		KPNP_E_STATE);
	BAD_VALUE_CHECK(v->ceout, reliable, 2u, kpnp_client_cevent(api_real_client(), &v->ceout), KPNP_E_STATE);
	v->rout.entities = NULL; /* as BAD_VALUE_CHECK, spelt out: its sizeof of a pointer member is flagged */
	INVALID(kpnp_client_snapshot_read(api_real_client(), kpnp_snap_num_of(1u), &v->rout));
	v->rout.entities = v->ents;
	EXPECT(kpnp_client_snapshot_read(api_real_client(), kpnp_snap_num_of(1u), &v->rout), KPNP_E_STATE);
	api_real_client_end();
	BAD_VALUE_CHECK(v->header, ack_delay_ms, KPNP_ACK_DELAY_MAX + 1u, kpnp_header_encode(&v->header, buf, &n),
		KPNP_OK);
	BAD_VALUE_CHECK(v->header, flags, 0x100u | KPNP_HEADER_ACK, kpnp_header_encode(&v->header, buf, &n), KPNP_OK);
	BAD_VALUE_CHECK(v->header, flags, 0u, kpnp_header_encode(&v->header, buf, &n), KPNP_OK);
}

/* 9.3: the writer refuses a kind outside the table, a direction or angle outside 0 to 255, a string with a zero
   byte and a member the kind does not use. */
static void range_gamedata(fixture *v)
{
	kpnp_mspan buf = kpnp_mspan_of(v->bytes, sizeof v->bytes);
	size_t n;

	BAD_VALUE_CHECK(v->item, kind, 0u, kpnp_gamedata_write(&v->item, buf, &n), KPNP_OK);
	BAD_VALUE_CHECK(v->item, kind, KPNP_GD_ANGLE + 1u, kpnp_gamedata_write(&v->item, buf, &n), KPNP_OK);
	BAD_VALUE_CHECK(v->item, f32, 1u, kpnp_gamedata_write(&v->item, buf, &n), KPNP_OK);
	BAD_VALUE_CHECK(v->item, pos[2], 8, kpnp_gamedata_write(&v->item, buf, &n), KPNP_OK);
	BAD_VALUE_CHECK(v->item, text, kpnp_span_of("ab", 2u), kpnp_gamedata_write(&v->item, buf, &n), KPNP_OK);
	v->item.kind = KPNP_GD_ANGLE;
	v->item.num = 0xFF;
	EXPECT(kpnp_gamedata_write(&v->item, buf, &n), KPNP_OK);
	v->item.num = 0x100;
	INVALID(kpnp_gamedata_write(&v->item, buf, &n));
	v->item.kind = KPNP_GD_DIRECTION;
	v->item.num = -1;
	INVALID(kpnp_gamedata_write(&v->item, buf, &n));
	v->item.num = 0;
	EXPECT(kpnp_gamedata_write(&v->item, buf, &n), KPNP_OK);
	v->item.kind = KPNP_GD_STRING;
	v->item.text = kpnp_span_of("a\0b", 3u);
	INVALID(kpnp_gamedata_write(&v->item, buf, &n));
	v->item.text = kpnp_span_of("ab", 2u);
	EXPECT(kpnp_gamedata_write(&v->item, buf, &n), KPNP_OK);
	init_all(v);
}

static void range_args_invalid(void)
{
	range_connections(fresh());
	range_close();
	range_text();
	range_server_structs(fresh());
	range_param(fresh());
	range_client_structs(fresh());
	range_gamedata(fresh());
}

/* ---- limits_by_side ---- */

/* 4.5: a server states the members both sides send and its own caps, leaving the other client members zero; a
   client states all of them. The level arena holds the caps. */
static void limits_by_side(void)
{
	fixture *v = fresh();
	kpnp_server *s = NULL;
	kpnp_client *c = NULL;

	BAD_VALUE_CHECK(v->slim, max_entities, 2048u, kpnp_server_create(&v->scfg, &s), KPNP_E_NOMEM);
	BAD_VALUE_CHECK(v->slim, history, 32u, kpnp_server_create(&v->scfg, &s), KPNP_E_NOMEM);
	BAD_VALUE_CHECK(v->slim, snap_interval, kpnp_dur_of(1u), kpnp_server_create(&v->scfg, &s), KPNP_E_NOMEM);
	BAD_VALUE_CHECK(v->slim, max_manifest, 0u, kpnp_server_create(&v->scfg, &s), KPNP_E_NOMEM);
	BAD_VALUE_CHECK(v->slim, mtu, KPNP_MTU_MIN - 1u, kpnp_server_create(&v->scfg, &s), KPNP_E_NOMEM);
	BAD_VALUE_CHECK(v->scfg, level_arena_budget, 1u, kpnp_server_create(&v->scfg, &s), KPNP_E_NOMEM);
	/* NOLINTNEXTLINE(bugprone-sizeof-expression): the macro keeps the pointer member's own bytes */
	BAD_VALUE_CHECK(v->scfg, limits, NULL, kpnp_server_create(&v->scfg, &s), KPNP_E_NOMEM);
	BAD_VALUE_CHECK(v->clim, mtu, KPNP_MTU_MAX + 1u, kpnp_client_create(&v->ccfg, &c), KPNP_E_NOMEM);
	BAD_VALUE_CHECK(v->clim, window, KPNP_WINDOW_MIN - 1u, kpnp_client_create(&v->ccfg, &c), KPNP_E_NOMEM);
	BAD_VALUE_CHECK(v->clim, ack_delay, kpnp_dur_of_ms(KPNP_ACK_DELAY_PARAM_MAX + 1u), kpnp_client_create(&v->ccfg, &c),
		KPNP_E_NOMEM);
	BAD_VALUE_CHECK(v->clim, ack_delay, kpnp_dur_of(1500u), kpnp_client_create(&v->ccfg, &c),
		KPNP_E_NOMEM); /* not whole ms */
	BAD_VALUE_CHECK(v->clim, max_table_bytes, (uint64_t)KPNP_CLIENT_LIMIT_MAX + 1u, kpnp_client_create(&v->ccfg, &c),
		KPNP_E_NOMEM);
	BAD_VALUE_CHECK(v->clim, history, KPNP_HISTORY_MIN - 1u, kpnp_client_create(&v->ccfg, &c), KPNP_E_NOMEM);
	BAD_VALUE_CHECK(v->clim, max_parts, KPNP_MAX_PARTS_MAX + 1u, kpnp_client_create(&v->ccfg, &c), KPNP_E_NOMEM);
	BAD_VALUE_CHECK(v->clim, snap_interval, kpnp_dur_of(KPNP_SNAP_USEC_MAX + 1u), kpnp_client_create(&v->ccfg, &c),
		KPNP_E_NOMEM);
	BAD_VALUE_CHECK(v->ccfg, level_arena_budget, 1u, kpnp_client_create(&v->ccfg, &c), KPNP_E_NOMEM);
	BAD_VALUE_CHECK(v->ccfg, version_count, 0u, kpnp_client_create(&v->ccfg, &c), KPNP_E_NOMEM);
	BAD_VALUE_CHECK(v->ver, v, KPNP_PROTO_VER_MAX + 1u, kpnp_client_create(&v->ccfg, &c), KPNP_E_NOMEM);
	BAD_VALUE_CHECK(v->ext[1], name, "", kpnp_client_create(&v->ccfg, &c), KPNP_E_NOMEM);
	BAD_VALUE_CHECK(v->ext[1], needs_block, 2u, kpnp_client_create(&v->ccfg, &c), KPNP_E_NOMEM);
	BAD_VALUE_CHECK(v->alloc, release, NULL, kpnp_server_create(&v->scfg, &s), KPNP_E_NOMEM);
	BAD_VALUE_CHECK(v->rnd, fill, NULL, kpnp_client_create(&v->ccfg, &c), KPNP_E_NOMEM);
}

/* ---- bad_size ---- */

static void bad_size_server(fixture *v)
{
	kpnp_server *s = api_real_server();
	kpnp_server *out;

	SIZE_CHECK(v->scfg, kpnp_server_create(&v->scfg, &out), KPNP_E_NOMEM);
	SIZE_CHECK(v->slim, kpnp_server_create(&v->scfg, &out), KPNP_E_NOMEM);
	SIZE_CHECK(v->alloc, kpnp_server_create(&v->scfg, &out), KPNP_E_NOMEM);
	SIZE_CHECK(v->rnd, kpnp_server_create(&v->scfg, &out), KPNP_E_NOMEM);
	SIZE_CHECK(v->ext[0], kpnp_server_create(&v->scfg, &out), KPNP_E_NOMEM);
	SIZE_CHECK(v->addr, kpnp_server_datagram(s, &v->addr, good_bytes(v), T0), KPNP_NOT_MINE);
	SIZE_CHECK(v->level, kpnp_server_level_begin(s, &v->level), KPNP_OK);
	SIZE_CHECK(v->fbind[1], kpnp_server_classes(s, v->cdesc, 2u), KPNP_OK);
	SIZE_CHECK(v->req, kpnp_server_connect(s, &v->req, T0, &v->ans), KPNP_OK);
	SIZE_CHECK(v->addr, kpnp_server_connect(s, &v->req, T0, &v->ans), KPNP_OK);
	SIZE_CHECK(v->ans, kpnp_server_connect(s, &v->req, T0, &v->ans), KPNP_OK);
	TEST_CHECK(v->ans.kind == KPNP_ANS_ACCEPT);
	SIZE_CHECK(v->rows, kpnp_server_tick(s, kpnp_tick_of(1u), &v->rows), KPNP_OK); /* row 0 is not read */
	SIZE_CHECK(v->view, kpnp_server_snapshot(s, C1, &v->view), KPNP_E_CLOSED);
	SIZE_CHECK(v->evout, kpnp_server_send_event(s, C1, &v->evout), KPNP_E_CLOSED);
	SIZE_CHECK(v->gb, kpnp_server_game_bytes(s, C1, &v->gb), KPNP_E_CLOSED);
	SIZE_CHECK(v->param, kpnp_server_param(s, C1, &v->param), KPNP_E_CLOSED);
	SIZE_CHECK(v->outgoing, kpnp_server_poll(s, C1, T0, &v->outgoing, &v->to), KPNP_E_CLOSED);
	SIZE_CHECK(v->to, kpnp_server_poll(s, C1, T0, &v->outgoing, &v->to), KPNP_E_CLOSED);
	SIZE_CHECK(v->sev, kpnp_server_next_event(s, &v->sev), KPNP_EMPTY);
	SIZE_CHECK(v->stats, kpnp_server_conn_stats(s, C1, &v->stats), KPNP_E_CLOSED); /* no such connection */
	api_real_server_end();
}

static void bad_size_client(fixture *v)
{
	kpnp_client *c = api_real_client();
	kpnp_client *out;

	SIZE_CHECK(v->ccfg, kpnp_client_create(&v->ccfg, &out), KPNP_E_NOMEM);
	SIZE_CHECK(v->clim, kpnp_client_create(&v->ccfg, &out), KPNP_E_NOMEM);
	SIZE_CHECK(v->alloc, kpnp_client_create(&v->ccfg, &out), KPNP_E_NOMEM);
	SIZE_CHECK(v->rnd, kpnp_client_create(&v->ccfg, &out), KPNP_E_NOMEM);
	SIZE_CHECK(v->word, kpnp_client_connect_word(c, 100u, &v->word), KPNP_OK);
	SIZE_CHECK(v->ain, kpnp_client_answer(c, &v->ain, T0, &v->aout), KPNP_OK);
	SIZE_CHECK(v->aout, kpnp_client_answer(c, &v->ain, T0, &v->aout), KPNP_OK);
	SIZE_CHECK(v->finfo, kpnp_client_class_field(c, K1, 0u, &v->finfo), KPNP_E_STATE); /* no level */
	SIZE_CHECK(v->stats, kpnp_client_conn_stats(c, &v->stats), KPNP_E_STATE); /* no accepting answer yet */
	SIZE_CHECK(v->ceout, kpnp_client_cevent(c, &v->ceout), KPNP_E_STATE);
	SIZE_CHECK(v->param, kpnp_client_param(c, &v->param), KPNP_E_STATE);
	SIZE_CHECK(v->rout, kpnp_client_snapshot_read(c, kpnp_snap_num_of(1u), &v->rout), KPNP_E_STATE);
	SIZE_CHECK(v->outgoing, kpnp_client_poll(c, T0, &v->outgoing), KPNP_EMPTY);
	SIZE_CHECK(v->cev, kpnp_client_next_event(c, &v->cev), KPNP_EMPTY);
	api_real_client_end();
}

static void bad_size_codec(fixture *v)
{
	size_t n;
	uint8_t room[KPNP_HEADER_WITH_ACK];
	kpnp_mspan out = kpnp_mspan_of(room, sizeof room);

	SIZE_CHECK(v->header, kpnp_header_decode(good_bytes(v), false, &v->header, &n), KPNP_E_MALFORMED);
	SIZE_CHECK(v->header, kpnp_header_encode(&v->header, out, &n), KPNP_OK);
	SIZE_CHECK(v->msg, kpnp_frame_next(&v->fit, &v->msg), KPNP_EMPTY);
	SIZE_CHECK(v->fit, kpnp_frame_next(&v->fit, &v->msg), KPNP_EMPTY);
	SIZE_CHECK(v->scmd, kpnp_stuffed_next(&v->sit, &v->scmd), KPNP_EMPTY);
	SIZE_CHECK(v->sit, kpnp_stuffed_next(&v->sit, &v->scmd), KPNP_EMPTY);
	SIZE_CHECK(v->item, kpnp_gamedata_read(good_bytes(v), &v->item, &n), KPNP_E_MALFORMED);
	SIZE_CHECK(v->item, kpnp_gamedata_write(&v->item, out, &n), KPNP_OK);
}

static void bad_size(void)
{
	bad_size_server(fresh());
	bad_size_client(fresh());
	bad_size_codec(fresh());
}

/* ---- pads_must_be_zero ---- */

static void pads_of_configs(fixture *v)
{
	kpnp_server *so;
	kpnp_client *co;

	BAD_VALUE_CHECK(v->scfg, pad, 1u, kpnp_server_create(&v->scfg, &so), KPNP_E_NOMEM);
	BAD_VALUE_CHECK(v->alloc, pad, 1u, kpnp_server_create(&v->scfg, &so), KPNP_E_NOMEM);
	BAD_VALUE_CHECK(v->rnd, pad, 1u, kpnp_server_create(&v->scfg, &so), KPNP_E_NOMEM);
	BAD_VALUE_CHECK(v->ccfg, keep_table_values, 2u, kpnp_client_create(&v->ccfg, &co), KPNP_E_NOMEM);
}

static void pads_of_server_calls(fixture *v)
{
	kpnp_server *s = api_real_server();

	BAD_VALUE_CHECK(v->addr, pad, 1u, kpnp_server_datagram(s, &v->addr, good_bytes(v), T0), KPNP_NOT_MINE);
	BAD_VALUE_CHECK(v->req, pad, 1u, kpnp_server_connect(s, &v->req, T0, &v->ans), KPNP_E_STATE); /* no level */
	BAD_VALUE_CHECK(v->fdesc[1], pad, 1u, kpnp_server_classes(s, v->cdesc, 2u), KPNP_E_STATE);
	BAD_VALUE_CHECK(v->fdesc[1], pad_end, 1u, kpnp_server_classes(s, v->cdesc, 2u), KPNP_E_STATE);
	BAD_VALUE_CHECK(v->fbind[1], pad, 1u, kpnp_server_classes(s, v->cdesc, 2u), KPNP_E_STATE);
	BAD_VALUE_CHECK(v->tdesc[1], pad, 1u, kpnp_server_tables(s, v->tdesc, 2u), KPNP_E_STATE);
	BAD_VALUE_CHECK(v->level, pad, 1u, kpnp_server_level_begin(s, &v->level), KPNP_OK);
	BAD_VALUE_CHECK(v->req, pad, 1u, kpnp_server_connect(s, &v->req, T0, &v->ans), KPNP_OK);
	TEST_CHECK(v->ans.kind == KPNP_ANS_ACCEPT);
	BAD_VALUE_CHECK(v->rows, pad, 1u, kpnp_server_tick(s, kpnp_tick_of(1u), &v->rows), KPNP_OK);
	BAD_VALUE_CHECK(v->view, pad, 1u, kpnp_server_snapshot(s, C1, &v->view), KPNP_E_CLOSED);
	BAD_VALUE_CHECK(v->evout, pad, 1u, kpnp_server_send_event(s, C1, &v->evout), KPNP_E_CLOSED);
	BAD_VALUE_CHECK(v->evout, pad_end, 1u, kpnp_server_send_event(s, C1, &v->evout), KPNP_E_CLOSED);
	BAD_VALUE_CHECK(v->gb, pad, 1u, kpnp_server_game_bytes(s, C1, &v->gb), KPNP_E_CLOSED);
	BAD_VALUE_CHECK(v->param, pad, 1u, kpnp_server_param(s, C1, &v->param), KPNP_E_CLOSED);
	BAD_VALUE_CHECK(v->outgoing, pad, 1u, kpnp_server_poll(s, C1, T0, &v->outgoing, &v->to), KPNP_E_CLOSED);
	api_real_server_end();
}

static void pads_of_client_calls(fixture *v)
{
	size_t n;

	BAD_VALUE_CHECK(v->cbind[1], pad, 1u, kpnp_client_bind(api_real_client_fresh(), v->cbind, 2u), KPNP_OK);
	BAD_VALUE_CHECK(v->ceout, pad, 1u, kpnp_client_cevent(api_real_client(), &v->ceout), KPNP_E_STATE);
	BAD_VALUE_CHECK(v->param, pad, 1u, kpnp_client_param(api_real_client(), &v->param), KPNP_E_STATE);
	BAD_VALUE_CHECK(v->outgoing, pad, 1u, kpnp_client_poll(api_real_client(), T0, &v->outgoing), KPNP_EMPTY);
	api_real_client_end();
	BAD_VALUE_CHECK(v->fit, pad, 1u, kpnp_frame_next(&v->fit, &v->msg), KPNP_EMPTY);
	BAD_VALUE_CHECK(v->sit, pad, 1u, kpnp_stuffed_next(&v->sit, &v->scmd), KPNP_EMPTY);
	BAD_VALUE_CHECK(v->item, pad, 1u, kpnp_gamedata_write(&v->item, kpnp_mspan_of(v->bytes, sizeof v->bytes), &n), KPNP_OK);
}

static void pads_must_be_zero(void)
{
	pads_of_configs(fresh());
	pads_of_server_calls(fresh());
	pads_of_client_calls(fresh());
}

/* ---- strided_arrays ---- */

/* A caller built against a newer header: one member more than the library's struct. */
typedef struct newer_class_desc {
	kpnp_class_desc d;
	uint64_t later;
} newer_class_desc;

/* Arrays of versioned structs are strided by their first element's size: a caller struct larger than the
   library's is refused (the library cannot honour members it does not know), as is a smaller one while every
   version is the first, and an array whose elements disagree. */
static void strided_arrays(void)
{
	fixture *v = fresh();
	kpnp_server *s = real_level(v);
	newer_class_desc newer[2];
	kpnp_client *co;
	kpnp_server *so;
	size_t i;

	memset(newer, 0, sizeof newer);
	for (i = 0u; i < 2u; i++) {
		newer[i].d = v->cdesc[i];
		newer[i].d.size = SZ(newer[i]);
	}
	EXPECT(kpnp_server_classes(s, &newer[0].d, 2u), KPNP_E_STRUCT_SIZE);
	v->cdesc[0].size = v->cdesc[1].size = SZ(v->cdesc[0]) - 4u;
	EXPECT(kpnp_server_classes(s, v->cdesc, 2u), KPNP_E_STRUCT_SIZE);
	init_all(v);
	v->cdesc[1].size = SZ(v->cdesc[1]) + 8u;
	EXPECT(kpnp_server_classes(s, v->cdesc, 2u), KPNP_E_STRUCT_SIZE);
	init_all(v);
	SIZE_CHECK(v->fdesc[1], kpnp_server_classes(s, v->cdesc, 2u), KPNP_OK);
	SIZE_CHECK(v->tdesc[1], kpnp_server_tables(s, v->tdesc, 2u), KPNP_OK);
	SIZE_CHECK(v->cbind[1], kpnp_client_bind(api_real_client_fresh(), v->cbind, 2u), KPNP_OK);
	api_real_client_end();
	SIZE_CHECK(v->ext[1], kpnp_client_create(&v->ccfg, &co), KPNP_E_NOMEM);
	SIZE_CHECK(v->ext[1], kpnp_server_create(&v->scfg, &so), KPNP_E_NOMEM);
	api_real_server_end();
}

/* kpnp_strided_at: element i at base + i * the first element's size, whatever the caller's sizeof. */
static void strided_at(void)
{
	fixture *v = fresh();
	newer_class_desc newer[3];

	TEST_CHECK(kpnp_strided_at(v->ext, 0u) == (const void *)&v->ext[0]);
	TEST_CHECK(kpnp_strided_at(v->ext, 1u) == (const void *)&v->ext[1]);
	memset(newer, 0, sizeof newer);
	newer[0].d.size = SZ(newer[0]);
	TEST_CHECK(kpnp_strided_at(&newer[0].d, 2u) == (const void *)&newer[2].d);
}

/* ---- stubs_not_implemented ----
   The calls of the replication areas have their stub lines in tests/api/test_api_<area>.c, and the manifest and the
   file calls theirs in tests/api/test_api_files.c. */

static void stubs_server(fixture *v)
{
	kpnp_server *s = api_real_server();
	kpnp_server *out = s;

	EXPECT(kpnp_server_create(&v->scfg, &out), KPNP_E_NOMEM);
	TEST_CHECK(out == NULL);
	EXPECT(kpnp_server_connect(s, &v->req, T0, &v->ans), KPNP_E_STATE); /* no level begun */
	EXPECT(kpnp_server_cancel(s, C1), KPNP_E_CLOSED);
	EXPECT(kpnp_server_datagram(s, &v->addr, good_bytes(v), T0), KPNP_NOT_MINE);
	EXPECT(kpnp_server_classes(s, v->cdesc, 2u), KPNP_E_STATE); /* no level begun */
	EXPECT(kpnp_server_level_begin(s, &v->level), KPNP_OK);
	EXPECT(kpnp_server_classes(s, v->cdesc, 2u), KPNP_OK);
	EXPECT(kpnp_server_classes(s, NULL, 0u), KPNP_OK);
	EXPECT(kpnp_server_level(s, C1, kpnp_entity_of(1u)), KPNP_E_CLOSED);
	EXPECT(kpnp_server_conn_stats(s, C1, &v->stats), KPNP_E_CLOSED);
	EXPECT(kpnp_server_param(s, C1, &v->param), KPNP_E_CLOSED);
	EXPECT(kpnp_server_close(s, C1, kpnp_close_reason_of(KPNP_CLOSE_RESTART), "back soon"), KPNP_E_CLOSED);
	EXPECT(kpnp_server_poll(s, C1, T0, &v->outgoing, &v->to), KPNP_E_CLOSED);
	EXPECT(kpnp_server_next_event(s, &v->sev), KPNP_EMPTY);
	TEST_CHECK(kpnp_time_eq(kpnp_server_wake(s), kpnp_time_of(KPNP_TIME_NEVER)));
	EXPECT(kpnp_server_connect(s, &v->req, T0, &v->ans), KPNP_OK); /* a level begun */
	TEST_CHECK(v->ans.kind == KPNP_ANS_ACCEPT && kpnp_conn_id_valid(v->ans.conn));
	EXPECT(kpnp_server_level(s, v->ans.conn, kpnp_entity_of(1u)), KPNP_E_STATE); /* no datagram received yet */
	api_real_server_end();
}

static void stubs_client(fixture *v)
{
	kpnp_client *c = api_client();
	kpnp_client *out = c;

	EXPECT(kpnp_client_create(&v->ccfg, &out), KPNP_E_NOMEM); /* the fixture's allocator gives nothing */
	TEST_CHECK(out == NULL);
	c = api_real_client_fresh();
	TEST_ASSERT(c != NULL);
	EXPECT(kpnp_client_bind(c, v->cbind, 2u), KPNP_OK);
	EXPECT(kpnp_client_answer(c, &v->ain, T0, &v->aout), KPNP_E_STATE); /* before the connect word */
	EXPECT(kpnp_client_connect_word(c, 100u, &v->word), KPNP_OK);
	TEST_CHECK(v->word.len == 6u && strcmp(v->word.text, "kpnp=1") == 0);
	EXPECT(kpnp_client_bind(c, v->cbind, 2u), KPNP_E_STATE); /* after the connect word */
	EXPECT(kpnp_client_answer(c, &v->ain, T0, &v->aout), KPNP_OK);
	TEST_CHECK(v->aout.kind == KPNP_AOUT_IGNORED);
	EXPECT(kpnp_client_datagram(c, good_bytes(v), T0), KPNP_E_STATE); /* no accepting answer yet */
	EXPECT(kpnp_client_class_field(c, K1, 0u, &v->finfo), KPNP_E_STATE); /* no level */
	EXPECT(kpnp_client_conn_stats(c, &v->stats), KPNP_E_STATE); /* no accepting answer yet */
	EXPECT(kpnp_client_enter(c, kpnp_level_serial_of(1u)), KPNP_E_STATE); /* not connected */
	EXPECT(kpnp_client_console(c, "say hi"), KPNP_E_STATE);
	EXPECT(kpnp_client_userinfo(c, "\\name\\x"), KPNP_E_STATE);
	EXPECT(kpnp_client_param(c, &v->param), KPNP_E_STATE);
	EXPECT(kpnp_client_poll(c, T0, &v->outgoing), KPNP_EMPTY);
	EXPECT(kpnp_client_next_event(c, &v->cev), KPNP_EMPTY);
	TEST_CHECK(kpnp_time_eq(kpnp_client_wake(c), kpnp_time_of(KPNP_TIME_NEVER)));
	/* a close before the answer: the CLOSED event at once, nothing sent, then the attempt is over */
	EXPECT(kpnp_client_close(c, kpnp_close_reason_of(KPNP_CLOSE_PROTOCOL), "bad legacy unit"), KPNP_OK);
	EXPECT(kpnp_client_poll(c, T0, &v->outgoing), KPNP_EMPTY);
	EXPECT(kpnp_client_next_event(c, &v->cev), KPNP_OK);
	TEST_CHECK(v->cev.kind == KPNP_CEV_CLOSED && v->cev.u.closed.cause == KPNP_CAUSE_CALLER);
	EXPECT(kpnp_client_poll(c, T0, &v->outgoing), KPNP_E_CLOSED);
	api_real_client_end();
}

static void stubs_codec(fixture *v)
{
	size_t n;
	kpnp_mspan buf = kpnp_mspan_of(v->bytes, sizeof v->bytes);

	EXPECT(kpnp_stuffed_next(&v->sit, &v->scmd), KPNP_EMPTY);
	EXPECT(kpnp_gamedata_read(good_bytes(v), &v->item, &n), KPNP_E_MALFORMED);
	EXPECT(kpnp_gamedata_write(&v->item, buf, &n), KPNP_OK);
}

static void stubs_not_implemented(void)
{
	stubs_server(fresh());
	stubs_client(fresh());
	stubs_codec(fresh());
}

/* ---- destroy_null ---- */

static void destroy_null(void)
{
	kpnp_server_destroy(NULL);
	kpnp_client_destroy(NULL);
	TEST_CHECK(1);
}

/* ---- begin_checks_the_iterators ---- */

/* begin checks the size and pad the caller set, never writes a size, and sets the rest to walk. */
static void begin_checks_the_iterators(void)
{
	fixture *v = fresh();
	kpnp_span text = kpnp_span_of(v->bytes, 3u);

	EXPECT(kpnp_frame_begin(&v->fit, text), KPNP_OK);
	TEST_CHECK(v->fit.rest.p == v->bytes && v->fit.rest.n == 3u);
	EXPECT(kpnp_stuffed_begin(&v->sit, text), KPNP_OK);
	TEST_CHECK(v->sit.rest.p == v->bytes && v->sit.rest.n == 3u);
	EXPECT(kpnp_split_begin(&v->split, text), KPNP_OK);
	TEST_CHECK(v->split.rest.p == v->bytes && v->split.rest.n == 3u);
	v->fit.size = 0u;
	v->sit.size = SZ(v->sit) + 1u;
	EXPECT(kpnp_frame_begin(&v->fit, text), KPNP_E_STRUCT_SIZE);
	EXPECT(kpnp_stuffed_begin(&v->sit, text), KPNP_E_STRUCT_SIZE);
	TEST_CHECK(v->fit.size == 0u && v->sit.size == SZ(v->sit) + 1u);
	init_all(v);
	v->fit.pad = 1u;
	v->sit.pad = 1u;
	EXPECT(kpnp_frame_begin(&v->fit, text), KPNP_E_INVALID);
	EXPECT(kpnp_stuffed_begin(&v->sit, text), KPNP_E_INVALID);
}

/* ---- path_check_is_public ---- */

/* 12.5: the one constructor of kpnp_path is exported: a manifest path made by hand (as a FILE_WANT event gives one)
   is checked, and a refused one leaves *out untouched. */
static void path_check_is_public(void)
{
	kpnp_manifest_path m;
	kpnp_path p;

	memset(&m, 0, sizeof m);
	memset(&p, 0, sizeof p);
	m.len = 13u;
	memcpy(m.text, "maps/test.bsp", 13u);
	EXPECT(kpnp_path_check(&m, &p), KPNP_OK);
	TEST_CHECK(p.len == 13u && memcmp(p.text, "maps/test.bsp", 13u) == 0);
	m.len = 7u;
	memcpy(m.text, "../x.ab", 7u);
	EXPECT(kpnp_path_check(&m, &p), KPNP_E_MALFORMED);
	TEST_CHECK(p.len == 13u);
	EXPECT(kpnp_path_check(NULL, &p), KPNP_E_INVALID);
}

/* ---- server_due ---- */

/* 5.5: kpnp_server_due refuses its arguments without writing *n; a server with no connection has none due; a
   pending connection is listed at its five seconds and not before, and with no room KPNP_E_BUFFER gives the count;
   a later now is only compared; the count is never above max_connections + max_pending (1 and its default 1 on
   the real server). */
static void server_due_lists(void)
{
	fixture *v = fresh();
	const kpnp_time_us t1 = kpnp_time_of(1000000u);
	const kpnp_time_us t2 = kpnp_time_of(6000000u); /* t1 + 5 s: the pending connection's five seconds */
	kpnp_conn_id ids[4];
	size_t n = 99u;
	kpnp_server *s;

	api_real_server_end(); /* a new server: no connection, no time given yet */
	s = api_real_server();
	TEST_ASSERT(s != NULL);
	EXPECT(kpnp_server_due(NULL, T0, ids, 4u, &n), KPNP_E_INVALID);
	EXPECT(kpnp_server_due(s, T0, ids, 4u, NULL), KPNP_E_INVALID);
	EXPECT(kpnp_server_due(s, T0, NULL, 1u, &n), KPNP_E_INVALID);
	TEST_CHECK(n == 99u);
	EXPECT(kpnp_server_due(s, T0, NULL, 0u, &n), KPNP_OK);
	TEST_CHECK(n == 0u);
	v->addr.port = 27910u;
	s = real_level(v);
	EXPECT(kpnp_server_connect(s, &v->req, t1, &v->ans), KPNP_OK);
	TEST_ASSERT(v->ans.kind == KPNP_ANS_ACCEPT);
	n = 99u;
	EXPECT(kpnp_server_due(s, T0, ids, 4u, &n), KPNP_E_INVALID); /* earlier than the latest */
	TEST_CHECK(n == 99u);
	memset(ids, 0, sizeof ids);
	EXPECT(kpnp_server_due(s, t1, ids, 4u, &n), KPNP_OK);
	TEST_CHECK(n == 0u);
	EXPECT(kpnp_server_due(s, t2, ids, 4u, &n), KPNP_OK);
	TEST_CHECK(n == 1u && kpnp_conn_id_eq(ids[0], v->ans.conn));
	n = 99u;
	EXPECT(kpnp_server_due(s, t2, NULL, 0u, &n), KPNP_E_BUFFER);
	TEST_CHECK(n == 1u);
	EXPECT(kpnp_server_due(s, t1, ids, 4u, &n), KPNP_OK); /* t2 was only compared */
	TEST_CHECK(n == 0u);
	api_real_server_end();
}

/* ---- the demo calls ---- */

/* 13: a client that never recorded has no figures to give; the arguments are refused first. */
static void client_demo_stats_before_start(void)
{
	kpnp_demo_rec_stats st;
	kpnp_client *c = api_real_client();

	TEST_ASSERT(c != NULL);
	memset(&st, 0, sizeof st);
	st.size = SZ(st);
	EXPECT(kpnp_client_demo_stats(NULL, &st), KPNP_E_INVALID);
	EXPECT(kpnp_client_demo_stats(c, NULL), KPNP_E_INVALID);
	EXPECT(kpnp_client_demo_stats(c, &st), KPNP_E_STATE);
	api_real_client_end();
}

/* 13: a new player has no event waiting, and *demo_time is left as it was. The player's limits are the fixture's
   client limits without the connection's members, over the malloc adapter. */
static void demo_peek_on_new_player(void)
{
	fixture *v = fresh();
	kpnp_demo_player_config cfg;
	kpnp_limits lim = v->clim;
	kpnp_allocator alloc;
	kpnp_demo_player *p = NULL;
	kpnp_time_us t = kpnp_time_of(7u);

	lim.mtu = 0u;
	lim.rate = kpnp_rate_of(0u);
	lim.window = 0u;
	lim.max_message = 0u;
	lim.ack_delay = kpnp_dur_of(0u);
	kpnp_malloc_alloc_init(&alloc);
	memset(&cfg, 0, sizeof cfg);
	cfg.size = SZ(cfg);
	cfg.limits = &lim;
	cfg.alloc = &alloc;
	cfg.level_arena_budget = (size_t)(lim.max_table_bytes + lim.max_manifest) + 65536u; /* the floor */
	TEST_ASSERT(kpnp_demo_player_create(&cfg, &p) == KPNP_OK && p != NULL);
	EXPECT(kpnp_demo_player_peek_time(NULL, &t), KPNP_E_INVALID);
	EXPECT(kpnp_demo_player_peek_time(p, NULL), KPNP_E_INVALID);
	EXPECT(kpnp_demo_player_peek_time(p, &t), KPNP_EMPTY);
	TEST_CHECK(kpnp_time_eq(t, kpnp_time_of(7u)));
	kpnp_demo_player_destroy(p);
}

/* ---- the server's event at each size, and a fresh field, on a real pair ---- */

#define PAIR_T kpnp_time_of(1000000u)

/* The first size of kpnp_server_event, every library's since API v1: up to u. */
#define SEV_FIRST ((uint32_t)offsetof(kpnp_server_event, acked))

/* A real server and a real client joined through the public calls alone, the client at 127.0.0.1. */
typedef struct api_pair {
	kpnp_server *s;
	kpnp_client *c;
	kpnp_addr from;
	kpnp_conn_id cid;
} api_pair;

/* The server's classes: "Thing" (1, kind 1), "Hero" (2, kind 2) and "Pad" (3, kind 4), the classes a level needs
   before it is sent; each has one field, "Count" (a U32 at offset 0), which Thing declares with flags. */
static kpnp_result pair_classes(kpnp_server *s, uint64_t flags)
{
	static const char *const names[3] = {"Thing", "Hero", "Pad"};
	static const uint64_t kinds[3] = {KPNP_KIND_ENTITY, KPNP_KIND_PLAYER, KPNP_KIND_INPUT};
	static kpnp_field_bind f;
	static kpnp_field_desc d[3];
	kpnp_class_desc c[3];
	size_t i;

	memset(&f, 0, sizeof f);
	f.size = SZ(f);
	f.ctype = KPNP_CT_U32;
	f.name = "Count";
	f.count = 1u;
	memset(d, 0, sizeof d);
	memset(c, 0, sizeof c);
	for (i = 0u; i < 3u; i++) {
		d[i].size = SZ(d[i]);
		d[i].bind = &f;
		c[i].size = SZ(c[i]);
		c[i].id = kpnp_class_id_of((uint32_t)i + 1u);
		c[i].kind = kinds[i];
		c[i].name = names[i];
		c[i].row_size = 4u;
		c[i].fields = &d[i];
		c[i].field_count = 1u;
	}
	d[0].flags = flags;
	return kpnp_server_classes(s, c, 3u);
}

/* Every datagram each side has, given to the other, rounds times. */
static void pair_pump(api_pair *p, size_t rounds)
{
	uint8_t buf[1400];
	kpnp_outgoing o;
	kpnp_addr to;
	size_t k;

	for (k = 0u; k < rounds; k++) {
		memset(&o, 0, sizeof o);
		o.size = SZ(o);
		o.buf = kpnp_mspan_of(buf, sizeof buf);
		while (kpnp_client_poll(p->c, PAIR_T, &o) == KPNP_OK) {
			(void)kpnp_server_datagram(p->s, &p->from, kpnp_span_of(buf, o.len), PAIR_T);
		}
		memset(&to, 0, sizeof to);
		to.size = SZ(to);
		while (kpnp_server_poll(p->s, p->cid, PAIR_T, &o, &to) == KPNP_OK) {
			(void)kpnp_client_datagram(p->c, kpnp_span_of(buf, o.len), PAIR_T);
		}
	}
}

/* An open level begun with the class of pair_classes, a connection accepted and its client's first datagrams
   given: the server holds the connection's KPNP_SEV_CONNECTED event, not taken. false when any step fails. */
static bool pair_connected(api_pair *p, uint64_t flags)
{
	kpnp_level_desc lv;
	kpnp_connect_req req;
	kpnp_connect_ans ans;
	kpnp_answer_in in;
	kpnp_answer_out out;
	char line[KPNP_ANSWER_TEXT_MAX + 16u];

	memset(p, 0, sizeof *p);
	p->s = api_real_server();
	p->c = api_real_client();
	memset(&lv, 0, sizeof lv);
	lv.size = SZ(lv);
	lv.flags = KPNP_LEVEL_OPEN;
	lv.tick_len = kpnp_dur_of(100000u);
	lv.game = "main";
	lv.map = "test";
	lv.title = "Test";
	lv.movement = "kp.pmove";
	p->from.size = SZ(p->from);
	p->from.family = KPNP_AF_IPV4;
	p->from.ip[0] = 127u;
	p->from.ip[3] = 1u;
	p->from.port = 27910u;
	memset(&req, 0, sizeof req);
	req.size = SZ(req);
	req.request = kpnp_span_of(connect_request, sizeof connect_request - 1u);
	req.from = &p->from;
	memset(&ans, 0, sizeof ans);
	ans.size = SZ(ans);
	if (p->s == NULL || p->c == NULL || kpnp_server_level_begin(p->s, &lv) != KPNP_OK ||
	    pair_classes(p->s, flags) != KPNP_OK || kpnp_server_connect(p->s, &req, PAIR_T, &ans) != KPNP_OK ||
	    ans.kind != KPNP_ANS_ACCEPT) {
		return false;
	}
	p->cid = ans.conn;
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): the next copy adds the tokens and the zero */
	memcpy(line, "client_connect", 14u);
	memcpy(line + 14u, ans.text, (size_t)ans.len + 1u);
	memset(&in, 0, sizeof in);
	in.size = SZ(in);
	in.kind = KPNP_AIN_CLIENT_CONNECT;
	in.line = line;
	memset(&out, 0, sizeof out);
	out.size = SZ(out);
	if (kpnp_client_answer(p->c, &in, PAIR_T, &out) != KPNP_OK || out.kind != KPNP_AOUT_KPNP) {
		return false;
	}
	pair_pump(p, 1u);
	return true;
}

static void pair_end(void)
{
	api_real_client_end();
	api_real_server_end();
}

/* The connection's CONNECTED event taken with the size given, into a buffer of 0xA5 longer than the struct: the
   library writes exactly that many bytes and keeps the size, and the members after u that the size holds are
   zero. */
static void connected_at_size(uint32_t size)
{
	union {
		kpnp_server_event ev;
		unsigned char b[sizeof(kpnp_server_event) + 8u];
	} buf;
	api_pair p;
	size_t i;
	bool guard = true;

	TEST_ASSERT(pair_connected(&p, 0u));
	memset(&buf, 0xA5, sizeof buf);
	buf.ev.size = size;
	EXPECT(kpnp_server_next_event(p.s, &buf.ev), KPNP_OK);
	TEST_CHECK_(buf.ev.size == size, "size %u kept", (unsigned)size);
	TEST_CHECK(buf.ev.kind == KPNP_SEV_CONNECTED && kpnp_conn_id_eq(buf.ev.conn, p.cid));
	for (i = size; i < sizeof buf.b; i++) {
		guard = guard && buf.b[i] == 0xA5u;
	}
	TEST_CHECK_(guard, "size %u: nothing written past it", (unsigned)size);
	if (size >= SEV_FIRST + 8u) {
		TEST_CHECK(buf.ev.acked.v == 0u);
	}
	if (size >= SEV_FIRST + 16u) {
		TEST_CHECK(buf.ev.acked_tick.v == 0u);
	}
	if (size >= SEV_FIRST + 24u) {
		TEST_CHECK(buf.ev.acked_known == 0u && buf.ev.pad_end == 0u);
	}
	pair_end();
}

/* tb:TB7: kpnp_server_next_event takes every size from API v1's (up to u) to the struct's own in steps of 8, and
   writes exactly the size set: the first, the first with acked, the first with acked and acked_tick, and the
   whole struct, whose members after u are zero for an event other than an INPUT. */
static void server_event_sizes_accepted(void)
{
	TEST_CHECK(SEV_FIRST + 24u == sizeof(kpnp_server_event));
	connected_at_size(SEV_FIRST);
	connected_at_size(SEV_FIRST + 8u);
	connected_at_size(SEV_FIRST + 16u);
	connected_at_size((uint32_t)sizeof(kpnp_server_event));
}

/* tb:TB7: a size that is not a multiple of 8, below the first or above the struct's is KPNP_E_STRUCT_SIZE, the
   struct is left as it was, and the event stays for a call with a size the library takes. */
static void server_event_sizes_refused(void)
{
	const uint32_t now = (uint32_t)sizeof(kpnp_server_event);
	const uint32_t bad[] = {0u, 8u, SEV_FIRST - 8u, SEV_FIRST + 4u, SEV_FIRST + 12u, now - 4u, now + 8u, now + 1u,
	                        0xFFFFFFF8u};
	kpnp_server_event ev;
	api_pair p;
	size_t i;

	TEST_ASSERT(pair_connected(&p, 0u));
	for (i = 0u; i < COUNT_OF(bad); i++) {
		unsigned char before[sizeof ev];
		unsigned char after[sizeof ev];

		memset(&ev, 0xA5, sizeof ev);
		ev.size = bad[i];
		memcpy(before, &ev, sizeof ev);
		EXPECT(kpnp_server_next_event(p.s, &ev), KPNP_E_STRUCT_SIZE);
		memcpy(after, &ev, sizeof ev); /* its bytes, padding included: the call wrote none of them */
		TEST_CHECK_(memcmp(before, after, sizeof ev) == 0, "size %u: untouched", (unsigned)bad[i]);
	}
	memset(&ev, 0, sizeof ev);
	ev.size = now;
	EXPECT(kpnp_server_next_event(p.s, &ev), KPNP_OK);
	TEST_CHECK(ev.kind == KPNP_SEV_CONNECTED);
	pair_end();
}

/* 7.2, 8.2: KPNP_FIELD_FRESH is bit 1. A class whose field carries it is declared as any other, and the client that
   reads its CLASSDEF gives the field's flags as the server declared them. */
static void fresh_field_declared(void)
{
	const uint64_t flags = KPNP_FIELD_FRESH;
	kpnp_server_event ev;
	kpnp_field_info info;
	api_pair p;

	TEST_CHECK(KPNP_FIELD_FRESH == 2u && KPNP_FIELD_EXACT == 1u);
	TEST_ASSERT(pair_connected(&p, flags));
	memset(&ev, 0, sizeof ev);
	ev.size = SZ(ev);
	EXPECT(kpnp_server_next_event(p.s, &ev), KPNP_OK);
	TEST_CHECK(ev.kind == KPNP_SEV_CONNECTED);
	EXPECT(kpnp_server_level(p.s, p.cid, kpnp_entity_of(1u)), KPNP_OK);
	pair_pump(&p, 4u);
	memset(&info, 0, sizeof info);
	info.size = SZ(info);
	EXPECT(kpnp_client_class_field(p.c, kpnp_class_id_of(1u), 0u, &info), KPNP_OK);
	TEST_CHECK_(info.flags == flags, "flags %llu", (unsigned long long)info.flags);
	pair_end();
}

/* ---- event_kinds_distinct ---- */

/* The kinds as the generated list has them (every KPNP_SEV_* and KPNP_CEV_* of kpnp.h): 1, 2, ... in order, with no
   gap and none twice. The test counts them itself: the header names no highest kind, because a newer library may
   deliver more. */
static void kinds_dense(const int *kinds, size_t n, const char *side)
{
	size_t i;

	TEST_CHECK_(n > 0u, "%s has kinds", side);
	for (i = 0u; i < n; i++) {
		TEST_CHECK_(kinds[i] == (int)(i + 1u), "%s kind %u is %d", side, (unsigned)(i + 1u), kinds[i]);
	}
}

static void event_kinds_distinct(void)
{
	static const int sev[] = KPNP_LAYOUT_SEV_KINDS;
	static const int cev[] = KPNP_LAYOUT_CEV_KINDS;

	static const int cause[] = {KPNP_CAUSE_PEER,     KPNP_CAUSE_CALLER,      KPNP_CAUSE_PROTOCOL,
	                            KPNP_CAUSE_TIMEOUT, KPNP_CAUSE_CANNOT_HOLD, KPNP_CAUSE_FILE};

	kinds_dense(sev, COUNT_OF(sev), "server");
	kinds_dense(cev, COUNT_OF(cev), "client");
	kinds_dense(cause, COUNT_OF(cause), "close cause");
}

/* ---- KPNP_API_REVISION 3 ---- */

/* 8.1: kpnp_server_tick takes kpnp_rows of the size before afresh and of the struct's own, and no size between,
   which would hold part of a pointer; below the first or above the struct's is refused too. Before a level is begun
   an accepted size gives KPNP_E_STATE, after the size is judged. */
static void server_tick_rows_sizes(void)
{
	fixture *v = fresh();
	kpnp_server *s = api_real_server();
	const uint32_t first = (uint32_t)offsetof(kpnp_rows, afresh);
	const uint32_t now = SZ(v->rows);
	uint32_t sz;

	TEST_ASSERT(s != NULL);
	v->rows.afresh = NULL;
	for (sz = 0u; sz <= now + 8u; sz++) {
		kpnp_result want = (sz == first || sz == now) ? KPNP_E_STATE : KPNP_E_STRUCT_SIZE;

		v->rows.size = sz;
		TEST_CHECK_(kpnp_server_tick(s, kpnp_tick_of(1u), &v->rows) == want, "size %u", (unsigned)sz);
	}
	api_real_server_end();
}

/* The most extensions a HELLO lists (4.7). */
#define EXT_MAX 32u

/* The result of creating a player with cfg, which is then destroyed. */
static kpnp_result demo_create_once(const kpnp_demo_player_config *cfg)
{
	kpnp_demo_player *p = NULL;
	kpnp_result r = kpnp_demo_player_create(cfg, &p);

	kpnp_demo_player_destroy(p);
	return r;
}

static kpnp_limits g_dlim;
static kpnp_allocator g_dalloc;
static kpnp_demo_player_config g_dcfg;

/* The player's configuration of the fixture: its client limits without the connection's members, over the malloc
   adapter, the floor for its arena, no list of extensions. */
static void demo_config_new(const fixture *v)
{
	g_dlim = v->clim;
	g_dlim.mtu = 0u;
	g_dlim.rate = kpnp_rate_of(0u);
	g_dlim.window = 0u;
	g_dlim.max_message = 0u;
	g_dlim.ack_delay = kpnp_dur_of(0u);
	kpnp_malloc_alloc_init(&g_dalloc);
	memset(&g_dcfg, 0, sizeof g_dcfg);
	g_dcfg.size = SZ(g_dcfg);
	g_dcfg.limits = &g_dlim;
	g_dcfg.alloc = &g_dalloc;
	g_dcfg.level_arena_budget = (size_t)(g_dlim.max_table_bytes + g_dlim.max_manifest) + 65536u; /* the floor */
}

/* 13: kpnp_demo_player_create takes the configuration of the size before the list of extensions and of the struct's
   own, and no size between; the first size reads no list. */
static void demo_config_sizes(void)
{
	fixture *v = fresh();
	kpnp_ext_offer list[2];
	const uint32_t first = (uint32_t)offsetof(kpnp_demo_player_config, ext);
	uint32_t sz;

	demo_config_new(v);
	memcpy(list, v->ext, sizeof list);
	for (sz = 0u; sz <= SZ(g_dcfg) + 8u; sz++) {
		kpnp_demo_player *p = NULL;
		kpnp_result want = (sz == first || sz == SZ(g_dcfg)) ? KPNP_OK : KPNP_E_STRUCT_SIZE;

		g_dcfg.size = sz;
		g_dcfg.ext = sz == SZ(g_dcfg) ? NULL : list; /* a list the first size does not read: its count is wrong */
		g_dcfg.ext_count = sz == SZ(g_dcfg) ? 0u : 3u;
		TEST_CHECK_(kpnp_demo_player_create(&g_dcfg, &p) == want, "size %u", (unsigned)sz);
		TEST_CHECK((p != NULL) == (want == KPNP_OK));
		kpnp_demo_player_destroy(p);
	}
}

/* 13: the player's list of extensions is judged as a client's: a NULL list with a count, a name twice, a name off the
   syntax of 4.7, a needs_block other than 0 or 1, KP_DRAFT_HASHFETCH_1 with a block and more than 32 entries are
   KPNP_E_INVALID; the same name without a block, and 32 names, are lists. */
static void demo_config_list(void)
{
	fixture *v = fresh();
	kpnp_ext_offer many[EXT_MAX + 1u];
	char names[EXT_MAX + 1u][16];
	kpnp_ext_offer list[2];
	unsigned c;
	size_t i;

	demo_config_new(v);
	g_dcfg.ext = list;
	g_dcfg.ext_count = 2u;
	for (c = 0u; c < 6u; c++) {
		memcpy(list, v->ext, sizeof list);
		list[1].needs_block = c == 3u ? 2u : list[1].needs_block;
		list[1].name = c == 1u ? list[0].name : c == 2u ? "NO SPACES ALLOWED" : list[1].name;
		if (c == 5u) {
			list[1].name = "KP_DRAFT_HASHFETCH_1"; /* numbers nothing: no block (4.7, 12.4) */
			list[1].needs_block = 1u;
		}
		g_dcfg.ext = c == 4u ? NULL : list;
		TEST_CHECK_(demo_create_once(&g_dcfg) == (c == 0u ? KPNP_OK : KPNP_E_INVALID), "list case %u", c);
	}
	g_dcfg.ext = list;
	list[1].name = "KP_DRAFT_HASHFETCH_1";
	list[1].needs_block = 0u;
	EXPECT(demo_create_once(&g_dcfg), KPNP_OK);
	memset(many, 0, sizeof many);
	for (i = 0u; i < COUNT_OF(many); i++) {
		many[i].size = SZ(many[i]);
		memcpy(names[i], "KP_DRAFT_N00_1", 15u); /* with its zero */
		names[i][10] = (char)('0' + i / 10u);
		names[i][11] = (char)('0' + i % 10u);
		many[i].name = names[i];
	}
	g_dcfg.ext = many;
	g_dcfg.ext_count = EXT_MAX; /* the most a HELLO lists is taken, one more is not */
	EXPECT(demo_create_once(&g_dcfg), KPNP_OK);
	g_dcfg.ext_count = EXT_MAX + 1u;
	EXPECT(demo_create_once(&g_dcfg), KPNP_E_INVALID);
}

/* 4.7: kpnp_server_ext_send and kpnp_client_ext_send judge their message before they look at the connection: a NULL
   message, a size other than the struct's, a pad that is not zero, an offset above 31, a place that is not one of
   the three (and, for a client, not stream 1: it has none), a NULL name and a NULL body with a length are refused
   as invalid, and the same message without the fault gets the connection's answer: KPNP_E_CLOSED from a server
   that has no such connection, KPNP_E_STATE from a client not yet connected. Each refusal is checked beside that
   control, so that it fails when its check is missing. */
static void ext_send_arguments(void)
{
	kpnp_ext_msg_out m;
	kpnp_server *s = api_real_server();
	kpnp_client *c = api_real_client_fresh();
	static const uint32_t bad_place[] = {0u, 3u, 5u, 6u, 7u, 8u, 0xFFFFFFFFu};
	size_t i;

	TEST_ASSERT(s != NULL && c != NULL);
	memset(&m, 0, sizeof m);
	m.size = SZ(m);
	m.ext = "KP_DRAFT_TEST_2";
	m.offset = 1u;
	m.place = KPNP_EXT_STREAM0;
	EXPECT(kpnp_server_ext_send(s, C1, &m), KPNP_E_CLOSED);
	EXPECT(kpnp_client_ext_send(c, &m), KPNP_E_STATE);
	INVALID(kpnp_server_ext_send(s, C1, NULL));
	INVALID(kpnp_client_ext_send(c, NULL));
	INVALID(kpnp_server_ext_send(NULL, C1, &m));
	INVALID(kpnp_client_ext_send(NULL, &m));
	INVALID(kpnp_server_ext_send(s, C0, &m));
	SIZE_CHECK(m, kpnp_server_ext_send(s, C1, &m), KPNP_E_CLOSED);
	SIZE_CHECK(m, kpnp_client_ext_send(c, &m), KPNP_E_STATE);
	BAD_VALUE_CHECK(m, pad, 1u, kpnp_server_ext_send(s, C1, &m), KPNP_E_CLOSED);
	BAD_VALUE_CHECK(m, pad, 1u, kpnp_client_ext_send(c, &m), KPNP_E_STATE);
	BAD_VALUE_CHECK(m, offset, 32u, kpnp_server_ext_send(s, C1, &m), KPNP_E_CLOSED);
	BAD_VALUE_CHECK(m, offset, 32u, kpnp_client_ext_send(c, &m), KPNP_E_STATE);
	for (i = 0u; i < COUNT_OF(bad_place); i++) {
		BAD_VALUE_CHECK(m, place, bad_place[i], kpnp_server_ext_send(s, C1, &m), KPNP_E_CLOSED);
		BAD_VALUE_CHECK(m, place, bad_place[i], kpnp_client_ext_send(c, &m), KPNP_E_STATE);
	}
	BAD_VALUE_CHECK(m, place, (uint32_t)KPNP_EXT_STREAM1, kpnp_client_ext_send(c, &m), KPNP_E_STATE);
	m.place = KPNP_EXT_STREAM1; /* a server has a stream 1: only the client's is refused */
	EXPECT(kpnp_server_ext_send(s, C1, &m), KPNP_E_CLOSED);
	m.place = KPNP_EXT_DIRECT;
	EXPECT(kpnp_server_ext_send(s, C1, &m), KPNP_E_CLOSED);
	EXPECT(kpnp_client_ext_send(c, &m), KPNP_E_STATE);
	m.place = KPNP_EXT_STREAM0;
	BAD_VALUE_CHECK(m, ext, NULL, kpnp_server_ext_send(s, C1, &m), KPNP_E_CLOSED);
	BAD_VALUE_CHECK(m, ext, NULL, kpnp_client_ext_send(c, &m), KPNP_E_STATE);
	BAD_VALUE_CHECK(m, body, kpnp_span_of(NULL, 1u), kpnp_server_ext_send(s, C1, &m), KPNP_E_CLOSED);
	BAD_VALUE_CHECK(m, body, kpnp_span_of(NULL, 1u), kpnp_client_ext_send(c, &m), KPNP_E_STATE);
	api_real_client_end();
	api_real_server_end();
}

TEST_LIST = {
	{"layout_asserts", layout_asserts},
	{"null_args_invalid", null_args_invalid},
	{"range_args_invalid", range_args_invalid},
	{"limits_by_side", limits_by_side},
	{"bad_size", bad_size},
	{"pads_must_be_zero", pads_must_be_zero},
	{"strided_arrays", strided_arrays},
	{"strided_at", strided_at},
	{"stubs_not_implemented", stubs_not_implemented},
	{"destroy_null", destroy_null},
	{"begin_checks_the_iterators", begin_checks_the_iterators},
	{"path_check_is_public", path_check_is_public},
	{"server_due_lists", server_due_lists},
	{"client_demo_stats_before_start", client_demo_stats_before_start},
	{"demo_peek_on_new_player", demo_peek_on_new_player},
	{"event_kinds_distinct", event_kinds_distinct},
	{"server_event_sizes_accepted", server_event_sizes_accepted},
	{"server_event_sizes_refused", server_event_sizes_refused},
	{"fresh_field_declared", fresh_field_declared},
	{"server_tick_rows_sizes", server_tick_rows_sizes},
	{"demo_config_sizes", demo_config_sizes},
	{"demo_config_list", demo_config_list},
	{"ext_send_arguments", ext_send_arguments},
	{NULL, NULL}
};
