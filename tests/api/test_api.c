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
   snapshot, KPNP_OK for tables the fixture's level takes. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "api_test.h"
#include "kpnp_test_count.h"
#include "kpnp/codec.h"
#include "kpnp/kpnp.h"
#include "layout_asserts.h"

#define INVALID(call) EXPECT(call, KPNP_E_INVALID)

/* A connect request as it arrives: the four bytes of all ones, the line, the connect word. */
static const char connect_request[] = "\xff\xff\xff\xff" "connect 32 1234 5678 \"\\name\\x\" kpnp=1\n";

/* ---- fixture: one valid object of every kind, with its size member set ---- */

typedef struct fixture {
	kpnp_limits slim, clim, dlim;
	kpnp_allocator alloc;
	kpnp_random rnd;
	kpnp_server_config scfg;
	kpnp_client_config ccfg;
	kpnp_demo_player_config dcfg;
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
	kpnp_manifest_entry mentry[2];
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
	kpnp_file_ref fref;
	kpnp_file_chunk chunk;
	kpnp_file_answer fans;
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
   own caps, a demo player only what it can hold. */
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
	v->dlim = *c;
	v->dlim.mtu = 0u;
	v->dlim.ack_delay = kpnp_dur_of(0u);
	v->dlim.rate = kpnp_rate_of(0u);
	v->dlim.window = v->dlim.max_message = 0u;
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
	size_t budget = (size_t)(v->clim.max_table_bytes + v->clim.max_manifest);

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
	v->scfg.level_arena_budget = budget;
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
	v->dcfg.size = SZ(v->dcfg);
	v->dcfg.limits = &v->dlim;
	v->dcfg.alloc = &v->alloc;
	v->dcfg.level_arena_budget = budget;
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
		v->mentry[i].size = SZ(v->mentry[i]);
		v->mentry[i].path = i == 0u ? "maps/test.bsp" : "pics/test.tga";
		v->mentry[i].flags = i == 0u ? KPNP_MANIFEST_NEEDED | KPNP_MANIFEST_IN_BAND : KPNP_MANIFEST_IN_BAND;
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
	v->fref.size = SZ(v->fref);
	v->fref.serial = kpnp_level_serial_of(1u);
	v->chunk.size = SZ(v->chunk);
	v->chunk.serial = kpnp_level_serial_of(1u);
	v->chunk.data = kpnp_span_of(v->bytes, 4u);
	v->fans.size = SZ(v->fans);
	v->fans.serial = kpnp_level_serial_of(1u);
	v->fans.answer = KPNP_FILE_FETCH;
	v->fans.from = kpnp_file_off_of(100u);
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
	INVALID(kpnp_server_manifest(NULL, v->mentry, 2u));
	INVALID(kpnp_server_manifest(s, NULL, 1u));
	INVALID(kpnp_server_level(NULL, C1, kpnp_entity_of(1u)));
}

