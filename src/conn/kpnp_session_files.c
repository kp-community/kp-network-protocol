/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The files area (kpnp_session_files.h): MANIFEST, FILEREQ and FILEDATA. The hooks and the calls are in place and
   take nothing yet: a client's MANIFEST is read as before and not kept, FILEREQ and FILEDATA are taken without
   effect, and no file event is given. */

#include "conn/kpnp_session_files.h"

#include "base/kpnp_registry.h"
#include "conn/kpnp_session_impl.h"

size_t kpnp_session_files_need(const kpnp_params_config *cfg)
{
	(void)cfg;
	return KPNP_SESSION_FILES_NEED;
}

kpnp_result kpnp_session_files_create(kpnp_session *s)
{
	(void)s;
	return KPNP_OK;
}

void kpnp_session_files_on_level(kpnp_session *s, kpnp_level_serial serial, kpnp_arena *level)
{
	(void)s;
	(void)serial;
	(void)level;
}

kpnp_result kpnp_session_files_rx(kpnp_session *s, kpnp_msg_type t, kpnp_span body)
{
	if (kpnp_msg_type_eq(t, kpnp_msg_type_of(KPNP_MSG_MANIFEST))) {
		return kpnp_session_rx_manifest(s, t, body);
	}
	return KPNP_OK;
}

kpnp_result kpnp_session_files_next_event(kpnp_session *s, kpnp_session_event *out)
{
	(void)s;
	(void)out;
	return KPNP_E_STATE;
}

bool kpnp_session_files_waiting(const kpnp_session *s)
{
	(void)s;
	return false;
}

kpnp_result kpnp_session_files_item(const kpnp_session *s, kpnp_entry_ix e, kpnp_manifest_item *out)
{
	(void)s;
	(void)e;
	(void)out;
	return KPNP_E_INVALID;
}

kpnp_result kpnp_session_files_have(kpnp_session *s, kpnp_level_serial serial, kpnp_entry_ix e, kpnp_time_us now)
{
	(void)s;
	(void)serial;
	(void)e;
	(void)now;
	return KPNP_E_STATE;
}

kpnp_result kpnp_session_files_skip(kpnp_session *s, kpnp_level_serial serial, kpnp_entry_ix e, kpnp_time_us now)
{
	(void)s;
	(void)serial;
	(void)e;
	(void)now;
	return KPNP_E_STATE;
}

kpnp_result kpnp_session_files_fetch(kpnp_session *s, kpnp_level_serial serial, kpnp_entry_ix e, kpnp_file_off from,
	kpnp_time_us now)
{
	(void)s;
	(void)serial;
	(void)e;
	(void)from;
	(void)now;
	return KPNP_E_STATE;
}

kpnp_result kpnp_session_files_bytes(kpnp_session *s, const kpnp_files_piece *p, kpnp_time_us now)
{
	(void)s;
	(void)p;
	(void)now;
	return KPNP_E_STATE;
}

kpnp_result kpnp_session_files_http_done(kpnp_session *s, kpnp_level_serial serial, kpnp_entry_ix e, kpnp_time_us now)
{
	(void)s;
	(void)serial;
	(void)e;
	(void)now;
	return KPNP_E_STATE;
}

kpnp_result kpnp_session_files_http_fail(kpnp_session *s, kpnp_level_serial serial, kpnp_entry_ix e, kpnp_time_us now)
{
	(void)s;
	(void)serial;
	(void)e;
	(void)now;
	return KPNP_E_STATE;
}

kpnp_result kpnp_session_files_fetch_step(kpnp_session *s, uint64_t room, kpnp_time_us now)
{
	(void)s;
	(void)room;
	(void)now;
	return KPNP_E_STATE;
}

bool kpnp_session_files_lost(const kpnp_session *s, kpnp_manifest_path *path)
{
	(void)s;
	(void)path;
	return false;
}

void kpnp_session_files_set_table(kpnp_session *s, const kpnp_files_table *t)
{
	(void)s;
	(void)t;
}

void kpnp_session_files_drop(kpnp_session *s)
{
	(void)s;
}

kpnp_result kpnp_session_files_send_step(kpnp_session *s, uint64_t room, kpnp_time_us now)
{
	(void)s;
	(void)room;
	(void)now;
	return KPNP_E_STATE;
}

kpnp_result kpnp_session_files_send_bytes(kpnp_session *s, const kpnp_files_piece *p, uint64_t room, kpnp_time_us now)
{
	(void)s;
	(void)p;
	(void)room;
	(void)now;
	return KPNP_E_STATE;
}

kpnp_result kpnp_session_files_send_fail(kpnp_session *s, kpnp_level_serial serial, kpnp_entry_ix e, uint64_t room,
	kpnp_time_us now)
{
	(void)s;
	(void)serial;
	(void)e;
	(void)room;
	(void)now;
	return KPNP_E_STATE;
}
