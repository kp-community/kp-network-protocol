/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The demo player (kpnp/kpnp.h). Until the stage that builds it, every function checks its arguments, size
   members and pads and then returns KPNP_E_NOT_IMPLEMENTED, and the player has no client to give. */

#include "endpoint/kpnp_endargs.h"
#include "kpnp/kpnp.h"

/* 13: a player has an allocator and no random port, and states what it can hold as a client does. */
static kpnp_result check_config(const kpnp_demo_player_config *cfg)
{
	kpnp_result r = kpnp_check_size(cfg->size, sizeof *cfg, sizeof *cfg);

	if (r == KPNP_OK) {
		r = kpnp_args_limits(cfg->limits, KPNP_ARGS_PLAYER);
	}
	if (r == KPNP_OK) {
		r = kpnp_args_ports(cfg->alloc, NULL, false);
	}
	if (r == KPNP_OK) {
		r = kpnp_args_arena(cfg->limits, cfg->level_arena_budget);
	}
	if (r == KPNP_OK && !kpnp_arg_pad_zero(&cfg->pad, sizeof cfg->pad)) {
		r = KPNP_E_INVALID;
	}
	return r;
}

/* 13 */
kpnp_result kpnp_demo_player_create(const kpnp_demo_player_config *cfg, kpnp_demo_player **out)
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
void kpnp_demo_player_destroy(kpnp_demo_player *p)
{
	(void)p;
}

/* 7.2, 8.2 */
kpnp_result kpnp_demo_player_bind(kpnp_demo_player *p, const kpnp_class_bind *b, size_t n)
{
	if (p == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(kpnp_args_class_binds(b, n));
}

/* 13 */
kpnp_result kpnp_demo_player_feed(kpnp_demo_player *p, kpnp_span bytes, size_t *taken)
{
	if (taken == NULL) {
		return KPNP_E_INVALID;
	}
	*taken = 0u;
	if (p == NULL || !kpnp_span_valid(bytes)) {
		return KPNP_E_INVALID;
	}
	return KPNP_E_NOT_IMPLEMENTED;
}

/* 13 */
kpnp_result kpnp_demo_player_finish(kpnp_demo_player *p)
{
	return p == NULL ? KPNP_E_INVALID : KPNP_E_NOT_IMPLEMENTED;
}

/* 13: the events carry the time of their record. */
kpnp_result kpnp_demo_player_next_event(kpnp_demo_player *p, kpnp_client_event *ev)
{
	if (p == NULL || ev == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(kpnp_check_size(ev->size, sizeof *ev, sizeof *ev));
}

/* 13: the client inside the player. Until the stage that builds the player there is none. */
const kpnp_client *kpnp_demo_player_client(const kpnp_demo_player *p)
{
	(void)p;
	return NULL;
}
