/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The server's files (12): the manifest of the level the game gives, and the files the game supplies to a client
   that asks (conn/kpnp_session_files.h). The calls check their arguments and then return KPNP_E_NOT_IMPLEMENTED
   without looking at the server, and the hooks the server's other files call do nothing yet. */

#include "endpoint/kpnp_endargs.h"
#include "endpoint/kpnp_server_impl.h"

/* ---- the hooks of the server's other files ---- */

void kpnp_srv_files_level_begin(kpnp_server *s)
{
	(void)s;
}

void kpnp_srv_files_to_conn(const kpnp_server *s, kpnp_srv_slot *x)
{
	(void)s;
	(void)x;
}

void kpnp_srv_files_decl_set(const kpnp_server *s, kpnp_decl_set *set)
{
	(void)s;
	(void)set;
}

void kpnp_srv_files_event(kpnp_server *s, kpnp_srv_slot *x, const kpnp_session_event *v)
{
	(void)s;
	(void)x;
	(void)v;
}

void kpnp_srv_files_poll(kpnp_server *s, kpnp_srv_slot *x)
{
	(void)s;
	(void)x;
}

/* ---- the calls ---- */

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
		r = kpnp_srv_check_manifest_entry(&one);
	}
	return kpnp_arg_stub(r);
}

/* 12.3 */
kpnp_result kpnp_server_file_bytes(kpnp_server *s, kpnp_conn_id c, const kpnp_file_chunk *b)
{
	if (s == NULL || !kpnp_conn_id_valid(c) || b == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(kpnp_args_file_chunk(b));
}

/* 12.3 */
kpnp_result kpnp_server_file_fail(kpnp_server *s, kpnp_conn_id c, const kpnp_file_ref *f)
{
	if (s == NULL || !kpnp_conn_id_valid(c) || f == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(kpnp_args_file_ref(f));
}
