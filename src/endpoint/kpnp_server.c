/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The server endpoint (kpnp/kpnp.h). Until the stage that builds it, every function checks its arguments, size
   members and pads and then returns KPNP_E_NOT_IMPLEMENTED. */

#include "base/kpnp_diag.h"
#include "endpoint/kpnp_endargs.h"
#include "kpnp/codec/negotiate.h"
#include "kpnp/kpnp.h"
#include "kpnp/registry.h"

/* An IPv4 address in its one form: ip[4] to ip[15] and scope_id zero (kpnp/kpnp.h, kpnp_addr). */
static bool ipv4_canonical(const kpnp_addr *a)
{
	size_t i;

	for (i = 4u; i < sizeof a->ip; i++) {
		if (a->ip[i] != 0u) {
			return false;
		}
	}
	return a->scope_id == 0u;
}

/* 4.8, 5.2: an address of a family this library knows; the size first, a zero pad, and an IPv4 address in its one
   form. */
static kpnp_result check_addr(const kpnp_addr *a)
{
	kpnp_result r = kpnp_check_size(a->size, sizeof *a, sizeof *a);

	if (r != KPNP_OK) {
		return r;
	}
	if ((a->family != KPNP_AF_LOCAL && a->family != KPNP_AF_IPV4 && a->family != KPNP_AF_IPV6) ||
	    !kpnp_arg_pad_zero(&a->pad, sizeof a->pad)) {
		return KPNP_E_INVALID;
	}
	return (a->family == KPNP_AF_IPV4 && !ipv4_canonical(a)) ? KPNP_E_INVALID : KPNP_OK;
}

