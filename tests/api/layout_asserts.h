/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Written by tools/gen_layout_asserts.py from the public headers; do not edit (a test fails when it is not
   what the script writes). Each member of a public struct starts where the one before it ends. */

#ifndef KPNP_TEST_LAYOUT_ASSERTS_H
#define KPNP_TEST_LAYOUT_ASSERTS_H

#include "kpnp/arena.h"
#include "kpnp/codec.h"
#include "kpnp/codec/frame.h"
#include "kpnp/codec/gamebytes.h"
#include "kpnp/codec/header.h"
#include "kpnp/codec/prim.h"
#include "kpnp/export.h"
#include "kpnp/kpnp.h"
#include "kpnp/ports.h"
#include "kpnp/registry.h"
#include "kpnp/types.h"
#include "kpnp/version.h"

#define KPNP_LAYOUT_SIZE(T, m) sizeof(((T *)0)->m)
#define KPNP_LAYOUT_STRUCTS 57u
#define KPNP_LAYOUT_SEV_KINDS {KPNP_SEV_CONNECTED, KPNP_SEV_CLOSED, KPNP_SEV_REPLACED, KPNP_SEV_ENTER, KPNP_SEV_INPUT, KPNP_SEV_COMMAND, KPNP_SEV_USERINFO, KPNP_SEV_CEVENT, KPNP_SEV_FILE_NEED, KPNP_SEV_PARAM, KPNP_SEV_DIAGNOSTIC}
#define KPNP_LAYOUT_CEV_KINDS {KPNP_CEV_CONNECTED, KPNP_CEV_CLOSED, KPNP_CEV_LEVEL, KPNP_CEV_CLASS, KPNP_CEV_TABLE, KPNP_CEV_TABLE_SET, KPNP_CEV_BASELINE, KPNP_CEV_FILE_WANT, KPNP_CEV_FILE_HTTP, KPNP_CEV_FILE_DATA, KPNP_CEV_FILE_DONE, KPNP_CEV_FILE_FAILED, KPNP_CEV_READY, KPNP_CEV_SNAPSHOT, KPNP_CEV_EVENT, KPNP_CEV_GAME_BYTES, KPNP_CEV_PARAM, KPNP_CEV_DIAGNOSTIC}