/* The structs a struct points to: a NULL pointer where one is required. */
static void null_pointed_to(fixture *v)
{
	kpnp_server *so;
	kpnp_client *co;
	kpnp_demo_player *po;

	/* NOLINTNEXTLINE(bugprone-sizeof-expression): the macro keeps the pointer member's own bytes */
	BAD_VALUE_CHECK(v->scfg, alloc, NULL, kpnp_server_create(&v->scfg, &so), KPNP_E_NOMEM);
	/* NOLINTNEXTLINE(bugprone-sizeof-expression): the macro keeps the pointer member's own bytes */
	BAD_VALUE_CHECK(v->scfg, random, NULL, kpnp_server_create(&v->scfg, &so), KPNP_E_NOMEM);
	/* NOLINTNEXTLINE(bugprone-sizeof-expression): the macro keeps the pointer member's own bytes */
	BAD_VALUE_CHECK(v->ccfg, alloc, NULL, kpnp_client_create(&v->ccfg, &co), KPNP_E_NOMEM);
	/* NOLINTNEXTLINE(bugprone-sizeof-expression): the macro keeps the pointer member's own bytes */
	BAD_VALUE_CHECK(v->ccfg, random, NULL, kpnp_client_create(&v->ccfg, &co), KPNP_E_NOMEM);
	BAD_VALUE(v->dcfg, alloc, NULL, kpnp_demo_player_create(&v->dcfg, &po));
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
	INVALID(kpnp_server_snapshot_due(NULL, C1, T0, &due));
	INVALID(kpnp_server_snapshot_due(s, C1, T0, NULL));
	INVALID(kpnp_server_conn_stats(NULL, C1, &v->stats));
	INVALID(kpnp_server_conn_stats(s, C1, NULL));
	INVALID(kpnp_server_send_event(NULL, C1, &v->evout));
	INVALID(kpnp_server_send_event(s, C1, NULL));
	INVALID(kpnp_server_game_bytes(NULL, C1, &v->gb));
	INVALID(kpnp_server_game_bytes(s, C1, NULL));
	INVALID(kpnp_server_param(NULL, C1, &v->param));
	INVALID(kpnp_server_param(s, C1, NULL));
	INVALID(kpnp_server_file_bytes(NULL, C1, &v->chunk));
	INVALID(kpnp_server_file_bytes(s, C1, NULL));
	INVALID(kpnp_server_file_fail(NULL, C1, &v->fref));
	INVALID(kpnp_server_file_fail(s, C1, NULL));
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
	size_t len;

	INVALID(kpnp_client_file_answer(NULL, &v->fans));
	INVALID(kpnp_client_file_answer(c, NULL));
	INVALID(kpnp_client_file_bytes(NULL, &v->chunk));
	INVALID(kpnp_client_file_bytes(c, NULL));
	INVALID(kpnp_client_file_done(NULL, &v->fref));
	INVALID(kpnp_client_file_done(c, NULL));
	INVALID(kpnp_client_file_fail(NULL, &v->fref));
	INVALID(kpnp_client_file_fail(c, NULL));
	INVALID(kpnp_client_close(NULL, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), ""));
	INVALID(kpnp_client_close(c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), NULL));
	INVALID(kpnp_client_snapshot_read(NULL, kpnp_snap_num_of(1u), &v->rout));
	INVALID(kpnp_client_snapshot_read(c, kpnp_snap_num_of(1u), NULL));
	INVALID(kpnp_client_poll(NULL, T0, &v->outgoing));
	INVALID(kpnp_client_poll(c, T0, NULL));
	INVALID(kpnp_client_next_event(NULL, &v->cev));
	INVALID(kpnp_client_next_event(c, NULL));
	INVALID(kpnp_client_demo_start(NULL));
	INVALID(kpnp_client_demo_take(NULL, kpnp_mspan_of(v->bytes, 1u), &len));
	INVALID(kpnp_client_demo_take(c, kpnp_mspan_of(NULL, 1u), &len));
	INVALID(kpnp_client_demo_take(c, kpnp_mspan_of(v->bytes, 1u), NULL));
	INVALID(kpnp_client_demo_stop(NULL));
}

