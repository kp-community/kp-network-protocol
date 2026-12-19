/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The client endpoint (kpnp/kpnp.h). Until the stage that builds it, every function checks its arguments, size
   members and pads and then returns KPNP_E_NOT_IMPLEMENTED. */

#include "endpoint/kpnp_endargs.h"
#include "kpnp/kpnp.h"

/* 4.7: the extensions the client offers: a name of at most KPNP_EXT_NAME_MAX bytes and the parameter's bytes. */
static kpnp_result check_ext_offers(const kpnp_ext_offer *ext, size_t n)
{
	kpnp_result r = kpnp_arg_array(ext, n, sizeof *ext, sizeof *ext);
	size_t i;

	for (i = 0u; i < n && r == KPNP_OK; i++) {
		kpnp_ext_offer one;

		kpnp_arg_load(&one, sizeof one, kpnp_arg_elem(ext, i));
		if (one.pad != 0u || !kpnp_arg_text(one.name, 1u, KPNP_EXT_NAME_MAX) || !kpnp_span_valid(one.bytes)) {
			r = KPNP_E_INVALID;
		}
	}
	return r;
}

/* 4.1: 1 to KPNP_CONNECT_VERSIONS_MAX versions, each from 1 to KPNP_PROTO_VER_MAX. */
static bool versions_ok(const kpnp_proto_ver *v, size_t n)
{
	size_t i;

	if (v == NULL || n == 0u || n > KPNP_CONNECT_VERSIONS_MAX) {
		return false;
	}
	for (i = 0u; i < n; i++) {
		if (v[i].v < 1u || v[i].v > KPNP_PROTO_VER_MAX) {
			return false;
		}
	}
	return true;
}

static kpnp_result check_config(const kpnp_client_config *cfg)
{
	kpnp_result r = kpnp_check_size(cfg->size, sizeof *cfg, sizeof *cfg);

	if (r == KPNP_OK) {
		r = kpnp_args_limits(cfg->limits, KPNP_ARGS_CLIENT);
	}
	if (r == KPNP_OK) {
		r = kpnp_args_ports(&cfg->alloc, &cfg->random);
	}
	if (r == KPNP_OK) {
		r = kpnp_args_arena(cfg->limits, cfg->level_arena_budget);
	}
	if (r == KPNP_OK) {
		r = check_ext_offers(cfg->ext, cfg->ext_count);
	}
	if (r != KPNP_OK) {
		return r;
	}
	if (cfg->pad != 0u || !versions_ok(cfg->versions, cfg->version_count) ||
	    (cfg->software != NULL && !kpnp_arg_text(cfg->software, 0u, KPNP_SOFTWARE_MAX))) {
		return KPNP_E_INVALID;
	}
	return KPNP_OK;
}

static kpnp_result check_answer_in(const kpnp_answer_in *in)
{
	kpnp_result r = kpnp_check_size(in->size, sizeof *in, sizeof *in);

	if (r != KPNP_OK) {
		return r;
	}
	if (in->kind < KPNP_AIN_CLIENT_CONNECT || in->kind > KPNP_AIN_PRINT || in->line == NULL) {
		return KPNP_E_INVALID;
	}
	return KPNP_OK;
}

/* 9.5: the row may be NULL (a class whose row size is 0); the library checks that against the class. */
static kpnp_result check_cevent_out(const kpnp_cevent_out *e)
{
	kpnp_result r = kpnp_check_size(e->size, sizeof *e, sizeof *e);

	if (r != KPNP_OK) {
		return r;
	}
	return (!kpnp_arg_class(e->cls) || !kpnp_arg_flag(e->reliable)) ? KPNP_E_INVALID : KPNP_OK;
}

/* 4.1 */
kpnp_result kpnp_client_create(const kpnp_client_config *cfg, kpnp_client **out)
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
void kpnp_client_destroy(kpnp_client *c)
{
	(void)c;
}

