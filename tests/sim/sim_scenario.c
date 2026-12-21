/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The scenario reader of the simulator (the format is described in sim_scenario.h). */

#include "sim_scenario.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sim_file.h"
#include "sim_oracle.h"

#define MAX_WORDS 24
#define HASH_HEX_DIGITS 64u

typedef enum field_kind {
	F_U32,
	F_U64,
	F_TIME
} field_kind;

typedef struct field {
	const char *key;
	size_t off;
	field_kind kind;
} field;

static const field LINK_FIELDS[] = {
	{"loss", offsetof(sim_link_cfg, loss_pm), F_U32},
	{"bad_loss", offsetof(sim_link_cfg, bad_loss_pm), F_U32},
	{"to_bad", offsetof(sim_link_cfg, to_bad_pm), F_U32},
	{"to_good", offsetof(sim_link_cfg, to_good_pm), F_U32},
	{"delay", offsetof(sim_link_cfg, delay_us), F_TIME},
	{"jitter", offsetof(sim_link_cfg, jitter_us), F_TIME},
	{"reorder", offsetof(sim_link_cfg, reorder_pm), F_U32},
	{"reorder_delay", offsetof(sim_link_cfg, reorder_us), F_TIME},
	{"dup", offsetof(sim_link_cfg, dup_pm), F_U32},
	{"rate", offsetof(sim_link_cfg, rate), F_U64},
	{"queue", offsetof(sim_link_cfg, queue_bytes), F_U64},
	{"mtu", offsetof(sim_link_cfg, mtu), F_U32}
};

static const field SIDE_FIELDS[] = {
	{"mtu", offsetof(sim_side_cfg, mtu), F_U32},
	{"rate", offsetof(sim_side_cfg, rate), F_U64},
	{"window", offsetof(sim_side_cfg, window), F_U64},
	{"max_message", offsetof(sim_side_cfg, max_message), F_U64},
	{"ack_delay", offsetof(sim_side_cfg, ack_delay_ms), F_U64},
	{"history", offsetof(sim_side_cfg, history), F_U64},
	{"send_queue", offsetof(sim_side_cfg, send_queue0), F_U64},
	{"send_queue1", offsetof(sim_side_cfg, send_queue1), F_U64},
	{"direct_queue", offsetof(sim_side_cfg, direct_queue), F_U64},
	{"keepalive", offsetof(sim_side_cfg, keepalive_us), F_TIME},
	{"idle", offsetof(sim_side_cfg, idle_us), F_TIME},
	{"close_gap", offsetof(sim_side_cfg, close_gap_us), F_TIME},
	{"ignore_rate", offsetof(sim_side_cfg, ignore_rate), F_U32}
};

/* ---- reading words ---- */

/* Cuts the comment, then the words of the line, in place. */
static int split_words(char *line, char **w, int max)
{
	int n = 0;
	char *p = strchr(line, '#');

	if (p != NULL) {
		*p = '\0';
	}
	p = line;
	while (*p != '\0' && n < max) {
		while (*p == ' ' || *p == '\t' || *p == '\r') {
			*p++ = '\0';
		}
		if (*p == '\0') {
			break;
		}
		w[n++] = p;
		while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\r') {
			p++;
		}
	}
	return n;
}

static void strip_colon(char *w)
{
	size_t n = strlen(w);

	if (n > 0u && w[n - 1u] == ':') {
		w[n - 1u] = '\0';
	}
}

static int side_index(const char *w)
{
	if (strcmp(w, "c") == 0) {
		return 0;
	}
	return strcmp(w, "s") == 0 ? 1 : -1;
}

static int dir_index(const char *w)
{
	if (strcmp(w, "c>s") == 0) {
		return 0;
	}
	return strcmp(w, "s>c") == 0 ? 1 : -1;
}

typedef struct parse_ctx {
	sim_scenario *sc;
	char *err;
	size_t size;
} parse_ctx;

static int fail(parse_ctx *c, const char *what, const char *word)
{
	snprintf(c->err, c->size, "%s: %s", what, word != NULL ? word : "");
	return 0;
}

