/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The client's files (12.2-12.5): the answers to the manifest's entries and the bytes of the fetches the caller
   makes (conn/kpnp_session_files.h). The calls check their arguments and then return KPNP_E_NOT_IMPLEMENTED
   without looking at the client, and the hooks the client's other files call do nothing yet. */

#include "endpoint/kpnp_client_impl.h"
#include "endpoint/kpnp_endargs.h"

/* ---- the hooks of the client's other files ---- */

void kpnp_cli_files_event(kpnp_client *c, const kpnp_session_event *v)
{
	(void)c;
	(void)v;
}

void kpnp_cli_files_level(kpnp_client *c)
{
	(void)c;
}

void kpnp_cli_files_given(kpnp_client *c, const kpnp_client_event *ev)
{
	(void)c;
	(void)ev;
}

void kpnp_cli_files_after(kpnp_client *c)
{
	(void)c;
}

void kpnp_cli_files_poll(kpnp_client *c, kpnp_time_us now)
{
	(void)c;
	(void)now;
}

/* ---- the calls ---- */

/* 12.2, 12.3 */
kpnp_result kpnp_client_file_answer(kpnp_client *c, const kpnp_file_answer *a)
{
	if (c == NULL || a == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(kpnp_args_file_answer(a));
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
