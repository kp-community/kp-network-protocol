/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The scenario reader of the endpoint simulator (esim_scenario.h). */

#include "esim_scenario.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kpnp/kpnp.h"
#include "sim_file.h"

#define MAX_WORDS 32
#define LINE_BYTES 512u
#define HEX_DIGITS 64u

/* One line being read: its words (cut in place in buf), and the line as it was, for a text to its end. */
typedef struct line {
	char buf[LINE_BYTES];
	char orig[LINE_BYTES];
	char *w[MAX_WORDS];
	int n;
} line;

typedef struct ctx {
	esim_scenario *sc;
	line *ln;
	char *err;
	size_t size;
} ctx;

typedef struct named {
	const char *name;
	uint64_t value;
} named;

static const named NAMES[] = {
	{"peer", KPNP_CAUSE_PEER},
	{"caller", KPNP_CAUSE_CALLER},
	{"protocol", KPNP_CAUSE_PROTOCOL},
	{"timeout", KPNP_CAUSE_TIMEOUT},
	{"cannot_hold", KPNP_CAUSE_CANNOT_HOLD},
	{"file", KPNP_CAUSE_FILE},
	{"fault", KPNP_CAUSE_FAULT},
	{"aout_p32", KPNP_AOUT_P32},
	{"aout_kpnp", KPNP_AOUT_KPNP},
	{"aout_abandon", KPNP_AOUT_ABANDON},
	{"aout_stop", KPNP_AOUT_STOP},
	{"aout_ignored", KPNP_AOUT_IGNORED},
	{"given_up_silence", KPNP_DIAG_GIVEN_UP_SILENCE},
	{"port_moved", KPNP_DIAG_PORT_MOVED},
	{"connect_timeout", KPNP_DIAG_CONNECT_TIMEOUT},
	{"pending_timeout", KPNP_DIAG_PENDING_TIMEOUT}
};

static const char *const OPS[] = {"=", ">=", "<=", ">", "<"};

int esim_value_name(const char *w, uint64_t *out)
{
	size_t i;

	for (i = 0u; i < sizeof NAMES / sizeof NAMES[0]; i++) {
		if (strcmp(NAMES[i].name, w) == 0) {
			*out = NAMES[i].value;
			return 1;
		}
	}
	return 0;
}

/* ---- words ---- */

static int is_blank(char ch)
{
	return ch == ' ' || ch == '\t' || ch == '\r';
}

/* The line without its comment, cut into words. */
static void cut_words(line *ln, const char *text, size_t len)
{
	char *p;

	if (len >= LINE_BYTES) {
		len = LINE_BYTES - 1u;
	}
	memcpy(ln->buf, text, len);
	ln->buf[len] = '\0';
	p = strchr(ln->buf, '#');
	if (p != NULL) {
		*p = '\0';
	}
	memcpy(ln->orig, ln->buf, LINE_BYTES);
	ln->n = 0;
	for (p = ln->buf; *p != '\0' && ln->n < MAX_WORDS;) {
		if (is_blank(*p)) {
			*p++ = '\0';
			continue;
		}
		ln->w[ln->n++] = p;
		while (*p != '\0' && !is_blank(*p)) {
			p++;
		}
	}
}

/* The line as it was from word i to its end, without blanks at the end, copied into out. */
static int rest_of_line(const line *ln, int i, char *out, size_t size)
{
	const char *from = ln->orig + (ln->w[i] - ln->buf);
	size_t n = strlen(from);

	while (n > 0u && is_blank(from[n - 1u])) {
		n--;
	}
	if (n >= size) {
		return 0;
	}
	memcpy(out, from, n);
	out[n] = '\0';
	return 1;
}

static int fail(ctx *c, const char *what, const char *word)
{
	snprintf(c->err, c->size, "%s: %s", what, word != NULL ? word : "");
	return 0;
}

static int number(ctx *c, const char *w, int time_units, uint64_t *out)
{
	return sim_parse_number(w, time_units, out) ? 1 : fail(c, "not a number", w);
}