/* The size of a pointer member is what each assert measures. */
/* NOLINTBEGIN(bugprone-sizeof-expression) */
/* kpnp_chunk_source (include/kpnp/arena.h) */
_Static_assert(offsetof(kpnp_chunk_source, size) == 0u, "kpnp_chunk_source: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_chunk_source, size) == 4u, "kpnp_chunk_source: size is 32 bits");
_Static_assert(offsetof(kpnp_chunk_source, pad) == offsetof(kpnp_chunk_source, size) + KPNP_LAYOUT_SIZE(kpnp_chunk_source, size), "kpnp_chunk_source: pad follows size");
_Static_assert(offsetof(kpnp_chunk_source, ctx) == offsetof(kpnp_chunk_source, pad) + KPNP_LAYOUT_SIZE(kpnp_chunk_source, pad), "kpnp_chunk_source: ctx follows pad");
_Static_assert(offsetof(kpnp_chunk_source, take) == offsetof(kpnp_chunk_source, ctx) + KPNP_LAYOUT_SIZE(kpnp_chunk_source, ctx), "kpnp_chunk_source: take follows ctx");
_Static_assert(offsetof(kpnp_chunk_source, give_back) == offsetof(kpnp_chunk_source, take) + KPNP_LAYOUT_SIZE(kpnp_chunk_source, take), "kpnp_chunk_source: give_back follows take");
/* kpnp_arena_config (include/kpnp/arena.h) */
_Static_assert(offsetof(kpnp_arena_config, size) == 0u, "kpnp_arena_config: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_arena_config, size) == 4u, "kpnp_arena_config: size is 32 bits");
_Static_assert(offsetof(kpnp_arena_config, pad) == offsetof(kpnp_arena_config, size) + KPNP_LAYOUT_SIZE(kpnp_arena_config, size), "kpnp_arena_config: pad follows size");
_Static_assert(offsetof(kpnp_arena_config, budget) == offsetof(kpnp_arena_config, pad) + KPNP_LAYOUT_SIZE(kpnp_arena_config, pad), "kpnp_arena_config: budget follows pad");
_Static_assert(offsetof(kpnp_arena_config, chunk_bytes) == offsetof(kpnp_arena_config, budget) + KPNP_LAYOUT_SIZE(kpnp_arena_config, budget), "kpnp_arena_config: chunk_bytes follows budget");
_Static_assert(offsetof(kpnp_arena_config, first) == offsetof(kpnp_arena_config, chunk_bytes) + KPNP_LAYOUT_SIZE(kpnp_arena_config, chunk_bytes), "kpnp_arena_config: first follows chunk_bytes");
_Static_assert(offsetof(kpnp_arena_config, source) == offsetof(kpnp_arena_config, first) + KPNP_LAYOUT_SIZE(kpnp_arena_config, first), "kpnp_arena_config: source follows first");
/* kpnp_arena (include/kpnp/arena.h) */
_Static_assert(offsetof(kpnp_arena, size) == 0u, "kpnp_arena: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_arena, size) == 4u, "kpnp_arena: size is 32 bits");
_Static_assert(offsetof(kpnp_arena, ready) == offsetof(kpnp_arena, size) + KPNP_LAYOUT_SIZE(kpnp_arena, size), "kpnp_arena: ready follows size");
_Static_assert(offsetof(kpnp_arena, gen) == offsetof(kpnp_arena, ready) + KPNP_LAYOUT_SIZE(kpnp_arena, ready), "kpnp_arena: gen follows ready");
_Static_assert(offsetof(kpnp_arena, cut_gen) == offsetof(kpnp_arena, gen) + KPNP_LAYOUT_SIZE(kpnp_arena, gen), "kpnp_arena: cut_gen follows gen");
_Static_assert(offsetof(kpnp_arena, source) == offsetof(kpnp_arena, cut_gen) + KPNP_LAYOUT_SIZE(kpnp_arena, cut_gen), "kpnp_arena: source follows cut_gen");
_Static_assert(offsetof(kpnp_arena, budget) == offsetof(kpnp_arena, source) + KPNP_LAYOUT_SIZE(kpnp_arena, source), "kpnp_arena: budget follows source");
_Static_assert(offsetof(kpnp_arena, chunk_bytes) == offsetof(kpnp_arena, budget) + KPNP_LAYOUT_SIZE(kpnp_arena, budget), "kpnp_arena: chunk_bytes follows budget");
_Static_assert(offsetof(kpnp_arena, held) == offsetof(kpnp_arena, chunk_bytes) + KPNP_LAYOUT_SIZE(kpnp_arena, chunk_bytes), "kpnp_arena: held follows chunk_bytes");
_Static_assert(offsetof(kpnp_arena, first_base) == offsetof(kpnp_arena, held) + KPNP_LAYOUT_SIZE(kpnp_arena, held), "kpnp_arena: first_base follows held");
_Static_assert(offsetof(kpnp_arena, first_len) == offsetof(kpnp_arena, first_base) + KPNP_LAYOUT_SIZE(kpnp_arena, first_base), "kpnp_arena: first_len follows first_base");
_Static_assert(offsetof(kpnp_arena, cur_base) == offsetof(kpnp_arena, first_len) + KPNP_LAYOUT_SIZE(kpnp_arena, first_len), "kpnp_arena: cur_base follows first_len");
_Static_assert(offsetof(kpnp_arena, cur_len) == offsetof(kpnp_arena, cur_base) + KPNP_LAYOUT_SIZE(kpnp_arena, cur_base), "kpnp_arena: cur_len follows cur_base");
_Static_assert(offsetof(kpnp_arena, cur_off) == offsetof(kpnp_arena, cur_len) + KPNP_LAYOUT_SIZE(kpnp_arena, cur_len), "kpnp_arena: cur_off follows cur_len");
_Static_assert(offsetof(kpnp_arena, used_before) == offsetof(kpnp_arena, cur_off) + KPNP_LAYOUT_SIZE(kpnp_arena, cur_off), "kpnp_arena: used_before follows cur_off");
_Static_assert(offsetof(kpnp_arena, cut_pos) == offsetof(kpnp_arena, used_before) + KPNP_LAYOUT_SIZE(kpnp_arena, used_before), "kpnp_arena: cut_pos follows used_before");
_Static_assert(offsetof(kpnp_arena, cuts) == offsetof(kpnp_arena, cut_pos) + KPNP_LAYOUT_SIZE(kpnp_arena, cut_pos), "kpnp_arena: cuts follows cut_pos");
/* kpnp_arena_mark (include/kpnp/arena.h) */
_Static_assert(offsetof(kpnp_arena_mark, chunk) == offsetof(kpnp_arena_mark, gen) + KPNP_LAYOUT_SIZE(kpnp_arena_mark, gen), "kpnp_arena_mark: chunk follows gen");
_Static_assert(offsetof(kpnp_arena_mark, used) == offsetof(kpnp_arena_mark, chunk) + KPNP_LAYOUT_SIZE(kpnp_arena_mark, chunk), "kpnp_arena_mark: used follows chunk");
/* kpnp_msg_view (include/kpnp/codec/frame.h) */
_Static_assert(offsetof(kpnp_msg_view, size) == 0u, "kpnp_msg_view: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_msg_view, size) == 4u, "kpnp_msg_view: size is 32 bits");
_Static_assert(offsetof(kpnp_msg_view, pad) == offsetof(kpnp_msg_view, size) + KPNP_LAYOUT_SIZE(kpnp_msg_view, size), "kpnp_msg_view: pad follows size");
_Static_assert(offsetof(kpnp_msg_view, type) == offsetof(kpnp_msg_view, pad) + KPNP_LAYOUT_SIZE(kpnp_msg_view, pad), "kpnp_msg_view: type follows pad");
_Static_assert(offsetof(kpnp_msg_view, body) == offsetof(kpnp_msg_view, type) + KPNP_LAYOUT_SIZE(kpnp_msg_view, type), "kpnp_msg_view: body follows type");
/* kpnp_frame_iter (include/kpnp/codec/frame.h) */
_Static_assert(offsetof(kpnp_frame_iter, size) == 0u, "kpnp_frame_iter: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_frame_iter, size) == 4u, "kpnp_frame_iter: size is 32 bits");
_Static_assert(offsetof(kpnp_frame_iter, pad) == offsetof(kpnp_frame_iter, size) + KPNP_LAYOUT_SIZE(kpnp_frame_iter, size), "kpnp_frame_iter: pad follows size");
_Static_assert(offsetof(kpnp_frame_iter, rest) == offsetof(kpnp_frame_iter, pad) + KPNP_LAYOUT_SIZE(kpnp_frame_iter, pad), "kpnp_frame_iter: rest follows pad");
/* kpnp_stuffed_iter (include/kpnp/codec/gamebytes.h) */
_Static_assert(offsetof(kpnp_stuffed_iter, size) == 0u, "kpnp_stuffed_iter: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_stuffed_iter, size) == 4u, "kpnp_stuffed_iter: size is 32 bits");
_Static_assert(offsetof(kpnp_stuffed_iter, pad) == offsetof(kpnp_stuffed_iter, size) + KPNP_LAYOUT_SIZE(kpnp_stuffed_iter, size), "kpnp_stuffed_iter: pad follows size");
_Static_assert(offsetof(kpnp_stuffed_iter, rest) == offsetof(kpnp_stuffed_iter, pad) + KPNP_LAYOUT_SIZE(kpnp_stuffed_iter, pad), "kpnp_stuffed_iter: rest follows pad");
/* kpnp_stuffed_cmd (include/kpnp/codec/gamebytes.h) */
_Static_assert(offsetof(kpnp_stuffed_cmd, size) == 0u, "kpnp_stuffed_cmd: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_stuffed_cmd, size) == 4u, "kpnp_stuffed_cmd: size is 32 bits");
_Static_assert(offsetof(kpnp_stuffed_cmd, action) == offsetof(kpnp_stuffed_cmd, size) + KPNP_LAYOUT_SIZE(kpnp_stuffed_cmd, size), "kpnp_stuffed_cmd: action follows size");
_Static_assert(offsetof(kpnp_stuffed_cmd, command) == offsetof(kpnp_stuffed_cmd, action) + KPNP_LAYOUT_SIZE(kpnp_stuffed_cmd, action), "kpnp_stuffed_cmd: command follows action");
_Static_assert(offsetof(kpnp_stuffed_cmd, arg) == offsetof(kpnp_stuffed_cmd, command) + KPNP_LAYOUT_SIZE(kpnp_stuffed_cmd, command), "kpnp_stuffed_cmd: arg follows command");
/* kpnp_header (include/kpnp/codec/header.h) */
_Static_assert(offsetof(kpnp_header, size) == 0u, "kpnp_header: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_header, size) == 4u, "kpnp_header: size is 32 bits");
_Static_assert(offsetof(kpnp_header, flags) == offsetof(kpnp_header, size) + KPNP_LAYOUT_SIZE(kpnp_header, size), "kpnp_header: flags follows size");
_Static_assert(offsetof(kpnp_header, conn) == offsetof(kpnp_header, flags) + KPNP_LAYOUT_SIZE(kpnp_header, flags), "kpnp_header: conn follows flags");
_Static_assert(offsetof(kpnp_header, seq) == offsetof(kpnp_header, conn) + KPNP_LAYOUT_SIZE(kpnp_header, conn), "kpnp_header: seq follows conn");
_Static_assert(offsetof(kpnp_header, ack) == offsetof(kpnp_header, seq) + KPNP_LAYOUT_SIZE(kpnp_header, seq), "kpnp_header: ack follows seq");
_Static_assert(offsetof(kpnp_header, has_ack) == offsetof(kpnp_header, ack) + KPNP_LAYOUT_SIZE(kpnp_header, ack), "kpnp_header: has_ack follows ack");
_Static_assert(offsetof(kpnp_header, ack_bits) == offsetof(kpnp_header, has_ack) + KPNP_LAYOUT_SIZE(kpnp_header, has_ack), "kpnp_header: ack_bits follows has_ack");
_Static_assert(offsetof(kpnp_header, ack_delay_ms) == offsetof(kpnp_header, ack_bits) + KPNP_LAYOUT_SIZE(kpnp_header, ack_bits), "kpnp_header: ack_delay_ms follows ack_bits");
/* kpnp_addr (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_addr, size) == 0u, "kpnp_addr: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_addr, size) == 4u, "kpnp_addr: size is 32 bits");
_Static_assert(offsetof(kpnp_addr, family) == offsetof(kpnp_addr, size) + KPNP_LAYOUT_SIZE(kpnp_addr, size), "kpnp_addr: family follows size");
_Static_assert(offsetof(kpnp_addr, ip) == offsetof(kpnp_addr, family) + KPNP_LAYOUT_SIZE(kpnp_addr, family), "kpnp_addr: ip follows family");
_Static_assert(offsetof(kpnp_addr, port) == offsetof(kpnp_addr, ip) + KPNP_LAYOUT_SIZE(kpnp_addr, ip), "kpnp_addr: port follows ip");
/* kpnp_limits (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_limits, size) == 0u, "kpnp_limits: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_limits, size) == 4u, "kpnp_limits: size is 32 bits");
_Static_assert(offsetof(kpnp_limits, mtu) == offsetof(kpnp_limits, size) + KPNP_LAYOUT_SIZE(kpnp_limits, size), "kpnp_limits: mtu follows size");
_Static_assert(offsetof(kpnp_limits, rate) == offsetof(kpnp_limits, mtu) + KPNP_LAYOUT_SIZE(kpnp_limits, mtu), "kpnp_limits: rate follows mtu");
_Static_assert(offsetof(kpnp_limits, window) == offsetof(kpnp_limits, rate) + KPNP_LAYOUT_SIZE(kpnp_limits, rate), "kpnp_limits: window follows rate");
_Static_assert(offsetof(kpnp_limits, max_message) == offsetof(kpnp_limits, window) + KPNP_LAYOUT_SIZE(kpnp_limits, window), "kpnp_limits: max_message follows window");
_Static_assert(offsetof(kpnp_limits, max_table_bytes) == offsetof(kpnp_limits, max_message) + KPNP_LAYOUT_SIZE(kpnp_limits, max_message), "kpnp_limits: max_table_bytes follows max_message");
_Static_assert(offsetof(kpnp_limits, max_manifest) == offsetof(kpnp_limits, max_table_bytes) + KPNP_LAYOUT_SIZE(kpnp_limits, max_table_bytes), "kpnp_limits: max_manifest follows max_table_bytes");
_Static_assert(offsetof(kpnp_limits, max_entities) == offsetof(kpnp_limits, max_manifest) + KPNP_LAYOUT_SIZE(kpnp_limits, max_manifest), "kpnp_limits: max_entities follows max_manifest");
_Static_assert(offsetof(kpnp_limits, max_classes) == offsetof(kpnp_limits, max_entities) + KPNP_LAYOUT_SIZE(kpnp_limits, max_entities), "kpnp_limits: max_classes follows max_entities");
_Static_assert(offsetof(kpnp_limits, max_tables) == offsetof(kpnp_limits, max_classes) + KPNP_LAYOUT_SIZE(kpnp_limits, max_classes), "kpnp_limits: max_tables follows max_classes");
_Static_assert(offsetof(kpnp_limits, max_table_entries) == offsetof(kpnp_limits, max_tables) + KPNP_LAYOUT_SIZE(kpnp_limits, max_tables), "kpnp_limits: max_table_entries follows max_tables");
_Static_assert(offsetof(kpnp_limits, snap_usec) == offsetof(kpnp_limits, max_table_entries) + KPNP_LAYOUT_SIZE(kpnp_limits, max_table_entries), "kpnp_limits: snap_usec follows max_table_entries");
_Static_assert(offsetof(kpnp_limits, ack_delay_ms) == offsetof(kpnp_limits, snap_usec) + KPNP_LAYOUT_SIZE(kpnp_limits, snap_usec), "kpnp_limits: ack_delay_ms follows snap_usec");
_Static_assert(offsetof(kpnp_limits, history) == offsetof(kpnp_limits, ack_delay_ms) + KPNP_LAYOUT_SIZE(kpnp_limits, ack_delay_ms), "kpnp_limits: history follows ack_delay_ms");
_Static_assert(offsetof(kpnp_limits, max_parts) == offsetof(kpnp_limits, history) + KPNP_LAYOUT_SIZE(kpnp_limits, history), "kpnp_limits: max_parts follows history");
/* kpnp_ext_offer (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_ext_offer, size) == 0u, "kpnp_ext_offer: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_ext_offer, size) == 4u, "kpnp_ext_offer: size is 32 bits");
_Static_assert(offsetof(kpnp_ext_offer, pad) == offsetof(kpnp_ext_offer, size) + KPNP_LAYOUT_SIZE(kpnp_ext_offer, size), "kpnp_ext_offer: pad follows size");
_Static_assert(offsetof(kpnp_ext_offer, name) == offsetof(kpnp_ext_offer, pad) + KPNP_LAYOUT_SIZE(kpnp_ext_offer, pad), "kpnp_ext_offer: name follows pad");
_Static_assert(offsetof(kpnp_ext_offer, bytes) == offsetof(kpnp_ext_offer, name) + KPNP_LAYOUT_SIZE(kpnp_ext_offer, name), "kpnp_ext_offer: bytes follows name");
/* kpnp_ext_info (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_ext_info, size) == 0u, "kpnp_ext_info: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_ext_info, size) == 4u, "kpnp_ext_info: size is 32 bits");
_Static_assert(offsetof(kpnp_ext_info, pad) == offsetof(kpnp_ext_info, size) + KPNP_LAYOUT_SIZE(kpnp_ext_info, size), "kpnp_ext_info: pad follows size");
_Static_assert(offsetof(kpnp_ext_info, bytes) == offsetof(kpnp_ext_info, pad) + KPNP_LAYOUT_SIZE(kpnp_ext_info, pad), "kpnp_ext_info: bytes follows pad");
_Static_assert(offsetof(kpnp_ext_info, name) == offsetof(kpnp_ext_info, bytes) + KPNP_LAYOUT_SIZE(kpnp_ext_info, bytes), "kpnp_ext_info: name follows bytes");
/* kpnp_outgoing (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_outgoing, size) == 0u, "kpnp_outgoing: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_outgoing, size) == 4u, "kpnp_outgoing: size is 32 bits");
_Static_assert(offsetof(kpnp_outgoing, pad) == offsetof(kpnp_outgoing, size) + KPNP_LAYOUT_SIZE(kpnp_outgoing, size), "kpnp_outgoing: pad follows size");
_Static_assert(offsetof(kpnp_outgoing, buf) == offsetof(kpnp_outgoing, pad) + KPNP_LAYOUT_SIZE(kpnp_outgoing, pad), "kpnp_outgoing: buf follows pad");
_Static_assert(offsetof(kpnp_outgoing, len) == offsetof(kpnp_outgoing, buf) + KPNP_LAYOUT_SIZE(kpnp_outgoing, buf), "kpnp_outgoing: len follows buf");
/* kpnp_field_bind (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_field_bind, size) == 0u, "kpnp_field_bind: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_field_bind, size) == 4u, "kpnp_field_bind: size is 32 bits");
_Static_assert(offsetof(kpnp_field_bind, ctype) == offsetof(kpnp_field_bind, size) + KPNP_LAYOUT_SIZE(kpnp_field_bind, size), "kpnp_field_bind: ctype follows size");
_Static_assert(offsetof(kpnp_field_bind, scale) == offsetof(kpnp_field_bind, ctype) + KPNP_LAYOUT_SIZE(kpnp_field_bind, ctype), "kpnp_field_bind: scale follows ctype");
_Static_assert(offsetof(kpnp_field_bind, name) == offsetof(kpnp_field_bind, scale) + KPNP_LAYOUT_SIZE(kpnp_field_bind, scale), "kpnp_field_bind: name follows scale");
_Static_assert(offsetof(kpnp_field_bind, offset) == offsetof(kpnp_field_bind, name) + KPNP_LAYOUT_SIZE(kpnp_field_bind, name), "kpnp_field_bind: offset follows name");
_Static_assert(offsetof(kpnp_field_bind, count) == offsetof(kpnp_field_bind, offset) + KPNP_LAYOUT_SIZE(kpnp_field_bind, offset), "kpnp_field_bind: count follows offset");
_Static_assert(offsetof(kpnp_field_bind, stride) == offsetof(kpnp_field_bind, count) + KPNP_LAYOUT_SIZE(kpnp_field_bind, count), "kpnp_field_bind: stride follows count");
_Static_assert(offsetof(kpnp_field_bind, capacity) == offsetof(kpnp_field_bind, stride) + KPNP_LAYOUT_SIZE(kpnp_field_bind, stride), "kpnp_field_bind: capacity follows stride");
/* kpnp_field_desc (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_field_desc, size) == 0u, "kpnp_field_desc: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_field_desc, size) == 4u, "kpnp_field_desc: size is 32 bits");
_Static_assert(offsetof(kpnp_field_desc, pad) == offsetof(kpnp_field_desc, size) + KPNP_LAYOUT_SIZE(kpnp_field_desc, size), "kpnp_field_desc: pad follows size");
_Static_assert(offsetof(kpnp_field_desc, form) == offsetof(kpnp_field_desc, pad) + KPNP_LAYOUT_SIZE(kpnp_field_desc, pad), "kpnp_field_desc: form follows pad");
_Static_assert(offsetof(kpnp_field_desc, enc) == offsetof(kpnp_field_desc, form) + KPNP_LAYOUT_SIZE(kpnp_field_desc, form), "kpnp_field_desc: enc follows form");
_Static_assert(offsetof(kpnp_field_desc, param) == offsetof(kpnp_field_desc, enc) + KPNP_LAYOUT_SIZE(kpnp_field_desc, enc), "kpnp_field_desc: param follows enc");
_Static_assert(offsetof(kpnp_field_desc, flags) == offsetof(kpnp_field_desc, param) + KPNP_LAYOUT_SIZE(kpnp_field_desc, param), "kpnp_field_desc: flags follows param");
_Static_assert(offsetof(kpnp_field_desc, bind) == offsetof(kpnp_field_desc, flags) + KPNP_LAYOUT_SIZE(kpnp_field_desc, flags), "kpnp_field_desc: bind follows flags");
/* kpnp_class_desc (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_class_desc, size) == 0u, "kpnp_class_desc: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_class_desc, size) == 4u, "kpnp_class_desc: size is 32 bits");
_Static_assert(offsetof(kpnp_class_desc, id) == offsetof(kpnp_class_desc, size) + KPNP_LAYOUT_SIZE(kpnp_class_desc, size), "kpnp_class_desc: id follows size");
_Static_assert(offsetof(kpnp_class_desc, kind) == offsetof(kpnp_class_desc, id) + KPNP_LAYOUT_SIZE(kpnp_class_desc, id), "kpnp_class_desc: kind follows id");
_Static_assert(offsetof(kpnp_class_desc, rate) == offsetof(kpnp_class_desc, kind) + KPNP_LAYOUT_SIZE(kpnp_class_desc, kind), "kpnp_class_desc: rate follows kind");
_Static_assert(offsetof(kpnp_class_desc, name) == offsetof(kpnp_class_desc, rate) + KPNP_LAYOUT_SIZE(kpnp_class_desc, rate), "kpnp_class_desc: name follows rate");
_Static_assert(offsetof(kpnp_class_desc, row_size) == offsetof(kpnp_class_desc, name) + KPNP_LAYOUT_SIZE(kpnp_class_desc, name), "kpnp_class_desc: row_size follows name");
_Static_assert(offsetof(kpnp_class_desc, fields) == offsetof(kpnp_class_desc, row_size) + KPNP_LAYOUT_SIZE(kpnp_class_desc, row_size), "kpnp_class_desc: fields follows row_size");
_Static_assert(offsetof(kpnp_class_desc, field_count) == offsetof(kpnp_class_desc, fields) + KPNP_LAYOUT_SIZE(kpnp_class_desc, fields), "kpnp_class_desc: field_count follows fields");
/* kpnp_class_bind (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_class_bind, size) == 0u, "kpnp_class_bind: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_class_bind, size) == 4u, "kpnp_class_bind: size is 32 bits");
_Static_assert(offsetof(kpnp_class_bind, pad) == offsetof(kpnp_class_bind, size) + KPNP_LAYOUT_SIZE(kpnp_class_bind, size), "kpnp_class_bind: pad follows size");
_Static_assert(offsetof(kpnp_class_bind, kind) == offsetof(kpnp_class_bind, pad) + KPNP_LAYOUT_SIZE(kpnp_class_bind, pad), "kpnp_class_bind: kind follows pad");
_Static_assert(offsetof(kpnp_class_bind, class_name) == offsetof(kpnp_class_bind, kind) + KPNP_LAYOUT_SIZE(kpnp_class_bind, kind), "kpnp_class_bind: class_name follows kind");
_Static_assert(offsetof(kpnp_class_bind, row_size) == offsetof(kpnp_class_bind, class_name) + KPNP_LAYOUT_SIZE(kpnp_class_bind, class_name), "kpnp_class_bind: row_size follows class_name");
_Static_assert(offsetof(kpnp_class_bind, fields) == offsetof(kpnp_class_bind, row_size) + KPNP_LAYOUT_SIZE(kpnp_class_bind, row_size), "kpnp_class_bind: fields follows row_size");
_Static_assert(offsetof(kpnp_class_bind, field_count) == offsetof(kpnp_class_bind, fields) + KPNP_LAYOUT_SIZE(kpnp_class_bind, fields), "kpnp_class_bind: field_count follows fields");
/* kpnp_table_desc (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_table_desc, size) == 0u, "kpnp_table_desc: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_table_desc, size) == 4u, "kpnp_table_desc: size is 32 bits");
_Static_assert(offsetof(kpnp_table_desc, id) == offsetof(kpnp_table_desc, size) + KPNP_LAYOUT_SIZE(kpnp_table_desc, size), "kpnp_table_desc: id follows size");
_Static_assert(offsetof(kpnp_table_desc, entries) == offsetof(kpnp_table_desc, id) + KPNP_LAYOUT_SIZE(kpnp_table_desc, id), "kpnp_table_desc: entries follows id");
_Static_assert(offsetof(kpnp_table_desc, length) == offsetof(kpnp_table_desc, entries) + KPNP_LAYOUT_SIZE(kpnp_table_desc, entries), "kpnp_table_desc: length follows entries");
_Static_assert(offsetof(kpnp_table_desc, name) == offsetof(kpnp_table_desc, length) + KPNP_LAYOUT_SIZE(kpnp_table_desc, length), "kpnp_table_desc: name follows length");
/* kpnp_manifest_entry (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_manifest_entry, size) == 0u, "kpnp_manifest_entry: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_manifest_entry, size) == 4u, "kpnp_manifest_entry: size is 32 bits");
_Static_assert(offsetof(kpnp_manifest_entry, pad) == offsetof(kpnp_manifest_entry, size) + KPNP_LAYOUT_SIZE(kpnp_manifest_entry, size), "kpnp_manifest_entry: pad follows size");
_Static_assert(offsetof(kpnp_manifest_entry, flags) == offsetof(kpnp_manifest_entry, pad) + KPNP_LAYOUT_SIZE(kpnp_manifest_entry, pad), "kpnp_manifest_entry: flags follows pad");
_Static_assert(offsetof(kpnp_manifest_entry, file_size) == offsetof(kpnp_manifest_entry, flags) + KPNP_LAYOUT_SIZE(kpnp_manifest_entry, flags), "kpnp_manifest_entry: file_size follows flags");
_Static_assert(offsetof(kpnp_manifest_entry, path) == offsetof(kpnp_manifest_entry, file_size) + KPNP_LAYOUT_SIZE(kpnp_manifest_entry, file_size), "kpnp_manifest_entry: path follows file_size");
_Static_assert(offsetof(kpnp_manifest_entry, hash) == offsetof(kpnp_manifest_entry, path) + KPNP_LAYOUT_SIZE(kpnp_manifest_entry, path), "kpnp_manifest_entry: hash follows path");
/* kpnp_level_desc (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_level_desc, size) == 0u, "kpnp_level_desc: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_level_desc, size) == 4u, "kpnp_level_desc: size is 32 bits");
_Static_assert(offsetof(kpnp_level_desc, pad) == offsetof(kpnp_level_desc, size) + KPNP_LAYOUT_SIZE(kpnp_level_desc, size), "kpnp_level_desc: pad follows size");
_Static_assert(offsetof(kpnp_level_desc, flags) == offsetof(kpnp_level_desc, pad) + KPNP_LAYOUT_SIZE(kpnp_level_desc, pad), "kpnp_level_desc: flags follows pad");
_Static_assert(offsetof(kpnp_level_desc, tick) == offsetof(kpnp_level_desc, flags) + KPNP_LAYOUT_SIZE(kpnp_level_desc, flags), "kpnp_level_desc: tick follows flags");
_Static_assert(offsetof(kpnp_level_desc, game) == offsetof(kpnp_level_desc, tick) + KPNP_LAYOUT_SIZE(kpnp_level_desc, tick), "kpnp_level_desc: game follows tick");
_Static_assert(offsetof(kpnp_level_desc, map) == offsetof(kpnp_level_desc, game) + KPNP_LAYOUT_SIZE(kpnp_level_desc, game), "kpnp_level_desc: map follows game");
_Static_assert(offsetof(kpnp_level_desc, title) == offsetof(kpnp_level_desc, map) + KPNP_LAYOUT_SIZE(kpnp_level_desc, map), "kpnp_level_desc: title follows map");
_Static_assert(offsetof(kpnp_level_desc, movement) == offsetof(kpnp_level_desc, title) + KPNP_LAYOUT_SIZE(kpnp_level_desc, title), "kpnp_level_desc: movement follows title");
_Static_assert(offsetof(kpnp_level_desc, move_id) == offsetof(kpnp_level_desc, movement) + KPNP_LAYOUT_SIZE(kpnp_level_desc, movement), "kpnp_level_desc: move_id follows movement");
/* kpnp_rows (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_rows, size) == 0u, "kpnp_rows: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_rows, size) == 4u, "kpnp_rows: size is 32 bits");
_Static_assert(offsetof(kpnp_rows, pad) == offsetof(kpnp_rows, size) + KPNP_LAYOUT_SIZE(kpnp_rows, size), "kpnp_rows: pad follows size");
_Static_assert(offsetof(kpnp_rows, base) == offsetof(kpnp_rows, pad) + KPNP_LAYOUT_SIZE(kpnp_rows, pad), "kpnp_rows: base follows pad");
_Static_assert(offsetof(kpnp_rows, stride) == offsetof(kpnp_rows, base) + KPNP_LAYOUT_SIZE(kpnp_rows, base), "kpnp_rows: stride follows base");
_Static_assert(offsetof(kpnp_rows, class_of) == offsetof(kpnp_rows, stride) + KPNP_LAYOUT_SIZE(kpnp_rows, stride), "kpnp_rows: class_of follows stride");
_Static_assert(offsetof(kpnp_rows, count) == offsetof(kpnp_rows, class_of) + KPNP_LAYOUT_SIZE(kpnp_rows, class_of), "kpnp_rows: count follows class_of");
/* kpnp_view (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_view, size) == 0u, "kpnp_view: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_view, size) == 4u, "kpnp_view: size is 32 bits");
_Static_assert(offsetof(kpnp_view, player_class) == offsetof(kpnp_view, size) + KPNP_LAYOUT_SIZE(kpnp_view, size), "kpnp_view: player_class follows size");
_Static_assert(offsetof(kpnp_view, input_applied) == offsetof(kpnp_view, player_class) + KPNP_LAYOUT_SIZE(kpnp_view, player_class), "kpnp_view: input_applied follows player_class");
_Static_assert(offsetof(kpnp_view, player_row) == offsetof(kpnp_view, input_applied) + KPNP_LAYOUT_SIZE(kpnp_view, input_applied), "kpnp_view: player_row follows input_applied");
_Static_assert(offsetof(kpnp_view, vis) == offsetof(kpnp_view, player_row) + KPNP_LAYOUT_SIZE(kpnp_view, player_row), "kpnp_view: vis follows player_row");
_Static_assert(offsetof(kpnp_view, visible) == offsetof(kpnp_view, vis) + KPNP_LAYOUT_SIZE(kpnp_view, vis), "kpnp_view: visible follows vis");
_Static_assert(offsetof(kpnp_view, visible_count) == offsetof(kpnp_view, visible) + KPNP_LAYOUT_SIZE(kpnp_view, visible), "kpnp_view: visible_count follows visible");
/* kpnp_rows_out (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_rows_out, size) == 0u, "kpnp_rows_out: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_rows_out, size) == 4u, "kpnp_rows_out: size is 32 bits");
_Static_assert(offsetof(kpnp_rows_out, player_class) == offsetof(kpnp_rows_out, size) + KPNP_LAYOUT_SIZE(kpnp_rows_out, size), "kpnp_rows_out: player_class follows size");
_Static_assert(offsetof(kpnp_rows_out, player_row) == offsetof(kpnp_rows_out, player_class) + KPNP_LAYOUT_SIZE(kpnp_rows_out, player_class), "kpnp_rows_out: player_row follows player_class");
_Static_assert(offsetof(kpnp_rows_out, entities) == offsetof(kpnp_rows_out, player_row) + KPNP_LAYOUT_SIZE(kpnp_rows_out, player_row), "kpnp_rows_out: entities follows player_row");
_Static_assert(offsetof(kpnp_rows_out, class_of) == offsetof(kpnp_rows_out, entities) + KPNP_LAYOUT_SIZE(kpnp_rows_out, entities), "kpnp_rows_out: class_of follows entities");
_Static_assert(offsetof(kpnp_rows_out, rows) == offsetof(kpnp_rows_out, class_of) + KPNP_LAYOUT_SIZE(kpnp_rows_out, class_of), "kpnp_rows_out: rows follows class_of");
_Static_assert(offsetof(kpnp_rows_out, row_stride) == offsetof(kpnp_rows_out, rows) + KPNP_LAYOUT_SIZE(kpnp_rows_out, rows), "kpnp_rows_out: row_stride follows rows");
_Static_assert(offsetof(kpnp_rows_out, capacity) == offsetof(kpnp_rows_out, row_stride) + KPNP_LAYOUT_SIZE(kpnp_rows_out, row_stride), "kpnp_rows_out: capacity follows row_stride");
_Static_assert(offsetof(kpnp_rows_out, count) == offsetof(kpnp_rows_out, capacity) + KPNP_LAYOUT_SIZE(kpnp_rows_out, capacity), "kpnp_rows_out: count follows capacity");
/* kpnp_event_out (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_event_out, size) == 0u, "kpnp_event_out: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_event_out, size) == 4u, "kpnp_event_out: size is 32 bits");
_Static_assert(offsetof(kpnp_event_out, cls) == offsetof(kpnp_event_out, size) + KPNP_LAYOUT_SIZE(kpnp_event_out, size), "kpnp_event_out: cls follows size");
_Static_assert(offsetof(kpnp_event_out, predicted) == offsetof(kpnp_event_out, cls) + KPNP_LAYOUT_SIZE(kpnp_event_out, cls), "kpnp_event_out: predicted follows cls");
_Static_assert(offsetof(kpnp_event_out, row) == offsetof(kpnp_event_out, predicted) + KPNP_LAYOUT_SIZE(kpnp_event_out, predicted), "kpnp_event_out: row follows predicted");
_Static_assert(offsetof(kpnp_event_out, reliable) == offsetof(kpnp_event_out, row) + KPNP_LAYOUT_SIZE(kpnp_event_out, row), "kpnp_event_out: reliable follows row");
/* kpnp_cevent_out (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_cevent_out, size) == 0u, "kpnp_cevent_out: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_cevent_out, size) == 4u, "kpnp_cevent_out: size is 32 bits");
_Static_assert(offsetof(kpnp_cevent_out, cls) == offsetof(kpnp_cevent_out, size) + KPNP_LAYOUT_SIZE(kpnp_cevent_out, size), "kpnp_cevent_out: cls follows size");
_Static_assert(offsetof(kpnp_cevent_out, row) == offsetof(kpnp_cevent_out, cls) + KPNP_LAYOUT_SIZE(kpnp_cevent_out, cls), "kpnp_cevent_out: row follows cls");
_Static_assert(offsetof(kpnp_cevent_out, reliable) == offsetof(kpnp_cevent_out, row) + KPNP_LAYOUT_SIZE(kpnp_cevent_out, row), "kpnp_cevent_out: reliable follows row");
/* kpnp_game_bytes (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_game_bytes, size) == 0u, "kpnp_game_bytes: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_game_bytes, size) == 4u, "kpnp_game_bytes: size is 32 bits");
_Static_assert(offsetof(kpnp_game_bytes, kind) == offsetof(kpnp_game_bytes, size) + KPNP_LAYOUT_SIZE(kpnp_game_bytes, size), "kpnp_game_bytes: kind follows size");
_Static_assert(offsetof(kpnp_game_bytes, unit) == offsetof(kpnp_game_bytes, kind) + KPNP_LAYOUT_SIZE(kpnp_game_bytes, kind), "kpnp_game_bytes: unit follows kind");
_Static_assert(offsetof(kpnp_game_bytes, reliable) == offsetof(kpnp_game_bytes, unit) + KPNP_LAYOUT_SIZE(kpnp_game_bytes, unit), "kpnp_game_bytes: reliable follows unit");
/* kpnp_param_change (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_param_change, size) == 0u, "kpnp_param_change: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_param_change, size) == 4u, "kpnp_param_change: size is 32 bits");
_Static_assert(offsetof(kpnp_param_change, has_rate) == offsetof(kpnp_param_change, size) + KPNP_LAYOUT_SIZE(kpnp_param_change, size), "kpnp_param_change: has_rate follows size");
_Static_assert(offsetof(kpnp_param_change, rate) == offsetof(kpnp_param_change, has_rate) + KPNP_LAYOUT_SIZE(kpnp_param_change, has_rate), "kpnp_param_change: rate follows has_rate");
_Static_assert(offsetof(kpnp_param_change, has_snap_usec) == offsetof(kpnp_param_change, rate) + KPNP_LAYOUT_SIZE(kpnp_param_change, rate), "kpnp_param_change: has_snap_usec follows rate");
_Static_assert(offsetof(kpnp_param_change, snap_usec) == offsetof(kpnp_param_change, has_snap_usec) + KPNP_LAYOUT_SIZE(kpnp_param_change, has_snap_usec), "kpnp_param_change: snap_usec follows has_snap_usec");
/* kpnp_file_ref (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_file_ref, size) == 0u, "kpnp_file_ref: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_file_ref, size) == 4u, "kpnp_file_ref: size is 32 bits");
_Static_assert(offsetof(kpnp_file_ref, entry) == offsetof(kpnp_file_ref, size) + KPNP_LAYOUT_SIZE(kpnp_file_ref, size), "kpnp_file_ref: entry follows size");
_Static_assert(offsetof(kpnp_file_ref, serial) == offsetof(kpnp_file_ref, entry) + KPNP_LAYOUT_SIZE(kpnp_file_ref, entry), "kpnp_file_ref: serial follows entry");
/* kpnp_file_chunk (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_file_chunk, size) == 0u, "kpnp_file_chunk: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_file_chunk, size) == 4u, "kpnp_file_chunk: size is 32 bits");
_Static_assert(offsetof(kpnp_file_chunk, entry) == offsetof(kpnp_file_chunk, size) + KPNP_LAYOUT_SIZE(kpnp_file_chunk, size), "kpnp_file_chunk: entry follows size");
_Static_assert(offsetof(kpnp_file_chunk, serial) == offsetof(kpnp_file_chunk, entry) + KPNP_LAYOUT_SIZE(kpnp_file_chunk, entry), "kpnp_file_chunk: serial follows entry");
_Static_assert(offsetof(kpnp_file_chunk, offset) == offsetof(kpnp_file_chunk, serial) + KPNP_LAYOUT_SIZE(kpnp_file_chunk, serial), "kpnp_file_chunk: offset follows serial");
_Static_assert(offsetof(kpnp_file_chunk, data) == offsetof(kpnp_file_chunk, offset) + KPNP_LAYOUT_SIZE(kpnp_file_chunk, offset), "kpnp_file_chunk: data follows offset");
/* kpnp_word (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_word, size) == 0u, "kpnp_word: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_word, size) == 4u, "kpnp_word: size is 32 bits");
_Static_assert(offsetof(kpnp_word, len) == offsetof(kpnp_word, size) + KPNP_LAYOUT_SIZE(kpnp_word, size), "kpnp_word: len follows size");
_Static_assert(offsetof(kpnp_word, text) == offsetof(kpnp_word, len) + KPNP_LAYOUT_SIZE(kpnp_word, len), "kpnp_word: text follows len");
/* kpnp_connect_req (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_connect_req, size) == 0u, "kpnp_connect_req: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_connect_req, size) == 4u, "kpnp_connect_req: size is 32 bits");
_Static_assert(offsetof(kpnp_connect_req, level_open) == offsetof(kpnp_connect_req, size) + KPNP_LAYOUT_SIZE(kpnp_connect_req, size), "kpnp_connect_req: level_open follows size");
_Static_assert(offsetof(kpnp_connect_req, argv) == offsetof(kpnp_connect_req, level_open) + KPNP_LAYOUT_SIZE(kpnp_connect_req, level_open), "kpnp_connect_req: argv follows level_open");
_Static_assert(offsetof(kpnp_connect_req, argc) == offsetof(kpnp_connect_req, argv) + KPNP_LAYOUT_SIZE(kpnp_connect_req, argv), "kpnp_connect_req: argc follows argv");
_Static_assert(offsetof(kpnp_connect_req, request_len) == offsetof(kpnp_connect_req, argc) + KPNP_LAYOUT_SIZE(kpnp_connect_req, argc), "kpnp_connect_req: request_len follows argc");
_Static_assert(offsetof(kpnp_connect_req, refusal_text) == offsetof(kpnp_connect_req, request_len) + KPNP_LAYOUT_SIZE(kpnp_connect_req, request_len), "kpnp_connect_req: refusal_text follows request_len");
_Static_assert(offsetof(kpnp_connect_req, from) == offsetof(kpnp_connect_req, refusal_text) + KPNP_LAYOUT_SIZE(kpnp_connect_req, refusal_text), "kpnp_connect_req: from follows refusal_text");
/* kpnp_connect_ans (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_connect_ans, size) == 0u, "kpnp_connect_ans: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_connect_ans, size) == 4u, "kpnp_connect_ans: size is 32 bits");
_Static_assert(offsetof(kpnp_connect_ans, kind) == offsetof(kpnp_connect_ans, size) + KPNP_LAYOUT_SIZE(kpnp_connect_ans, size), "kpnp_connect_ans: kind follows size");
_Static_assert(offsetof(kpnp_connect_ans, conn) == offsetof(kpnp_connect_ans, kind) + KPNP_LAYOUT_SIZE(kpnp_connect_ans, kind), "kpnp_connect_ans: conn follows kind");
_Static_assert(offsetof(kpnp_connect_ans, len) == offsetof(kpnp_connect_ans, conn) + KPNP_LAYOUT_SIZE(kpnp_connect_ans, conn), "kpnp_connect_ans: len follows conn");
_Static_assert(offsetof(kpnp_connect_ans, text) == offsetof(kpnp_connect_ans, len) + KPNP_LAYOUT_SIZE(kpnp_connect_ans, len), "kpnp_connect_ans: text follows len");
/* kpnp_answer_in (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_answer_in, size) == 0u, "kpnp_answer_in: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_answer_in, size) == 4u, "kpnp_answer_in: size is 32 bits");
_Static_assert(offsetof(kpnp_answer_in, kind) == offsetof(kpnp_answer_in, size) + KPNP_LAYOUT_SIZE(kpnp_answer_in, size), "kpnp_answer_in: kind follows size");
_Static_assert(offsetof(kpnp_answer_in, line) == offsetof(kpnp_answer_in, kind) + KPNP_LAYOUT_SIZE(kpnp_answer_in, kind), "kpnp_answer_in: line follows kind");
/* kpnp_answer_out (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_answer_out, size) == 0u, "kpnp_answer_out: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_answer_out, size) == 4u, "kpnp_answer_out: size is 32 bits");
_Static_assert(offsetof(kpnp_answer_out, kind) == offsetof(kpnp_answer_out, size) + KPNP_LAYOUT_SIZE(kpnp_answer_out, size), "kpnp_answer_out: kind follows size");
/* kpnp_server_config (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_server_config, size) == 0u, "kpnp_server_config: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_server_config, size) == 4u, "kpnp_server_config: size is 32 bits");
_Static_assert(offsetof(kpnp_server_config, pad) == offsetof(kpnp_server_config, size) + KPNP_LAYOUT_SIZE(kpnp_server_config, size), "kpnp_server_config: pad follows size");
_Static_assert(offsetof(kpnp_server_config, limits) == offsetof(kpnp_server_config, pad) + KPNP_LAYOUT_SIZE(kpnp_server_config, pad), "kpnp_server_config: limits follows pad");
_Static_assert(offsetof(kpnp_server_config, alloc) == offsetof(kpnp_server_config, limits) + KPNP_LAYOUT_SIZE(kpnp_server_config, limits), "kpnp_server_config: alloc follows limits");
_Static_assert(offsetof(kpnp_server_config, random) == offsetof(kpnp_server_config, alloc) + KPNP_LAYOUT_SIZE(kpnp_server_config, alloc), "kpnp_server_config: random follows alloc");
_Static_assert(offsetof(kpnp_server_config, max_connections) == offsetof(kpnp_server_config, random) + KPNP_LAYOUT_SIZE(kpnp_server_config, random), "kpnp_server_config: max_connections follows random");
_Static_assert(offsetof(kpnp_server_config, max_pending) == offsetof(kpnp_server_config, max_connections) + KPNP_LAYOUT_SIZE(kpnp_server_config, max_connections), "kpnp_server_config: max_pending follows max_connections");
_Static_assert(offsetof(kpnp_server_config, quarantine) == offsetof(kpnp_server_config, max_pending) + KPNP_LAYOUT_SIZE(kpnp_server_config, max_pending), "kpnp_server_config: quarantine follows max_pending");
_Static_assert(offsetof(kpnp_server_config, conn_arena_budget) == offsetof(kpnp_server_config, quarantine) + KPNP_LAYOUT_SIZE(kpnp_server_config, quarantine), "kpnp_server_config: conn_arena_budget follows quarantine");
_Static_assert(offsetof(kpnp_server_config, level_arena_budget) == offsetof(kpnp_server_config, conn_arena_budget) + KPNP_LAYOUT_SIZE(kpnp_server_config, conn_arena_budget), "kpnp_server_config: level_arena_budget follows conn_arena_budget");
_Static_assert(offsetof(kpnp_server_config, tick_store_budget) == offsetof(kpnp_server_config, level_arena_budget) + KPNP_LAYOUT_SIZE(kpnp_server_config, level_arena_budget), "kpnp_server_config: tick_store_budget follows level_arena_budget");
_Static_assert(offsetof(kpnp_server_config, software) == offsetof(kpnp_server_config, tick_store_budget) + KPNP_LAYOUT_SIZE(kpnp_server_config, tick_store_budget), "kpnp_server_config: software follows tick_store_budget");
/* kpnp_client_config (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_client_config, size) == 0u, "kpnp_client_config: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_client_config, size) == 4u, "kpnp_client_config: size is 32 bits");
_Static_assert(offsetof(kpnp_client_config, pad) == offsetof(kpnp_client_config, size) + KPNP_LAYOUT_SIZE(kpnp_client_config, size), "kpnp_client_config: pad follows size");
_Static_assert(offsetof(kpnp_client_config, limits) == offsetof(kpnp_client_config, pad) + KPNP_LAYOUT_SIZE(kpnp_client_config, pad), "kpnp_client_config: limits follows pad");
_Static_assert(offsetof(kpnp_client_config, alloc) == offsetof(kpnp_client_config, limits) + KPNP_LAYOUT_SIZE(kpnp_client_config, limits), "kpnp_client_config: alloc follows limits");
_Static_assert(offsetof(kpnp_client_config, random) == offsetof(kpnp_client_config, alloc) + KPNP_LAYOUT_SIZE(kpnp_client_config, alloc), "kpnp_client_config: random follows alloc");
_Static_assert(offsetof(kpnp_client_config, ext) == offsetof(kpnp_client_config, random) + KPNP_LAYOUT_SIZE(kpnp_client_config, random), "kpnp_client_config: ext follows random");
_Static_assert(offsetof(kpnp_client_config, ext_count) == offsetof(kpnp_client_config, ext) + KPNP_LAYOUT_SIZE(kpnp_client_config, ext), "kpnp_client_config: ext_count follows ext");
_Static_assert(offsetof(kpnp_client_config, conn_arena_budget) == offsetof(kpnp_client_config, ext_count) + KPNP_LAYOUT_SIZE(kpnp_client_config, ext_count), "kpnp_client_config: conn_arena_budget follows ext_count");
_Static_assert(offsetof(kpnp_client_config, level_arena_budget) == offsetof(kpnp_client_config, conn_arena_budget) + KPNP_LAYOUT_SIZE(kpnp_client_config, conn_arena_budget), "kpnp_client_config: level_arena_budget follows conn_arena_budget");
_Static_assert(offsetof(kpnp_client_config, software) == offsetof(kpnp_client_config, level_arena_budget) + KPNP_LAYOUT_SIZE(kpnp_client_config, level_arena_budget), "kpnp_client_config: software follows level_arena_budget");
_Static_assert(offsetof(kpnp_client_config, versions) == offsetof(kpnp_client_config, software) + KPNP_LAYOUT_SIZE(kpnp_client_config, software), "kpnp_client_config: versions follows software");
_Static_assert(offsetof(kpnp_client_config, version_count) == offsetof(kpnp_client_config, versions) + KPNP_LAYOUT_SIZE(kpnp_client_config, versions), "kpnp_client_config: version_count follows versions");
/* kpnp_demo_player_config (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_demo_player_config, size) == 0u, "kpnp_demo_player_config: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_demo_player_config, size) == 4u, "kpnp_demo_player_config: size is 32 bits");
_Static_assert(offsetof(kpnp_demo_player_config, pad) == offsetof(kpnp_demo_player_config, size) + KPNP_LAYOUT_SIZE(kpnp_demo_player_config, size), "kpnp_demo_player_config: pad follows size");
_Static_assert(offsetof(kpnp_demo_player_config, limits) == offsetof(kpnp_demo_player_config, pad) + KPNP_LAYOUT_SIZE(kpnp_demo_player_config, pad), "kpnp_demo_player_config: limits follows pad");
_Static_assert(offsetof(kpnp_demo_player_config, alloc) == offsetof(kpnp_demo_player_config, limits) + KPNP_LAYOUT_SIZE(kpnp_demo_player_config, limits), "kpnp_demo_player_config: alloc follows limits");
_Static_assert(offsetof(kpnp_demo_player_config, level_arena_budget) == offsetof(kpnp_demo_player_config, alloc) + KPNP_LAYOUT_SIZE(kpnp_demo_player_config, alloc), "kpnp_demo_player_config: level_arena_budget follows alloc");
/* kpnp_ev_closed (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_ev_closed, text) == offsetof(kpnp_ev_closed, reason) + KPNP_LAYOUT_SIZE(kpnp_ev_closed, reason), "kpnp_ev_closed: text follows reason");
_Static_assert(offsetof(kpnp_ev_closed, by_peer) == offsetof(kpnp_ev_closed, text) + KPNP_LAYOUT_SIZE(kpnp_ev_closed, text), "kpnp_ev_closed: by_peer follows text");
/* kpnp_ev_diag (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_ev_diag, code) == offsetof(kpnp_ev_diag, text) + KPNP_LAYOUT_SIZE(kpnp_ev_diag, text), "kpnp_ev_diag: code follows text");
/* kpnp_ev_hello (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_ev_hello, software) == offsetof(kpnp_ev_hello, limits) + KPNP_LAYOUT_SIZE(kpnp_ev_hello, limits), "kpnp_ev_hello: software follows limits");
_Static_assert(offsetof(kpnp_ev_hello, ext) == offsetof(kpnp_ev_hello, software) + KPNP_LAYOUT_SIZE(kpnp_ev_hello, software), "kpnp_ev_hello: ext follows software");
_Static_assert(offsetof(kpnp_ev_hello, ext_count) == offsetof(kpnp_ev_hello, ext) + KPNP_LAYOUT_SIZE(kpnp_ev_hello, ext), "kpnp_ev_hello: ext_count follows ext");
/* kpnp_server_event (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_server_event, size) == 0u, "kpnp_server_event: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_server_event, size) == 4u, "kpnp_server_event: size is 32 bits");
_Static_assert(offsetof(kpnp_server_event, kind) == offsetof(kpnp_server_event, size) + KPNP_LAYOUT_SIZE(kpnp_server_event, size), "kpnp_server_event: kind follows size");
_Static_assert(offsetof(kpnp_server_event, conn) == offsetof(kpnp_server_event, kind) + KPNP_LAYOUT_SIZE(kpnp_server_event, kind), "kpnp_server_event: conn follows kind");
_Static_assert(offsetof(kpnp_server_event, pad) == offsetof(kpnp_server_event, conn) + KPNP_LAYOUT_SIZE(kpnp_server_event, conn), "kpnp_server_event: pad follows conn");
_Static_assert(offsetof(kpnp_server_event, u) == offsetof(kpnp_server_event, pad) + KPNP_LAYOUT_SIZE(kpnp_server_event, pad), "kpnp_server_event: u follows pad");
_Static_assert(offsetof(kpnp_server_event, u.input.row) == offsetof(kpnp_server_event, u.input.cmd) + KPNP_LAYOUT_SIZE(kpnp_server_event, u.input.cmd), "kpnp_server_event: u.input.row follows u.input.cmd");
_Static_assert(offsetof(kpnp_server_event, u.command.text) == offsetof(kpnp_server_event, u.command.after) + KPNP_LAYOUT_SIZE(kpnp_server_event, u.command.after), "kpnp_server_event: u.command.text follows u.command.after");
_Static_assert(offsetof(kpnp_server_event, u.cevent.row) == offsetof(kpnp_server_event, u.cevent.after) + KPNP_LAYOUT_SIZE(kpnp_server_event, u.cevent.after), "kpnp_server_event: u.cevent.row follows u.cevent.after");
_Static_assert(offsetof(kpnp_server_event, u.cevent.cls) == offsetof(kpnp_server_event, u.cevent.row) + KPNP_LAYOUT_SIZE(kpnp_server_event, u.cevent.row), "kpnp_server_event: u.cevent.cls follows u.cevent.row");
_Static_assert(offsetof(kpnp_server_event, u.file_need.offset) == offsetof(kpnp_server_event, u.file_need.serial) + KPNP_LAYOUT_SIZE(kpnp_server_event, u.file_need.serial), "kpnp_server_event: u.file_need.offset follows u.file_need.serial");
_Static_assert(offsetof(kpnp_server_event, u.file_need.max_bytes) == offsetof(kpnp_server_event, u.file_need.offset) + KPNP_LAYOUT_SIZE(kpnp_server_event, u.file_need.offset), "kpnp_server_event: u.file_need.max_bytes follows u.file_need.offset");
_Static_assert(offsetof(kpnp_server_event, u.file_need.entry) == offsetof(kpnp_server_event, u.file_need.max_bytes) + KPNP_LAYOUT_SIZE(kpnp_server_event, u.file_need.max_bytes), "kpnp_server_event: u.file_need.entry follows u.file_need.max_bytes");
/* kpnp_client_event (include/kpnp/kpnp.h) */
_Static_assert(offsetof(kpnp_client_event, size) == 0u, "kpnp_client_event: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_client_event, size) == 4u, "kpnp_client_event: size is 32 bits");
_Static_assert(offsetof(kpnp_client_event, kind) == offsetof(kpnp_client_event, size) + KPNP_LAYOUT_SIZE(kpnp_client_event, size), "kpnp_client_event: kind follows size");
_Static_assert(offsetof(kpnp_client_event, demo_time) == offsetof(kpnp_client_event, kind) + KPNP_LAYOUT_SIZE(kpnp_client_event, kind), "kpnp_client_event: demo_time follows kind");
_Static_assert(offsetof(kpnp_client_event, u) == offsetof(kpnp_client_event, demo_time) + KPNP_LAYOUT_SIZE(kpnp_client_event, demo_time), "kpnp_client_event: u follows demo_time");
_Static_assert(offsetof(kpnp_client_event, u.level.tick) == offsetof(kpnp_client_event, u.level.serial) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.level.serial), "kpnp_client_event: u.level.tick follows u.level.serial");
_Static_assert(offsetof(kpnp_client_event, u.level.flags) == offsetof(kpnp_client_event, u.level.tick) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.level.tick), "kpnp_client_event: u.level.flags follows u.level.tick");
_Static_assert(offsetof(kpnp_client_event, u.level.map) == offsetof(kpnp_client_event, u.level.flags) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.level.flags), "kpnp_client_event: u.level.map follows u.level.flags");
_Static_assert(offsetof(kpnp_client_event, u.level.title) == offsetof(kpnp_client_event, u.level.map) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.level.map), "kpnp_client_event: u.level.title follows u.level.map");
_Static_assert(offsetof(kpnp_client_event, u.level.move_id) == offsetof(kpnp_client_event, u.level.title) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.level.title), "kpnp_client_event: u.level.move_id follows u.level.title");
_Static_assert(offsetof(kpnp_client_event, u.level.player) == offsetof(kpnp_client_event, u.level.move_id) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.level.move_id), "kpnp_client_event: u.level.player follows u.level.move_id");
_Static_assert(offsetof(kpnp_client_event, u.level.game) == offsetof(kpnp_client_event, u.level.player) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.level.player), "kpnp_client_event: u.level.game follows u.level.player");
_Static_assert(offsetof(kpnp_client_event, u.level.movement) == offsetof(kpnp_client_event, u.level.game) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.level.game), "kpnp_client_event: u.level.movement follows u.level.game");
_Static_assert(offsetof(kpnp_client_event, u.cls.field_count) == offsetof(kpnp_client_event, u.cls.kind) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.cls.kind), "kpnp_client_event: u.cls.field_count follows u.cls.kind");
_Static_assert(offsetof(kpnp_client_event, u.cls.id) == offsetof(kpnp_client_event, u.cls.field_count) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.cls.field_count), "kpnp_client_event: u.cls.id follows u.cls.field_count");
_Static_assert(offsetof(kpnp_client_event, u.cls.bound) == offsetof(kpnp_client_event, u.cls.id) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.cls.id), "kpnp_client_event: u.cls.bound follows u.cls.id");
_Static_assert(offsetof(kpnp_client_event, u.cls.name) == offsetof(kpnp_client_event, u.cls.bound) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.cls.bound), "kpnp_client_event: u.cls.name follows u.cls.bound");
_Static_assert(offsetof(kpnp_client_event, u.table.length) == offsetof(kpnp_client_event, u.table.entries) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.table.entries), "kpnp_client_event: u.table.length follows u.table.entries");
_Static_assert(offsetof(kpnp_client_event, u.table.id) == offsetof(kpnp_client_event, u.table.length) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.table.length), "kpnp_client_event: u.table.id follows u.table.length");
_Static_assert(offsetof(kpnp_client_event, u.table.name) == offsetof(kpnp_client_event, u.table.id) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.table.id), "kpnp_client_event: u.table.name follows u.table.id");
_Static_assert(offsetof(kpnp_client_event, u.table_set.index) == offsetof(kpnp_client_event, u.table_set.table) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.table_set.table), "kpnp_client_event: u.table_set.index follows u.table_set.table");
_Static_assert(offsetof(kpnp_client_event, u.table_set.value) == offsetof(kpnp_client_event, u.table_set.index) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.table_set.index), "kpnp_client_event: u.table_set.value follows u.table_set.index");
_Static_assert(offsetof(kpnp_client_event, u.baseline.cls) == offsetof(kpnp_client_event, u.baseline.entity) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.baseline.entity), "kpnp_client_event: u.baseline.cls follows u.baseline.entity");
_Static_assert(offsetof(kpnp_client_event, u.file_want.file_size) == offsetof(kpnp_client_event, u.file_want.serial) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.file_want.serial), "kpnp_client_event: u.file_want.file_size follows u.file_want.serial");
_Static_assert(offsetof(kpnp_client_event, u.file_want.flags) == offsetof(kpnp_client_event, u.file_want.file_size) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.file_want.file_size), "kpnp_client_event: u.file_want.flags follows u.file_want.file_size");
_Static_assert(offsetof(kpnp_client_event, u.file_want.entry) == offsetof(kpnp_client_event, u.file_want.flags) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.file_want.flags), "kpnp_client_event: u.file_want.entry follows u.file_want.flags");
_Static_assert(offsetof(kpnp_client_event, u.file_want.hash) == offsetof(kpnp_client_event, u.file_want.entry) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.file_want.entry), "kpnp_client_event: u.file_want.hash follows u.file_want.entry");
_Static_assert(offsetof(kpnp_client_event, u.file_want.path) == offsetof(kpnp_client_event, u.file_want.hash) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.file_want.hash), "kpnp_client_event: u.file_want.path follows u.file_want.hash");
_Static_assert(offsetof(kpnp_client_event, u.file_http.file_size) == offsetof(kpnp_client_event, u.file_http.serial) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.file_http.serial), "kpnp_client_event: u.file_http.file_size follows u.file_http.serial");
_Static_assert(offsetof(kpnp_client_event, u.file_http.base_url) == offsetof(kpnp_client_event, u.file_http.file_size) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.file_http.file_size), "kpnp_client_event: u.file_http.base_url follows u.file_http.file_size");
_Static_assert(offsetof(kpnp_client_event, u.file_http.entry) == offsetof(kpnp_client_event, u.file_http.base_url) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.file_http.base_url), "kpnp_client_event: u.file_http.entry follows u.file_http.base_url");
_Static_assert(offsetof(kpnp_client_event, u.file_http.hash) == offsetof(kpnp_client_event, u.file_http.entry) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.file_http.entry), "kpnp_client_event: u.file_http.hash follows u.file_http.entry");
_Static_assert(offsetof(kpnp_client_event, u.file_data.offset) == offsetof(kpnp_client_event, u.file_data.serial) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.file_data.serial), "kpnp_client_event: u.file_data.offset follows u.file_data.serial");
_Static_assert(offsetof(kpnp_client_event, u.file_data.data) == offsetof(kpnp_client_event, u.file_data.offset) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.file_data.offset), "kpnp_client_event: u.file_data.data follows u.file_data.offset");
_Static_assert(offsetof(kpnp_client_event, u.file_data.entry) == offsetof(kpnp_client_event, u.file_data.data) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.file_data.data), "kpnp_client_event: u.file_data.entry follows u.file_data.data");
_Static_assert(offsetof(kpnp_client_event, u.file_done.entry) == offsetof(kpnp_client_event, u.file_done.serial) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.file_done.serial), "kpnp_client_event: u.file_done.entry follows u.file_done.serial");
_Static_assert(offsetof(kpnp_client_event, u.file_failed.why) == offsetof(kpnp_client_event, u.file_failed.serial) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.file_failed.serial), "kpnp_client_event: u.file_failed.why follows u.file_failed.serial");
_Static_assert(offsetof(kpnp_client_event, u.file_failed.entry) == offsetof(kpnp_client_event, u.file_failed.why) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.file_failed.why), "kpnp_client_event: u.file_failed.entry follows u.file_failed.why");
_Static_assert(offsetof(kpnp_client_event, u.snapshot.tick) == offsetof(kpnp_client_event, u.snapshot.number) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.snapshot.number), "kpnp_client_event: u.snapshot.tick follows u.snapshot.number");
_Static_assert(offsetof(kpnp_client_event, u.snapshot.input_applied) == offsetof(kpnp_client_event, u.snapshot.tick) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.snapshot.tick), "kpnp_client_event: u.snapshot.input_applied follows u.snapshot.tick");
_Static_assert(offsetof(kpnp_client_event, u.snapshot.vis) == offsetof(kpnp_client_event, u.snapshot.input_applied) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.snapshot.input_applied), "kpnp_client_event: u.snapshot.vis follows u.snapshot.input_applied");
_Static_assert(offsetof(kpnp_client_event, u.snapshot.player_class) == offsetof(kpnp_client_event, u.snapshot.vis) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.snapshot.vis), "kpnp_client_event: u.snapshot.player_class follows u.snapshot.vis");
_Static_assert(offsetof(kpnp_client_event, u.event.predicted) == offsetof(kpnp_client_event, u.event.tick) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.event.tick), "kpnp_client_event: u.event.predicted follows u.event.tick");
_Static_assert(offsetof(kpnp_client_event, u.event.row) == offsetof(kpnp_client_event, u.event.predicted) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.event.predicted), "kpnp_client_event: u.event.row follows u.event.predicted");
_Static_assert(offsetof(kpnp_client_event, u.event.cls) == offsetof(kpnp_client_event, u.event.row) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.event.row), "kpnp_client_event: u.event.cls follows u.event.row");
_Static_assert(offsetof(kpnp_client_event, u.game_bytes.kind) == offsetof(kpnp_client_event, u.game_bytes.unit) + KPNP_LAYOUT_SIZE(kpnp_client_event, u.game_bytes.unit), "kpnp_client_event: u.game_bytes.kind follows u.game_bytes.unit");
/* kpnp_allocator (include/kpnp/ports.h) */
_Static_assert(offsetof(kpnp_allocator, size) == 0u, "kpnp_allocator: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_allocator, size) == 4u, "kpnp_allocator: size is 32 bits");
_Static_assert(offsetof(kpnp_allocator, pad) == offsetof(kpnp_allocator, size) + KPNP_LAYOUT_SIZE(kpnp_allocator, size), "kpnp_allocator: pad follows size");
_Static_assert(offsetof(kpnp_allocator, ctx) == offsetof(kpnp_allocator, pad) + KPNP_LAYOUT_SIZE(kpnp_allocator, pad), "kpnp_allocator: ctx follows pad");
_Static_assert(offsetof(kpnp_allocator, allocate) == offsetof(kpnp_allocator, ctx) + KPNP_LAYOUT_SIZE(kpnp_allocator, ctx), "kpnp_allocator: allocate follows ctx");
_Static_assert(offsetof(kpnp_allocator, release) == offsetof(kpnp_allocator, allocate) + KPNP_LAYOUT_SIZE(kpnp_allocator, allocate), "kpnp_allocator: release follows allocate");
/* kpnp_random (include/kpnp/ports.h) */
_Static_assert(offsetof(kpnp_random, size) == 0u, "kpnp_random: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_random, size) == 4u, "kpnp_random: size is 32 bits");
_Static_assert(offsetof(kpnp_random, pad) == offsetof(kpnp_random, size) + KPNP_LAYOUT_SIZE(kpnp_random, size), "kpnp_random: pad follows size");
_Static_assert(offsetof(kpnp_random, ctx) == offsetof(kpnp_random, pad) + KPNP_LAYOUT_SIZE(kpnp_random, pad), "kpnp_random: ctx follows pad");
_Static_assert(offsetof(kpnp_random, fill) == offsetof(kpnp_random, ctx) + KPNP_LAYOUT_SIZE(kpnp_random, ctx), "kpnp_random: fill follows ctx");
/* kpnp_reg_msg (include/kpnp/registry.h) */
_Static_assert(offsetof(kpnp_reg_msg, size) == 0u, "kpnp_reg_msg: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_reg_msg, size) == 4u, "kpnp_reg_msg: size is 32 bits");
_Static_assert(offsetof(kpnp_reg_msg, from) == offsetof(kpnp_reg_msg, size) + KPNP_LAYOUT_SIZE(kpnp_reg_msg, size), "kpnp_reg_msg: from follows size");
_Static_assert(offsetof(kpnp_reg_msg, type) == offsetof(kpnp_reg_msg, from) + KPNP_LAYOUT_SIZE(kpnp_reg_msg, from), "kpnp_reg_msg: type follows from");
_Static_assert(offsetof(kpnp_reg_msg, name) == offsetof(kpnp_reg_msg, type) + KPNP_LAYOUT_SIZE(kpnp_reg_msg, type), "kpnp_reg_msg: name follows type");
_Static_assert(offsetof(kpnp_reg_msg, section) == offsetof(kpnp_reg_msg, name) + KPNP_LAYOUT_SIZE(kpnp_reg_msg, name), "kpnp_reg_msg: section follows name");
_Static_assert(offsetof(kpnp_reg_msg, places) == offsetof(kpnp_reg_msg, section) + KPNP_LAYOUT_SIZE(kpnp_reg_msg, section), "kpnp_reg_msg: places follows section");
_Static_assert(offsetof(kpnp_reg_msg, body) == offsetof(kpnp_reg_msg, places) + KPNP_LAYOUT_SIZE(kpnp_reg_msg, places), "kpnp_reg_msg: body follows places");
_Static_assert(offsetof(kpnp_reg_msg, level_prefixed) == offsetof(kpnp_reg_msg, body) + KPNP_LAYOUT_SIZE(kpnp_reg_msg, body), "kpnp_reg_msg: level_prefixed follows body");
/* kpnp_reg_param (include/kpnp/registry.h) */
_Static_assert(offsetof(kpnp_reg_param, size) == 0u, "kpnp_reg_param: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_reg_param, size) == 4u, "kpnp_reg_param: size is 32 bits");
_Static_assert(offsetof(kpnp_reg_param, from) == offsetof(kpnp_reg_param, size) + KPNP_LAYOUT_SIZE(kpnp_reg_param, size), "kpnp_reg_param: from follows size");
_Static_assert(offsetof(kpnp_reg_param, id) == offsetof(kpnp_reg_param, from) + KPNP_LAYOUT_SIZE(kpnp_reg_param, from), "kpnp_reg_param: id follows from");
_Static_assert(offsetof(kpnp_reg_param, def) == offsetof(kpnp_reg_param, id) + KPNP_LAYOUT_SIZE(kpnp_reg_param, id), "kpnp_reg_param: def follows id");
_Static_assert(offsetof(kpnp_reg_param, min) == offsetof(kpnp_reg_param, def) + KPNP_LAYOUT_SIZE(kpnp_reg_param, def), "kpnp_reg_param: min follows def");
_Static_assert(offsetof(kpnp_reg_param, max) == offsetof(kpnp_reg_param, min) + KPNP_LAYOUT_SIZE(kpnp_reg_param, min), "kpnp_reg_param: max follows min");
_Static_assert(offsetof(kpnp_reg_param, read_floor) == offsetof(kpnp_reg_param, max) + KPNP_LAYOUT_SIZE(kpnp_reg_param, max), "kpnp_reg_param: read_floor follows max");
_Static_assert(offsetof(kpnp_reg_param, name) == offsetof(kpnp_reg_param, read_floor) + KPNP_LAYOUT_SIZE(kpnp_reg_param, read_floor), "kpnp_reg_param: name follows read_floor");
_Static_assert(offsetof(kpnp_reg_param, value_kind) == offsetof(kpnp_reg_param, name) + KPNP_LAYOUT_SIZE(kpnp_reg_param, name), "kpnp_reg_param: value_kind follows name");
_Static_assert(offsetof(kpnp_reg_param, param_from) == offsetof(kpnp_reg_param, value_kind) + KPNP_LAYOUT_SIZE(kpnp_reg_param, value_kind), "kpnp_reg_param: param_from follows value_kind");
_Static_assert(offsetof(kpnp_reg_param, max_bytes) == offsetof(kpnp_reg_param, param_from) + KPNP_LAYOUT_SIZE(kpnp_reg_param, param_from), "kpnp_reg_param: max_bytes follows param_from");
_Static_assert(offsetof(kpnp_reg_param, has_def) == offsetof(kpnp_reg_param, max_bytes) + KPNP_LAYOUT_SIZE(kpnp_reg_param, max_bytes), "kpnp_reg_param: has_def follows max_bytes");
_Static_assert(offsetof(kpnp_reg_param, has_min) == offsetof(kpnp_reg_param, has_def) + KPNP_LAYOUT_SIZE(kpnp_reg_param, has_def), "kpnp_reg_param: has_min follows has_def");
_Static_assert(offsetof(kpnp_reg_param, has_max) == offsetof(kpnp_reg_param, has_min) + KPNP_LAYOUT_SIZE(kpnp_reg_param, has_min), "kpnp_reg_param: has_max follows has_min");
_Static_assert(offsetof(kpnp_reg_param, has_read_floor) == offsetof(kpnp_reg_param, has_max) + KPNP_LAYOUT_SIZE(kpnp_reg_param, has_max), "kpnp_reg_param: has_read_floor follows has_max");
_Static_assert(offsetof(kpnp_reg_param, has_max_bytes) == offsetof(kpnp_reg_param, has_read_floor) + KPNP_LAYOUT_SIZE(kpnp_reg_param, has_read_floor), "kpnp_reg_param: has_max_bytes follows has_read_floor");
_Static_assert(offsetof(kpnp_reg_param, repeatable) == offsetof(kpnp_reg_param, has_max_bytes) + KPNP_LAYOUT_SIZE(kpnp_reg_param, has_max_bytes), "kpnp_reg_param: repeatable follows has_max_bytes");
/* kpnp_reg_value (include/kpnp/registry.h) */
_Static_assert(offsetof(kpnp_reg_value, size) == 0u, "kpnp_reg_value: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_reg_value, size) == 4u, "kpnp_reg_value: size is 32 bits");
_Static_assert(offsetof(kpnp_reg_value, pad) == offsetof(kpnp_reg_value, size) + KPNP_LAYOUT_SIZE(kpnp_reg_value, size), "kpnp_reg_value: pad follows size");
_Static_assert(offsetof(kpnp_reg_value, value) == offsetof(kpnp_reg_value, pad) + KPNP_LAYOUT_SIZE(kpnp_reg_value, pad), "kpnp_reg_value: value follows pad");
_Static_assert(offsetof(kpnp_reg_value, name) == offsetof(kpnp_reg_value, value) + KPNP_LAYOUT_SIZE(kpnp_reg_value, value), "kpnp_reg_value: name follows value");
/* kpnp_reg_encoding (include/kpnp/registry.h) */
_Static_assert(offsetof(kpnp_reg_encoding, size) == 0u, "kpnp_reg_encoding: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_reg_encoding, size) == 4u, "kpnp_reg_encoding: size is 32 bits");
_Static_assert(offsetof(kpnp_reg_encoding, form) == offsetof(kpnp_reg_encoding, size) + KPNP_LAYOUT_SIZE(kpnp_reg_encoding, size), "kpnp_reg_encoding: form follows size");
_Static_assert(offsetof(kpnp_reg_encoding, enc) == offsetof(kpnp_reg_encoding, form) + KPNP_LAYOUT_SIZE(kpnp_reg_encoding, form), "kpnp_reg_encoding: enc follows form");
_Static_assert(offsetof(kpnp_reg_encoding, param_kind) == offsetof(kpnp_reg_encoding, enc) + KPNP_LAYOUT_SIZE(kpnp_reg_encoding, enc), "kpnp_reg_encoding: param_kind follows enc");
_Static_assert(offsetof(kpnp_reg_encoding, param_min) == offsetof(kpnp_reg_encoding, param_kind) + KPNP_LAYOUT_SIZE(kpnp_reg_encoding, param_kind), "kpnp_reg_encoding: param_min follows param_kind");
_Static_assert(offsetof(kpnp_reg_encoding, param_max) == offsetof(kpnp_reg_encoding, param_min) + KPNP_LAYOUT_SIZE(kpnp_reg_encoding, param_min), "kpnp_reg_encoding: param_max follows param_min");
_Static_assert(offsetof(kpnp_reg_encoding, has_param_range) == offsetof(kpnp_reg_encoding, param_max) + KPNP_LAYOUT_SIZE(kpnp_reg_encoding, param_max), "kpnp_reg_encoding: has_param_range follows param_max");
/* kpnp_reg_name (include/kpnp/registry.h) */
_Static_assert(offsetof(kpnp_reg_name, size) == 0u, "kpnp_reg_name: size is the first member");
_Static_assert(KPNP_LAYOUT_SIZE(kpnp_reg_name, size) == 4u, "kpnp_reg_name: size is 32 bits");
_Static_assert(offsetof(kpnp_reg_name, what) == offsetof(kpnp_reg_name, size) + KPNP_LAYOUT_SIZE(kpnp_reg_name, size), "kpnp_reg_name: what follows size");
_Static_assert(offsetof(kpnp_reg_name, kind) == offsetof(kpnp_reg_name, what) + KPNP_LAYOUT_SIZE(kpnp_reg_name, what), "kpnp_reg_name: kind follows what");
_Static_assert(offsetof(kpnp_reg_name, type) == offsetof(kpnp_reg_name, kind) + KPNP_LAYOUT_SIZE(kpnp_reg_name, kind), "kpnp_reg_name: type follows kind");
_Static_assert(offsetof(kpnp_reg_name, takes) == offsetof(kpnp_reg_name, type) + KPNP_LAYOUT_SIZE(kpnp_reg_name, type), "kpnp_reg_name: takes follows type");
_Static_assert(offsetof(kpnp_reg_name, default_num) == offsetof(kpnp_reg_name, takes) + KPNP_LAYOUT_SIZE(kpnp_reg_name, takes), "kpnp_reg_name: default_num follows takes");
_Static_assert(offsetof(kpnp_reg_name, default_den) == offsetof(kpnp_reg_name, default_num) + KPNP_LAYOUT_SIZE(kpnp_reg_name, default_num), "kpnp_reg_name: default_den follows default_num");
_Static_assert(offsetof(kpnp_reg_name, min) == offsetof(kpnp_reg_name, default_den) + KPNP_LAYOUT_SIZE(kpnp_reg_name, default_den), "kpnp_reg_name: min follows default_den");
_Static_assert(offsetof(kpnp_reg_name, max) == offsetof(kpnp_reg_name, min) + KPNP_LAYOUT_SIZE(kpnp_reg_name, min), "kpnp_reg_name: max follows min");
_Static_assert(offsetof(kpnp_reg_name, is_flags) == offsetof(kpnp_reg_name, max) + KPNP_LAYOUT_SIZE(kpnp_reg_name, max), "kpnp_reg_name: is_flags follows max");
_Static_assert(offsetof(kpnp_reg_name, has_default) == offsetof(kpnp_reg_name, is_flags) + KPNP_LAYOUT_SIZE(kpnp_reg_name, is_flags), "kpnp_reg_name: has_default follows is_flags");
_Static_assert(offsetof(kpnp_reg_name, has_min) == offsetof(kpnp_reg_name, has_default) + KPNP_LAYOUT_SIZE(kpnp_reg_name, has_default), "kpnp_reg_name: has_min follows has_default");
_Static_assert(offsetof(kpnp_reg_name, has_max) == offsetof(kpnp_reg_name, has_min) + KPNP_LAYOUT_SIZE(kpnp_reg_name, has_min), "kpnp_reg_name: has_max follows has_min");
_Static_assert(offsetof(kpnp_reg_name, name) == offsetof(kpnp_reg_name, has_max) + KPNP_LAYOUT_SIZE(kpnp_reg_name, has_max), "kpnp_reg_name: name follows has_max");
_Static_assert(offsetof(kpnp_reg_name, of_class) == offsetof(kpnp_reg_name, name) + KPNP_LAYOUT_SIZE(kpnp_reg_name, name), "kpnp_reg_name: of_class follows name");
_Static_assert(offsetof(kpnp_reg_name, table) == offsetof(kpnp_reg_name, of_class) + KPNP_LAYOUT_SIZE(kpnp_reg_name, of_class), "kpnp_reg_name: table follows of_class");
/* kpnp_span (include/kpnp/types.h) */
_Static_assert(offsetof(kpnp_span, n) == offsetof(kpnp_span, p) + KPNP_LAYOUT_SIZE(kpnp_span, p), "kpnp_span: n follows p");
/* kpnp_mspan (include/kpnp/types.h) */
_Static_assert(offsetof(kpnp_mspan, n) == offsetof(kpnp_mspan, p) + KPNP_LAYOUT_SIZE(kpnp_mspan, p), "kpnp_mspan: n follows p");
/* kpnp_name (include/kpnp/types.h) */
_Static_assert(offsetof(kpnp_name, text) == offsetof(kpnp_name, len) + KPNP_LAYOUT_SIZE(kpnp_name, len), "kpnp_name: text follows len");
/* kpnp_ext_name (include/kpnp/types.h) */
_Static_assert(offsetof(kpnp_ext_name, draft) == offsetof(kpnp_ext_name, len) + KPNP_LAYOUT_SIZE(kpnp_ext_name, len), "kpnp_ext_name: draft follows len");
_Static_assert(offsetof(kpnp_ext_name, prefix_len) == offsetof(kpnp_ext_name, draft) + KPNP_LAYOUT_SIZE(kpnp_ext_name, draft), "kpnp_ext_name: prefix_len follows draft");
_Static_assert(offsetof(kpnp_ext_name, text) == offsetof(kpnp_ext_name, prefix_len) + KPNP_LAYOUT_SIZE(kpnp_ext_name, prefix_len), "kpnp_ext_name: text follows prefix_len");
/* kpnp_gamedir (include/kpnp/types.h) */
_Static_assert(offsetof(kpnp_gamedir, text) == offsetof(kpnp_gamedir, len) + KPNP_LAYOUT_SIZE(kpnp_gamedir, len), "kpnp_gamedir: text follows len");
/* kpnp_manifest_path (include/kpnp/types.h) */
_Static_assert(offsetof(kpnp_manifest_path, text) == offsetof(kpnp_manifest_path, len) + KPNP_LAYOUT_SIZE(kpnp_manifest_path, len), "kpnp_manifest_path: text follows len");
/* kpnp_path (include/kpnp/types.h) */
_Static_assert(offsetof(kpnp_path, text) == offsetof(kpnp_path, len) + KPNP_LAYOUT_SIZE(kpnp_path, len), "kpnp_path: text follows len");
/* NOLINTEND(bugprone-sizeof-expression) */

#endif /* KPNP_TEST_LAYOUT_ASSERTS_H */
