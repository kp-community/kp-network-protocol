/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The scenario lines of the synthetic world (esim_scenario.h): "world:", "clients", "bound:" and the words of the
   "link" step. */

#include <stdio.h>
#include <string.h>

#include "esim_scenario.h"
#include "sim_text.h"

#define REPL_EDICTS_MAX 1024u /* the classic world's entity numbers */
#define REPL_EDICTS_DEFAULT 1024u
#define REPL_EVENTS_DEFAULT 4u
#define REPL_SETTLE_DEFAULT UINT64_C(1000000)
#define PREFIX_MAX 20u

static int bad(char *err, size_t errsize, const char *what, const char *word)
{
	snprintf(err, errsize, "%s: %s", what, word != NULL ? word : "");
	return 0;
}

static int num(const char *w, int time_units, uint64_t *out, char *err, size_t errsize)
{
	return sim_parse_number(w, time_units, out) ? 1 : bad(err, errsize, "not a number", w);
}

static int num32(const char *w, uint32_t *out, char *err, size_t errsize)
{
	uint64_t v = 0u;

	if (!num(w, 0, &v, err, errsize)) {
		return 0;
	}
	if (v > UINT32_MAX) {
		return bad(err, errsize, "too large", w);
	}
	*out = (uint32_t)v;
	return 1;
}

/* One key of the world line. */
static int world_key(esim_world_cfg *wc, const char *k, const char *v, char *err, size_t errsize)
{
	static const char *const NAMES[] = {"present", "visible", "edicts", "baselines", "events", "read", "dump"};
	uint32_t *const counts[] = {&wc->present, &wc->visible, &wc->edicts, &wc->baselines, &wc->events, &wc->read,
		&wc->dump};
	size_t i;

	for (i = 0u; i < sizeof NAMES / sizeof NAMES[0]; i++) {
		if (strcmp(NAMES[i], k) == 0) {
			return num32(v, counts[i], err, errsize);
		}
	}
	if (strcmp(k, "seed") == 0 || strcmp(k, "store") == 0) {
		return num(v, 0, k[1] == 'e' ? &wc->seed : &wc->store, err, errsize);
	}
	if (strcmp(k, "next_tick") == 0 || strcmp(k, "settle") == 0) {
		return num(v, 1, k[0] == 'n' ? &wc->next_tick : &wc->settle, err, errsize);
	}
	return bad(err, errsize, "unknown world key", k);
}

/* world: classic <key> <value> ... */
static int parse_world(esim_scenario *sc, char **w, int n, char *err, size_t errsize)
{
	esim_world_cfg *wc = &sc->world;
	int i;

	if (n < 2 || strcmp(w[1], "classic") != 0) {
		return bad(err, errsize, "world", "the only world is classic");
	}
	memset(wc, 0, sizeof *wc);
	wc->on = 1u;
	wc->edicts = REPL_EDICTS_DEFAULT;
	wc->events = REPL_EVENTS_DEFAULT;
	wc->settle = REPL_SETTLE_DEFAULT;
	wc->seed = 1u;
	for (i = 2; i + 1 < n; i += 2) {
		if (!world_key(wc, w[i], w[i + 1], err, errsize)) {
			return 0;
		}
	}
	if (i != n) {
		return bad(err, errsize, "a key without a value", w[i]);
	}
	if (wc->edicts < 3u || wc->edicts > REPL_EDICTS_MAX || wc->present == 0u || wc->visible == 0u) {
		return bad(err, errsize, "world", "present and visible above 0, edicts 3 to 1024");
	}
	return 1;
}

/* clients <prefix> <n>: <key> <value> ... */
static int parse_clients(esim_scenario *sc, char **w, int n, char *err, size_t errsize)
{
	char name[ESIM_WORD_BYTES];
	size_t len = n >= 3 ? strlen(w[2]) : 0u;
	uint64_t count = 0u;
	uint32_t host = 0u;
	uint32_t k;
	int i;

	if (len < 2u || w[2][len - 1u] != ':' || strlen(w[1]) > PREFIX_MAX) {
		return bad(err, errsize, "clients <prefix of at most 20 bytes> <n>:", "");
	}
	w[2][len - 1u] = '\0';
	if (!num(w[2], 0, &count, err, errsize)) {
		return 0;
	}
	if (count == 0u || count > ESIM_MAX_PEERS - sc->npeers) {
		return bad(err, errsize, "clients", "1 to the peers left");
	}
	for (k = 0u; k < (uint32_t)count; k++) {
		esim_peer_cfg *p;

		snprintf(name, sizeof name, "%.20s%u", w[1], (unsigned)k);
		p = esim_peer_add(sc, name, err, errsize);
		if (p == NULL) {
			return 0;
		}
		for (i = 3; i + 1 < n; i += 2) {
			if (!esim_peer_key(p, w[i], w[i + 1], err, errsize)) {
				return 0;
			}
		}
		if (i != n) {
			return bad(err, errsize, "a key without a value", w[i]);
		}
		host = k == 0u ? p->host : host;
		p->host = host + k;
		p->qport = 1000u + p->host;
	}
	return host + (uint32_t)count - 1u <= 254u ? 1 : bad(err, errsize, "clients", "hosts past 254");
}

int esim_scenario_repl_line(esim_scenario *sc, const esim_words *lw)
{
	char **w = lw->w;

	if (strcmp(w[0], "world:") == 0) {
		return parse_world(sc, w, lw->n, lw->err, lw->errsize);
	}
	if (strcmp(w[0], "clients") == 0) {
		return parse_clients(sc, w, lw->n, lw->err, lw->errsize);
	}
	if (strcmp(w[0], "bound:") == 0) {
		return lw->n == 2 ? num32(w[1], &sc->world.bound, lw->err, lw->errsize)
			: bad(lw->err, lw->errsize, "bound: <n>", "");
	}
	return -1;
}

int esim_scenario_repl_link(const esim_scenario *sc, esim_step *s, const esim_words *lw)
{
	char **w = lw->w;
	int n = lw->n;
	char *err = lw->err;
	size_t errsize = lw->errsize;
	uint32_t i;

	if (n != 7 || strcmp(w[5], "loss") != 0) {
		return bad(err, errsize, "link", "<name>|all c>s|s>c loss <n>");
	}
	s->all = strcmp(w[3], "all") == 0 ? 1u : 0u;
	i = 0u;
	while (s->all == 0u && i < sc->npeers && strcmp(sc->peer[i].name, w[3]) != 0) {
		i++;
	}
	if (s->all == 0u && i == sc->npeers) {
		return bad(err, errsize, "unknown peer", w[3]);
	}
	s->peer = s->all != 0u ? 0u : i;
	if (strcmp(w[4], "c>s") != 0 && strcmp(w[4], "s>c") != 0) {
		return bad(err, errsize, "not a direction", w[4]);
	}
	s->dir = w[4][0] == 'c' ? 0u : 1u;
	if (!num(w[6], 0, &s->arg, err, errsize) || s->arg > 1000u) {
		return bad(err, errsize, "loss per mille", w[6]);
	}
	return 1;
}