static int number32(ctx *c, const char *w, uint32_t *out)
{
	uint64_t v;

	if (!number(c, w, 0, &v)) {
		return 0;
	}
	if (v > UINT32_MAX) {
		return fail(c, "too large", w);
	}
	*out = (uint32_t)v;
	return 1;
}

static int copy_word(ctx *c, const char *w, char *out, size_t size)
{
	size_t n = strlen(w);

	if (n >= size) {
		return fail(c, "too long", w);
	}
	memcpy(out, w, n + 1u);
	return 1;
}

static int add_ext(ctx *c, esim_ext_list *l, const char *w)
{
	if (l->n == ESIM_MAX_EXT) {
		return fail(c, "too many extensions", w);
	}
	return copy_word(c, w, l->name[l->n++], ESIM_WORD_BYTES);
}

static int peer_of(ctx *c, const char *w, uint32_t *out)
{
	uint32_t i;

	for (i = 0u; i < c->sc->npeers; i++) {
		if (strcmp(c->sc->peer[i].name, w) == 0) {
			*out = i;
			return 1;
		}
	}
	return fail(c, "unknown peer", w);
}

static int dir_of(ctx *c, const char *w, uint32_t *out)
{
	if (strcmp(w, "c>s") == 0 || strcmp(w, "s>c") == 0) {
		*out = w[0] == 'c' ? 0u : 1u;
		return 1;
	}
	return fail(c, "not a direction", w);
}

/* ---- links ---- */

static int link_key(ctx *c, sim_link_cfg *l, const char *key, const char *value)
{
	static const char *const TIMES[] = {"delay", "jitter", "reorder_delay"};
	uint64_t *time_at[3];
	uint32_t *pm_at[3];
	static const char *const PMS[] = {"loss", "reorder", "dup"};
	size_t i;
	uint64_t v;

	time_at[0] = &l->delay_us;
	time_at[1] = &l->jitter_us;
	time_at[2] = &l->reorder_us;
	pm_at[0] = &l->loss_pm;
	pm_at[1] = &l->reorder_pm;
	pm_at[2] = &l->dup_pm;
	for (i = 0u; i < 3u; i++) {
		if (strcmp(key, TIMES[i]) == 0) {
			return number(c, value, 1, time_at[i]);
		}
		if (strcmp(key, PMS[i]) == 0) {
			if (!number(c, value, 0, &v) || v > 1000u) {
				return fail(c, "per mille", value);
			}
			*pm_at[i] = (uint32_t)v;
			return 1;
		}
	}
	return fail(c, "unknown link key", key);
}

/* link: <key> <value> ... */
static int parse_link(ctx *c)
{
	sim_link_cfg *l = &c->sc->link;
	int i;

	for (i = 1; i + 1 < c->ln->n; i += 2) {
		if (!link_key(c, l, c->ln->w[i], c->ln->w[i + 1])) {
			return 0;
		}
	}
	return i == c->ln->n ? 1 : fail(c, "a key without a value", c->ln->w[i]);
}

/* ---- the server and the peers ---- */

/* A 32-bit number in hexadecimal. */
static int hex32(ctx *c, const char *w, uint32_t *out)
{
	char *end = NULL;
	unsigned long v = strtoul(w, &end, 16);

	if (end == w || *end != '\0' || v > UINT32_MAX) {
		return fail(c, "not a 32-bit hexadecimal number", w);
	}
	*out = (uint32_t)v;
	return 1;
}

static int server_cid(ctx *c, const char *w)
{
	esim_server_cfg *s = &c->sc->server;

	if (s->ncid == ESIM_MAX_CIDS) {
		return fail(c, "too many identifiers", w);
	}
	return hex32(c, w, &s->cid[s->ncid++]);
}

