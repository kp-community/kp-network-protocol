/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The lab mode's datagram counts and capture (esim_lab.h). The hooks count nothing here, and the world's wire part
   stays unset. */

#include "esim_lab.h"

bool esim_lab_wire_create(esim_world *w, const esim_lab_cfg *cfg)
{
	(void)w;
	(void)cfg;
	return true;
}

void esim_lab_wire_destroy(esim_world *w)
{
	(void)w;
}

void esim_lab_sent(esim_world *w, uint32_t peer, uint32_t dir, const uint8_t *b, size_t n, const sim_link_out *o)
{
	(void)w;
	(void)peer;
	(void)dir;
	(void)b;
	(void)n;
	(void)o;
}

void esim_lab_arrived(esim_world *w, uint32_t peer, uint32_t dir, const uint8_t *b, size_t n)
{
	(void)w;
	(void)peer;
	(void)dir;
	(void)b;
	(void)n;
}

void esim_lab_wire_window(esim_world *w, uint32_t peer, esim_window which)
{
	(void)w;
	(void)peer;
	(void)which;
}

void esim_lab_wire_client_event(esim_world *w, uint32_t peer, const kpnp_client_event *ev)
{
	(void)w;
	(void)peer;
	(void)ev;
}

void esim_lab_wire_json(const esim_world *w, lab_json *j)
{
	(void)w;
	(void)j;
}

uint64_t esim_lab_wire_transit(const esim_world *w, uint32_t peer, uint32_t dir, uint16_t seq)
{
	(void)w;
	(void)peer;
	(void)dir;
	(void)seq;
	return 0u;
}
