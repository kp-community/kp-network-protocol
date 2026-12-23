/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The lab mode's timing, latency and link figures and its results file (esim_lab.h). The hooks measure nothing
   here: a run in lab mode plays the scenario and writes no file. The three forwards to esim_lab_wire.c that
   esim_lab.h states are made here. */

#include <stdlib.h>
#include <string.h>

#include "esim_lab.h"

struct esim_lab {
	esim_lab_cfg cfg;
};

bool esim_lab_create(esim_world *w, const esim_lab_cfg *cfg)
{
	struct esim_lab *l;

	if (w == NULL || cfg == NULL) {
		return false;
	}
	l = calloc(1u, sizeof *l);
	if (l == NULL) {
		return false;
	}
	l->cfg = *cfg;
	w->lab = l;
	if (!esim_lab_wire_create(w, cfg)) {
		esim_lab_destroy(w);
		return false;
	}
	return true;
}

void esim_lab_destroy(esim_world *w)
{
	if (w == NULL) {
		return;
	}
	esim_lab_wire_destroy(w);
	free(w->lab);
	w->lab = NULL;
}

void esim_lab_end(esim_world *w, esim_phase ph, uint32_t peer, uint64_t begun_ns)
{
	(void)w;
	(void)ph;
	(void)peer;
	(void)begun_ns;
}

void esim_lab_tick(esim_world *w, uint64_t tick, uint64_t wall_begun_ns, uint64_t thread_begun_ns)
{
	(void)w;
	(void)tick;
	(void)wall_begun_ns;
	(void)thread_begun_ns;
}

void esim_lab_frame(esim_world *w, uint32_t peer)
{
	(void)w;
	(void)peer;
}

void esim_lab_level(esim_world *w, uint32_t peer)
{
	esim_lab_wire_window(w, peer, ESIM_WIN_LEVEL);
}

void esim_lab_made(esim_world *w, uint32_t peer, uint64_t tick)
{
	(void)w;
	(void)peer;
	(void)tick;
}

void esim_lab_command(esim_world *w, uint32_t peer, uint64_t num)
{
	(void)w;
	(void)peer;
	(void)num;
}

void esim_lab_server_event(esim_world *w, uint32_t peer, const kpnp_server_event *ev)
{
	(void)w;
	(void)peer;
	(void)ev;
}

void esim_lab_client_event(esim_world *w, uint32_t peer, const kpnp_client_event *ev)
{
	esim_lab_wire_client_event(w, peer, ev);
}

bool esim_lab_finish(esim_world *w)
{
	esim_lab_wire_window(w, ESIM_LAB_SERVER, ESIM_WIN_END);
	return true;
}