static int server_key(ctx *c, int i)
{
	esim_server_cfg *s = &c->sc->server;
	const char *k = c->ln->w[i];
	const char *v = c->ln->w[i + 1];

	if (strcmp(k, "conns") == 0) {
		return number32(c, v, &s->conns);
	}
	if (strcmp(k, "pending") == 0) {
		return number32(c, v, &s->pending);
	}
	if (strcmp(k, "take") == 0) {
		return number32(c, v, &s->take);
	}
	if (strcmp(k, "frame") == 0) {
		return number(c, v, 1, &s->frame);
	}
	if (strcmp(k, "level") == 0) {
		s->open = strcmp(v, "open") == 0 ? 1u : 0u;
		return s->open != 0u || strcmp(v, "closed") == 0 ? 1 : fail(c, "open or closed", v);
	}
	if (strcmp(k, "ext") == 0) {
		return add_ext(c, &s->ext, v);
	}
	return strcmp(k, "cid") == 0 ? server_cid(c, v) : fail(c, "unknown server key", k);
}

static int parse_server(ctx *c)
{
	int i;

	for (i = 1; i + 1 < c->ln->n; i += 2) {
		if (strcmp(c->ln->w[i], "refusal") == 0) {
			return rest_of_line(c->ln, i + 1, c->sc->server.refusal, ESIM_TEXT_BYTES) ? 1
				: fail(c, "refusal", "too long");
		}
		if (!server_key(c, i)) {
			return 0;
		}
	}
	return i == c->ln->n ? 1 : fail(c, "a key without a value", c->ln->w[i]);
}

static int peer_key(ctx *c, esim_peer_cfg *p, const char *k, const char *v)
{
	if (strcmp(k, "host") == 0) {
		return number32(c, v, &p->host) && (p->host > 0u && p->host < 255u ? 1 : fail(c, "host", v));
	}
	if (strcmp(k, "port") == 0) {
		return number32(c, v, &p->port) && (p->port > 0u && p->port <= UINT16_MAX ? 1 : fail(c, "port", v));
	}
	if (strcmp(k, "qport") == 0) {
		return number32(c, v, &p->qport);
	}
	if (strcmp(k, "request") == 0) {
		return number32(c, v, &p->request);
	}
	if (strcmp(k, "take") == 0) {
		return number32(c, v, &p->take);
	}
	if (strcmp(k, "frame") == 0) {
		return number(c, v, 1, &p->frame);
	}
	if (strcmp(k, "packets") == 0) {
		return number32(c, v, &p->packets);
	}
	if (strcmp(k, "retry") == 0) {
		return number(c, v, 1, &p->retry);
	}
	if (strcmp(k, "every") == 0) {
		return number(c, v, 1, &p->every);
	}
	return strcmp(k, "ext") == 0 ? add_ext(c, &p->ext, v) : fail(c, "unknown peer key", k);
}

static void peer_defaults(esim_peer_cfg *p, const sim_link_cfg *link, uint32_t index)
{
	memset(p, 0, sizeof *p);
	p->host = 1u + index;
	p->port = 27901u;
	p->qport = 1000u + index;
	p->request = 100u;
	p->every = 100000u;
	p->packets = 10u;
	p->link[0] = *link;
	p->link[1] = *link;
}

/* client <name>: ... or p32 <name>: ... */
static int parse_peer(ctx *c)
{
	line *ln = c->ln;
	esim_peer_cfg *p;
	size_t len;
	int i;

	if (ln->n < 2 || c->sc->npeers == ESIM_MAX_PEERS) {
		return fail(c, "peer", ln->n < 2 ? "needs a name" : "too many");
	}
	p = &c->sc->peer[c->sc->npeers];
	peer_defaults(p, &c->sc->link, c->sc->npeers);
	p->kind = ln->w[0][0] == 'c' ? ESIM_PEER_KPNP : ESIM_PEER_P32;
	len = strlen(ln->w[1]);
	if (len < 2u || ln->w[1][len - 1u] != ':') {
		return fail(c, "peer name ends with a colon", ln->w[1]);
	}
	ln->w[1][len - 1u] = '\0';
	if (!copy_word(c, ln->w[1], p->name, sizeof p->name)) {
		return 0;
	}
	c->sc->npeers++;
	for (i = 2; i + 1 < ln->n; i += 2) {
		if (strcmp(ln->w[i], "line") == 0) {
			return rest_of_line(ln, i + 1, p->line, ESIM_TEXT_BYTES) ? 1 : fail(c, "line", "too long");
		}
		if (!peer_key(c, p, ln->w[i], ln->w[i + 1])) {
			return 0;
		}
	}
	return i == ln->n ? 1 : fail(c, "a key without a value", ln->w[i]);
}