/* Do the words fit a shape: the words of the shape, a "*" for any word, no more and no fewer? */
static int fits(char **w, int n, const char *shape)
{
	const char *p = shape;
	int i = 0;

	while (*p != '\0') {
		size_t len = strcspn(p, " ");

		if (i >= n || (!(len == 1u && *p == '*') && (strlen(w[i]) != len || strncmp(w[i], p, len) != 0))) {
			return 0;
		}
		i++;
		p += len;
		p += *p == ' ' ? 1 : 0;
	}
	return i == n;
}

/* A number or a time in a word. */
static int num(parse_ctx *c, const char *w, int time_units, uint64_t *out)
{
	return sim_parse_number(w, time_units, out) ? 1 : fail(c, "a bad number", w);
}

/* ---- sets of keys and values ---- */

static int store(void *base, const field *f, const char *value)
{
	uint64_t v;
	uint8_t *at = (uint8_t *)base + f->off;

	if (!sim_parse_number(value, f->kind == F_TIME, &v)) {
		return 0;
	}
	if (f->kind == F_U32) {
		uint32_t small;

		if (v > UINT32_MAX) {
			return 0;
		}
		small = (uint32_t)v;
		memcpy(at, &small, sizeof small);
	} else {
		memcpy(at, &v, sizeof v);
	}
	return 1;
}

typedef struct field_table {
	const field *fields;
	size_t count;
} field_table;

static int set_fields(parse_ctx *c, void *base, const field_table *t, char **w, int n)
{
	int i;

	if ((n & 1) != 0) {
		return fail(c, "a key has no value", w[n - 1]);
	}
	for (i = 0; i < n; i += 2) {
		size_t k = 0u;

		while (k < t->count && strcmp(t->fields[k].key, w[i]) != 0) {
			k++;
		}
		if (k == t->count) {
			return fail(c, "an unknown key", w[i]);
		}
		if (!store(base, &t->fields[k], w[i + 1])) {
			return fail(c, "a value that is not a number", w[i + 1]);
		}
	}
	return 1;
}

/* ---- directives ---- */

static int parse_link(parse_ctx *c, char **w, int n)
{
	static const field_table TABLE = {LINK_FIELDS, sizeof LINK_FIELDS / sizeof LINK_FIELDS[0]};
	int dir;

	if (n < 2) {
		return fail(c, "a link needs a direction", "");
	}
	strip_colon(w[1]);
	dir = dir_index(w[1]);
	if (dir < 0) {
		return fail(c, "a link direction is c>s or s>c, not", w[1]);
	}
	return set_fields(c, &c->sc->link[dir], &TABLE, w + 2, n - 2);
}

static int parse_side(parse_ctx *c, int side, char **w, int n)
{
	static const field_table TABLE = {SIDE_FIELDS, sizeof SIDE_FIELDS / sizeof SIDE_FIELDS[0]};

	return set_fields(c, &c->sc->side[side], &TABLE, w + 1, n - 1);
}

static int parse_client(parse_ctx *c, char **w, int n)
{
	return parse_side(c, 0, w, n);
}

static int parse_server(parse_ctx *c, char **w, int n)
{
	return parse_side(c, 1, w, n);
}

static int parse_hello(parse_ctx *c, char **w, int n)
{
	if (!fits(w, n, "hello at *")) {
		return fail(c, "hello is: hello at <t>|never", "");
	}
	if (strcmp(w[2], "never") == 0) {
		c->sc->hello_never = 1;
		return 1;
	}
	return num(c, w[2], 1, &c->sc->hello_at);
}

static sim_step *add_step(parse_ctx *c, sim_step_kind kind, const char *side)
{
	sim_scenario *sc = c->sc;
	int index = side_index(side);
	sim_step *s;

	if (index < 0) {
		fail(c, "a side is c or s, not", side);
		return NULL;
	}
	if (sc->nsteps == SIM_MAX_STEPS) {
		fail(c, "too many steps", "");
		return NULL;
	}
	s = &sc->steps[sc->nsteps++];
	memset(s, 0, sizeof *s);
	s->kind = kind;
	s->side = (uint32_t)index;
	return s;
}