/* 7.2, 8.2 */
kpnp_result kpnp_client_bind(kpnp_client *c, const kpnp_class_bind *b, size_t n)
{
	if (c == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(kpnp_args_class_binds(b, n));
}

/* 4.1 */
kpnp_result kpnp_client_connect_word(kpnp_client *c, size_t request_len, kpnp_word *word)
{
	(void)request_len;
	if (c == NULL || word == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(kpnp_check_size(word->size, sizeof *word, sizeof *word));
}

/* 4.3 */
kpnp_result kpnp_client_answer(kpnp_client *c, const kpnp_answer_in *in, kpnp_time_us now, kpnp_answer_out *out)
{
	kpnp_result r;

	(void)now;
	if (c == NULL || in == NULL || out == NULL) {
		return KPNP_E_INVALID;
	}
	r = check_answer_in(in);
	if (r == KPNP_OK) {
		r = kpnp_check_size(out->size, sizeof *out, sizeof *out);
	}
	return kpnp_arg_stub(r);
}

/* 5.1 */
kpnp_result kpnp_client_datagram(kpnp_client *c, kpnp_span d, kpnp_time_us now)
{
	(void)now;
	if (c == NULL || !kpnp_span_valid(d)) {
		return KPNP_E_INVALID;
	}
	return KPNP_E_NOT_IMPLEMENTED;
}

/* 11.1: the serial of a level, never zero. */
kpnp_result kpnp_client_enter(kpnp_client *c, kpnp_level_serial s)
{
	if (c == NULL || kpnp_level_serial_is_none(s)) {
		return KPNP_E_INVALID;
	}
	return KPNP_E_NOT_IMPLEMENTED;
}

/* 10: the row may be NULL (an input class whose row size is 0); the library checks that against the class. */
kpnp_result kpnp_client_command(kpnp_client *c, const void *cmd_row, kpnp_time_us now, kpnp_cmd_num *num)
{
	(void)cmd_row;
	(void)now;
	if (c == NULL || num == NULL) {
		return KPNP_E_INVALID;
	}
	return KPNP_E_NOT_IMPLEMENTED;
}

/* 10 */
kpnp_result kpnp_client_console(kpnp_client *c, const char *text)
{
	if (c == NULL || !kpnp_arg_text(text, 0u, KPNP_COMMAND_TEXT_MAX)) {
		return KPNP_E_INVALID;
	}
	return KPNP_E_NOT_IMPLEMENTED;
}

/* 10 */
kpnp_result kpnp_client_userinfo(kpnp_client *c, const char *text)
{
	if (c == NULL || !kpnp_arg_text(text, 0u, KPNP_USERINFO_MAX)) {
		return KPNP_E_INVALID;
	}
	return KPNP_E_NOT_IMPLEMENTED;
}

/* 9.5 */
kpnp_result kpnp_client_cevent(kpnp_client *c, const kpnp_cevent_out *e)
{
	if (c == NULL || e == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(check_cevent_out(e));
}

/* 4.6 */
kpnp_result kpnp_client_param(kpnp_client *c, const kpnp_param_change *p)
{
	if (c == NULL || p == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(kpnp_args_param(p, false));
}

/* 12.2 */
kpnp_result kpnp_client_file_have(kpnp_client *c, const kpnp_file_ref *f, bool have)
{
	(void)have;
	if (c == NULL || f == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(kpnp_args_file_ref(f));
}

/* 12.4 */
kpnp_result kpnp_client_file_bytes(kpnp_client *c, const kpnp_file_chunk *b)
{
	if (c == NULL || b == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(kpnp_args_file_chunk(b));
}

/* 12.4 */
kpnp_result kpnp_client_file_done(kpnp_client *c, const kpnp_file_ref *f)
{
	if (c == NULL || f == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(kpnp_args_file_ref(f));
}

/* 12.4 */
kpnp_result kpnp_client_file_fail(kpnp_client *c, const kpnp_file_ref *f)
{
	if (c == NULL || f == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(kpnp_args_file_ref(f));
}

/* 5.6 */
kpnp_result kpnp_client_close(kpnp_client *c, kpnp_close_reason r, const char *text)
{
	if (c == NULL || !kpnp_args_close(r, text)) {
		return KPNP_E_INVALID;
	}
	return KPNP_E_NOT_IMPLEMENTED;
}

/* 8.1 */
kpnp_result kpnp_client_snapshot_read(const kpnp_client *c, kpnp_snap_num n, kpnp_rows_out *out)
{
	if (c == NULL || out == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(kpnp_args_snapshot_read(n, out));
}

/* 5.5 */
kpnp_result kpnp_client_poll(kpnp_client *c, kpnp_time_us now, kpnp_outgoing *out)
{
	(void)now;
	if (c == NULL || out == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(kpnp_args_outgoing(out));
}

/* Library interface; no section of the RFC applies. */
kpnp_result kpnp_client_next_event(kpnp_client *c, kpnp_client_event *ev)
{
	if (c == NULL || ev == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(kpnp_check_size(ev->size, sizeof *ev, sizeof *ev));
}

/* 5.5: nothing is scheduled yet, so there is no time to wake at. */
kpnp_time_us kpnp_client_wake(const kpnp_client *c)
{
	(void)c;
	return kpnp_time_of(KPNP_TIME_NEVER);
}

/* 13 */
kpnp_result kpnp_client_demo_start(kpnp_client *c)
{
	return c == NULL ? KPNP_E_INVALID : KPNP_E_NOT_IMPLEMENTED;
}

/* 13 */
kpnp_result kpnp_client_demo_take(kpnp_client *c, kpnp_mspan buf, size_t *len)
{
	if (c == NULL || len == NULL || !kpnp_mspan_valid(buf)) {
		return KPNP_E_INVALID;
	}
	return KPNP_E_NOT_IMPLEMENTED;
}

/* 13 */
kpnp_result kpnp_client_demo_stop(kpnp_client *c)
{
	return c == NULL ? KPNP_E_INVALID : KPNP_E_NOT_IMPLEMENTED;
}