/* ---- drops ---- */

static int parse_drop(ctx *c)
{
	line *ln = c->ln;
	esim_drop *d;

	if (ln->n < 4 || c->sc->ndrops == ESIM_MAX_DROPS) {
		return fail(c, "drop", ln->n < 4 ? "too short" : "too many");
	}
	d = &c->sc->drop[c->sc->ndrops];
	memset(d, 0, sizeof *d);
	if (!peer_of(c, ln->w[1], &d->peer)) {
		return 0;
	}
	c->sc->ndrops++;
	if (strcmp(ln->w[2], "connect") == 0 || strcmp(ln->w[2], "answer") == 0) {
		d->kind = ln->w[2][0] == 'c' ? ESIM_DROP_CONNECT : ESIM_DROP_ANSWER;
		d->dir = d->kind == ESIM_DROP_CONNECT ? 0u : 1u;
		return ln->n == 4 ? number(c, ln->w[3], 0, &d->n) : fail(c, "drop", "connect <n> or answer <n>");
	}
	if (!dir_of(c, ln->w[2], &d->dir)) {
		return 0;
	}
	if (strcmp(ln->w[3], "all") == 0) {
		d->kind = ESIM_DROP_ALL;
		return ln->n == 4 ? 1 : fail(c, "drop", "all takes nothing after it");
	}
	if (ln->n != 5) {
		return fail(c, "drop", "seq <n> or close <n>");
	}
	if (strcmp(ln->w[3], "seq") == 0 || strcmp(ln->w[3], "close") == 0) {
		d->kind = ln->w[3][0] == 's' ? ESIM_DROP_SEQ : ESIM_DROP_CLOSE;
		return number(c, ln->w[4], 0, &d->n);
	}
	return fail(c, "seq, close or all", ln->w[3]);
}

/* ---- steps ---- */

typedef struct step_word {
	const char *word;
	esim_step_kind kind;
	int words;   /* after the action: -1 for any */
} step_word;

static const step_word STEP_WORDS[] = {
	{"connect", ESIM_ST_CONNECT, 1},
	{"newlevel", ESIM_ST_NEWLEVEL, 0},
	{"console", ESIM_ST_CONSOLE, 2},
	{"userinfo", ESIM_ST_USERINFO, 2},
	{"param", ESIM_ST_PARAM, 3},
	{"sparam", ESIM_ST_SPARAM, 3},
	{"close", ESIM_ST_CLOSE, 3},
	{"sclose", ESIM_ST_SCLOSE, 3},
	{"cancel", ESIM_ST_CANCEL, 1},
	{"move", ESIM_ST_MOVE, 3},
	{"crash", ESIM_ST_CRASH, 1},
	{"forge", ESIM_ST_FORGE, -1}
};

static int forge_want(ctx *c, const char *w, esim_forge_want *out)
{
	if (strcmp(w, "discarded") == 0) {
		*out = ESIM_FORGE_DISCARDED;
	} else if (strcmp(w, "not_mine") == 0) {
		*out = ESIM_FORGE_NOT_MINE;
	} else {
		return fail(c, "discarded or not_mine", w);
	}
	return 1;
}

/* forge <name> [cid <hex>] [host <h>] [port <p>] expect <want>, from word 3 on. */
static int step_forge(ctx *c, esim_step *s)
{
	line *ln = c->ln;
	int i;

	for (i = 4; i + 1 < ln->n; i += 2) {
		if (strcmp(ln->w[i], "host") == 0) {
			if (!number32(c, ln->w[i + 1], &s->host)) {
				return 0;
			}
		} else if (strcmp(ln->w[i], "port") == 0) {
			if (!number32(c, ln->w[i + 1], &s->port)) {
				return 0;
			}
		} else if (strcmp(ln->w[i], "cid") == 0) {
			if (!hex32(c, ln->w[i + 1], &s->cid)) {
				return 0;
			}
			s->has_cid = 1u;
		} else if (strcmp(ln->w[i], "expect") == 0 && i + 2 == ln->n) {
			return forge_want(c, ln->w[i + 1], &s->want);
		} else {
			return fail(c, "forge", ln->w[i]);
		}
	}
	return fail(c, "forge", "needs expect <result> last");
}

