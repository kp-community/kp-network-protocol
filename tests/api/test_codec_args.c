/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.codec_args: the argument checks of every function of the codec headers under kpnp/codec/ as the library stands:
   a NULL where a pointer is required, a span with a length and no pointer, a size member that is not the struct's,
   a pad that is not zero, a flag that is not 0 or 1, an array whose elements differ. Each function whose arguments
   pass its checks answers API_PASSED (api_test.h), except the functions that are built, whose results are the
   codec's own and are tested for what they do: the walk and writer starts, the arithmetic helpers,
   kpnp_codec_outcome, and every function of prim.h, header.h, frame.h, negotiate.h, class.h, gamebytes.h and
   demofmt.h. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "api_test.h"
#include "kpnp_test_count.h"
#include "kpnp/codec.h"
#include "kpnp/registry.h"
#include "layout_asserts.h"

#define INVALID(call) EXPECT(call, KPNP_E_INVALID)
#define GOOD(call) EXPECT(call, KPNP_OK)

#define BAD_PAD(obj, call) BAD_VALUE_CHECK(obj, pad, 1u, call, API_PASSED)

typedef struct fixture {
	uint8_t bytes[64];
	kpnp_span in;
	kpnp_mspan out;
	size_t n;
	kpnp_bits bits;
	kpnp_span span;
	kpnp_name name;
	kpnp_msg_view msg;
	kpnp_versions vers;
	kpnp_versions vers2;
	kpnp_answer_read ans;
	kpnp_proto_ver pv;
	kpnp_param_iter pit;
	kpnp_param_view pview;
	kpnp_ext_view ext[2];
	kpnp_hello hello;
	kpnp_param pmsg;
	kpnp_close close_msg;
	kpnp_stream stream;
	kpnp_command cmd;
	kpnp_level_serial serial;
	kpnp_fielddef fdef[2];
	kpnp_classdef cdef;
	kpnp_tabledef tdef;
	kpnp_table_env env;
	kpnp_arena arena;
	const kpnp_class *cls_out;
	kpnp_rec_ctx ctx;
	kpnp_record rec;
	kpnp_wval row[4];
	kpnp_wval start[4];
	kpnp_level level;
	kpnp_manifest_item item[2];
	kpnp_manifest_iter mit;
	kpnp_tableset tset;
	kpnp_decl_set set;
	kpnp_decl_cursor cur;
	kpnp_msg_type type;
	kpnp_snap_head sh;
	kpnp_event_head eh;
	kpnp_input_head ih;
	kpnp_cevent_head ch;
	kpnp_body_iter bit;
	kpnp_body_writer bw;
	kpnp_filereq freq;
	kpnp_filedata fdata;
	kpnp_demo_iter dit;
	kpnp_demo_record drec;
	kpnp_path path;
	uint32_t verdict;
	uint32_t rule;
	uint64_t total;
	kpnp_level_serial level_out;
} fixture;

static fixture fx;

/* The objects the library is given: a byte each, never read through. */
static const kpnp_class *some_class(void)
{
	static char obj;

	return (const kpnp_class *)&obj;
}

static kpnp_result table_none(void *user, kpnp_table_id id, kpnp_tabledef *out)
{
	(void)user;
	(void)id;
	(void)out;
	return KPNP_EMPTY;
}

static const kpnp_class *class_none(void *user, kpnp_class_id id)
{
	(void)user;
	(void)id;
	return NULL;
}