static int parse_rate(parse_ctx *c, char **w, int n)
{
	sim_step *s;

	if (!fits(w, n, "rate * * at *")) {
		return fail(c, "rate is: rate <side> <n> at <t>", "");
	}
	s = add_step(c, SIM_STEP_RATE, w[1]);
	return s != NULL && num(c, w[2], 0, &s->rate) && num(c, w[4], 1, &s->at);
}

static int parse_close(parse_ctx *c, char **w, int n)
{
	sim_step *s;

	if (!fits(w, n, "close * at * reason *")) {
		return fail(c, "close is: close <side> at <t> reason <r>", "");
	}
	s = add_step(c, SIM_STEP_CLOSE, w[1]);
	return s != NULL && num(c, w[3], 1, &s->at) && num(c, w[5], 0, &s->reason);
}

static sim_app *add_app(parse_ctx *c, sim_app_kind kind, const char *side)
{
	sim_scenario *sc = c->sc;
	int index = side_index(side);
	sim_app *a;

	if (index < 0) {
		fail(c, "a side is c or s, not", side);
		return NULL;
	}
	if (sc->napps == SIM_MAX_APPS) {
		fail(c, "too many application scripts", "");
		return NULL;
	}
	a = &sc->apps[sc->napps++];
	memset(a, 0, sizeof *a);
	a->kind = kind;
	a->side = (uint32_t)index;
	return a;
}

/* A message size: from least to what a uint32_t holds. */
static int size_word(parse_ctx *c, const char *w, uint32_t least, uint32_t *out)
{
	uint64_t v;

	if (!num(c, w, 0, &v)) {
		return 0;
	}
	if (v < least || v > UINT32_MAX) {
		return fail(c, "a message size out of range", w);
	}
	*out = (uint32_t)v;
	return 1;
}

static int parse_send(parse_ctx *c, char **w, int n)
{
	uint64_t id;
	sim_app *a;

	if (!fits(w, n, "send * stream * * bytes every * until *")) {
		return fail(c, "send is: send <side> stream <id> <n> bytes every <t> until <t>", "");
	}
	if (!num(c, w[3], 0, &id) || id > 1u || (id == 1u && strcmp(w[1], "c") == 0)) {
		return fail(c, "a stream this side does not send", w[3]);
	}
	a = add_app(c, SIM_APP_STREAM, w[1]);
	if (a == NULL) {
		return 0;
	}
	a->stream = (uint32_t)id;
	return size_word(c, w[4], 1u, &a->bytes) && num(c, w[7], 1, &a->every) && num(c, w[9], 1, &a->until)
		&& (a->every != 0u || fail(c, "a message every zero microseconds", ""));
}

static int parse_direct(parse_ctx *c, char **w, int n)
{
	sim_app *a;

	if (!fits(w, n, "direct * * bytes every * expires *") && !fits(w, n, "direct * * bytes every * expires * until *")) {
		return fail(c, "direct is: direct <side> <n> bytes every <t> expires <t> [until <t>]", "");
	}
	a = add_app(c, SIM_APP_DIRECT, w[1]);
	if (a == NULL) {
		return 0;
	}
	a->until = UINT64_MAX;
	if (!size_word(c, w[2], 4u, &a->bytes) || !num(c, w[5], 1, &a->every) || !num(c, w[7], 1, &a->expires)) {
		return 0;
	}
	if (n == 10 && !num(c, w[9], 1, &a->until)) {
		return 0;
	}
	return a->every != 0u || fail(c, "a message every zero microseconds", "");
}

static int add_fault(parse_ctx *c, sim_fault_kind kind, const char *dir, const char *val, int time_units)
{
	sim_scenario *sc = c->sc;
	int index = dir_index(dir);
	sim_fault *f;

	if (index < 0) {
		return fail(c, "a link direction is c>s or s>c, not", dir);
	}
	if (sc->nfaults == SIM_MAX_FAULTS) {
		return fail(c, "too many faults", "");
	}
	f = &sc->faults[sc->nfaults];
	memset(f, 0, sizeof *f);
	f->kind = kind;
	f->dir = (uint32_t)index;
	if (!num(c, val, time_units, &f->arg)) {
		return 0;
	}
	sc->nfaults++;
	return 1;
}

