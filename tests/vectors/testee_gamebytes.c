/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The area gamebytes: vectors of kind unit (9.2, 9.3): the server's test of the first byte of one send call of the
   game. */

#include "testee.h"

typedef kpnp_result (*unit_test_fn)(kpnp_span unit, uint32_t *verdict);

static const char *verdict_name(uint32_t verdict)
{
	switch (verdict) {
	case KPNP_UNIT_SEND:
		return "send";
	case KPNP_UNIT_CLOSE_FINISHED:
		return "close-0";
	case KPNP_UNIT_CLOSE_RESTART:
		return "close-6";
	default:
		return "never";
	}
}

static int decode_with(unit_test_fn test, const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_span in;
	uint32_t verdict = 0;
	kpnp_result res;
	int st = tv_need_bytes(r, &in, outcome);

	if (st != TV_OK) {
		return st;
	}
	res = test(in, &verdict);
	if (res != KPNP_OK) {
		return tv_status(res, KPNP_AT_BODY, outcome);
	}
	tv_put_hex(o, "unit", in);
	tv_put_sym(o, "verdict", verdict_name(verdict));
	return TV_OK;
}

static int decode_legacy(const tv_req *r, tv_out *o, const char **outcome)
{
	return decode_with(kpnp_legacy_unit_test, r, o, outcome);
}

static int decode_gamedata(const tv_req *r, tv_out *o, const char **outcome)
{
	return decode_with(kpnp_gamedata_unit_test, r, o, outcome);
}

const tv_route tv_gamebytes_routes[] = {
	{"unit", "legacy", decode_legacy, tv_encode_nothing},
	{"unit", "gamedata", decode_gamedata, tv_encode_nothing},
	{NULL, NULL, NULL, NULL},
};