/* The value after a key word (rate, reason, port), or ext+k for a close. */
static int step_value(ctx *c, esim_step *s)
{
	const char *v = c->ln->w[5];

	if (s->kind == ESIM_ST_CLOSE && strncmp(v, "ext+", 4u) == 0) {
		s->ext_rel = 1u;
		return number(c, v + 4, 0, &s->arg);
	}
	return number(c, v, 0, &s->arg);
}

static int step_args(ctx *c, esim_step *s)
{
	line *ln = c->ln;

	if (s->kind == ESIM_ST_NEWLEVEL) {
		return 1;
	}
	if (!peer_of(c, ln->w[3], &s->peer)) {
		return 0;
	}
	switch (s->kind) {
	case ESIM_ST_CONSOLE:
	case ESIM_ST_USERINFO:
		return copy_word(c, ln->w[4], s->text, sizeof s->text);
	case ESIM_ST_PARAM:
	case ESIM_ST_SPARAM:
	case ESIM_ST_CLOSE:
	case ESIM_ST_SCLOSE:
	case ESIM_ST_MOVE:
		return step_value(c, s);
	case ESIM_ST_FORGE:
		return step_forge(c, s);
	default:
		return 1;
	}
}

static int parse_at(ctx *c)
{
	line *ln = c->ln;
	esim_step *s;
	size_t i;

	if (ln->n < 3 || c->sc->nsteps == ESIM_MAX_STEPS) {
		return fail(c, "at", ln->n < 3 ? "too short" : "too many steps");
	}
	s = &c->sc->step[c->sc->nsteps];
	memset(s, 0, sizeof *s);
	if (!number(c, ln->w[1], 1, &s->at)) {
		return 0;
	}
	for (i = 0u; i < sizeof STEP_WORDS / sizeof STEP_WORDS[0]; i++) {
		if (strcmp(STEP_WORDS[i].word, ln->w[2]) == 0) {
			if (STEP_WORDS[i].words >= 0 && ln->n != 3 + STEP_WORDS[i].words) {
				return fail(c, "wrong number of words for", ln->w[2]);
			}
			if (STEP_WORDS[i].words < 0 && ln->n < 4) {
				return fail(c, "too short", ln->w[2]);
			}
			s->kind = STEP_WORDS[i].kind;
			c->sc->nsteps++;
			return step_args(c, s);
		}
	}
	return fail(c, "unknown action", ln->w[2]);
}

/* ---- the rest ---- */

static int parse_expect(ctx *c)
{
	line *ln = c->ln;
	esim_expect *e;
	size_t i;

	if (ln->n != 5 || c->sc->nexpects == ESIM_MAX_EXPECTS) {
		return fail(c, "expect", ln->n != 5 ? "expect <peer> <fact> <op> <value>" : "too many");
	}
	e = &c->sc->expect[c->sc->nexpects];
	memset(e, 0, sizeof *e);
	if (!peer_of(c, ln->w[1], &e->peer) || !copy_word(c, ln->w[2], e->fact, sizeof e->fact)) {
		return 0;
	}
	for (i = 0u; i < sizeof OPS / sizeof OPS[0] && strcmp(OPS[i], ln->w[3]) != 0; i++) {
	}
	if (i == sizeof OPS / sizeof OPS[0]) {
		return fail(c, "not an operator", ln->w[3]);
	}
	e->op = (sim_op)i;
	c->sc->nexpects++;
	if (esim_value_name(ln->w[4], &e->value)) {
		return 1;
	}
	return number(c, ln->w[4], 1, &e->value);
}