static int parse_drop(parse_ctx *c, char **w, int n)
{
	if (!fits(w, n, "drop * * *")) {
		return fail(c, "drop is: drop <c>s|s>c> seq|after|close <n>", "");
	}
	if (strcmp(w[2], "seq") == 0) {
		return add_fault(c, SIM_FAULT_DROP_SEQ, w[1], w[3], 0);
	}
	if (strcmp(w[2], "after") == 0) {
		return add_fault(c, SIM_FAULT_DROP_AFTER, w[1], w[3], 1);
	}
	if (strcmp(w[2], "close") == 0) {
		return add_fault(c, SIM_FAULT_DROP_CLOSE, w[1], w[3], 0);
	}
	return fail(c, "drop mode is seq, after or close, not", w[2]);
}

static int parse_corrupt(parse_ctx *c, char **w, int n)
{
	if (!fits(w, n, "corrupt * seq *")) {
		return fail(c, "corrupt is: corrupt <c>s|s>c> seq <n>", "");
	}
	return add_fault(c, SIM_FAULT_CORRUPT_SEQ, w[1], w[3], 0);
}

static int parse_expect(parse_ctx *c, char **w, int n)
{
	sim_scenario *sc = c->sc;

	if (sc->nexpects == SIM_MAX_EXPECTS) {
		return fail(c, "too many expect lines", "");
	}
	if (!sim_expect_parse(w + 1, n - 1, &sc->expects[sc->nexpects], c->err, c->size)) {
		return 0;
	}
	sc->nexpects++;
	return 1;
}

static int parse_scenario(parse_ctx *c, char **w, int n)
{
	if (n != 2 || strlen(w[1]) >= SIM_NAME_BYTES) {
		return fail(c, "scenario is: scenario: <name>", "");
	}
	memcpy(c->sc->name, w[1], strlen(w[1]) + 1u);
	return 1;
}

static int parse_seed(parse_ctx *c, char **w, int n)
{
	return n == 2 ? num(c, w[1], 0, &c->sc->seed) : fail(c, "seed is: seed: <n>", "");
}

static int parse_long(parse_ctx *c, char **w, int n)
{
	if (n != 2) {
		return fail(c, "long is: long: yes|no", "");
	}
	c->sc->long_run = strcmp(w[1], "yes") == 0;
	return 1;
}

static int parse_run(parse_ctx *c, char **w, int n)
{
	return fits(w, n, "run until *") ? num(c, w[2], 1, &c->sc->run_until) : fail(c, "run is: run until <t>", "");
}

static int hex_digits(const char *s)
{
	size_t i;

	if (strlen(s) != HASH_HEX_DIGITS) {
		return 0;
	}
	for (i = 0u; i < HASH_HEX_DIGITS; i++) {
		if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) {
			return 0;
		}
	}
	return 1;
}

static int parse_hash(parse_ctx *c, char **w, int n)
{
	if (n != 2) {
		return fail(c, "hash is: hash: <64 hex digits>|pending", "");
	}
	if (strcmp(w[1], "pending") == 0) {
		return 1;
	}
	if (!hex_digits(w[1])) {
		return fail(c, "a hash is 64 lower-case hex digits or pending, not", w[1]);
	}
	memcpy(c->sc->hash, w[1], HASH_HEX_DIGITS + 1u);
	return 1;
}

typedef int (*directive_fn)(parse_ctx *c, char **w, int n);

typedef struct directive {
	const char *name;
	directive_fn fn;
} directive;

static const directive DIRECTIVES[] = {
	{"scenario", parse_scenario}, {"seed", parse_seed}, {"long", parse_long}, {"run", parse_run},
	{"hash", parse_hash}, {"link", parse_link}, {"client", parse_client}, {"server", parse_server},
	{"hello", parse_hello}, {"rate", parse_rate}, {"send", parse_send}, {"direct", parse_direct},
	{"close", parse_close}, {"drop", parse_drop}, {"corrupt", parse_corrupt}, {"expect", parse_expect}
};