static kpnp_result start_none(void *user, uint32_t start, kpnp_entity e, kpnp_class_id want, kpnp_class_id *cls,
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

static kpnp_result manifest_none(void *user, size_t i, kpnp_manifest_item *out)
{
	(void)user;
	(void)i;
	(void)out;
	return KPNP_EMPTY;
}

static kpnp_result table_at_none(void *user, size_t i, kpnp_tabledef *out)
{
	(void)user;
	(void)i;
	(void)out;
	return KPNP_EMPTY;
}

static kpnp_result value_none(void *user, size_t i, kpnp_tableset *out)
{
	(void)user;
	(void)i;
	(void)out;
	return KPNP_EMPTY;
}

static kpnp_result class_at_none(void *user, size_t i, const kpnp_class **out)
{
	(void)user;
	(void)i;
	(void)out;
	return KPNP_EMPTY;
}

static kpnp_result baseline_none(void *user, size_t i, kpnp_baseline_item *out)
{
	(void)user;
	(void)i;
	(void)out;
	return KPNP_EMPTY;
}

/* Valid arguments of every kind, with each size member set. */
static void reset(void)
{
	fixture *v = &fx;
	size_t i;

	memset(v, 0, sizeof *v);
	memset(v->bytes, 'a', sizeof v->bytes);
	v->in = kpnp_span_of(v->bytes, 8u);
	v->out = kpnp_mspan_of(v->bytes, sizeof v->bytes);
	v->msg.size = SZ(v->msg);
	v->vers.size = SZ(v->vers);
	v->vers.count = 1u;
	v->vers.v[0] = kpnp_proto_ver_of(1u);
	v->vers2 = v->vers;
	v->ans.size = SZ(v->ans);
	v->pv = kpnp_proto_ver_of(1u);
	v->pit.size = SZ(v->pit);
	v->pview.size = SZ(v->pview);
	for (i = 0u; i < 2u; i++) {
		v->ext[i].size = SZ(v->ext[i]);
		v->fdef[i].size = SZ(v->fdef[i]);
		v->item[i].size = SZ(v->item[i]);
	}
	v->hello.size = SZ(v->hello);
	v->hello.ext = v->ext;
	v->hello.offered_count = 1u;
	v->hello.offered[0] = kpnp_proto_ver_of(1u);
	v->pmsg.size = SZ(v->pmsg);
	v->close_msg.size = SZ(v->close_msg);
	v->stream.size = SZ(v->stream);
	v->cmd.size = SZ(v->cmd);
	v->cdef.size = SZ(v->cdef);
	v->cdef.id = kpnp_class_id_of(1u);
	v->cdef.fields = v->fdef;
	v->cdef.field_count = 2u;
	v->tdef.size = SZ(v->tdef);
	v->tdef.id = kpnp_table_id_of(1u);
	v->env.size = SZ(v->env);
	v->env.table_of = table_none;
	v->ctx.size = SZ(v->ctx);
	v->ctx.class_of = class_none;
	v->ctx.start_of = start_none;
	v->rec.size = SZ(v->rec);
	v->rec.shape = KPNP_SHAPE_ENTITY;
	v->rec.start = KPNP_START_ZERO;
	v->level.size = SZ(v->level);
	v->mit.size = SZ(v->mit);
	v->tset.size = SZ(v->tset);
	v->tset.table = kpnp_table_id_of(1u);
	v->set.size = SZ(v->set);
	v->set.level = &v->level;
	v->set.manifest_at = manifest_none;
	v->set.table_at = table_at_none;
	v->set.value_at = value_none;
	v->set.class_at = class_at_none;
	v->set.baseline_at = baseline_none;
	v->cur.size = SZ(v->cur);
	v->type = kpnp_msg_type_of(KPNP_MSG_PAD);
	v->sh.size = SZ(v->sh);
	v->eh.size = SZ(v->eh);
	v->ih.size = SZ(v->ih);
	v->ch.size = SZ(v->ch);
	v->bit.size = SZ(v->bit);
	v->bw.size = SZ(v->bw);
	v->bw.buf = v->out;
	v->freq.size = SZ(v->freq);
	v->fdata.size = SZ(v->fdata);
	v->dit.size = SZ(v->dit);
	v->drec.size = SZ(v->drec);
}

static kpnp_span no_pointer(void)
{
	return kpnp_span_of(NULL, 1u);
}

static kpnp_mspan no_room_pointer(void)
{
	return kpnp_mspan_of(NULL, 1u);
}

/* ---- prim.h ---- */

static void prim_args(void)
{
	fixture *v = &fx;
	static const uint8_t counted[] = { 0x03, 'a', 'b', 'c' };
	kpnp_span word = kpnp_span_of(counted, sizeof counted);
	kpnp_mspan apart = kpnp_mspan_of(v->bytes + 16, 32u); /* room that does not overlap the input */

	reset();
	INVALID(kpnp_bits_decode(v->in, NULL, &v->n));
	INVALID(kpnp_bits_decode(v->in, &v->bits, NULL));
	INVALID(kpnp_bits_decode(no_pointer(), &v->bits, &v->n));
	GOOD(kpnp_bits_decode(v->in, &v->bits, &v->n));
	INVALID(kpnp_bits_encode(NULL, v->out, &v->n));
	INVALID(kpnp_bits_encode(&v->bits, v->out, NULL));
	INVALID(kpnp_bits_encode(&v->bits, no_room_pointer(), &v->n));
	GOOD(kpnp_bits_encode(&v->bits, apart, &v->n));
	INVALID(kpnp_run_decode(v->in, NULL, &v->n));
	INVALID(kpnp_run_decode(v->in, &v->span, NULL));
	INVALID(kpnp_run_decode(no_pointer(), &v->span, &v->n));
	GOOD(kpnp_run_decode(word, &v->span, &v->n));
	INVALID(kpnp_run_encode(v->in, v->out, NULL));
	INVALID(kpnp_run_encode(no_pointer(), v->out, &v->n));
	INVALID(kpnp_run_encode(v->in, no_room_pointer(), &v->n));
	GOOD(kpnp_run_encode(v->in, apart, &v->n));
	INVALID(kpnp_string_decode(v->in, NULL, &v->n));
	INVALID(kpnp_string_decode(v->in, &v->span, NULL));
	INVALID(kpnp_string_decode(no_pointer(), &v->span, &v->n));
	GOOD(kpnp_string_decode(word, &v->span, &v->n));
	INVALID(kpnp_string_encode(v->in, v->out, NULL));
	INVALID(kpnp_string_encode(no_pointer(), v->out, &v->n));
	INVALID(kpnp_string_encode(v->in, no_room_pointer(), &v->n));
	v->bytes[3] = 0u;
	INVALID(kpnp_string_encode(v->in, v->out, &v->n));
	v->bytes[3] = 'a';
	GOOD(kpnp_string_encode(v->in, apart, &v->n));
	INVALID(kpnp_name_decode(v->in, NULL, &v->n));
	INVALID(kpnp_name_decode(v->in, &v->name, NULL));
	INVALID(kpnp_name_decode(no_pointer(), &v->name, &v->n));
	GOOD(kpnp_name_decode(word, &v->name, &v->n));
}

/* ---- frame.h ---- */

/* A value of the place type that none of its names has, as a caller of a bad build could pass. */
static kpnp_reg_place place_bits(uint32_t bits)
{
	kpnp_reg_place p = KPNP_PLACE_D;

	TEST_CHECK(sizeof p == sizeof bits);
	memcpy(&p, &bits, sizeof p < sizeof bits ? sizeof p : sizeof bits);
	return p;
}

static void frame_args(void)
{
	fixture *v = &fx;
	static const uint8_t pad_message[] = { 0x00, 0x01, 0xAA };
	kpnp_span whole = kpnp_span_of(pad_message, sizeof pad_message);

	reset();
	INVALID(kpnp_frame_rule(kpnp_msg_type_of(KPNP_MSG_STREAM), KPNP_PLACE_D, KPNP_FROM_CLIENT, NULL));
	INVALID(kpnp_frame_rule(kpnp_msg_type_of(KPNP_MSG_STREAM), place_bits(0u), KPNP_FROM_CLIENT, &v->rule));
	INVALID(kpnp_frame_rule(kpnp_msg_type_of(KPNP_MSG_STREAM), place_bits(3u), KPNP_FROM_CLIENT, &v->rule));
	INVALID(kpnp_frame_rule(kpnp_msg_type_of(KPNP_MSG_STREAM), place_bits(8u), KPNP_FROM_CLIENT, &v->rule));
	INVALID(kpnp_frame_rule(kpnp_msg_type_of(KPNP_MSG_STREAM), KPNP_PLACE_D, KPNP_FROM_NONE, &v->rule));
	INVALID(kpnp_frame_rule(kpnp_msg_type_of(KPNP_MSG_STREAM), KPNP_PLACE_D, KPNP_FROM_EITHER, &v->rule));
	GOOD(kpnp_frame_rule(kpnp_msg_type_of(KPNP_MSG_STREAM), KPNP_PLACE_D, KPNP_FROM_CLIENT, &v->rule));
	GOOD(kpnp_frame_rule(kpnp_msg_type_of(KPNP_MSG_STREAM), KPNP_PLACE_S0, KPNP_FROM_SERVER, &v->rule));
	GOOD(kpnp_frame_rule(kpnp_msg_type_of(KPNP_MSG_STREAM), KPNP_PLACE_S1, KPNP_FROM_SERVER, &v->rule));
	INVALID(kpnp_frame_stream_next(v->in, 4096u, NULL, &v->n));
	INVALID(kpnp_frame_stream_next(v->in, 4096u, &v->msg, NULL));
	INVALID(kpnp_frame_stream_next(no_pointer(), 4096u, &v->msg, &v->n));
	GOOD(kpnp_frame_stream_next(whole, 4096u, &v->msg, &v->n));
	SIZE_CHECK(v->msg, kpnp_frame_stream_next(whole, 4096u, &v->msg, &v->n), KPNP_OK);
}

/* ---- negotiate.h ---- */

/* The connect word, the version choice and the accepting answer. */
static void negotiate_word_args(void)
{
	static const uint8_t request[] = {0xFFu, 0xFFu, 0xFFu, 0xFFu, 'a'};
	fixture *v = &fx;
	kpnp_versions got;
	uint8_t buf[64];
	kpnp_mspan room = kpnp_mspan_of(buf, sizeof buf);
	kpnp_span req = kpnp_span_of(request, sizeof request);
	kpnp_proto_ver pv;
	uint32_t i;

	/* What each call gives once its arguments pass is tested in unit.negotiate. */
	reset();
	got = v->vers;
	INVALID(kpnp_connect_word_parse(v->in, NULL));
	INVALID(kpnp_connect_word_parse(no_pointer(), &got));
	EXPECT(kpnp_connect_word_parse(v->in, &got), KPNP_E_MALFORMED);
	SIZE_CHECK(got, kpnp_connect_word_parse(v->in, &got), KPNP_E_MALFORMED);
	INVALID(kpnp_connect_word_write(NULL, room, &v->n));
	INVALID(kpnp_connect_word_write(&v->vers, room, NULL));
	INVALID(kpnp_connect_word_write(&v->vers, no_room_pointer(), &v->n));
	GOOD(kpnp_connect_word_write(&v->vers, room, &v->n));
	SIZE_CHECK(v->vers, kpnp_connect_word_write(&v->vers, room, &v->n), KPNP_OK);
	v->vers.count = 0u;
	INVALID(kpnp_connect_word_write(&v->vers, room, &v->n));
	v->vers.count = KPNP_CONNECT_VERSIONS_MAX + 1u;
	INVALID(kpnp_connect_word_write(&v->vers, room, &v->n));
	v->vers.count = KPNP_CONNECT_VERSIONS_MAX;
	for (i = 0u; i < KPNP_CONNECT_VERSIONS_MAX; i++) {
		v->vers.v[i] = kpnp_proto_ver_of(i + 1u);
	}
	GOOD(kpnp_connect_word_write(&v->vers, room, &v->n));
	v->vers.count = 1u;
	INVALID(kpnp_connect_word_append(req, NULL, room, &v->n));
	INVALID(kpnp_connect_word_append(req, &v->vers, room, NULL));
	INVALID(kpnp_connect_word_append(no_pointer(), &v->vers, room, &v->n));
	INVALID(kpnp_connect_word_append(req, &v->vers, no_room_pointer(), &v->n));
	INVALID(kpnp_connect_word_append(v->in, &v->vers, room, &v->n));
	GOOD(kpnp_connect_word_append(req, &v->vers, room, &v->n));
	SIZE_CHECK(v->vers, kpnp_connect_word_append(req, &v->vers, room, &v->n), KPNP_OK);
	INVALID(kpnp_version_choose(NULL, &v->vers2, &pv));
	INVALID(kpnp_version_choose(&v->vers, NULL, &pv));
	INVALID(kpnp_version_choose(&v->vers, &v->vers2, NULL));
	GOOD(kpnp_version_choose(&v->vers, &v->vers2, &pv));
	SIZE_CHECK(v->vers, kpnp_version_choose(&v->vers, &v->vers2, &pv), KPNP_OK);
	SIZE_CHECK(v->vers2, kpnp_version_choose(&v->vers, &v->vers2, &pv), KPNP_OK);
	INVALID(kpnp_accept_write(v->pv, kpnp_conn_id_of(1u), room, NULL));
	INVALID(kpnp_accept_write(v->pv, kpnp_conn_id_of(1u), no_room_pointer(), &v->n));
	INVALID(kpnp_accept_write(v->pv, kpnp_conn_id_of(0u), room, &v->n));
	GOOD(kpnp_accept_write(v->pv, kpnp_conn_id_of(1u), room, &v->n));
}

static void negotiate_answer_args(void)
{
	fixture *v = &fx;
	kpnp_versions got;
	uint8_t buf[64];
	kpnp_mspan room = kpnp_mspan_of(buf, sizeof buf);

	reset();
	INVALID(kpnp_answer_classify(v->in, NULL, &v->ans));
	INVALID(kpnp_answer_classify(v->in, &v->vers, NULL));
	INVALID(kpnp_answer_classify(no_pointer(), &v->vers, &v->ans));
	GOOD(kpnp_answer_classify(v->in, &v->vers, &v->ans));
	SIZE_CHECK(v->ans, kpnp_answer_classify(v->in, &v->vers, &v->ans), KPNP_OK);
	SIZE_CHECK(v->vers, kpnp_answer_classify(v->in, &v->vers, &v->ans), KPNP_OK);
	INVALID(kpnp_refusal_write(v->in, NULL, 100u, room, &v->n));
	INVALID(kpnp_refusal_write(v->in, &v->vers, 100u, room, NULL));
	INVALID(kpnp_refusal_write(no_pointer(), &v->vers, 100u, room, &v->n));
	INVALID(kpnp_refusal_write(v->in, &v->vers, 100u, no_room_pointer(), &v->n));
	v->bytes[2] = 0xFFu;
	INVALID(kpnp_refusal_write(v->in, &v->vers, 100u, room, &v->n));
	v->bytes[2] = 0u;
	INVALID(kpnp_refusal_write(v->in, &v->vers, 100u, room, &v->n));
	v->bytes[2] = 'a';
	GOOD(kpnp_refusal_write(kpnp_span_of(v->bytes, 4u), &v->vers, 100u, room, &v->n));
	SIZE_CHECK(v->vers, kpnp_refusal_write(kpnp_span_of(v->bytes, 4u), &v->vers, 100u, room, &v->n), KPNP_OK);
	got = v->vers;
	INVALID(kpnp_refusal_read(v->in, NULL));
	INVALID(kpnp_refusal_read(no_pointer(), &got));
	EXPECT(kpnp_refusal_read(v->in, &got), KPNP_EMPTY);
	SIZE_CHECK(got, kpnp_refusal_read(v->in, &got), KPNP_EMPTY);
}

/* ---- control.h ---- */

static void control_params(void)
{
	static const uint8_t rate_body[] = {0x03, 0x03, 0xD0, 0x86, 0x03};
	fixture *v = &fx;
	kpnp_span one = kpnp_span_of(rate_body, sizeof rate_body);

	reset();
	INVALID(kpnp_params_begin(NULL, v->in));
	INVALID(kpnp_params_begin(&v->pit, no_pointer()));
	GOOD(kpnp_params_begin(&v->pit, v->in));
	TEST_CHECK(v->pit.rest.p == v->bytes && v->pit.rest.n == 8u);
	SIZE_CHECK(v->pit, kpnp_params_begin(&v->pit, v->in), KPNP_OK);
	BAD_VALUE_CHECK(v->pit, pad, 1u, kpnp_params_begin(&v->pit, v->in), KPNP_OK);
	INVALID(kpnp_params_next(NULL, &v->pview));
	INVALID(kpnp_params_next(&v->pit, NULL));
	GOOD(kpnp_params_begin(&v->pit, one));
	SIZE_CHECK(v->pit, kpnp_params_next(&v->pit, &v->pview), KPNP_OK);
	GOOD(kpnp_params_begin(&v->pit, one));
	SIZE_CHECK(v->pview, kpnp_params_next(&v->pit, &v->pview), KPNP_OK);
	GOOD(kpnp_params_begin(&v->pit, one));
	BAD_VALUE_CHECK(v->pit, pad, 1u, kpnp_params_next(&v->pit, &v->pview), KPNP_OK);
}

static void control_hello(void)
{
	static const uint8_t hello_body[] = {0x01, 0x01, 0x01};
	/* "offered" and two "ext" parameters, KP_A_V1 and KP_B_V1, each with base 0 */
	static const uint8_t hello_ext_body[] = {0x01, 0x01, 0x01, 0x0A, 0x09, 0x00, 0x07, 'K', 'P', '_', 'A', '_',
	                                         'V', '1', 0x0A, 0x09, 0x00, 0x07, 'K', 'P', '_', 'B', '_', 'V', '1'};
	fixture *v = &fx;
	kpnp_span plain = kpnp_span_of(hello_body, sizeof hello_body);
	kpnp_span exts = kpnp_span_of(hello_ext_body, sizeof hello_ext_body);

	reset();
	INVALID(kpnp_hello_read(plain, KPNP_FROM_CLIENT, NULL));
	INVALID(kpnp_hello_read(no_pointer(), KPNP_FROM_CLIENT, &v->hello));
	INVALID(kpnp_hello_read(plain, KPNP_FROM_NONE, &v->hello));
	INVALID(kpnp_hello_read(plain, KPNP_FROM_EITHER, &v->hello));
	GOOD(kpnp_hello_read(plain, KPNP_FROM_CLIENT, &v->hello));
	GOOD(kpnp_hello_read(plain, KPNP_FROM_SERVER, &v->hello));
	SIZE_CHECK(v->hello, kpnp_hello_read(plain, KPNP_FROM_CLIENT, &v->hello), KPNP_OK);
	GOOD(kpnp_hello_read(exts, KPNP_FROM_CLIENT, &v->hello));
	TEST_CHECK(v->hello.ext_count == 2u);
	INVALID(kpnp_hello_ext(NULL, 0u, &v->ext[0]));
	INVALID(kpnp_hello_ext(&v->hello, 0u, NULL));
	GOOD(kpnp_hello_ext(&v->hello, 0u, &v->ext[0]));
	GOOD(kpnp_hello_ext(&v->hello, 1u, &v->ext[0]));
	INVALID(kpnp_hello_ext(&v->hello, 2u, &v->ext[0]));
	INVALID(kpnp_hello_ext(&v->hello, SIZE_MAX, &v->ext[0]));
	SIZE_CHECK(v->hello, kpnp_hello_ext(&v->hello, 0u, &v->ext[0]), KPNP_OK);
	SIZE_CHECK(v->ext[0], kpnp_hello_ext(&v->hello, 0u, &v->ext[0]), KPNP_OK);
}

static void control_hello_write(void)
{
	fixture *v = &fx;
	size_t i;

	reset();
	INVALID(kpnp_hello_write(NULL, KPNP_FROM_CLIENT, v->out, &v->n));
	INVALID(kpnp_hello_write(&v->hello, KPNP_FROM_CLIENT, v->out, NULL));
	INVALID(kpnp_hello_write(&v->hello, KPNP_FROM_CLIENT, no_room_pointer(), &v->n));
	INVALID(kpnp_hello_write(&v->hello, KPNP_FROM_NONE, v->out, &v->n));
	GOOD(kpnp_hello_write(&v->hello, KPNP_FROM_CLIENT, v->out, &v->n));
	SIZE_CHECK(v->hello, kpnp_hello_write(&v->hello, KPNP_FROM_SERVER, v->out, &v->n), KPNP_OK);
	v->hello.offered_count = 0u;
	INVALID(kpnp_hello_write(&v->hello, KPNP_FROM_CLIENT, v->out, &v->n));
	v->hello.offered_count = KPNP_CONNECT_VERSIONS_MAX + 1u;
	INVALID(kpnp_hello_write(&v->hello, KPNP_FROM_CLIENT, v->out, &v->n));
	v->hello.offered_count = KPNP_CONNECT_VERSIONS_MAX;
	for (i = 0u; i < KPNP_CONNECT_VERSIONS_MAX; i++) {
		v->hello.offered[i] = kpnp_proto_ver_of(1u);
	}
	GOOD(kpnp_hello_write(&v->hello, KPNP_FROM_CLIENT, v->out, &v->n));
	INVALID(kpnp_hello_write(&v->hello, KPNP_FROM_SERVER, v->out, &v->n)); /* a server offers the one version in use */
	v->hello.offered_count = 1u;
	BAD_VALUE_CHECK(v->hello, software, kpnp_span_of(NULL, 1u),
		kpnp_hello_write(&v->hello, KPNP_FROM_CLIENT, v->out, &v->n), KPNP_OK);
	/* the extensions to send are an array strided by its own size */
	v->hello.ext_count = 2u;
	v->ext[0].name = kpnp_span_of("KP_A_V1", 7u);
	v->ext[1].name = kpnp_span_of("KP_B_V1", 7u);
	GOOD(kpnp_hello_write(&v->hello, KPNP_FROM_CLIENT, v->out, &v->n));
	v->hello.ext = NULL;
	INVALID(kpnp_hello_write(&v->hello, KPNP_FROM_CLIENT, v->out, &v->n));
	v->hello.ext = v->ext;
	for (i = 0u; i < 2u; i++) {
		uint32_t keep = v->ext[i].size;

		v->ext[i].size = keep + 1u;
		TEST_CHECK_(kpnp_hello_write(&v->hello, KPNP_FROM_CLIENT, v->out, &v->n) == KPNP_E_STRUCT_SIZE,
		            "element %u of the extensions differs", (unsigned)i);
		v->ext[i].size = keep;
	}
	v->ext[1].name_ok = 2u;
	INVALID(kpnp_hello_write(&v->hello, KPNP_FROM_CLIENT, v->out, &v->n));
	v->ext[1].name_ok = 1u;
	GOOD(kpnp_hello_write(&v->hello, KPNP_FROM_CLIENT, v->out, &v->n));
	v->ext[0].name = kpnp_span_of(NULL, 3u);
	INVALID(kpnp_hello_write(&v->hello, KPNP_FROM_CLIENT, v->out, &v->n));
	/* 4.7: a server's extension name is of the syntax of 4.7 */
	v->ext[0].name = kpnp_span_of("KP_A_V1", 7u);
	GOOD(kpnp_hello_write(&v->hello, KPNP_FROM_SERVER, v->out, &v->n));
	v->ext[0].name = kpnp_span_of("kp_a_v1", 7u);
	GOOD(kpnp_hello_write(&v->hello, KPNP_FROM_CLIENT, v->out, &v->n));
	INVALID(kpnp_hello_write(&v->hello, KPNP_FROM_SERVER, v->out, &v->n));
}

static void control_messages(void)
{
	fixture *v = &fx;
	static uint8_t big[KPNP_CLOSE_TEXT_MAX + 8u];
	static uint8_t room[KPNP_CLOSE_TEXT_MAX + 8u];
	static const uint8_t rate_body[] = {0x03, 0x03, 0xD0, 0x86, 0x03};
	kpnp_span rate = kpnp_span_of(rate_body, sizeof rate_body);

	reset();
	INVALID(kpnp_param_read(rate, KPNP_FROM_CLIENT, NULL));
	INVALID(kpnp_param_read(no_pointer(), KPNP_FROM_CLIENT, &v->pmsg));
	INVALID(kpnp_param_read(rate, KPNP_FROM_NONE, &v->pmsg));
	GOOD(kpnp_param_read(rate, KPNP_FROM_SERVER, &v->pmsg));
	SIZE_CHECK(v->pmsg, kpnp_param_read(rate, KPNP_FROM_CLIENT, &v->pmsg), KPNP_OK);
	INVALID(kpnp_param_write(NULL, KPNP_FROM_CLIENT, v->out, &v->n));
	INVALID(kpnp_param_write(&v->pmsg, KPNP_FROM_CLIENT, v->out, NULL));
	INVALID(kpnp_param_write(&v->pmsg, KPNP_FROM_NONE, v->out, &v->n));
	INVALID(kpnp_param_write(&v->pmsg, KPNP_FROM_CLIENT, no_room_pointer(), &v->n));
	GOOD(kpnp_param_write(&v->pmsg, KPNP_FROM_CLIENT, v->out, &v->n));
	SIZE_CHECK(v->pmsg, kpnp_param_write(&v->pmsg, KPNP_FROM_CLIENT, v->out, &v->n), KPNP_OK);
	BAD_VALUE_CHECK(v->pmsg, pad, 1u, kpnp_param_write(&v->pmsg, KPNP_FROM_CLIENT, v->out, &v->n), KPNP_OK);

	INVALID(kpnp_close_read(v->in, NULL));
	INVALID(kpnp_close_read(no_pointer(), &v->close_msg));
	GOOD(kpnp_close_read(v->in, &v->close_msg));
	SIZE_CHECK(v->close_msg, kpnp_close_read(v->in, &v->close_msg), KPNP_OK);
	INVALID(kpnp_close_write(NULL, v->out, &v->n));
	INVALID(kpnp_close_write(&v->close_msg, v->out, NULL));
	INVALID(kpnp_close_write(&v->close_msg, no_room_pointer(), &v->n));
	v->close_msg.text = kpnp_span_of(NULL, 0u);
	GOOD(kpnp_close_write(&v->close_msg, v->out, &v->n));
	SIZE_CHECK(v->close_msg, kpnp_close_write(&v->close_msg, v->out, &v->n), KPNP_OK);
	BAD_VALUE_CHECK(v->close_msg, pad, 1u, kpnp_close_write(&v->close_msg, v->out, &v->n), KPNP_OK);
	BAD_VALUE_CHECK(v->close_msg, text, kpnp_span_of(NULL, 1u), kpnp_close_write(&v->close_msg, v->out, &v->n),
		KPNP_OK);
	memset(big, 'x', sizeof big);
	v->close_msg.text = kpnp_span_of(big, KPNP_CLOSE_TEXT_MAX);
	GOOD(kpnp_close_write(&v->close_msg, kpnp_mspan_of(room, sizeof room), &v->n));
	EXPECT(kpnp_close_write(&v->close_msg, kpnp_mspan_of(room, KPNP_CLOSE_TEXT_MAX), &v->n), KPNP_E_BUFFER);
	v->close_msg.text = kpnp_span_of(big, KPNP_CLOSE_TEXT_MAX + 1u);
	INVALID(kpnp_close_write(&v->close_msg, v->out, &v->n));
	v->close_msg.text = kpnp_span_of(big, 8u);
	big[5] = 0u;
	INVALID(kpnp_close_write(&v->close_msg, v->out, &v->n));
}

static void control_streams(void)
{
	fixture *v = &fx;
	static const uint8_t stream_body[] = {0x00, 0x00, 'x'};
	kpnp_span stream = kpnp_span_of(stream_body, sizeof stream_body);
	kpnp_mspan apart = kpnp_mspan_of(v->bytes + 16, 32u); /* room that does not overlap the input */

	reset();
	INVALID(kpnp_stream_read(stream, KPNP_FROM_CLIENT, NULL));
	INVALID(kpnp_stream_read(no_pointer(), KPNP_FROM_CLIENT, &v->stream));
	INVALID(kpnp_stream_read(stream, KPNP_FROM_NONE, &v->stream));
	GOOD(kpnp_stream_read(stream, KPNP_FROM_SERVER, &v->stream));
	SIZE_CHECK(v->stream, kpnp_stream_read(stream, KPNP_FROM_CLIENT, &v->stream), KPNP_OK);
	INVALID(kpnp_stream_write(NULL, KPNP_FROM_CLIENT, v->out, &v->n));
	INVALID(kpnp_stream_write(&v->stream, KPNP_FROM_NONE, v->out, &v->n));
	INVALID(kpnp_stream_write(&v->stream, KPNP_FROM_CLIENT, v->out, NULL));
	INVALID(kpnp_stream_write(&v->stream, KPNP_FROM_CLIENT, no_room_pointer(), &v->n));
	GOOD(kpnp_stream_write(&v->stream, KPNP_FROM_CLIENT, v->out, &v->n));
	SIZE_CHECK(v->stream, kpnp_stream_write(&v->stream, KPNP_FROM_CLIENT, v->out, &v->n), KPNP_OK);
	BAD_VALUE_CHECK(v->stream, data, kpnp_span_of(NULL, 1u), kpnp_stream_write(&v->stream, KPNP_FROM_CLIENT, v->out, &v->n), KPNP_OK);

	reset();
	INVALID(kpnp_command_read(v->in, NULL));
	INVALID(kpnp_command_read(no_pointer(), &v->cmd));
	GOOD(kpnp_command_read(v->in, &v->cmd));
	SIZE_CHECK(v->cmd, kpnp_command_read(v->in, &v->cmd), KPNP_OK);
	INVALID(kpnp_command_write(NULL, v->out, &v->n));
	INVALID(kpnp_command_write(&v->cmd, v->out, NULL));
	INVALID(kpnp_command_write(&v->cmd, no_room_pointer(), &v->n));
	v->cmd.text = kpnp_span_of(NULL, 0u);
	GOOD(kpnp_command_write(&v->cmd, v->out, &v->n));
	SIZE_CHECK(v->cmd, kpnp_command_write(&v->cmd, v->out, &v->n), KPNP_OK);
	BAD_VALUE_CHECK(v->cmd, pad, 1u, kpnp_command_write(&v->cmd, v->out, &v->n), KPNP_OK);
	BAD_VALUE_CHECK(v->cmd, text, kpnp_span_of(NULL, 1u), kpnp_command_write(&v->cmd, v->out, &v->n), KPNP_OK);

	INVALID(kpnp_userinfo_read(v->in, NULL));
	INVALID(kpnp_userinfo_read(no_pointer(), &v->span));
	GOOD(kpnp_userinfo_read(v->in, &v->span));
	INVALID(kpnp_userinfo_write(v->in, apart, NULL));
	INVALID(kpnp_userinfo_write(no_pointer(), apart, &v->n));
	INVALID(kpnp_userinfo_write(v->in, no_room_pointer(), &v->n));
	GOOD(kpnp_userinfo_write(v->in, apart, &v->n));
}

/* The helpers that are arithmetic: 6.3 and 4.5. */
static void control_helpers(void)
{
	uint64_t k;
	size_t shown;
	uint8_t text[300];

	for (k = 0u; k < 64u; k++) {
		kpnp_msg_type t = kpnp_reserved_msg_type(k);

		TEST_CHECK_(t.v >= 48u && t.v <= 62u && t.v % 2u == 0u, "pick %u gives %u", (unsigned)k, (unsigned)t.v);
		TEST_CHECK_(t.v == 48u + 2u * (k % 8u), "pick %u gives %u", (unsigned)k, (unsigned)t.v);
		TEST_CHECK(kpnp_reg_msg_reserved(t));
	}
	TEST_CHECK(kpnp_reserved_msg_type(UINT64_MAX).v == 48u + 2u * 7u);
	TEST_CHECK(kpnp_reserved_param_id(0u).v == 27u);
	TEST_CHECK(kpnp_reserved_param_id(1u).v == 58u);
	TEST_CHECK(kpnp_reserved_param_id(2u).v == 89u);
	TEST_CHECK(kpnp_reserved_param_id(UINT64_C(1) << 32).v == 27u);
	TEST_CHECK(kpnp_reserved_param_id((UINT64_C(1) << 32) + 1u).v == 58u);
	TEST_CHECK(kpnp_reserved_param_id(UINT32_MAX).v == UINT64_C(31) * UINT32_MAX + 27u);
	TEST_CHECK(kpnp_reserved_param_id(UINT64_MAX).v == UINT64_C(31) * UINT32_MAX + 27u);
	for (k = 0u; k < 1000u; k++) {
		TEST_CHECK(kpnp_reg_param_reserved(kpnp_reserved_param_id(k)));
	}
	memset(text, 'x', sizeof text);
	shown = kpnp_close_text_shown(kpnp_span_of(text, 300u)).n;
	TEST_CHECK_(shown == 255u, "shown %u", (unsigned)shown);
	TEST_CHECK(kpnp_close_text_shown(kpnp_span_of(text, 255u)).n == 255u);
	TEST_CHECK(kpnp_close_text_shown(kpnp_span_of(text, 254u)).n == 254u);
	text[10] = 0u;
	TEST_CHECK(kpnp_close_text_shown(kpnp_span_of(text, 300u)).n == 10u);
	text[0] = 0u;
	TEST_CHECK(kpnp_close_text_shown(kpnp_span_of(text, 300u)).n == 0u);
	TEST_CHECK(kpnp_close_text_shown(kpnp_span_of(NULL, 0u)).n == 0u);
	TEST_CHECK(kpnp_close_text_shown(kpnp_span_of(NULL, 5u)).n == 0u);
	TEST_CHECK(kpnp_close_text_shown(kpnp_span_of(text, 300u)).p == text);
}

/* ---- class.h ---- */

static void set_name_text(kpnp_name *n, const char *text)
{
	memset(n, 0, sizeof *n);
	n->len = (uint8_t)strlen(text);
	memcpy(n->text, text, n->len);
}

/* A class that compiles: kind 1, two fields of encoding 0 with names the registry does not hold, an arena over a
   block of its own. */
static void make_class_valid(fixture *v)
{
	static uint8_t block[16384];
	kpnp_arena_config cfg;

	set_name_text(&v->cdef.name, "MYMOD_e");
	v->cdef.kind = KPNP_KIND_ENTITY;
	set_name_text(&v->fdef[0].name, "MYMOD_a");
	set_name_text(&v->fdef[1].name, "MYMOD_b");
	memset(&cfg, 0, sizeof cfg);
	cfg.size = SZ(cfg);
	cfg.first = kpnp_mspan_of(block, sizeof block);
	v->arena.size = SZ(v->arena);
	TEST_CHECK(kpnp_arena_init(&v->arena, &cfg) == KPNP_OK);
}

static void class_args(void)
{
	fixture *v = &fx;

	reset();
	make_class_valid(v);
	INVALID(kpnp_class_compile(NULL, &v->env, &v->arena, &v->cls_out));
	INVALID(kpnp_class_compile(&v->cdef, NULL, &v->arena, &v->cls_out));
	INVALID(kpnp_class_compile(&v->cdef, &v->env, NULL, &v->cls_out));
	INVALID(kpnp_class_compile(&v->cdef, &v->env, &v->arena, NULL));
	GOOD(kpnp_class_compile(&v->cdef, &v->env, &v->arena, &v->cls_out));
	SIZE_CHECK(v->cdef, kpnp_class_compile(&v->cdef, &v->env, &v->arena, &v->cls_out), KPNP_OK);
	SIZE_CHECK(v->env, kpnp_class_compile(&v->cdef, &v->env, &v->arena, &v->cls_out), KPNP_OK);
	BAD_VALUE_CHECK(v->env, pad, 1u, kpnp_class_compile(&v->cdef, &v->env, &v->arena, &v->cls_out), KPNP_OK);
	BAD_VALUE_CHECK(v->env, table_of, NULL, kpnp_class_compile(&v->cdef, &v->env, &v->arena, &v->cls_out), KPNP_OK);
	v->cdef.pad[6] = 1u;
	INVALID(kpnp_class_compile(&v->cdef, &v->env, &v->arena, &v->cls_out));
	v->cdef.pad[6] = 0u;
	/* the fields: strided by their own size, each with its pads */
	v->fdef[1].size += 1u;
	TEST_CHECK(kpnp_class_compile(&v->cdef, &v->env, &v->arena, &v->cls_out) == KPNP_E_STRUCT_SIZE);
	v->fdef[1].size -= 1u;
	v->fdef[0].size = 0u;
	v->fdef[1].size = 0u;
	TEST_CHECK(kpnp_class_compile(&v->cdef, &v->env, &v->arena, &v->cls_out) == KPNP_E_STRUCT_SIZE);
	v->fdef[0].size = SZ(v->fdef[0]);
	v->fdef[1].size = SZ(v->fdef[1]);
	v->fdef[1].pad = 1u;
	INVALID(kpnp_class_compile(&v->cdef, &v->env, &v->arena, &v->cls_out));
	v->fdef[1].pad = 0u;
	v->fdef[1].pad_end[0] = 1u;
	INVALID(kpnp_class_compile(&v->cdef, &v->env, &v->arena, &v->cls_out));
	v->fdef[1].pad_end[0] = 0u;
	v->cdef.fields = NULL;
	INVALID(kpnp_class_compile(&v->cdef, &v->env, &v->arena, &v->cls_out));
	v->cdef.field_count = 0u;
	GOOD(kpnp_class_compile(&v->cdef, &v->env, &v->arena, &v->cls_out));

	reset();
	make_class_valid(v);
	GOOD(kpnp_class_compile(&v->cdef, &v->env, &v->arena, &v->cls_out));
	INVALID(kpnp_class_info(NULL, &v->cdef));
	INVALID(kpnp_class_info(v->cls_out, NULL));
	GOOD(kpnp_class_info(v->cls_out, &v->cdef));
	SIZE_CHECK(v->cdef, kpnp_class_info(v->cls_out, &v->cdef), KPNP_OK);
	INVALID(kpnp_class_field(NULL, 0u, &v->fdef[0]));
	INVALID(kpnp_class_field(v->cls_out, 0u, NULL));
	GOOD(kpnp_class_field(v->cls_out, 0u, &v->fdef[0]));
	SIZE_CHECK(v->fdef[0], kpnp_class_field(v->cls_out, 0u, &v->fdef[0]), KPNP_OK);
	INVALID(kpnp_class_field(v->cls_out, 2u, &v->fdef[0]));
	TEST_CHECK(kpnp_class_max_record(NULL) == 0u);
}

/* ---- record.h ---- */

/* The class of the records of record_args: the one compiled into the fixture. */
static const kpnp_class *args_class_of(void *user, kpnp_class_id id)
{
	return id.v == 1u ? *(const kpnp_class *const *)user : NULL;
}

static void record_args(void)
{
	fixture *v = &fx;
	static const uint8_t cevent[] = {0x01, 0x0C, 0x03, 0x05}; /* class 1, head 0C (fields 0 and 1), values 3 and 5 */
	const kpnp_wval *held = NULL;
#define READ_REC kpnp_record_read(v->in, &v->ctx, &v->rec, v->row, &v->n)

	reset();
	/* a client event class, and a record of it: what the library reads, writes and describes */
	make_class_valid(v);
	v->cdef.kind = KPNP_KIND_CLIENT_EVENT;
	v->cdef.rate = 1u;
	GOOD(kpnp_class_compile(&v->cdef, &v->env, &v->arena, &v->cls_out));
	v->ctx.user = &v->cls_out;
	v->ctx.class_of = args_class_of;
	memcpy(v->bytes, cevent, sizeof cevent);
	v->in = kpnp_span_of(v->bytes, sizeof cevent);
	v->rec.shape = KPNP_SHAPE_CEVENT;
	INVALID(kpnp_record_read(v->in, NULL, &v->rec, v->row, &v->n));
	INVALID(kpnp_record_read(v->in, &v->ctx, NULL, v->row, &v->n));
	INVALID(kpnp_record_read(v->in, &v->ctx, &v->rec, NULL, &v->n));
	INVALID(kpnp_record_read(v->in, &v->ctx, &v->rec, v->row, NULL));
	INVALID(kpnp_record_read(no_pointer(), &v->ctx, &v->rec, v->row, &v->n));
	GOOD(READ_REC);
	TEST_CHECK(v->n == sizeof cevent && v->row[0].v == 3u && v->row[1].v == 5u);
	SIZE_CHECK(v->ctx, READ_REC, KPNP_OK);
	BAD_VALUE_CHECK(v->ctx, pad, 1u, READ_REC, KPNP_OK);
	BAD_VALUE_CHECK(v->ctx, class_of, NULL, READ_REC, KPNP_OK);
	BAD_VALUE_CHECK(v->ctx, start_of, NULL, READ_REC, KPNP_OK);
	v->ctx.input_class = v->cls_out; /* a class of kind 5 is no input class */
	INVALID(READ_REC);
	v->ctx.input_class = NULL;
	GOOD(READ_REC);
	SIZE_CHECK(v->rec, READ_REC, KPNP_OK);
	BAD_VALUE_CHECK(v->rec, pad, 1u, READ_REC, KPNP_OK);
	BAD_VALUE_CHECK(v->rec, shape, 0u, READ_REC, KPNP_OK);
	v->rec.shape = KPNP_SHAPE_BASELINE + 1u;
	INVALID(READ_REC);
	v->rec.shape = KPNP_SHAPE_COMMAND;
	v->rec.start = KPNP_START_BASE;
	INVALID(READ_REC);
	v->rec.start = KPNP_START_PREVIOUS;
	EXPECT(READ_REC, KPNP_E_RANGE); /* no input class */
	v->rec.start = KPNP_START_ZERO;
	EXPECT(READ_REC, KPNP_E_RANGE);
	v->rec.shape = KPNP_SHAPE_CEVENT;
	GOOD(READ_REC);

	INVALID(kpnp_record_write(NULL, some_class(), NULL, v->row, v->out, &v->n));
	INVALID(kpnp_record_write(&v->rec, NULL, NULL, v->row, v->out, &v->n));
	INVALID(kpnp_record_write(&v->rec, some_class(), NULL, NULL, v->out, &v->n));
	INVALID(kpnp_record_write(&v->rec, some_class(), NULL, v->row, v->out, NULL));
	INVALID(kpnp_record_write(&v->rec, some_class(), NULL, v->row, no_room_pointer(), &v->n));
	GOOD(kpnp_record_write(&v->rec, v->cls_out, NULL, v->row, v->out, &v->n));
	TEST_CHECK(v->n == sizeof cevent);
	GOOD(kpnp_record_write(&v->rec, v->cls_out, v->start, v->row, v->out, &v->n));
	SIZE_CHECK(v->rec, kpnp_record_write(&v->rec, v->cls_out, NULL, v->row, v->out, &v->n), KPNP_OK);
	BAD_VALUE_CHECK(v->rec, pad, 1u, kpnp_record_write(&v->rec, v->cls_out, NULL, v->row, v->out, &v->n), KPNP_OK);
	INVALID(kpnp_record_diff(&v->rec, NULL, NULL, v->row, &v->bits));
	INVALID(kpnp_record_diff(NULL, some_class(), NULL, v->row, &v->bits));
	INVALID(kpnp_record_diff(&v->rec, some_class(), NULL, NULL, &v->bits));
	INVALID(kpnp_record_diff(&v->rec, some_class(), NULL, v->row, NULL));
	GOOD(kpnp_record_diff(&v->rec, v->cls_out, NULL, v->row, &v->bits));
	GOOD(kpnp_record_diff(&v->rec, v->cls_out, v->start, v->row, &v->bits));
	SIZE_CHECK(v->rec, kpnp_record_diff(&v->rec, v->cls_out, NULL, v->row, &v->bits), KPNP_OK);
	BAD_VALUE_CHECK(v->rec, pad, 1u, kpnp_record_diff(&v->rec, v->cls_out, NULL, v->row, &v->bits), KPNP_OK);
	INVALID(kpnp_record_sent(&v->rec, NULL, NULL, v->row, v->start));
	INVALID(kpnp_record_sent(NULL, some_class(), NULL, v->row, v->start));
	INVALID(kpnp_record_sent(&v->rec, some_class(), NULL, NULL, v->start));
	INVALID(kpnp_record_sent(&v->rec, some_class(), NULL, v->row, NULL));
	GOOD(kpnp_record_sent(&v->rec, v->cls_out, NULL, v->row, v->start));
	SIZE_CHECK(v->rec, kpnp_record_sent(&v->rec, v->cls_out, NULL, v->row, v->start), KPNP_OK);
	BAD_VALUE_CHECK(v->rec, pad, 1u, kpnp_record_sent(&v->rec, v->cls_out, NULL, v->row, v->start), KPNP_OK);
	INVALID(kpnp_record_start_row(NULL, &v->rec, NULL, &held));
	INVALID(kpnp_record_start_row(&v->ctx, NULL, NULL, &held));
	INVALID(kpnp_record_start_row(&v->ctx, &v->rec, NULL, NULL));
	GOOD(kpnp_record_start_row(&v->ctx, &v->rec, NULL, &held));
	TEST_CHECK(held == NULL); /* zero start: no row */
	SIZE_CHECK(v->ctx, kpnp_record_start_row(&v->ctx, &v->rec, NULL, &held), KPNP_OK);
	BAD_VALUE_CHECK(v->ctx, pad, 1u, kpnp_record_start_row(&v->ctx, &v->rec, NULL, &held), KPNP_OK);
	SIZE_CHECK(v->rec, kpnp_record_start_row(&v->ctx, &v->rec, NULL, &held), KPNP_OK);
	BAD_VALUE_CHECK(v->rec, pad, 1u, kpnp_record_start_row(&v->ctx, &v->rec, NULL, &held), KPNP_OK);
	BAD_VALUE_CHECK(v->rec, start, 0u, kpnp_record_start_row(&v->ctx, &v->rec, NULL, &held), KPNP_OK);
	BAD_VALUE_CHECK(v->rec, start, KPNP_START_DEFAULT + 1u, kpnp_record_start_row(&v->ctx, &v->rec, NULL, &held),
	                KPNP_OK);
	v->rec.start = KPNP_START_PREVIOUS;
	INVALID(kpnp_record_start_row(&v->ctx, &v->rec, NULL, &held));
	GOOD(kpnp_record_start_row(&v->ctx, &v->rec, v->start, &held));
	TEST_CHECK(held == v->start);
	v->rec.start = KPNP_START_ZERO;
#undef READ_REC
}

/* ---- decl.h ---- */

static void decl_level_manifest(void)
{
	static const uint8_t level_ok[] = {0x01, 0x02, 0xA0, 0x8D, 0x06, 0x01, 0x04, 'm', 'a', 'i', 'n', 0x03, 's', 'r',
	                                   '1',  0x07, 'S',  'k',  'i',  'd',  'r',  'o', 'w', 0x08, 'k', 'p', '.', 'p',
	                                   'm',  'o',  'v',  'e',  0x00};
	static const uint8_t manifest_ok[] = {0x01, 0x01, 'p', 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	                                      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	                                      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
	fixture *v = &fx;
	kpnp_span level_body = kpnp_span_of(level_ok, sizeof level_ok);
	kpnp_span manifest_body = kpnp_span_of(manifest_ok, sizeof manifest_ok);
	uint8_t big[128];
	kpnp_mspan room = kpnp_mspan_of(big, sizeof big);

	reset();
	INVALID(kpnp_level_read(level_body, 2048u, NULL));
	INVALID(kpnp_level_read(no_pointer(), 2048u, &v->level));
	INVALID(kpnp_level_read(level_body, 0u, &v->level));
	INVALID(kpnp_level_read(level_body, UINT64_C(0x100000000), &v->level));
	GOOD(kpnp_level_read(level_body, 2048u, &v->level));
	SIZE_CHECK(v->level, kpnp_level_read(level_body, 2048u, &v->level), KPNP_OK);
	INVALID(kpnp_level_write(NULL, v->out, &v->n));
	INVALID(kpnp_level_write(&v->level, v->out, NULL));
	INVALID(kpnp_level_write(&v->level, no_room_pointer(), &v->n));
	GOOD(kpnp_level_write(&v->level, v->out, &v->n));
	SIZE_CHECK(v->level, kpnp_level_write(&v->level, v->out, &v->n), KPNP_OK);
	v->level.pad[0] = 1u;
	INVALID(kpnp_level_write(&v->level, v->out, &v->n));
	v->level.pad[0] = 0u;
	v->level.pad[5] = 1u;
	INVALID(kpnp_level_write(&v->level, v->out, &v->n));
	v->level.pad[5] = 0u;
	BAD_VALUE_CHECK(v->level, map, kpnp_span_of(NULL, 1u), kpnp_level_write(&v->level, v->out, &v->n), KPNP_OK);
	BAD_VALUE_CHECK(v->level, title, kpnp_span_of(NULL, 1u), kpnp_level_write(&v->level, v->out, &v->n), KPNP_OK);
	BAD_VALUE_CHECK(v->level, move_id, kpnp_span_of(NULL, 1u), kpnp_level_write(&v->level, v->out, &v->n), KPNP_OK);

	INVALID(kpnp_manifest_begin(NULL, manifest_body));
	INVALID(kpnp_manifest_begin(&v->mit, no_pointer()));
	GOOD(kpnp_manifest_begin(&v->mit, manifest_body));
	SIZE_CHECK(v->mit, kpnp_manifest_begin(&v->mit, manifest_body), KPNP_OK);
	BAD_VALUE_CHECK(v->mit, pad, 1u, kpnp_manifest_begin(&v->mit, manifest_body), KPNP_OK);
	INVALID(kpnp_manifest_next(NULL, &v->item[0]));
	INVALID(kpnp_manifest_next(&v->mit, NULL));
	GOOD(kpnp_manifest_begin(&v->mit, manifest_body));
	GOOD(kpnp_manifest_next(&v->mit, &v->item[0]));
	GOOD(kpnp_manifest_begin(&v->mit, manifest_body));
	SIZE_CHECK(v->mit, kpnp_manifest_next(&v->mit, &v->item[0]), KPNP_OK);
	GOOD(kpnp_manifest_begin(&v->mit, manifest_body));
	SIZE_CHECK(v->item[0], kpnp_manifest_next(&v->mit, &v->item[0]), KPNP_OK);
	GOOD(kpnp_manifest_begin(&v->mit, manifest_body));
	BAD_VALUE_CHECK(v->mit, pad, 1u, kpnp_manifest_next(&v->mit, &v->item[0]), KPNP_OK);

	INVALID(kpnp_manifest_write(v->item, 2u, room, NULL));
	INVALID(kpnp_manifest_write(v->item, 2u, no_room_pointer(), &v->n));
	INVALID(kpnp_manifest_write(NULL, 2u, room, &v->n));
	GOOD(kpnp_manifest_write(NULL, 0u, room, &v->n));
	GOOD(kpnp_manifest_write(v->item, 2u, room, &v->n));
	SIZE_CHECK(v->item[0], kpnp_manifest_write(v->item, 2u, room, &v->n), KPNP_OK);
	v->item[1].size += 1u;
	TEST_CHECK(kpnp_manifest_write(v->item, 2u, room, &v->n) == KPNP_E_STRUCT_SIZE);
	v->item[1].size -= 1u;
	v->item[1].pad = 1u;
	INVALID(kpnp_manifest_write(v->item, 2u, room, &v->n));
	v->item[1].pad = 0u;
	v->item[1].pad_end[6] = 1u;
	INVALID(kpnp_manifest_write(v->item, 2u, room, &v->n));
	v->item[1].pad_end[6] = 0u;
	GOOD(kpnp_manifest_write(v->item, 1u, room, &v->n));

	INVALID(kpnp_manifest_tally(NULL, v->in, 1000u));
	INVALID(kpnp_manifest_tally(&v->total, no_pointer(), 1000u));
	GOOD(kpnp_manifest_tally(&v->total, v->in, 1000u));
}

/* A table environment that holds table 1 (4 entries, values of at most 8 bytes). */
static kpnp_result table_one(void *user, kpnp_table_id id, kpnp_tabledef *out)
{
	(void)user;
	if (id.v != 1u) {
		return KPNP_EMPTY;
	}
	out->entries = 4u;
	out->length = 8u;
	return KPNP_OK;
}

static void decl_classdef_args(void)
{
	fixture *v = &fx;
	static const uint8_t classdef[] = {0x01, 0x01, 0x07, 'M', 'Y', 'M', 'O', 'D', '_', 'e', 0x00, 0x00};

	reset();
	make_class_valid(v);
	v->in = kpnp_span_of(classdef, sizeof classdef);
	INVALID(kpnp_classdef_read(v->in, NULL, &v->arena, &v->cls_out));
	INVALID(kpnp_classdef_read(v->in, &v->env, NULL, &v->cls_out));
	INVALID(kpnp_classdef_read(v->in, &v->env, &v->arena, NULL));
	INVALID(kpnp_classdef_read(no_pointer(), &v->env, &v->arena, &v->cls_out));
	GOOD(kpnp_classdef_read(v->in, &v->env, &v->arena, &v->cls_out));
	SIZE_CHECK(v->env, kpnp_classdef_read(v->in, &v->env, &v->arena, &v->cls_out), KPNP_OK);
	BAD_VALUE_CHECK(v->env, pad, 1u, kpnp_classdef_read(v->in, &v->env, &v->arena, &v->cls_out), KPNP_OK);
	BAD_VALUE_CHECK(v->env, table_of, NULL, kpnp_classdef_read(v->in, &v->env, &v->arena, &v->cls_out), KPNP_OK);
	INVALID(kpnp_classdef_write(NULL, v->out, &v->n));
	INVALID(kpnp_classdef_write(&v->cdef, v->out, NULL));
	INVALID(kpnp_classdef_write(&v->cdef, no_room_pointer(), &v->n));
	GOOD(kpnp_classdef_write(&v->cdef, v->out, &v->n));
	SIZE_CHECK(v->cdef, kpnp_classdef_write(&v->cdef, v->out, &v->n), KPNP_OK);
	v->cdef.pad[0] = 1u;
	INVALID(kpnp_classdef_write(&v->cdef, v->out, &v->n));
	v->cdef.pad[0] = 0u;
	v->fdef[1].size += 1u;
	TEST_CHECK(kpnp_classdef_write(&v->cdef, v->out, &v->n) == KPNP_E_STRUCT_SIZE);
	v->fdef[1].size -= 1u;
	v->fdef[0].pad = 1u;
	INVALID(kpnp_classdef_write(&v->cdef, v->out, &v->n));
	v->fdef[0].pad = 0u;
}

static void decl_tabledef_args(void)
{
	fixture *v = &fx;
	static const uint8_t tabledef[] = {0x01, 0x03, 't', '.', 'a', 0x01, 0x01};

	reset();
	v->in = kpnp_span_of(tabledef, sizeof tabledef);
	set_name_text(&v->tdef.name, "t.a");
	INVALID(kpnp_tabledef_read(v->in, KPNP_CLIENT_LIMIT_MAX, NULL));
	INVALID(kpnp_tabledef_read(no_pointer(), KPNP_CLIENT_LIMIT_MAX, &v->tdef));
	INVALID(kpnp_tabledef_read(v->in, 0u, &v->tdef));
	INVALID(kpnp_tabledef_read(v->in, (uint64_t)KPNP_CLIENT_LIMIT_MAX + 1u, &v->tdef));
	GOOD(kpnp_tabledef_read(v->in, KPNP_CLIENT_LIMIT_MAX, &v->tdef));
	SIZE_CHECK(v->tdef, kpnp_tabledef_read(v->in, KPNP_CLIENT_LIMIT_MAX, &v->tdef), KPNP_OK);
	INVALID(kpnp_tabledef_write(NULL, v->out, &v->n));
	INVALID(kpnp_tabledef_write(&v->tdef, v->out, NULL));
	INVALID(kpnp_tabledef_write(&v->tdef, no_room_pointer(), &v->n));
	GOOD(kpnp_tabledef_write(&v->tdef, v->out, &v->n));
	SIZE_CHECK(v->tdef, kpnp_tabledef_write(&v->tdef, v->out, &v->n), KPNP_OK);
	v->tdef.pad[4] = 1u;
	INVALID(kpnp_tabledef_write(&v->tdef, v->out, &v->n));
	v->tdef.pad[4] = 0u;
	v->tdef.id = kpnp_table_id_of(0u);
	INVALID(kpnp_tabledef_write(&v->tdef, v->out, &v->n));
	v->tdef.id = kpnp_table_id_of(KPNP_TABLE_NUM_MAX + 1u);
	INVALID(kpnp_tabledef_write(&v->tdef, v->out, &v->n));
	v->tdef.id = kpnp_table_id_of(KPNP_TABLE_NUM_MAX);
	GOOD(kpnp_tabledef_write(&v->tdef, v->out, &v->n));
}

static void decl_tableset_args(void)
{
	fixture *v = &fx;
	static const uint8_t tableset[] = {0x01, 0x01, 'a'};

	reset();
	v->env.table_of = table_one;
	v->in = kpnp_span_of(tableset, sizeof tableset);
	INVALID(kpnp_tableset_read(v->in, NULL, &v->tset));
	INVALID(kpnp_tableset_read(v->in, &v->env, NULL));
	INVALID(kpnp_tableset_read(no_pointer(), &v->env, &v->tset));
	GOOD(kpnp_tableset_read(v->in, &v->env, &v->tset));
	SIZE_CHECK(v->tset, kpnp_tableset_read(v->in, &v->env, &v->tset), KPNP_OK);
	SIZE_CHECK(v->env, kpnp_tableset_read(v->in, &v->env, &v->tset), KPNP_OK);
	INVALID(kpnp_tableset_write(NULL, v->out, &v->n));
	INVALID(kpnp_tableset_write(&v->tset, v->out, NULL));
	INVALID(kpnp_tableset_write(&v->tset, no_room_pointer(), &v->n));
	GOOD(kpnp_tableset_write(&v->tset, v->out, &v->n));
	SIZE_CHECK(v->tset, kpnp_tableset_write(&v->tset, v->out, &v->n), KPNP_OK);
	v->tset.table = kpnp_table_id_of(0u);
	INVALID(kpnp_tableset_write(&v->tset, v->out, &v->n));
	v->tset.table = kpnp_table_id_of(1u);
	v->tset.value = kpnp_span_of(NULL, 1u);
	INVALID(kpnp_tableset_write(&v->tset, v->out, &v->n));
	v->tset.value = kpnp_span_of(NULL, 0u);
}

static void decl_baseline_args(void)
{
	fixture *v = &fx;
	static const uint8_t baseline[] = {0x05, 0x01, 0x0C, 0x03, 0x05}; /* entity 5, class 1, head 0C, values 3 and 5 */

	reset();
	make_class_valid(v);
	GOOD(kpnp_class_compile(&v->cdef, &v->env, &v->arena, &v->cls_out));
	v->ctx.user = &v->cls_out;
	v->ctx.class_of = args_class_of;
	v->ctx.max_entities = 8u;
	v->in = kpnp_span_of(baseline, sizeof baseline);
	v->rec.entity = kpnp_entity_of(5u);
	v->rec.head.w[0] = 0x0Cu;
	INVALID(kpnp_baseline_read(v->in, NULL, &v->rec, v->row));
	INVALID(kpnp_baseline_read(v->in, &v->ctx, NULL, v->row));
	INVALID(kpnp_baseline_read(v->in, &v->ctx, &v->rec, NULL));
	INVALID(kpnp_baseline_read(no_pointer(), &v->ctx, &v->rec, v->row));
	GOOD(kpnp_baseline_read(v->in, &v->ctx, &v->rec, v->row));
	SIZE_CHECK(v->ctx, kpnp_baseline_read(v->in, &v->ctx, &v->rec, v->row), KPNP_OK);
	SIZE_CHECK(v->rec, kpnp_baseline_read(v->in, &v->ctx, &v->rec, v->row), KPNP_OK);
	PAD_IGNORED_CHECK(v->rec, kpnp_baseline_read(v->in, &v->ctx, &v->rec, v->row), KPNP_OK);
	INVALID(kpnp_baseline_write(NULL, v->cls_out, v->row, v->out, &v->n));
	INVALID(kpnp_baseline_write(&v->rec, NULL, v->row, v->out, &v->n));
	INVALID(kpnp_baseline_write(&v->rec, v->cls_out, NULL, v->out, &v->n));
	INVALID(kpnp_baseline_write(&v->rec, v->cls_out, v->row, v->out, NULL));
	INVALID(kpnp_baseline_write(&v->rec, v->cls_out, v->row, no_room_pointer(), &v->n));
	GOOD(kpnp_baseline_write(&v->rec, v->cls_out, v->row, v->out, &v->n));
	SIZE_CHECK(v->rec, kpnp_baseline_write(&v->rec, v->cls_out, v->row, v->out, &v->n), KPNP_OK);
	BAD_VALUE_CHECK(v->rec, pad, 1u, kpnp_baseline_write(&v->rec, v->cls_out, v->row, v->out, &v->n), KPNP_OK);
}

static void decl_writer(void)
{
	static const uint8_t level_ok[] = {0x01, 0x02, 0xA0, 0x8D, 0x06, 0x01, 0x04, 'm', 'a', 'i', 'n', 0x03, 's', 'r',
	                                   '1',  0x07, 'S',  'k',  'i',  'd',  'r',  'o', 'w', 0x08, 'k', 'p', '.', 'p',
	                                   'm',  'o',  'v',  'e',  0x00};
	fixture *v = &fx;

	reset();
	GOOD(kpnp_level_read(kpnp_span_of(level_ok, sizeof level_ok), 2048u, &v->level));
	v->set.max_message = 4096u;
	v->set.max_manifest = 4096u;
	INVALID(kpnp_decl_cursor_init(NULL));
	v->cur.phase = 3u;
	v->cur.next = 9u;
	GOOD(kpnp_decl_cursor_init(&v->cur));
	TEST_CHECK(v->cur.phase == 0u && v->cur.next == 0u && v->cur.size == SZ(v->cur));
	v->cur.size = 0u;
	EXPECT(kpnp_decl_cursor_init(&v->cur), KPNP_E_STRUCT_SIZE);
	v->cur.size = SZ(v->cur) + 1u;
	EXPECT(kpnp_decl_cursor_init(&v->cur), KPNP_E_STRUCT_SIZE);
	v->cur.size = SZ(v->cur) - 1u;
	EXPECT(kpnp_decl_cursor_init(&v->cur), KPNP_E_STRUCT_SIZE);
	v->cur.size = SZ(v->cur);

	INVALID(kpnp_decl_write_next(NULL, &v->cur, &v->type, v->out, &v->n));
	INVALID(kpnp_decl_write_next(&v->set, NULL, &v->type, v->out, &v->n));
	INVALID(kpnp_decl_write_next(&v->set, &v->cur, NULL, v->out, &v->n));
	INVALID(kpnp_decl_write_next(&v->set, &v->cur, &v->type, v->out, NULL));
	INVALID(kpnp_decl_write_next(&v->set, &v->cur, &v->type, no_room_pointer(), &v->n));
	/* the first message is the level; with the lists empty, every later call finds the set written */
	GOOD(kpnp_decl_write_next(&v->set, &v->cur, &v->type, v->out, &v->n));
	TEST_CHECK(v->type.v == KPNP_MSG_LEVEL && v->n == sizeof level_ok);
	SIZE_CHECK(v->set, kpnp_decl_write_next(&v->set, &v->cur, &v->type, v->out, &v->n), KPNP_EMPTY);
	SIZE_CHECK(v->cur, kpnp_decl_write_next(&v->set, &v->cur, &v->type, v->out, &v->n), KPNP_EMPTY);
	SIZE_CHECK(v->level, kpnp_decl_write_next(&v->set, &v->cur, &v->type, v->out, &v->n), KPNP_EMPTY);
	BAD_VALUE_CHECK(v->set, pad, 1u, kpnp_decl_write_next(&v->set, &v->cur, &v->type, v->out, &v->n), KPNP_EMPTY);
	v->set.level = NULL;
	INVALID(kpnp_decl_write_next(&v->set, &v->cur, &v->type, v->out, &v->n));
	v->set.level = &v->level;
	/* an accessor is required for every list that is not empty, and for no other */
	v->set.manifest_at = NULL;
	EXPECT(kpnp_decl_write_next(&v->set, &v->cur, &v->type, v->out, &v->n), KPNP_EMPTY);
	v->set.manifest_count = 1u;
	INVALID(kpnp_decl_write_next(&v->set, &v->cur, &v->type, v->out, &v->n));
	v->set.manifest_at = manifest_none;
	EXPECT(kpnp_decl_write_next(&v->set, &v->cur, &v->type, v->out, &v->n), KPNP_EMPTY);
	v->set.table_at = NULL;
	v->set.table_count = 2u;
	INVALID(kpnp_decl_write_next(&v->set, &v->cur, &v->type, v->out, &v->n));
	v->set.table_at = table_at_none;
	v->set.value_at = NULL;
	v->set.value_count = 2u;
	INVALID(kpnp_decl_write_next(&v->set, &v->cur, &v->type, v->out, &v->n));
	v->set.value_at = value_none;
	v->set.class_at = NULL;
	v->set.class_count = 2u;
	INVALID(kpnp_decl_write_next(&v->set, &v->cur, &v->type, v->out, &v->n));
	v->set.class_at = class_at_none;
	v->set.baseline_at = NULL;
	v->set.baseline_count = 2u;
	INVALID(kpnp_decl_write_next(&v->set, &v->cur, &v->type, v->out, &v->n));
	v->set.baseline_at = baseline_none;
	EXPECT(kpnp_decl_write_next(&v->set, &v->cur, &v->type, v->out, &v->n), KPNP_EMPTY);
}

/* ---- payload.h ---- */

/* A SNAP of part 0 whose player record names a class that is not declared, so that every read of it fails the same
   way and leaves the walk where it was; a SNAP of part 1; an INPUT of one command. */
static const uint8_t snap_part0[] = {0x01, 0x01, 0x00, 0x00, 0x00, 0x05, 0x02, 0x04, 0x00};
static const uint8_t snap_part1[] = {0x01, 0x01, 0x00, 0x00, 0x03, 0x61, 0x61};
static const uint8_t input_one[] = {0x01, 0x00, 0x05, 0x01, 0x00};

#define PARTS KPNP_MAX_PARTS_MAX /* the largest "max_parts": the bytes of v->in read as part 48 */

static void payload_begin_next(void)
{
	fixture *v = &fx;
	kpnp_span part0 = kpnp_span_of(snap_part0, sizeof snap_part0);
	kpnp_span one = kpnp_span_of(input_one, sizeof input_one);

	reset();
	INVALID(kpnp_snap_begin(&v->bit, NULL, v->in, PARTS));
	INVALID(kpnp_snap_begin(NULL, &v->sh, v->in, PARTS));
	INVALID(kpnp_snap_begin(&v->bit, &v->sh, no_pointer(), PARTS));
	INVALID(kpnp_snap_begin(&v->bit, &v->sh, v->in, 0u));
	INVALID(kpnp_snap_begin(&v->bit, &v->sh, v->in, KPNP_MAX_PARTS_MAX + 1u));
	GOOD(kpnp_snap_begin(&v->bit, &v->sh, v->in, PARTS));
	SIZE_CHECK(v->sh, kpnp_snap_begin(&v->bit, &v->sh, v->in, PARTS), KPNP_OK);
	SIZE_CHECK(v->bit, kpnp_snap_begin(&v->bit, &v->sh, v->in, PARTS), KPNP_OK);
	BAD_VALUE_CHECK(v->bit, pad, 1u, kpnp_snap_begin(&v->bit, &v->sh, v->in, PARTS), KPNP_OK);
	INVALID(kpnp_event_begin(&v->bit, NULL, v->in));
	INVALID(kpnp_event_begin(NULL, &v->eh, v->in));
	INVALID(kpnp_event_begin(&v->bit, &v->eh, no_pointer()));
	GOOD(kpnp_event_begin(&v->bit, &v->eh, v->in));
	SIZE_CHECK(v->eh, kpnp_event_begin(&v->bit, &v->eh, v->in), KPNP_OK);
	SIZE_CHECK(v->bit, kpnp_event_begin(&v->bit, &v->eh, v->in), KPNP_OK);
	INVALID(kpnp_input_begin(&v->bit, NULL, one));
	INVALID(kpnp_input_begin(NULL, &v->ih, one));
	INVALID(kpnp_input_begin(&v->bit, &v->ih, no_pointer()));
	GOOD(kpnp_input_begin(&v->bit, &v->ih, one));
	SIZE_CHECK(v->ih, kpnp_input_begin(&v->bit, &v->ih, one), KPNP_OK);
	BAD_VALUE_CHECK(v->bit, pad, 1u, kpnp_input_begin(&v->bit, &v->ih, one), KPNP_OK);
	EXPECT(kpnp_input_begin(&v->bit, &v->ih, v->in), KPNP_E_RANGE); /* a count of 97 */
	INVALID(kpnp_cevent_begin(&v->bit, NULL, v->in));
	INVALID(kpnp_cevent_begin(NULL, &v->ch, v->in));
	INVALID(kpnp_cevent_begin(&v->bit, &v->ch, no_pointer()));
	GOOD(kpnp_cevent_begin(&v->bit, &v->ch, v->in));
	SIZE_CHECK(v->ch, kpnp_cevent_begin(&v->bit, &v->ch, v->in), KPNP_OK);
	BAD_VALUE_CHECK(v->bit, pad, 1u, kpnp_cevent_begin(&v->bit, &v->ch, v->in), KPNP_OK);

	/* the player record of part 0: a class that is not declared leaves the walk as it was */
	GOOD(kpnp_snap_begin(&v->bit, &v->sh, part0, PARTS));
	INVALID(kpnp_snap_player(NULL, &v->ctx, &v->sh, &v->rec, v->row));
	INVALID(kpnp_snap_player(&v->bit, NULL, &v->sh, &v->rec, v->row));
	INVALID(kpnp_snap_player(&v->bit, &v->ctx, NULL, &v->rec, v->row));
	INVALID(kpnp_snap_player(&v->bit, &v->ctx, &v->sh, NULL, v->row));
	INVALID(kpnp_snap_player(&v->bit, &v->ctx, &v->sh, &v->rec, NULL));
	EXPECT(kpnp_snap_player(&v->bit, &v->ctx, &v->sh, &v->rec, v->row), KPNP_E_RANGE);
	SIZE_CHECK(v->sh, kpnp_snap_player(&v->bit, &v->ctx, &v->sh, &v->rec, v->row), KPNP_E_RANGE);
	SIZE_CHECK(v->bit, kpnp_snap_player(&v->bit, &v->ctx, &v->sh, &v->rec, v->row), KPNP_E_RANGE);
	SIZE_CHECK(v->ctx, kpnp_snap_player(&v->bit, &v->ctx, &v->sh, &v->rec, v->row), KPNP_E_RANGE);
	SIZE_CHECK(v->rec, kpnp_snap_player(&v->bit, &v->ctx, &v->sh, &v->rec, v->row), KPNP_E_RANGE);
	/* a part that is not part 0 has no player record */
	GOOD(kpnp_snap_begin(&v->bit, &v->sh, kpnp_span_of(snap_part1, sizeof snap_part1), PARTS));
	INVALID(kpnp_snap_player(&v->bit, &v->ctx, &v->sh, &v->rec, v->row));
}

/* The four next functions take the same arguments; `want` is what each read of the walk gives. */
#define NEXT_CHECKS(fn, want) \
	do { \
		INVALID(fn(NULL, &v->ctx, &v->rec, v->row)); \
		INVALID(fn(&v->bit, NULL, &v->rec, v->row)); \
		INVALID(fn(&v->bit, &v->ctx, NULL, v->row)); \
		INVALID(fn(&v->bit, &v->ctx, &v->rec, NULL)); \
		EXPECT(fn(&v->bit, &v->ctx, &v->rec, v->row), want); \
		SIZE_CHECK(v->bit, fn(&v->bit, &v->ctx, &v->rec, v->row), want); \
		BAD_VALUE_CHECK(v->bit, pad, 1u, fn(&v->bit, &v->ctx, &v->rec, v->row), want); \
		SIZE_CHECK(v->ctx, fn(&v->bit, &v->ctx, &v->rec, v->row), want); \
		BAD_VALUE_CHECK(v->ctx, pad, 1u, fn(&v->bit, &v->ctx, &v->rec, v->row), want); \
		SIZE_CHECK(v->rec, fn(&v->bit, &v->ctx, &v->rec, v->row), want); \
		PAD_IGNORED_CHECK(v->rec, fn(&v->bit, &v->ctx, &v->rec, v->row), want); \
	} while (0)

static void payload_next(void)
{
	fixture *v = &fx;

	reset();
	/* every record here is refused by its class or its number, which leaves the walk where it was */
	GOOD(kpnp_snap_begin(&v->bit, &v->sh, kpnp_span_of(snap_part1, sizeof snap_part1), PARTS));
	NEXT_CHECKS(kpnp_snap_next, KPNP_E_RANGE);
	GOOD(kpnp_snap_begin(&v->bit, &v->sh, kpnp_span_of(snap_part0, sizeof snap_part0), PARTS));
	EXPECT(kpnp_snap_next(&v->bit, &v->ctx, &v->rec, v->row), KPNP_E_INVALID); /* the player record comes first */
	GOOD(kpnp_event_begin(&v->bit, &v->eh, v->in));
	NEXT_CHECKS(kpnp_event_next, KPNP_E_RANGE);
	GOOD(kpnp_input_begin(&v->bit, &v->ih, kpnp_span_of(input_one, sizeof input_one)));
	NEXT_CHECKS(kpnp_input_next, KPNP_E_RANGE);
	GOOD(kpnp_cevent_begin(&v->bit, &v->ch, v->in));
	NEXT_CHECKS(kpnp_cevent_next, KPNP_E_RANGE);
}

static void payload_writer(void)
{
	fixture *v = &fx;
	kpnp_span vis = kpnp_span_of(v->bytes + 32, 2u); /* beyond the bytes the writer fills */

	reset();
	INVALID(kpnp_body_writer_init(NULL, v->out));
	INVALID(kpnp_body_writer_init(&v->bw, no_room_pointer()));
	v->bw.len = 5u;
	v->bw.pf_at = 2u;
	v->bw.prev = kpnp_entity_of(7u);
	GOOD(kpnp_body_writer_init(&v->bw, v->out));
	TEST_CHECK(v->bw.buf.p == v->bytes && v->bw.buf.n == sizeof v->bytes);
	TEST_CHECK(v->bw.len == 0u && v->bw.pf_at == 0u && v->bw.prev.v == 0u);
	SIZE_CHECK(v->bw, kpnp_body_writer_init(&v->bw, v->out), KPNP_OK);
	GOOD(kpnp_body_writer_init(&v->bw, kpnp_mspan_of(NULL, 0u)));

	/* a writer whose position lies outside its room is not one */
	GOOD(kpnp_body_writer_init(&v->bw, v->out));
	v->sh.number = kpnp_snap_num_of(1u);
	INVALID(kpnp_snap_write_head(NULL, &v->sh));
	INVALID(kpnp_snap_write_head(&v->bw, NULL));
	GOOD(kpnp_snap_write_head(&v->bw, &v->sh));
	v->bw.len = 0u;
	v->bw.pf_at = 0u;
	SIZE_CHECK(v->bw, kpnp_snap_write_head(&v->bw, &v->sh), KPNP_OK);
	v->bw.len = 0u;
	v->bw.pf_at = 0u;
	SIZE_CHECK(v->sh, kpnp_snap_write_head(&v->bw, &v->sh), KPNP_OK);
	v->bw.len = 0u;
	v->bw.pf_at = 0u;
	BAD_VALUE_CHECK(v->sh, pad, 1u, kpnp_snap_write_head(&v->bw, &v->sh), KPNP_OK);
	v->bw.len = 0u;
	v->bw.pf_at = 0u;
	BAD_VALUE_CHECK(v->sh, number, kpnp_snap_num_of(0u), kpnp_snap_write_head(&v->bw, &v->sh), KPNP_OK);
	v->bw.len = sizeof v->bytes + 1u;
	INVALID(kpnp_snap_write_head(&v->bw, &v->sh));
	v->bw.len = 4u;
	v->bw.pf_at = 5u;
	INVALID(kpnp_snap_write_head(&v->bw, &v->sh));
	v->bw.pf_at = 0u;
	v->bw.len = 0u;

	/* "vis" and the last-part bit need a head; "vis" needs part 0 */
	GOOD(kpnp_body_writer_init(&v->bw, v->out));
	INVALID(kpnp_snap_write_vis(&v->bw, vis));
	INVALID(kpnp_snap_mark_last(NULL));
	INVALID(kpnp_snap_mark_last(&v->bw));
	GOOD(kpnp_snap_write_head(&v->bw, &v->sh));
	INVALID(kpnp_snap_write_vis(NULL, vis));
	INVALID(kpnp_snap_write_vis(&v->bw, no_pointer()));
	GOOD(kpnp_snap_write_vis(&v->bw, vis));
	SIZE_CHECK(v->bw, kpnp_snap_write_vis(&v->bw, vis), KPNP_OK);
	GOOD(kpnp_snap_mark_last(&v->bw));
	SIZE_CHECK(v->bw, kpnp_snap_mark_last(&v->bw), KPNP_OK);
	v->bw.pf_at = v->bw.len; /* at the end: there is no byte of "pf" */
	INVALID(kpnp_snap_mark_last(&v->bw));
	GOOD(kpnp_body_writer_init(&v->bw, v->out));
	v->sh.pf = 2u;
	GOOD(kpnp_snap_write_head(&v->bw, &v->sh));
	INVALID(kpnp_snap_write_vis(&v->bw, vis)); /* part 1 */
	v->sh.pf = 0u;
	v->bw.len = 0u;
	v->bw.pf_at = 0u;

	INVALID(kpnp_event_write_head(NULL, &v->eh));
	INVALID(kpnp_event_write_head(&v->bw, NULL));
	GOOD(kpnp_event_write_head(&v->bw, &v->eh));
	v->bw.len = 0u;
	SIZE_CHECK(v->bw, kpnp_event_write_head(&v->bw, &v->eh), KPNP_OK);
	v->bw.len = 0u;
	SIZE_CHECK(v->eh, kpnp_event_write_head(&v->bw, &v->eh), KPNP_OK);
	v->bw.len = 0u;
	BAD_VALUE_CHECK(v->eh, pad, 1u, kpnp_event_write_head(&v->bw, &v->eh), KPNP_OK);
	v->bw.len = 0u;
	INVALID(kpnp_input_write_head(NULL, &v->ih));
	INVALID(kpnp_input_write_head(&v->bw, NULL));
	GOOD(kpnp_input_write_head(&v->bw, &v->ih));
	v->bw.len = 0u;
	SIZE_CHECK(v->ih, kpnp_input_write_head(&v->bw, &v->ih), KPNP_OK);
	v->bw.len = 0u;
	BAD_VALUE_CHECK(v->ih, pad, 1u, kpnp_input_write_head(&v->bw, &v->ih), KPNP_OK);
	v->bw.len = 0u;
	BAD_VALUE_CHECK(v->ih, count, 33u, kpnp_input_write_head(&v->bw, &v->ih), KPNP_OK);
	v->bw.len = 0u;
	INVALID(kpnp_cevent_write_head(NULL, &v->ch));
	INVALID(kpnp_cevent_write_head(&v->bw, NULL));
	GOOD(kpnp_cevent_write_head(&v->bw, &v->ch));
	v->bw.len = 0u;
	SIZE_CHECK(v->ch, kpnp_cevent_write_head(&v->bw, &v->ch), KPNP_OK);
	v->bw.len = 0u;
	BAD_VALUE_CHECK(v->ch, pad, 1u, kpnp_cevent_write_head(&v->bw, &v->ch), KPNP_OK);
	v->bw.len = 0u;

}

static void payload_writer_records(void)
{
	fixture *v = &fx;
	size_t head_len;

	reset();
	GOOD(kpnp_body_writer_init(&v->bw, v->out));
	v->sh.number = kpnp_snap_num_of(1u);
	GOOD(kpnp_snap_write_head(&v->bw, &v->sh)); /* part 0 */
	head_len = v->bw.len;
	/* the player record, from a player class: head bit 1 and "ref" 2 (class 1, from zero) */
	make_class_valid(v);
	v->cdef.kind = KPNP_KIND_PLAYER;
	GOOD(kpnp_class_compile(&v->cdef, &v->env, &v->arena, &v->cls_out));
	v->rec.shape = KPNP_SHAPE_PLAYER;
	v->rec.head.w[0] = 2u;
	v->rec.ref = 2u;
	INVALID(kpnp_snap_write_player(NULL, &v->rec, v->cls_out, NULL, v->row));
	INVALID(kpnp_snap_write_player(&v->bw, NULL, v->cls_out, NULL, v->row));
	INVALID(kpnp_snap_write_player(&v->bw, &v->rec, NULL, NULL, v->row));
	INVALID(kpnp_snap_write_player(&v->bw, &v->rec, v->cls_out, NULL, NULL));
	GOOD(kpnp_snap_write_player(&v->bw, &v->rec, v->cls_out, NULL, v->row));
	TEST_CHECK(v->bw.len == head_len + 2u && v->bytes[head_len] == 0x02u && v->bytes[head_len + 1u] == 0x02u);
	v->bw.len = head_len;
	GOOD(kpnp_snap_write_player(&v->bw, &v->rec, v->cls_out, v->start, v->row));
	v->bw.len = head_len;
	SIZE_CHECK(v->rec, kpnp_snap_write_player(&v->bw, &v->rec, v->cls_out, NULL, v->row), KPNP_OK);
	v->bw.len = head_len;
	BAD_VALUE_CHECK(v->rec, pad, 1u, kpnp_snap_write_player(&v->bw, &v->rec, v->cls_out, NULL, v->row), KPNP_OK);
	v->bw.len = head_len;
	BAD_VALUE_CHECK(v->rec, shape, KPNP_SHAPE_ENTITY,
	                kpnp_snap_write_player(&v->bw, &v->rec, v->cls_out, NULL, v->row), KPNP_OK);
	v->bw.len = head_len;
	SIZE_CHECK(v->bw, kpnp_snap_write_player(&v->bw, &v->rec, v->cls_out, NULL, v->row), KPNP_OK);
	v->bw.len = head_len;

	/* an entity record, from an entity class: entity 5, from zero (step 5, head bit 1, "ref" 2) */
	make_class_valid(v);
	GOOD(kpnp_class_compile(&v->cdef, &v->env, &v->arena, &v->cls_out));
	v->rec.shape = KPNP_SHAPE_ENTITY;
	v->rec.entity = kpnp_entity_of(5u);
	INVALID(kpnp_body_write_record(NULL, &v->rec, v->cls_out, NULL, v->row));
	INVALID(kpnp_body_write_record(&v->bw, NULL, v->cls_out, NULL, v->row));
	INVALID(kpnp_body_write_record(&v->bw, &v->rec, NULL, NULL, v->row));
	INVALID(kpnp_body_write_record(&v->bw, &v->rec, v->cls_out, NULL, NULL));
	GOOD(kpnp_body_write_record(&v->bw, &v->rec, v->cls_out, NULL, v->row));
	TEST_CHECK(v->bw.len == head_len + 3u && v->bw.prev.v == 5u && v->bytes[head_len] == 0x05u);
	INVALID(kpnp_body_write_record(&v->bw, &v->rec, v->cls_out, NULL, v->row)); /* entity 5 again: no step */
	v->bw.len = head_len;
	v->bw.prev = kpnp_entity_of(0u);
	GOOD(kpnp_body_write_record(&v->bw, &v->rec, v->cls_out, v->start, v->row));
	v->bw.len = head_len;
	v->bw.prev = kpnp_entity_of(0u);
	SIZE_CHECK(v->bw, kpnp_body_write_record(&v->bw, &v->rec, v->cls_out, NULL, v->row), KPNP_OK);
	v->bw.len = head_len;
	v->bw.prev = kpnp_entity_of(0u);
	SIZE_CHECK(v->rec, kpnp_body_write_record(&v->bw, &v->rec, v->cls_out, NULL, v->row), KPNP_OK);
	v->bw.len = head_len;
	v->bw.prev = kpnp_entity_of(0u);
	BAD_VALUE_CHECK(v->rec, pad, 1u, kpnp_body_write_record(&v->bw, &v->rec, v->cls_out, NULL, v->row), KPNP_OK);
	v->bw.len = head_len;
	v->bw.prev = kpnp_entity_of(0u);
	BAD_VALUE_CHECK(v->rec, shape, KPNP_SHAPE_PLAYER,
	                kpnp_body_write_record(&v->bw, &v->rec, v->cls_out, NULL, v->row), KPNP_OK);
	v->bw.len = head_len;
	v->bw.prev = kpnp_entity_of(0u);
	/* a record that does not fit leaves the writer as it was */
	v->bw.buf.n = head_len + 2u;
	EXPECT(kpnp_body_write_record(&v->bw, &v->rec, v->cls_out, NULL, v->row), KPNP_E_BUFFER);
	TEST_CHECK(v->bw.len == head_len && v->bw.prev.v == 0u);
}

static void payload_misc(void)
{
	fixture *v = &fx;
	kpnp_mspan apart = kpnp_mspan_of(v->bytes + 16, 32u); /* room that does not overlap the input */

	reset();
	INVALID(kpnp_serial_body_read(v->in, NULL, &v->span));
	INVALID(kpnp_serial_body_read(v->in, &v->level_out, NULL));
	INVALID(kpnp_serial_body_read(no_pointer(), &v->level_out, &v->span));
	GOOD(kpnp_serial_body_read(v->in, &v->level_out, &v->span));
	INVALID(kpnp_serial_body_write(v->level_out, v->in, v->out, NULL));
	INVALID(kpnp_serial_body_write(v->level_out, no_pointer(), v->out, &v->n));
	INVALID(kpnp_serial_body_write(v->level_out, v->in, no_room_pointer(), &v->n));
	GOOD(kpnp_serial_body_write(v->level_out, v->in, apart, &v->n));

	INVALID(kpnp_filereq_read(v->in, NULL));
	INVALID(kpnp_filereq_read(no_pointer(), &v->freq));
	GOOD(kpnp_filereq_read(v->in, &v->freq));
	SIZE_CHECK(v->freq, kpnp_filereq_read(v->in, &v->freq), KPNP_OK);
	INVALID(kpnp_filereq_write(NULL, v->out, &v->n));
	INVALID(kpnp_filereq_write(&v->freq, v->out, NULL));
	INVALID(kpnp_filereq_write(&v->freq, no_room_pointer(), &v->n));
	GOOD(kpnp_filereq_write(&v->freq, apart, &v->n));
	SIZE_CHECK(v->freq, kpnp_filereq_write(&v->freq, apart, &v->n), KPNP_OK);
	BAD_VALUE_CHECK(v->freq, pad, 1u, kpnp_filereq_write(&v->freq, apart, &v->n), KPNP_OK);
	INVALID(kpnp_filedata_read(v->in, NULL));
	INVALID(kpnp_filedata_read(no_pointer(), &v->fdata));
	GOOD(kpnp_filedata_read(v->in, &v->fdata));
	SIZE_CHECK(v->fdata, kpnp_filedata_read(v->in, &v->fdata), KPNP_OK);
	INVALID(kpnp_filedata_write(NULL, v->out, &v->n));
	INVALID(kpnp_filedata_write(&v->fdata, v->out, NULL));
	INVALID(kpnp_filedata_write(&v->fdata, no_room_pointer(), &v->n));
	GOOD(kpnp_filedata_write(&v->fdata, apart, &v->n));
	SIZE_CHECK(v->fdata, kpnp_filedata_write(&v->fdata, apart, &v->n), KPNP_OK);
	BAD_VALUE_CHECK(v->fdata, pad, 1u, kpnp_filedata_write(&v->fdata, apart, &v->n), KPNP_OK);
	BAD_VALUE_CHECK(v->fdata, data, kpnp_span_of(NULL, 1u), kpnp_filedata_write(&v->fdata, apart, &v->n), KPNP_OK);
}

/* ---- gamebytes.h and demofmt.h ---- */

static void gamebytes_new(void)
{
	fixture *v = &fx;

	reset();
	INVALID(kpnp_legacy_unit_test(v->in, NULL));
	INVALID(kpnp_legacy_unit_test(no_pointer(), &v->verdict));
	GOOD(kpnp_legacy_unit_test(kpnp_span_of(NULL, 0u), &v->verdict)); /* an empty unit is never sent */
	GOOD(kpnp_legacy_unit_test(v->in, &v->verdict));
	INVALID(kpnp_gamedata_unit_test(v->in, NULL));
	INVALID(kpnp_gamedata_unit_test(no_pointer(), &v->verdict));
	/* the first byte of the fixture is no item kind of 1 to 3: the unit is never sent */
	GOOD(kpnp_gamedata_unit_test(v->in, &v->verdict));
	INVALID(kpnp_stuffed_sound(v->in, NULL));
	INVALID(kpnp_stuffed_sound(no_pointer(), &v->path));
	GOOD(kpnp_stuffed_sound(v->in, &v->path));
}

static void demo_args(void)
{
	fixture *v = &fx;

	reset();
	INVALID(kpnp_demo_begin(NULL, v->in));
	INVALID(kpnp_demo_begin(&v->dit, no_pointer()));
	/* the 8 zero bytes are not the signature: the checks pass and the bytes are refused */
	SIZE_CHECK(v->dit, kpnp_demo_begin(&v->dit, v->in), KPNP_E_MALFORMED);
	INVALID(kpnp_demo_next(NULL, &v->drec));
	INVALID(kpnp_demo_next(&v->dit, NULL));
	/* a walk that was never begun has no bytes: its end */
	SIZE_CHECK(v->dit, kpnp_demo_next(&v->dit, &v->drec), KPNP_EMPTY);
	SIZE_CHECK(v->drec, kpnp_demo_next(&v->dit, &v->drec), KPNP_EMPTY);
	INVALID(kpnp_demo_signature_write(v->out, NULL));
	INVALID(kpnp_demo_signature_write(no_room_pointer(), &v->n));
	GOOD(kpnp_demo_signature_write(v->out, &v->n));
	INVALID(kpnp_demo_record_write(NULL, v->out, &v->n));
	INVALID(kpnp_demo_record_write(&v->drec, v->out, NULL));
	INVALID(kpnp_demo_record_write(&v->drec, no_room_pointer(), &v->n));
	GOOD(kpnp_demo_record_write(&v->drec, v->out, &v->n));
	SIZE_CHECK(v->drec, kpnp_demo_record_write(&v->drec, v->out, &v->n), KPNP_OK);
	BAD_VALUE_CHECK(v->drec, pad, 1u, kpnp_demo_record_write(&v->drec, v->out, &v->n), KPNP_OK);
	BAD_VALUE_CHECK(v->drec, body, kpnp_span_of(NULL, 1u), kpnp_demo_record_write(&v->drec, v->out, &v->n), KPNP_OK);
}

/* ---- kpnp_codec_outcome: the table of 3.1 ---- */

static void outcome_table(void)
{
	static const kpnp_result peer[] = {KPNP_E_SHORT, KPNP_E_MALFORMED, KPNP_E_RANGE, KPNP_E_TRAILING, KPNP_E_LIMIT};
	/* by r (the rows of peer), then by where the fault lies: datagram, stream, body */
	static const kpnp_result want[5][3] = {
		{KPNP_DISCARDED, KPNP_WAIT, KPNP_E_PROTOCOL},
		{KPNP_DISCARDED, KPNP_E_PROTOCOL, KPNP_E_PROTOCOL},
		{KPNP_DISCARDED, KPNP_E_PROTOCOL, KPNP_E_PROTOCOL},
		{KPNP_DISCARDED, KPNP_E_PROTOCOL, KPNP_E_PROTOCOL},
		{KPNP_DISCARDED, KPNP_E_PROTOCOL, KPNP_E_PROTOCOL},
	};
	static const uint32_t at[3] = {KPNP_AT_DATAGRAM, KPNP_AT_STREAM, KPNP_AT_BODY};
	size_t i;
	size_t j;
	kpnp_result r;

	for (i = 0u; i < 5u; i++) {
		for (j = 0u; j < 3u; j++) {
			kpnp_result got = kpnp_codec_outcome(peer[i], at[j]);

			TEST_CHECK_(got == want[i][j], "%s at %u: %d", kpnp_result_name(peer[i]), (unsigned)at[j], (int)got);
		}
	}
	/* every other result is returned as it is, wherever the fault lies */
	for (r = KPNP_E_CANNOT_HOLD; r <= KPNP_WAIT + 1; r++) {
		bool mapped = r == KPNP_E_SHORT || r == KPNP_E_MALFORMED || r == KPNP_E_RANGE || r == KPNP_E_TRAILING ||
		              r == KPNP_E_LIMIT;

		for (j = 0u; j < 3u && !mapped; j++) {
			kpnp_result got = kpnp_codec_outcome(r, at[j]);

			TEST_CHECK_(got == r, "result %d at %u: %d", (int)r, (unsigned)at[j], (int)got);
		}
	}
	/* a place that is none of the three */
	EXPECT(kpnp_codec_outcome(KPNP_OK, 0u), KPNP_E_INVALID);
	EXPECT(kpnp_codec_outcome(KPNP_E_SHORT, 4u), KPNP_E_INVALID);
	EXPECT(kpnp_codec_outcome(KPNP_E_RANGE, UINT32_MAX), KPNP_E_INVALID);
}

/* ---- the layout of the values the codecs share ---- */

static void shared_values(void)
{
	kpnp_bits b;
	size_t words = COUNT_OF(b.w);
	unsigned ct_first = KPNP_CT_I8;
	unsigned ct_last = KPNP_CT_BYTES;

	memset(&b, 0, sizeof b);
	TEST_CHECK_(words * KPNP_BITS_WORD_BITS >= KPNP_BITSTR_MAX_BITS, "%u words", (unsigned)words);
	TEST_CHECK(words == KPNP_BITS_WORDS);
	TEST_CHECK(ct_first == 1u && ct_last == 11u && (unsigned)KPNP_CT_F32_DEG == 10u);
}

TEST_LIST = {
	{"prim_args", prim_args},
	{"frame_args", frame_args},
	{"negotiate_word_args", negotiate_word_args},
	{"negotiate_answer_args", negotiate_answer_args},
	{"control_params", control_params},
	{"control_hello", control_hello},
	{"control_hello_write", control_hello_write},
	{"control_messages", control_messages},
	{"control_streams", control_streams},
	{"control_helpers", control_helpers},
	{"class_args", class_args},
	{"record_args", record_args},
	{"decl_level_manifest", decl_level_manifest},
	{"decl_classdef_args", decl_classdef_args},
	{"decl_tabledef_args", decl_tabledef_args},
	{"decl_tableset_args", decl_tableset_args},
	{"decl_baseline_args", decl_baseline_args},
	{"decl_writer", decl_writer},
	{"payload_begin_next", payload_begin_next},
	{"payload_next", payload_next},
	{"payload_writer", payload_writer},
	{"payload_writer_records", payload_writer_records},
	{"payload_misc", payload_misc},
	{"gamebytes_new", gamebytes_new},
	{"demo_args", demo_args},
	{"outcome_table", outcome_table},
	{"shared_values", shared_values},
	{NULL, NULL}
};
