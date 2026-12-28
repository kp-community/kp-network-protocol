/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The steps of a scenario in the endpoint simulator (esim_world.h): the engines' calls at the times the "at" lines
   give, and the datagrams a step forges. */

#include <inttypes.h>
#include <string.h>

#include "esim_repl.h"
#include "esim_world.h"

#define FORGE_SEQ 0x1234u

static void step_connect(esim_world *w, esim_peer *p)
{
	if (p->cfg->kind == ESIM_PEER_P32) {
		esim_p32_connect(w, p);
		return;
	}
	if (p->crashed || p->over) {
		return;
	}
	esim_client_request(w, p);
	p->asked = true;
	p->retry_at = p->cfg->retry != 0u ? w->now + p->cfg->retry : UINT64_MAX;
	esim_send(w, p, 0u, p->req, p->req_n);
}

static void step_forge(esim_world *w, esim_peer *p, const esim_step *s)
{
	static const kpnp_result WANT[] = {KPNP_DISCARDED, KPNP_NOT_MINE};
	uint32_t cid = s->has_cid != 0u ? s->cid : p->cid.v;
	uint8_t b[9];
	kpnp_addr from = esim_addr(s->host != 0u ? s->host : p->cfg->host, s->port != 0u ? s->port : p->addr.port);
	kpnp_result r;

	b[0] = 0x40u;
	b[1] = (uint8_t)cid;
	b[2] = (uint8_t)(cid >> 8);
	b[3] = (uint8_t)(cid >> 16);
	b[4] = (uint8_t)(cid >> 24);
	b[5] = (uint8_t)(FORGE_SEQ & 0xFFu);
	b[6] = (uint8_t)(FORGE_SEQ >> 8);
	b[7] = 0u; /* a PAD message: type 0, length 0 */
	b[8] = 0u;
	r = kpnp_server_datagram(w->s, &from, kpnp_span_of(b, sizeof b), kpnp_time_of(w->now));
	esim_line(w, "forge %s cid=%08" PRIx32 " host %u port %u r=%d", p->cfg->name, cid, (unsigned)from.ip[3],
		(unsigned)from.port, (int)r);
	if (r != WANT[s->want]) {
		esim_breach(w, "forge %s: kpnp_server_datagram gave %d, the rule wants %d", p->cfg->name, (int)r,
			(int)WANT[s->want]);
	}
	if (r == KPNP_NOT_MINE) {
		esim_engine_p32(w, p, &from, b, sizeof b);
	}
}

static void step_newlevel(esim_world *w)
{
	kpnp_result r = esim_begin_level(w);
	uint32_t i;

	esim_line(w, "s newlevel r=%d", (int)r);
	for (i = 0u; r == KPNP_OK && i < w->sc->npeers; i++) {
		if (w->peer[i].srv_live && w->peer[i].srv_connected) {
			esim_server_level(w, &w->peer[i]);
		}
	}
}

static kpnp_result step_param(esim_world *w, esim_peer *p, const esim_step *s)
{
	kpnp_param_change pc;
	kpnp_result r;

	memset(&pc, 0, sizeof pc);
	pc.size = (uint32_t)sizeof pc;
	pc.has_rate = 1u;
	pc.rate = kpnp_rate_of(s->arg);
	if (s->kind == ESIM_ST_PARAM) {
		r = kpnp_client_param(p->c, &pc);
		p->sent.param += r == KPNP_OK ? 1u : 0u;
	} else {
		r = kpnp_server_param(w->s, p->cid, &pc);
		p->sent.sparam += r == KPNP_OK ? 1u : 0u;
	}
	return r;
}

static kpnp_result step_client_call(esim_world *w, esim_peer *p, const esim_step *s)
{
	kpnp_result r = KPNP_E_STATE;

	if (p->c == NULL) {
		return KPNP_E_CLOSED;
	}
	if (s->kind == ESIM_ST_CONSOLE) {
		r = kpnp_client_console(p->c, s->text);
		p->sent.console += r == KPNP_OK ? 1u : 0u;
	} else if (s->kind == ESIM_ST_USERINFO) {
		r = kpnp_client_userinfo(p->c, s->text);
		p->sent.userinfo += r == KPNP_OK ? 1u : 0u;
	} else if (s->kind == ESIM_ST_CLOSE) {
		uint64_t reason = s->ext_rel != 0u ? p->res.c_ext_base + s->arg : s->arg;

		r = kpnp_client_close(p->c, kpnp_close_reason_of(reason), "bye");
		if (r == KPNP_OK && w->now < p->ended_at) {
			p->ended_at = w->now;
		}
		return r;
	}
	return r;
}

static kpnp_result step_server_call(esim_world *w, esim_peer *p, const esim_step *s)
{
	kpnp_result r;

	if (s->kind == ESIM_ST_SCLOSE) {
		r = kpnp_server_close(w->s, p->cid, kpnp_close_reason_of(s->arg), "bye");
		esim_wake_check(w);
		if (r == KPNP_OK && w->now < p->ended_at) {
			p->ended_at = w->now;
		}
		return r;
	}
	r = kpnp_server_cancel(w->s, p->cid);
	esim_wake_check(w);
	if (r == KPNP_OK) {
		p->srv_live = false;
		p->srv_end_at = w->now;
		esim_note_ended_cid(w, p->cid);
	}
	return r;
}

void esim_run_step(esim_world *w, const esim_step *s)
{
	esim_peer *p = &w->peer[s->peer];
	kpnp_result r = KPNP_OK;
	bool sent = true;

	switch (s->kind) {
	case ESIM_ST_CONNECT:
		step_connect(w, p);
		return;
	case ESIM_ST_NEWLEVEL:
		step_newlevel(w);
		return;
	case ESIM_ST_FORGE:
		step_forge(w, p, s);
		return;
	case ESIM_ST_LINK:
	case ESIM_ST_LATECLASS:
	case ESIM_ST_LATETABLE:
		esim_repl_step(w, s);
		return;
	case ESIM_ST_MOVE:
		p->addr.port = (uint16_t)s->arg;
		esim_line(w, "%s moves to port %" PRIu64, p->cfg->name, s->arg);
		return;
	case ESIM_ST_CRASH:
		kpnp_client_destroy(p->c);
		p->c = NULL;
		p->crashed = p->over = true;
		p->live = false;
		esim_line(w, "%s crashes", p->cfg->name);
		return;
	case ESIM_ST_PARAM:
	case ESIM_ST_SPARAM:
		r = step_param(w, p, s);
		break;
	case ESIM_ST_SCLOSE:
	case ESIM_ST_CANCEL:
		r = step_server_call(w, p, s);
		sent = false;
		break;
	default:
		r = step_client_call(w, p, s);
		sent = s->kind != ESIM_ST_CLOSE; /* a close sends no message the events oracle counts */
		break;
	}
	if (sent && r == KPNP_OK) {
		p->sent.last = w->now;
	}
	esim_line(w, "step %u %s r=%d", (unsigned)s->kind, p->cfg->name, (int)r);
}