static int parse_hash(ctx *c)
{
	const char *h = c->ln->n == 2 ? c->ln->w[1] : "";
	size_t n = strlen(h);
	size_t i;

	if (strcmp(h, "pending") == 0) {
		c->sc->hash[0] = '\0';
		return 1;
	}
	for (i = 0u; i < n; i++) {
		if (!((h[i] >= '0' && h[i] <= '9') || (h[i] >= 'a' && h[i] <= 'f'))) {
			break;
		}
	}
	if (n != HEX_DIGITS || i != n) {
		return fail(c, "hash: 64 lower-case hex digits or pending", h);
	}
	memcpy(c->sc->hash, h, n + 1u);
	return 1;
}

static int parse_head(ctx *c)
{
	line *ln = c->ln;
	const char *w = ln->w[0];

	if (ln->n != 2 && strcmp(w, "run") != 0) {
		return fail(c, "one value after", w);
	}
	if (strcmp(w, "scenario:") == 0) {
		return copy_word(c, ln->w[1], c->sc->name, sizeof c->sc->name);
	}
	if (strcmp(w, "seed:") == 0) {
		return number(c, ln->w[1], 0, &c->sc->seed);
	}
	if (ln->n != 3 || strcmp(ln->w[1], "until") != 0) {
		return fail(c, "run until <time>", "");
	}
	return number(c, ln->w[2], 1, &c->sc->run_until);
}

static int parse_line(ctx *c)
{
	const char *w = c->ln->w[0];

	if (strcmp(w, "scenario:") == 0 || strcmp(w, "seed:") == 0 || strcmp(w, "run") == 0) {
		return parse_head(c);
	}
	if (strcmp(w, "server:") == 0) {
		return parse_server(c);
	}
	if (strcmp(w, "client") == 0 || strcmp(w, "p32") == 0) {
		return parse_peer(c);
	}
	if (strncmp(w, "link", 4u) == 0) {
		return parse_link(c);
	}
	if (strcmp(w, "drop") == 0) {
		return parse_drop(c);
	}
	if (strcmp(w, "at") == 0) {
		return parse_at(c);
	}
	if (strcmp(w, "expect") == 0) {
		return parse_expect(c);
	}
	return strcmp(w, "hash:") == 0 ? parse_hash(c) : fail(c, "unknown directive", w);
}

static void defaults(esim_scenario *sc)
{
	memset(sc, 0, sizeof *sc);
	sc->seed = 1u;
	sc->server.conns = 4u;
	sc->server.open = 1u;
	memcpy(sc->server.refusal, "This server needs a newer Kingpin client", 41u);
	sc->link.delay_us = 20000u;
}

static int check(ctx *c)
{
	uint32_t i;

	if (c->sc->name[0] == '\0' || c->sc->run_until == 0u || c->sc->npeers == 0u) {
		return fail(c, "a scenario needs", "scenario:, a peer and run until");
	}
	for (i = 0u; i < c->sc->nsteps; i++) {
		if (c->sc->step[i].at > c->sc->run_until) {
			return fail(c, "a step after the end of the run", c->sc->name);
		}
	}
	return 1;
}

int esim_scenario_parse(const char *text, esim_scenario *sc, char *err, size_t errsize)
{
	static line ln;
	ctx c;
	size_t number_of_line = 0u;
	const char *p = text;

	defaults(sc);
	c.sc = sc;
	c.ln = &ln;
	c.err = err;
	c.size = errsize;
	while (*p != '\0') {
		const char *end = strchr(p, '\n');
		size_t len = end != NULL ? (size_t)(end - p) : strlen(p);

		number_of_line++;
		cut_words(&ln, p, len);
		if (ln.n > 0 && !parse_line(&c)) {
			char why[256];

			snprintf(why, sizeof why, "%s", err);
			snprintf(err, errsize, "line %zu: %s", number_of_line, why);
			return 0;
		}
		p = end != NULL ? end + 1 : p + len;
	}
	return check(&c);
}

int esim_scenario_load(const char *path, esim_scenario *sc, char *err, size_t errsize)
{
	size_t len = 0u;
	uint8_t *text = sim_file_read(path, &len);
	int ok;

	if (text == NULL) {
		snprintf(err, errsize, "cannot read the file");
		return 0;
	}
	ok = esim_scenario_parse((const char *)text, sc, err, errsize);
	free(text);
	return ok;
}