static kpnp_result check_config(const kpnp_server_config *cfg)
{
	kpnp_result r = kpnp_check_size(cfg->size, sizeof *cfg, sizeof *cfg);

	if (r == KPNP_OK) {
		r = kpnp_args_limits(cfg->limits, KPNP_ARGS_SERVER);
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
	if (!kpnp_arg_pad_zero(&cfg->pad, sizeof cfg->pad) || cfg->max_connections == 0u ||
	    (cfg->software != NULL && !kpnp_arg_text(cfg->software, 0u, KPNP_SOFTWARE_MAX))) {
		return KPNP_E_INVALID;
	}
	return KPNP_OK;
}

/* 4.1: the request is a connectionless packet of protocol 32 (it begins with FF FF FF FF), whose line the library
   can find; the connect word in it is looked for by the one argument split (kpnp/codec/negotiate.h). */
static kpnp_result check_request(kpnp_span request)
{
	kpnp_span word;
	kpnp_result r;

	if (!kpnp_span_valid(request)) {
		return KPNP_E_INVALID;
	}
	r = kpnp_connect_word_find(request, &word);
	return (r == KPNP_OK || r == KPNP_EMPTY) ? KPNP_OK : KPNP_E_INVALID;
}

static kpnp_result check_connect_req(const kpnp_connect_req *q)
{
	kpnp_result r = kpnp_check_size(q->size, sizeof *q, sizeof *q);

	if (r == KPNP_OK && q->from == NULL) {
		r = KPNP_E_INVALID;
	}
	if (r == KPNP_OK) {
		r = check_addr(q->from);
	}
	if (r != KPNP_OK) {
		return r;
	}
	if (!kpnp_arg_pad_zero(&q->pad, sizeof q->pad) || check_request(q->request) != KPNP_OK) {
		return KPNP_E_INVALID;
	}
	if (q->refusal_text != NULL && !kpnp_arg_text(q->refusal_text, 0u, KPNP_ANSWER_TEXT_MAX)) {
		return KPNP_E_INVALID;
	}
	return KPNP_OK;
}

/* 7.2, 7.3: one field: its pads, a form this document defines (any other is a protocol error), a param in the
   range 7.3 gives its encoding, and the binding it points to, alone. */
static kpnp_result check_field_desc(const kpnp_field_desc *f)
{
	const kpnp_reg_encoding *e = kpnp_reg_encoding_find(f->form, f->enc);

	if (!kpnp_arg_pad_zero(&f->pad, sizeof f->pad) || !kpnp_arg_pad_zero(&f->pad_end, sizeof f->pad_end) ||
	    f->form > 2u || f->bind == NULL) {
		return KPNP_E_INVALID;
	}
	if (e != NULL && e->has_param_range != 0u && (f->param < e->param_min || f->param > e->param_max)) {
		return KPNP_E_INVALID;
	}
	return kpnp_args_field_bind(f->bind);
}

static kpnp_result check_field_descs(const kpnp_field_desc *f, size_t n)
{
	kpnp_result r = kpnp_arg_array(f, n, sizeof *f, sizeof *f);
	size_t i;

	for (i = 0u; i < n && r == KPNP_OK; i++) {
		kpnp_field_desc one;

		kpnp_arg_load(&one, sizeof one, kpnp_strided_at(f, i));
		r = check_field_desc(&one);
	}
	return r;
}

/* kpnp/kpnp.h, kpnp_field_bind: whether each binding of a class that passed check_class_desc can hold its field as
   declared. */
static kpnp_result check_class_holds(const kpnp_class_desc *d)
{
	kpnp_result r = KPNP_OK;
	size_t i;

	for (i = 0u; i < d->field_count && r == KPNP_OK; i++) {
		kpnp_field_desc one;
		kpnp_field_bind bind;

		kpnp_arg_load(&one, sizeof one, kpnp_strided_at(d->fields, i));
		kpnp_arg_load(&bind, sizeof bind, one.bind);
		r = kpnp_args_holds(d, &one, &bind);
	}
	return r;
}

/* 7.2: a client event class has a rate of at least 1, any other class a rate of 0. */
static kpnp_result check_class_desc(const kpnp_class_desc *d)
{
	bool rate_ok = d->kind == KPNP_KIND_CLIENT_EVENT ? d->rate >= 1u : d->rate == 0u;
	kpnp_result r;

	if (!kpnp_arg_class(d->id) || !kpnp_args_kind(d->kind) || !rate_ok) {
		return KPNP_E_INVALID;
	}
	if (!kpnp_arg_text(d->name, 1u, KPNP_NAME_MAX) || d->field_count > KPNP_CLASS_MAX_FIELDS) {
		return KPNP_E_INVALID;
	}
	r = check_field_descs(d->fields, d->field_count);
	if (r == KPNP_OK) {
		kpnp_args_binds b;

		b.base = d->fields;
		b.n = d->field_count;
		b.descs = true;
		r = kpnp_args_class_fields(&b, d->row_size); /* inside the row, no byte or name twice */
	}
	return r;
}

/* 7.5 */
static kpnp_result check_table_desc(const kpnp_table_desc *t)
{
	if (!kpnp_arg_table(t->id) || !kpnp_arg_text(t->name, 1u, KPNP_NAME_MAX) ||
	    !kpnp_arg_pad_zero(&t->pad, sizeof t->pad)) {
		return KPNP_E_INVALID;
	}
	return KPNP_OK;
}

/* 12.1 */
static kpnp_result check_manifest_entry(const kpnp_manifest_entry *e)
{
	if (!kpnp_arg_pad_zero(&e->pad, sizeof e->pad) || !kpnp_arg_pad_zero(&e->pad_end, sizeof e->pad_end) ||
	    !kpnp_arg_text(e->path, 1u, KPNP_PATH_MAX)) {
		return KPNP_E_INVALID;
	}
	return KPNP_OK;
}

/* 7.1: the strings and their lengths, and the tick length. */
static kpnp_result check_level_desc(const kpnp_level_desc *d)
{
	kpnp_result r = kpnp_check_size(d->size, sizeof *d, sizeof *d);

	if (r != KPNP_OK) {
		return r;
	}
	if (!kpnp_arg_pad_zero(&d->pad, sizeof d->pad) || d->tick_len.v < KPNP_TICK_USEC_MIN ||
	    d->tick_len.v > KPNP_TICK_USEC_MAX) {
		return KPNP_E_INVALID;
	}
	if (!kpnp_arg_text(d->game, 1u, KPNP_GAMEDIR_MAX) || !kpnp_arg_text(d->map, 0u, KPNP_MAP_MAX) ||
	    !kpnp_arg_text(d->title, 0u, KPNP_TITLE_MAX) || !kpnp_arg_text(d->movement, 1u, KPNP_NAME_MAX)) {
		return KPNP_E_INVALID;
	}
	if (!kpnp_span_valid(d->move_id) || d->move_id.n > KPNP_MOVE_ID_MAX) {
		return KPNP_E_INVALID;
	}
	return KPNP_OK;
}

/* 8.1: the rows of a tick. */
static kpnp_result check_rows(const kpnp_rows *w)
{
	kpnp_result r = kpnp_check_size(w->size, sizeof *w, sizeof *w);

	if (r != KPNP_OK) {
		return r;
	}
	if (!kpnp_arg_pad_zero(&w->pad, sizeof w->pad) || (w->count != 0u && (w->base == NULL ||
	    w->class_of == NULL))) {
		return KPNP_E_INVALID;
	}
	return KPNP_OK;
}

/* 8.1: a client's view. */
static kpnp_result check_view(const kpnp_view *v)
{
	kpnp_result r = kpnp_check_size(v->size, sizeof *v, sizeof *v);

	if (r != KPNP_OK) {
		return r;
	}
	if (!kpnp_arg_class(v->player_class) || !kpnp_span_valid(v->vis) ||
	    !kpnp_arg_pad_zero(&v->pad, sizeof v->pad) ||
	    (v->visible == NULL && v->visible_count != 0u)) {
		return KPNP_E_INVALID;
	}
	return KPNP_OK;
}

/* 9.1: the row may be NULL (a class whose row size is 0); the library checks that against the class. */
static kpnp_result check_event_out(const kpnp_event_out *e)
{
	kpnp_result r = kpnp_check_size(e->size, sizeof *e, sizeof *e);

	if (r != KPNP_OK) {
		return r;
	}
	if (!kpnp_arg_class(e->cls) || !kpnp_arg_flag(e->reliable) || !kpnp_arg_pad_zero(&e->pad, sizeof e->pad) ||
	    !kpnp_arg_pad_zero(&e->pad_end, sizeof e->pad_end)) {
		return KPNP_E_INVALID;
	}
	return KPNP_OK;
}

/* 9.2, 9.3 */
static kpnp_result check_game_bytes(const kpnp_game_bytes *g)
{
	kpnp_result r = kpnp_check_size(g->size, sizeof *g, sizeof *g);

	if (r != KPNP_OK) {
		return r;
	}
	if (g->kind < KPNP_GB_LEGACY || g->kind > KPNP_GB_GAMEDATA || !kpnp_span_valid(g->unit) ||
	    !kpnp_arg_flag(g->reliable) || !kpnp_arg_pad_zero(&g->pad, sizeof g->pad)) {
		return KPNP_E_INVALID;
	}
	return KPNP_OK;
}

/* The object and the connection every per-connection call names. */
static bool conn_ok(const kpnp_server *s, kpnp_conn_id c)
{
	return s != NULL && kpnp_conn_id_valid(c);
}

/* 4.2 */
kpnp_result kpnp_server_create(const kpnp_server_config *cfg, kpnp_server **out)
{
	if (out == NULL) {
		return KPNP_E_INVALID;
	}
	*out = NULL;
	if (cfg == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(check_config(cfg));
}

/* Library interface; no section of the RFC applies. */
void kpnp_server_destroy(kpnp_server *s)
{
	(void)s;
}

/* 4.1-4.4 */
kpnp_result kpnp_server_connect(kpnp_server *s, const kpnp_connect_req *req, kpnp_time_us now, kpnp_connect_ans *ans)
{
	kpnp_result r;

	(void)now;
	if (s == NULL || req == NULL || ans == NULL) {
		return KPNP_E_INVALID;
	}
	r = check_connect_req(req);
	if (r == KPNP_OK) {
		r = kpnp_check_size(ans->size, sizeof *ans, sizeof *ans);
	}
	return kpnp_arg_stub(r);
}

/* 4.2 */
kpnp_result kpnp_server_cancel(kpnp_server *s, kpnp_conn_id c)
{
	return conn_ok(s, c) ? KPNP_E_NOT_IMPLEMENTED : KPNP_E_INVALID;
}

/* 5.1, 5.2 */
kpnp_result kpnp_server_datagram(kpnp_server *s, const kpnp_addr *from, kpnp_span d, kpnp_time_us now)
{
	(void)now;
	if (s == NULL || from == NULL || !kpnp_span_valid(d)) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(check_addr(from));
}

/* 7.1 */
kpnp_result kpnp_server_level_begin(kpnp_server *s, const kpnp_level_desc *d)
{
	if (s == NULL || d == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(check_level_desc(d));
}

/* 7.2: every class is checked for misuse first, then whether its bindings hold its fields, so that a misuse is
   never reported as a declaration the server cannot hold. */
kpnp_result kpnp_server_classes(kpnp_server *s, const kpnp_class_desc *c, size_t n)
{
	kpnp_result r;
	size_t i;

	if (s == NULL) {
		return KPNP_E_INVALID;
	}
	r = kpnp_arg_array(c, n, sizeof *c, sizeof *c);
	for (i = 0u; i < n && r == KPNP_OK; i++) {
		kpnp_class_desc one;

		kpnp_arg_load(&one, sizeof one, kpnp_strided_at(c, i));
		r = check_class_desc(&one);
	}
	for (i = 0u; i < n && r == KPNP_OK; i++) {
		kpnp_class_desc one;

		kpnp_arg_load(&one, sizeof one, kpnp_strided_at(c, i));
		r = check_class_holds(&one);
	}
	return kpnp_arg_stub(r);
}

/* 7.5 */
kpnp_result kpnp_server_tables(kpnp_server *s, const kpnp_table_desc *t, size_t n)
{
	kpnp_result r;
	size_t i;

	if (s == NULL) {
		return KPNP_E_INVALID;
	}
	r = kpnp_arg_array(t, n, sizeof *t, sizeof *t);
	for (i = 0u; i < n && r == KPNP_OK; i++) {
		kpnp_table_desc one;

		kpnp_arg_load(&one, sizeof one, kpnp_strided_at(t, i));
		r = check_table_desc(&one);
	}
	return kpnp_arg_stub(r);
}

/* 7.5 */
kpnp_result kpnp_server_table_set(kpnp_server *s, kpnp_table_id t, kpnp_table_ix i, kpnp_span value)
{
	(void)i;
	if (s == NULL || !kpnp_arg_table(t) || !kpnp_span_valid(value)) {
		return KPNP_E_INVALID;
	}
	return KPNP_E_NOT_IMPLEMENTED;
}

/* 8.5: the row may be NULL (a class whose row size is 0); the library checks that against the class. */
kpnp_result kpnp_server_baseline(kpnp_server *s, kpnp_entity e, kpnp_class_id cls, const void *row)
{
	(void)e;
	(void)row;
	if (s == NULL || !kpnp_arg_class(cls)) {
		return KPNP_E_INVALID;
	}
	return KPNP_E_NOT_IMPLEMENTED;
}

/* 12.1 */
kpnp_result kpnp_server_manifest(kpnp_server *s, const kpnp_manifest_entry *e, size_t n)
{
	kpnp_result r;
	size_t i;

	if (s == NULL) {
		return KPNP_E_INVALID;
	}
	r = kpnp_arg_array(e, n, sizeof *e, sizeof *e);
	for (i = 0u; i < n && r == KPNP_OK; i++) {
		kpnp_manifest_entry one;

		kpnp_arg_load(&one, sizeof one, kpnp_strided_at(e, i));
		r = check_manifest_entry(&one);
	}
	return kpnp_arg_stub(r);
}

/* 7.1, 11.1 */
kpnp_result kpnp_server_level(kpnp_server *s, kpnp_conn_id c, kpnp_entity player)
{
	(void)player;
	return conn_ok(s, c) ? KPNP_E_NOT_IMPLEMENTED : KPNP_E_INVALID;
}

/* 8.1 */
kpnp_result kpnp_server_tick(kpnp_server *s, kpnp_tick t, const kpnp_rows *world)
{
	(void)t;
	if (s == NULL || world == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(check_rows(world));
}

/* 8.1 */
kpnp_result kpnp_server_snapshot(kpnp_server *s, kpnp_conn_id c, const kpnp_view *v)
{
	if (!conn_ok(s, c) || v == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(check_view(v));
}

/* 8.1, 4.6 */
kpnp_result kpnp_server_snapshot_due(const kpnp_server *s, kpnp_conn_id c, kpnp_time_us now, bool *due)
{
	(void)now;
	if (s == NULL || !kpnp_conn_id_valid(c) || due == NULL) {
		return KPNP_E_INVALID;
	}
	return KPNP_E_NOT_IMPLEMENTED;
}

/* Library interface; no section of the RFC applies. */
kpnp_result kpnp_server_conn_stats(const kpnp_server *s, kpnp_conn_id c, kpnp_conn_stats *out)
{
	if (!conn_ok(s, c) || out == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(kpnp_stats_check(out->size));
}

/* 9.1 */
kpnp_result kpnp_server_send_event(kpnp_server *s, kpnp_conn_id c, const kpnp_event_out *e)
{
	if (!conn_ok(s, c) || e == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(check_event_out(e));
}

/* 9.2, 9.3 */
kpnp_result kpnp_server_game_bytes(kpnp_server *s, kpnp_conn_id c, const kpnp_game_bytes *g)
{
	if (!conn_ok(s, c) || g == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(check_game_bytes(g));
}

/* 4.6 */
kpnp_result kpnp_server_param(kpnp_server *s, kpnp_conn_id c, const kpnp_param_change *p)
{
	if (!conn_ok(s, c) || p == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(kpnp_args_param(p, true));
}

/* 12.3 */
kpnp_result kpnp_server_file_bytes(kpnp_server *s, kpnp_conn_id c, const kpnp_file_chunk *b)
{
	if (!conn_ok(s, c) || b == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(kpnp_args_file_chunk(b));
}

/* 12.3 */
kpnp_result kpnp_server_file_fail(kpnp_server *s, kpnp_conn_id c, const kpnp_file_ref *f)
{
	if (!conn_ok(s, c) || f == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(kpnp_args_file_ref(f));
}

/* 5.6 */
kpnp_result kpnp_server_close(kpnp_server *s, kpnp_conn_id c, kpnp_close_reason r, const char *text)
{
	if (!conn_ok(s, c) || !kpnp_args_close(r, text)) {
		return KPNP_E_INVALID;
	}
	return KPNP_E_NOT_IMPLEMENTED;
}

/* 5.5 */
kpnp_result kpnp_server_poll(kpnp_server *s, kpnp_conn_id c, kpnp_time_us now, kpnp_outgoing *out, kpnp_addr *to)
{
	kpnp_result r;

	(void)now;
	if (!conn_ok(s, c) || out == NULL || to == NULL) {
		return KPNP_E_INVALID;
	}
	r = kpnp_args_outgoing(out);
	if (r == KPNP_OK) {
		r = kpnp_check_size(to->size, sizeof *to, sizeof *to);
	}
	return kpnp_arg_stub(r);
}

/* Library interface; no section of the RFC applies. */
kpnp_result kpnp_server_next_event(kpnp_server *s, kpnp_server_event *ev)
{
	if (s == NULL || ev == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(kpnp_check_size(ev->size, sizeof *ev, sizeof *ev));
}

/* 5.5: nothing is scheduled yet, so there is no time to wake at. */
kpnp_time_us kpnp_server_wake(const kpnp_server *s)
{
	(void)s;
	return kpnp_time_of(KPNP_TIME_NEVER);
}