static int parse_line(parse_ctx *c, char **w, int n)
{
	size_t i;

	strip_colon(w[0]);
	for (i = 0u; i < sizeof DIRECTIVES / sizeof DIRECTIVES[0]; i++) {
		if (strcmp(DIRECTIVES[i].name, w[0]) == 0) {
			return DIRECTIVES[i].fn(c, w, n);
		}
	}
	return fail(c, "an unknown directive", w[0]);
}

/* ---- the whole scenario ---- */

static void set_defaults(sim_scenario *sc)
{
	size_t i;

	memset(sc, 0, sizeof *sc);
	for (i = 0u; i < 2u; i++) {
		sim_side_cfg *s = &sc->side[i];

		s->mtu = 1200u;
		s->rate = 125000u;
		s->window = 16384u;
		s->max_message = 65536u;
		s->ack_delay_ms = 25u;
		s->history = 256u;
		s->send_queue0 = 65536u;
		s->send_queue1 = 65536u;
		s->direct_queue = 16384u;
		s->keepalive_us = 1000000u;
		s->idle_us = 30000000u;
		s->close_gap_us = 50000u;
	}
}

/* A side's own limits: those the simulator can run, with a rate 4.5 allows. */
static int side_in_range(const sim_side_cfg *s)
{
	return s->mtu >= 64u && s->mtu <= SIM_MAX_MTU && s->ack_delay_ms <= 100u && s->window != 0u && s->max_message != 0u
		&& s->rate != 0u && s->rate <= SIM_MAX_RATE;
}

static int validate(parse_ctx *c)
{
	const sim_scenario *sc = c->sc;
	size_t i;

	if (sc->name[0] == '\0' || sc->run_until == 0u) {
		return fail(c, "a scenario needs a name and a run until time", "");
	}
	if (sc->run_until > SIM_MAX_TIME_US) {
		return fail(c, "run until is past the oracles' range of 2^50 microseconds", "");
	}
	for (i = 0u; i < sc->nsteps; i++) {
		if (sc->steps[i].kind == SIM_STEP_RATE && sc->steps[i].rate > SIM_MAX_RATE) {
			return fail(c, "a rate above 4294967295, the largest 4.5 allows", "");
		}
	}
	for (i = 0u; i < 2u; i++) {
		if (!side_in_range(&sc->side[i])) {
			return fail(c, "a side's limits are out of range", i == 0u ? "client" : "server");
		}
	}
	return 1;
}

/* Reads the lines of the text in turn; the first line that fails is reported with its number. */
static int parse_lines(parse_ctx *c, char *text)
{
	char *line;
	char *save = NULL;
	int number = 0;

	for (line = text; line != NULL; line = save) {
		char *w[MAX_WORDS];
		char *end = strchr(line, '\n');
		int n;

		save = end == NULL ? NULL : end + 1;
		if (end != NULL) {
			*end = '\0';
		}
		number++;
		n = split_words(line, w, MAX_WORDS);
		if (n > 0 && !parse_line(c, w, n)) {
			char reason[256];

			snprintf(reason, sizeof reason, "line %d: %s", number, c->err);
			snprintf(c->err, c->size, "%s", reason);
			return 0;
		}
	}
	return 1;
}

int sim_scenario_parse(const char *text, sim_scenario *sc, char *err, size_t errsize)
{
	parse_ctx ctx;
	char *copy = malloc(strlen(text) + 1u);
	int ok;

	ctx.sc = sc;
	ctx.err = err;
	ctx.size = errsize;
	if (copy == NULL) {
		return fail(&ctx, "out of memory", "");
	}
	memcpy(copy, text, strlen(text) + 1u);
	set_defaults(sc);
	ok = parse_lines(&ctx, copy);
	free(copy);
	return ok && validate(&ctx);
}

int sim_scenario_load(const char *path, sim_scenario *sc, char *err, size_t errsize)
{
	parse_ctx ctx;
	size_t len;
	uint8_t *text = sim_file_read(path, &len);
	int ok;

	if (text == NULL) {
		ctx.sc = sc;
		ctx.err = err;
		ctx.size = errsize;
		return fail(&ctx, "cannot read", path);
	}
	ok = sim_scenario_parse((const char *)text, sc, err, errsize);
	free(text);
	return ok;
}
