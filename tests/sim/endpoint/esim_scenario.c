/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The scenario reader of the endpoint simulator (esim_scenario.h). */

#include "esim_scenario.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kpnp/kpnp.h"
#include "sim_file.h"
#include "sim_text.h"

#define MAX_WORDS 48
#define LINE_BYTES 512u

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

/* The line without its comment, cut into words: 1, or 0 when the line is longer than LINE_BYTES - 1 bytes or has
   more than MAX_WORDS words. */
static int cut_words(line *ln, const char *text, size_t len)
{
	if (len >= LINE_BYTES) {
		ln->n = 0;
		return 0;
	}
	memcpy(ln->buf, text, len);
	ln->buf[len] = '\0';
	sim_text_uncomment(ln->buf);
	memcpy(ln->orig, ln->buf, LINE_BYTES);
	ln->n = sim_text_words(ln->buf, ln->w, MAX_WORDS);
	return ln->n >= 0;
}

/* The line as it was from word i to its end, without blanks at the end, copied into out. */
static int rest_of_line(const line *ln, int i, char *out, size_t size)
{
	const char *from = ln->orig + (ln->w[i] - ln->buf);
	size_t n = strlen(from);

	while (n > 0u && sim_text_blank(from[n - 1u])) {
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

/* ---- keys and values ---- */

typedef enum key_kind {
	K_COUNT,      /* a number */
	K_TIME,       /* a number or a time */
	K_PER_MILLE,  /* 0 to 1000 */
	K_FPS,        /* 0, or 4 to 1000: below 4 a frame's milliseconds pass a command's 250 */
	K_HOST,       /* 1 to 254: the last byte of 10.0.0.host */
	K_PORT        /* 1 to 65535 */
} key_kind;

/* A key of a line and the member of the configuration its value goes to. */
typedef struct key_def {
	const char *name;
	size_t off;
	size_t size;      /* the member's width: 4 or 8 bytes */
	key_kind kind;
} key_def;

#define KEY(name, type, member, kind) {(name), offsetof(type, member), sizeof(((type *)0)->member), (kind)}
#define COUNT_OF(a) (sizeof(a) / sizeof((a)[0]))
/* set_key stores 4 or 8 bytes: every member a table names is one of the two. */
#define KEY_SIZE_OK(type, member) \
	_Static_assert(sizeof(((type *)0)->member) == 4u || sizeof(((type *)0)->member) == 8u, #type "." #member)

KEY_SIZE_OK(sim_link_cfg, loss_pm);
KEY_SIZE_OK(sim_link_cfg, bad_loss_pm);
KEY_SIZE_OK(sim_link_cfg, to_bad_pm);
KEY_SIZE_OK(sim_link_cfg, to_good_pm);
KEY_SIZE_OK(sim_link_cfg, reorder_pm);
KEY_SIZE_OK(sim_link_cfg, dup_pm);
KEY_SIZE_OK(sim_link_cfg, delay_us);
KEY_SIZE_OK(sim_link_cfg, jitter_us);
KEY_SIZE_OK(sim_link_cfg, reorder_us);
KEY_SIZE_OK(sim_link_cfg, rate);
KEY_SIZE_OK(sim_link_cfg, queue_bytes);
KEY_SIZE_OK(esim_server_cfg, conns);
KEY_SIZE_OK(esim_server_cfg, pending);
KEY_SIZE_OK(esim_server_cfg, take);
KEY_SIZE_OK(esim_server_cfg, frame);
KEY_SIZE_OK(esim_peer_cfg, host);
KEY_SIZE_OK(esim_peer_cfg, port);
KEY_SIZE_OK(esim_peer_cfg, qport);
KEY_SIZE_OK(esim_peer_cfg, request);
KEY_SIZE_OK(esim_peer_cfg, take);
KEY_SIZE_OK(esim_peer_cfg, frame);
KEY_SIZE_OK(esim_peer_cfg, packets);
KEY_SIZE_OK(esim_peer_cfg, retry);
KEY_SIZE_OK(esim_peer_cfg, every);
KEY_SIZE_OK(esim_peer_cfg, history);
KEY_SIZE_OK(esim_peer_cfg, max_parts);
KEY_SIZE_OK(esim_peer_cfg, mtu);
KEY_SIZE_OK(esim_peer_cfg, max_entities);
KEY_SIZE_OK(esim_peer_cfg, rate);
KEY_SIZE_OK(esim_peer_cfg, fps);

static const key_def LINK_KEYS[] = {
	KEY("loss", sim_link_cfg, loss_pm, K_PER_MILLE),
	KEY("bad_loss", sim_link_cfg, bad_loss_pm, K_PER_MILLE),
	KEY("to_bad", sim_link_cfg, to_bad_pm, K_PER_MILLE),
	KEY("to_good", sim_link_cfg, to_good_pm, K_PER_MILLE),
	KEY("reorder", sim_link_cfg, reorder_pm, K_PER_MILLE),
	KEY("dup", sim_link_cfg, dup_pm, K_PER_MILLE),
	KEY("delay", sim_link_cfg, delay_us, K_TIME),
	KEY("jitter", sim_link_cfg, jitter_us, K_TIME),
	KEY("reorder_delay", sim_link_cfg, reorder_us, K_TIME),
	KEY("rate", sim_link_cfg, rate, K_COUNT),
	KEY("queue", sim_link_cfg, queue_bytes, K_COUNT)
};

static const key_def SERVER_KEYS[] = {
	KEY("conns", esim_server_cfg, conns, K_COUNT),
	KEY("pending", esim_server_cfg, pending, K_COUNT),
	KEY("take", esim_server_cfg, take, K_COUNT),
	KEY("frame", esim_server_cfg, frame, K_TIME)
};

static const key_def PEER_KEYS[] = {
	KEY("host", esim_peer_cfg, host, K_HOST),
	KEY("port", esim_peer_cfg, port, K_PORT),
	KEY("qport", esim_peer_cfg, qport, K_COUNT),
	KEY("request", esim_peer_cfg, request, K_COUNT),
	KEY("take", esim_peer_cfg, take, K_COUNT),
	KEY("frame", esim_peer_cfg, frame, K_TIME),
	KEY("packets", esim_peer_cfg, packets, K_COUNT),
	KEY("retry", esim_peer_cfg, retry, K_TIME),
	KEY("every", esim_peer_cfg, every, K_TIME),
	KEY("history", esim_peer_cfg, history, K_COUNT),
	KEY("max_parts", esim_peer_cfg, max_parts, K_COUNT),
	KEY("mtu", esim_peer_cfg, mtu, K_COUNT),
	KEY("max_entities", esim_peer_cfg, max_entities, K_COUNT),
	KEY("rate", esim_peer_cfg, rate, K_COUNT),
	KEY("fps", esim_peer_cfg, fps, K_FPS)
};

static const key_def *find_key(const key_def *table, size_t n, const char *name)
{
	size_t i;

	for (i = 0u; i < n; i++) {
		if (strcmp(table[i].name, name) == 0) {
			return &table[i];
		}
	}
	return NULL;
}

/* The largest value of a key. */
static uint64_t key_max(const key_def *k)
{
	switch (k->kind) {
	case K_PER_MILLE:
	case K_FPS:
		return 1000u;
	case K_HOST:
		return 254u;
	case K_PORT:
		return UINT16_MAX;
	default:
		return k->size == sizeof(uint32_t) ? UINT32_MAX : UINT64_MAX;
	}
}

/* Stores the value v of key k in the configuration at base: 1, or 0 with err set when v is not a value of k. */
static int set_key(ctx *c, void *base, const key_def *k, const char *v)
{
	uint8_t *at = (uint8_t *)base + k->off;
	uint64_t n;

	if (!number(c, v, k->kind == K_TIME, &n)) {
		return 0;
	}
	if (n > key_max(k) || ((k->kind == K_HOST || k->kind == K_PORT) && n == 0u) ||
		(k->kind == K_FPS && n != 0u && n < 4u)) {
		return fail(c, k->name, v);
	}
	if (k->size == sizeof(uint32_t)) {
		uint32_t n32 = (uint32_t)n;

		memcpy(at, &n32, sizeof n32);
	} else {
		memcpy(at, &n, sizeof n);
	}
	return 1;
}

/* ---- links ---- */

static int link_key(ctx *c, sim_link_cfg *l, const char *name, const char *value)
{
	const key_def *k = find_key(LINK_KEYS, COUNT_OF(LINK_KEYS), name);

	return k != NULL ? set_key(c, l, k, value) : fail(c, "unknown link key", name);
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
	const key_def *num = find_key(SERVER_KEYS, COUNT_OF(SERVER_KEYS), k);

	if (num != NULL) {
		return set_key(c, s, num, v);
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
	const key_def *num = find_key(PEER_KEYS, COUNT_OF(PEER_KEYS), k);

	if (num != NULL) {
		return set_key(c, p, num, v);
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

int esim_peer_key(esim_peer_cfg *p, const char *k, const char *v, char *err, size_t errsize)
{
	ctx c;

	memset(&c, 0, sizeof c);
	c.err = err;
	c.size = errsize;
	return peer_key(&c, p, k, v);
}

esim_peer_cfg *esim_peer_add(esim_scenario *sc, const char *name, char *err, size_t errsize)
{
	esim_peer_cfg *p;
	size_t n = strlen(name);

	if (sc->npeers == ESIM_MAX_PEERS || n >= sizeof p->name) {
		snprintf(err, errsize, "peer: %s", sc->npeers == ESIM_MAX_PEERS ? "too many" : "name too long");
		return NULL;
	}
	p = &sc->peer[sc->npeers];
	peer_defaults(p, &sc->link, sc->npeers);
	p->kind = ESIM_PEER_KPNP;
	memcpy(p->name, name, n + 1u);
	sc->npeers++;
	return p;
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
	int words;          /* after the action: -1 for any */
	const char *key;    /* the key word before the value (rate, reason, port), or NULL */
} step_word;

static const step_word STEP_WORDS[] = {
	{"connect", ESIM_ST_CONNECT, 1, NULL},
	{"newlevel", ESIM_ST_NEWLEVEL, 0, NULL},
	{"console", ESIM_ST_CONSOLE, 2, NULL},
	{"userinfo", ESIM_ST_USERINFO, 2, NULL},
	{"param", ESIM_ST_PARAM, 3, "rate"},
	{"sparam", ESIM_ST_SPARAM, 3, "rate"},
	{"close", ESIM_ST_CLOSE, 3, "reason"},
	{"sclose", ESIM_ST_SCLOSE, 3, "reason"},
	{"cancel", ESIM_ST_CANCEL, 1, NULL},
	{"move", ESIM_ST_MOVE, 3, "port"},
	{"crash", ESIM_ST_CRASH, 1, NULL},
	{"forge", ESIM_ST_FORGE, -1, NULL},
	{"link", ESIM_ST_LINK, 4, NULL},
	{"lateclass", ESIM_ST_LATECLASS, 0, NULL},
	{"latetable", ESIM_ST_LATETABLE, 0, NULL}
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

/* The value after the action's key word (rate, reason, port), or ext+k for a close. */
static int step_value(ctx *c, esim_step *s, const char *key)
{
	const char *v = c->ln->w[5];

	if (key == NULL || strcmp(c->ln->w[4], key) != 0) {
		return fail(c, "the key word here is", key != NULL ? key : "none");
	}
	if (s->kind == ESIM_ST_CLOSE && strncmp(v, "ext+", 4u) == 0) {
		s->ext_rel = 1u;
		return number(c, v + 4, 0, &s->arg);
	}
	return number(c, v, 0, &s->arg);
}

static int step_args(ctx *c, esim_step *s, const char *key)
{
	line *ln = c->ln;

	if (s->kind == ESIM_ST_NEWLEVEL || s->kind == ESIM_ST_LATECLASS || s->kind == ESIM_ST_LATETABLE) {
		return 1;
	}
	if (s->kind == ESIM_ST_LINK) {
		esim_words lw = {ln->w, ln->n, c->err, c->size};

		return esim_scenario_repl_link(c->sc, s, &lw);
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
		return step_value(c, s, key);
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
	for (i = 0u; i < COUNT_OF(STEP_WORDS); i++) {
		if (strcmp(STEP_WORDS[i].word, ln->w[2]) == 0) {
			if (STEP_WORDS[i].words >= 0 && ln->n != 3 + STEP_WORDS[i].words) {
				return fail(c, "wrong number of words for", ln->w[2]);
			}
			if (STEP_WORDS[i].words < 0 && ln->n < 4) {
				return fail(c, "too short", ln->w[2]);
			}
			s->kind = STEP_WORDS[i].kind;
			c->sc->nsteps++;
			return step_args(c, s, STEP_WORDS[i].key);
		}
	}
	return fail(c, "unknown action", ln->w[2]);
}

/* ---- the rest ---- */

static int parse_expect(ctx *c)
{
	line *ln = c->ln;
	esim_expect *e;

	if (ln->n != 5 || c->sc->nexpects == ESIM_MAX_EXPECTS) {
		return fail(c, "expect", ln->n != 5 ? "expect <peer> <fact> <op> <value>" : "too many");
	}
	e = &c->sc->expect[c->sc->nexpects];
	memset(e, 0, sizeof *e);
	if (strcmp(ln->w[1], "world") == 0) {
		e->peer = ESIM_PEER_WORLD;
	} else if (!peer_of(c, ln->w[1], &e->peer)) {
		return 0;
	}
	if (!copy_word(c, ln->w[2], e->fact, sizeof e->fact)) {
		return 0;
	}
	if (!sim_op_parse(ln->w[3], &e->op)) {
		return fail(c, "not an operator", ln->w[3]);
	}
	c->sc->nexpects++;
	if (esim_value_name(ln->w[4], &e->value)) {
		return 1;
	}
	return number(c, ln->w[4], 1, &e->value);
}

static int parse_hash(ctx *c)
{
	const char *h = c->ln->n == 2 ? c->ln->w[1] : "";

	return sim_text_hash(h, c->sc->hash) ? 1 : fail(c, "hash: 64 lower-case hex digits or pending", h);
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
	esim_words lw = {c->ln->w, c->ln->n, c->err, c->size};
	int repl = esim_scenario_repl_line(c->sc, &lw);

	if (repl >= 0) {
		return repl;
	}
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
	for (i = 0u; c->sc->world.on == 0u && i < c->sc->npeers; i++) {
		if (c->sc->peer[i].fps != 0u || c->sc->peer[i].rate != 0u) {
			return fail(c, "fps and rate need a world", c->sc->peer[i].name);
		}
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
		int ok;

		number_of_line++;
		if (cut_words(&ln, p, len)) {
			ok = ln.n == 0 || parse_line(&c);
		} else {
			ok = fail(&c, "a line is at most 511 bytes and 48 words", "");
		}
		if (!ok) {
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