static void null_demo(fixture *v)
{
	kpnp_demo_player *p = api_demo();
	kpnp_demo_player *out = p;

	INVALID(kpnp_demo_player_create(NULL, &out));
	TEST_CHECK(out == NULL);
	INVALID(kpnp_demo_player_create(&v->dcfg, NULL));
	INVALID(kpnp_demo_player_bind(NULL, v->cbind, 2u));
	INVALID(kpnp_demo_player_bind(p, NULL, 1u));
	INVALID(kpnp_demo_player_feed(NULL, good_bytes(v)));
	INVALID(kpnp_demo_player_feed(p, null_bytes()));
	INVALID(kpnp_demo_player_finish(NULL));
	INVALID(kpnp_demo_player_next_event(NULL, &v->cev));
	INVALID(kpnp_demo_player_next_event(p, NULL));
	TEST_CHECK(kpnp_demo_player_client(NULL) == NULL);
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
	null_demo(fresh());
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
	INVALID(kpnp_server_snapshot_due(s, C0, T0, &due));
	INVALID(kpnp_server_conn_stats(s, C0, &v->stats));
	INVALID(kpnp_server_send_event(s, C0, &v->evout));
	INVALID(kpnp_server_game_bytes(s, C0, &v->gb));
	INVALID(kpnp_server_param(s, C0, &v->param));
	INVALID(kpnp_server_file_bytes(s, C0, &v->chunk));
	INVALID(kpnp_server_file_fail(s, C0, &v->fref));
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
	BAD_VALUE(v->mentry[1], path, NULL, kpnp_server_manifest(s, v->mentry, 2u));
	BAD_VALUE_CHECK(v->level, tick_len, kpnp_dur_of(KPNP_TICK_USEC_MIN - 1u), kpnp_server_level_begin(s, &v->level),
	                KPNP_OK);
	BAD_VALUE_CHECK(v->level, tick_len, kpnp_dur_of(KPNP_TICK_USEC_MAX + 1u), kpnp_server_level_begin(s, &v->level),
	                KPNP_OK);
	BAD_VALUE_CHECK(v->level, game, "", kpnp_server_level_begin(s, &v->level), KPNP_OK);
	BAD_VALUE_CHECK(v->level, movement, NULL, kpnp_server_level_begin(s, &v->level), KPNP_OK);
	BAD_VALUE_CHECK(v->level, move_id, kpnp_span_of(v->bytes, KPNP_MOVE_ID_MAX + 1u),
	                kpnp_server_level_begin(s, &v->level), KPNP_OK);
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
	BAD_VALUE(v->chunk, serial, kpnp_level_serial_of(0u), kpnp_server_file_bytes(s, C1, &v->chunk));
	BAD_VALUE(v->fref, serial, kpnp_level_serial_of(0u), kpnp_server_file_fail(s, C1, &v->fref));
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

/* 12.2, 12.3: an answer of the list, an offset only with a fetch, and a level. */
static void range_file_answer(fixture *v)
{
	kpnp_client *c = api_client();

	BAD_VALUE(v->fans, answer, 0u, kpnp_client_file_answer(c, &v->fans));
	BAD_VALUE(v->fans, answer, KPNP_FILE_SKIP + 1u, kpnp_client_file_answer(c, &v->fans));
	BAD_VALUE(v->fans, answer, KPNP_FILE_HAVE, kpnp_client_file_answer(c, &v->fans)); /* an offset with HAVE */
	BAD_VALUE(v->fans, serial, kpnp_level_serial_of(0u), kpnp_client_file_answer(c, &v->fans));
	v->fans.from = kpnp_file_off_of(0u);
	PASSES(kpnp_client_file_answer(c, &v->fans)); /* a fetch from the start */
	v->fans.answer = KPNP_FILE_SKIP;
	PASSES(kpnp_client_file_answer(c, &v->fans));
	v->fans.answer = KPNP_FILE_HAVE;
	PASSES(kpnp_client_file_answer(c, &v->fans));
	init_all(v);
}

static void range_client_structs(fixture *v)
{
	kpnp_client *c = api_client();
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
	BAD_VALUE(v->cbind[1], class_name, "", kpnp_demo_player_bind(api_demo(), v->cbind, 2u));
	BAD_VALUE_CHECK(v->fbind[1], count, 0u, kpnp_client_bind(api_real_client_fresh(), v->cbind, 2u), KPNP_OK);
	api_real_client_end();
	BAD_VALUE(v->fbind[1], ctype, 0u, kpnp_demo_player_bind(api_demo(), v->cbind, 2u));
	BAD_VALUE_CHECK(v->ceout, cls, kpnp_class_id_of(0u), kpnp_client_cevent(api_real_client(), &v->ceout),
		KPNP_E_STATE);
	BAD_VALUE_CHECK(v->ceout, reliable, 2u, kpnp_client_cevent(api_real_client(), &v->ceout), KPNP_E_STATE);
	v->rout.entities = NULL; /* as BAD_VALUE_CHECK, spelt out: its sizeof of a pointer member is flagged */
	INVALID(kpnp_client_snapshot_read(api_real_client(), kpnp_snap_num_of(1u), &v->rout));
	v->rout.entities = v->ents;
	EXPECT(kpnp_client_snapshot_read(api_real_client(), kpnp_snap_num_of(1u), &v->rout), KPNP_E_STATE);
	api_real_client_end();
	BAD_VALUE(v->fref, serial, kpnp_level_serial_of(0u), kpnp_client_file_done(c, &v->fref));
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
	range_file_answer(fresh());
	range_client_structs(fresh());
	range_gamedata(fresh());
}

/* ---- limits_by_side ---- */

/* 4.5: a server states the members both sides send and its own caps, leaving the other client members zero; a
   client states all of them; a demo player only what it can hold. The level arena holds the caps. */
static void limits_by_side(void)
{
	fixture *v = fresh();
	kpnp_server *s = NULL;
	kpnp_client *c = NULL;
	kpnp_demo_player *p = NULL;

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
	BAD_VALUE(v->dlim, mtu, 1200u, kpnp_demo_player_create(&v->dcfg, &p));
	BAD_VALUE(v->dlim, ack_delay, kpnp_dur_of_ms(25u), kpnp_demo_player_create(&v->dcfg, &p));
	BAD_VALUE(v->dlim, max_entities, 0u, kpnp_demo_player_create(&v->dcfg, &p));
	BAD_VALUE(v->dcfg, level_arena_budget, 1u, kpnp_demo_player_create(&v->dcfg, &p));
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
	BAD_SIZE(v->chunk, kpnp_server_file_bytes(s, C1, &v->chunk));
	BAD_SIZE(v->fref, kpnp_server_file_fail(s, C1, &v->fref));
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
	kpnp_demo_player *p;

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
	BAD_SIZE(v->fans, kpnp_client_file_answer(c, &v->fans));
	BAD_SIZE(v->chunk, kpnp_client_file_bytes(c, &v->chunk));
	SIZE_CHECK(v->rout, kpnp_client_snapshot_read(c, kpnp_snap_num_of(1u), &v->rout), KPNP_E_STATE);
	SIZE_CHECK(v->outgoing, kpnp_client_poll(c, T0, &v->outgoing), KPNP_EMPTY);
	SIZE_CHECK(v->cev, kpnp_client_next_event(c, &v->cev), KPNP_EMPTY);
	BAD_SIZE(v->dcfg, kpnp_demo_player_create(&v->dcfg, &p));
	BAD_SIZE(v->dlim, kpnp_demo_player_create(&v->dcfg, &p));
	BAD_SIZE(v->alloc, kpnp_demo_player_create(&v->dcfg, &p));
	BAD_SIZE(v->cev, kpnp_demo_player_next_event(api_demo(), &v->cev));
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
	kpnp_demo_player *po;

	BAD_VALUE_CHECK(v->scfg, pad, 1u, kpnp_server_create(&v->scfg, &so), KPNP_E_NOMEM);
	BAD_VALUE_CHECK(v->alloc, pad, 1u, kpnp_server_create(&v->scfg, &so), KPNP_E_NOMEM);
	BAD_VALUE_CHECK(v->rnd, pad, 1u, kpnp_server_create(&v->scfg, &so), KPNP_E_NOMEM);
	BAD_VALUE_CHECK(v->ccfg, pad, 1u, kpnp_client_create(&v->ccfg, &co), KPNP_E_NOMEM);
	BAD_VALUE(v->dcfg, pad, 1u, kpnp_demo_player_create(&v->dcfg, &po));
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
	BAD_VALUE(v->mentry[1], pad, 1u, kpnp_server_manifest(s, v->mentry, 2u));
	BAD_VALUE(v->mentry[1], pad_end, 1u, kpnp_server_manifest(s, v->mentry, 2u));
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
	kpnp_client *c = api_client();
	size_t n;

	BAD_VALUE_CHECK(v->cbind[1], pad, 1u, kpnp_client_bind(api_real_client_fresh(), v->cbind, 2u), KPNP_OK);
	BAD_VALUE(v->fbind[1], pad, 1u, kpnp_demo_player_bind(api_demo(), v->cbind, 2u));
	BAD_VALUE_CHECK(v->ceout, pad, 1u, kpnp_client_cevent(api_real_client(), &v->ceout), KPNP_E_STATE);
	BAD_VALUE_CHECK(v->param, pad, 1u, kpnp_client_param(api_real_client(), &v->param), KPNP_E_STATE);
	BAD_VALUE(v->fans, pad, 1u, kpnp_client_file_answer(c, &v->fans));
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
	BAD_SIZE(v->mentry[1], kpnp_server_manifest(s, v->mentry, 2u));
	SIZE_CHECK(v->cbind[1], kpnp_client_bind(api_real_client_fresh(), v->cbind, 2u), KPNP_OK);
	api_real_client_end();
	BAD_SIZE(v->fbind[1], kpnp_demo_player_bind(api_demo(), v->cbind, 2u));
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
   The calls of the replication areas have their stub lines in tests/api/test_api_<area>.c. */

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
	PASSES(kpnp_server_manifest(s, v->mentry, 2u));
	EXPECT(kpnp_server_level(s, C1, kpnp_entity_of(1u)), KPNP_E_CLOSED);
	EXPECT(kpnp_server_conn_stats(s, C1, &v->stats), KPNP_E_CLOSED);
	EXPECT(kpnp_server_param(s, C1, &v->param), KPNP_E_CLOSED);
	PASSES(kpnp_server_file_bytes(s, C1, &v->chunk));
	PASSES(kpnp_server_file_fail(s, C1, &v->fref));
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
	size_t len;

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
	PASSES(kpnp_client_file_answer(c, &v->fans));
	PASSES(kpnp_client_file_bytes(c, &v->chunk));
	PASSES(kpnp_client_file_done(c, &v->fref));
	PASSES(kpnp_client_file_fail(c, &v->fref));
	EXPECT(kpnp_client_poll(c, T0, &v->outgoing), KPNP_EMPTY);
	EXPECT(kpnp_client_next_event(c, &v->cev), KPNP_EMPTY);
	TEST_CHECK(kpnp_time_eq(kpnp_client_wake(c), kpnp_time_of(KPNP_TIME_NEVER)));
	PASSES(kpnp_client_demo_start(c));
	PASSES(kpnp_client_demo_take(c, kpnp_mspan_of(v->bytes, sizeof v->bytes), &len));
	PASSES(kpnp_client_demo_stop(c));
	/* a close before the answer: the CLOSED event at once, nothing sent, then the attempt is over */
	EXPECT(kpnp_client_close(c, kpnp_close_reason_of(KPNP_CLOSE_PROTOCOL), "bad legacy unit"), KPNP_OK);
	EXPECT(kpnp_client_poll(c, T0, &v->outgoing), KPNP_EMPTY);
	EXPECT(kpnp_client_next_event(c, &v->cev), KPNP_OK);
	TEST_CHECK(v->cev.kind == KPNP_CEV_CLOSED && v->cev.u.closed.cause == KPNP_CAUSE_CALLER);
	EXPECT(kpnp_client_poll(c, T0, &v->outgoing), KPNP_E_CLOSED);
	api_real_client_end();
}

static void stubs_demo_and_codec(fixture *v)
{
	kpnp_demo_player *p = api_demo();
	kpnp_demo_player *out = p;
	size_t n;
	kpnp_mspan buf = kpnp_mspan_of(v->bytes, sizeof v->bytes);

	PASSES(kpnp_demo_player_create(&v->dcfg, &out));
	TEST_CHECK(out == NULL);
	PASSES(kpnp_demo_player_bind(p, v->cbind, 2u));
	PASSES(kpnp_demo_player_feed(p, good_bytes(v)));
	PASSES(kpnp_demo_player_finish(p));
	PASSES(kpnp_demo_player_next_event(p, &v->cev));
	TEST_CHECK(kpnp_demo_player_client(p) == NULL); /* no client until the player is built */
	EXPECT(kpnp_stuffed_next(&v->sit, &v->scmd), KPNP_EMPTY);
	EXPECT(kpnp_gamedata_read(good_bytes(v), &v->item, &n), KPNP_E_MALFORMED);
	EXPECT(kpnp_gamedata_write(&v->item, buf, &n), KPNP_OK);
}

static void stubs_not_implemented(void)
{
	stubs_server(fresh());
	stubs_client(fresh());
	stubs_demo_and_codec(fresh());
}

/* ---- destroy_null ---- */

static void destroy_null(void)
{
	kpnp_server_destroy(NULL);
	kpnp_client_destroy(NULL);
	kpnp_demo_player_destroy(NULL);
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
	{"event_kinds_distinct", event_kinds_distinct},
	{NULL, NULL}
};
