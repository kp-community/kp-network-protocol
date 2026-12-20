/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The area stuffed: vectors of kind stuffed (9.4, 16): the text of one message 13 and the commands it holds. */

#include "testee.h"

static const char *action_name(uint32_t action)
{
	switch (action) {
	case KPNP_STUFF_PLAY:
		return "play";
	case KPNP_STUFF_CMD:
		return "cmd";
	case KPNP_STUFF_DISCONNECT:
		return "disconnect";
	default:
		return "discarded";
	}
}

/* The sound names a "play" command plays: each word of its argument with ".wav" added when it holds no ".". A word
   that fails the checks of 12.5 is not played and the others still are (16): the library's KPNP_E_MALFORMED for one
   word leaves that word out. */
static kpnp_result put_sounds(tv_out *o, unsigned i, kpnp_span arg)
{
	kpnp_split_iter it;
	kpnp_span word;
	kpnp_result res;
	unsigned j = 0;

	TV_INIT(&it);
	res = kpnp_split_begin(&it, arg);
	while (res == KPNP_OK && (res = kpnp_split_next(&it, &word)) == KPNP_OK) {
		kpnp_path sound;

		memset(&sound, 0, sizeof sound);
		res = kpnp_stuffed_sound(word, &sound);
		if (res == KPNP_OK) {
			tv_put_strf(o, kpnp_path_span(&sound), "commands/%u/sounds/%u", i, j++);
		} else if (res == KPNP_E_MALFORMED) {
			res = KPNP_OK;
		}
	}
	return res == KPNP_EMPTY ? KPNP_OK : res;
}

static kpnp_result put_command(tv_out *o, unsigned i, const kpnp_stuffed_cmd *cmd)
{
	tv_put_symf(o, action_name(cmd->action), "commands/%u/action", i);
	tv_put_strf(o, cmd->command, "commands/%u/command", i);
	if (cmd->arg.n == 0 || cmd->action == KPNP_STUFF_DISCARDED) {
		tv_put_nonef(o, "commands/%u/arg", i);
	} else {
		tv_put_strf(o, cmd->arg, "commands/%u/arg", i);
	}
	return cmd->action == KPNP_STUFF_PLAY ? put_sounds(o, i, cmd->arg) : KPNP_OK;
}

static int decode_stuffed(const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_span in;
	kpnp_stuffed_iter it;
	kpnp_stuffed_cmd cmd;
	kpnp_result res;
	unsigned i = 0;
	int st = tv_need_bytes(r, &in, outcome);

	if (st != TV_OK) {
		return st;
	}
	TV_INIT(&it);
	res = kpnp_stuffed_begin(&it, in);
	while (res == KPNP_OK) {
		TV_INIT(&cmd);
		res = kpnp_stuffed_next(&it, &cmd);
		if (res == KPNP_OK) {
			res = put_command(o, i++, &cmd);
		}
	}
	return tv_status(res == KPNP_EMPTY ? KPNP_OK : res, KPNP_AT_BODY, outcome);
}

const tv_route tv_stuffed_routes[] = {
	{"stuffed", NULL, decode_stuffed, tv_encode_nothing},
	{NULL, NULL, NULL, NULL},
};
