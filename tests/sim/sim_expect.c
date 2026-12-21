/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The predicates of a scenario (sim_expect.h). */

#include "kpnp_test_stats.h"
#include "sim_expect.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#define DIRECTION_C2S "c>s"
#define DIRECTION_S2C "s>c"

static const char *const END_WORDS[] = {"open", "closed", "peer", "error", "timeout"};
static const char *const OP_WORDS[] = {"=", ">=", "<=", ">", "<"};

#define STAT_ROW(name, is_time) {#name, offsetof(kpnp_conn_stats, name), (is_time)},

static const struct {
	const char *name;
	size_t offset;
	int is_time;
} STAT_FIELDS[] = {
	KPNP_TEST_STATS_FIELDS(STAT_ROW)
};

#define STAT_FIELD_COUNT ((uint32_t)KPNP_TEST_STAT_COUNT)

uint32_t sim_stat_count(void)
{
	return STAT_FIELD_COUNT;
}

uint32_t sim_stat_delivery_count(void)
{
	return KPNP_TEST_DELIVERY_STAT_COUNT;
}

const char *sim_stat_name(uint32_t index)
{
	return index < STAT_FIELD_COUNT ? STAT_FIELDS[index].name : "";
}

uint64_t sim_stat_value(const kpnp_conn_stats *st, uint32_t index)
{
	uint64_t v = 0u;

	if (st != NULL && index < STAT_FIELD_COUNT) {
		memcpy(&v, (const uint8_t *)st + STAT_FIELDS[index].offset, sizeof v);
	}
	return v;
}

int sim_parse_number(const char *s, int time_units, uint64_t *out)
{
	uint64_t v = 0u;
	uint64_t scale = 1u;
	const char *p = s;

	if (*p < '0' || *p > '9') {
		return 0;
	}
	while (*p >= '0' && *p <= '9') {
		if (v > (UINT64_MAX - 9u) / 10u) {
			return 0;
		}
		v = v * 10u + (uint64_t)(*p - '0');
		p++;
	}
	if (time_units && strcmp(p, "ms") == 0) {
		scale = 1000u;
	} else if (time_units && strcmp(p, "s") == 0) {
		scale = 1000000u;
	} else if (*p != '\0' && !(time_units && strcmp(p, "us") == 0)) {
		return 0;
	}
	if (v > UINT64_MAX / scale) {
		return 0;
	}
	*out = v * scale;
	return 1;
}

static int word_index(const char *const *words, size_t count, const char *w)
{
	size_t i;

	for (i = 0u; i < count; i++) {
		if (strcmp(words[i], w) == 0) {
			return (int)i;
		}
	}
	return -1;
}

/* A direction: the receiving side, or -1. */
static int receiver_of(const char *w)
{
	if (strcmp(w, DIRECTION_C2S) == 0) {
		return 1;
	}
	return strcmp(w, DIRECTION_S2C) == 0 ? 0 : -1;
}

static int side_of(const char *w)
{
	if (strcmp(w, "c") == 0) {
		return 0;
	}
	return strcmp(w, "s") == 0 ? 1 : -1;
}

/* The operator and the number at w[at] and w[at + 1]. */
static int parse_compare(char **w, int n, int at, int time_units, sim_expect *e)
{
	int op;

	if (n != at + 2) {
		return 0;
	}
	op = word_index(OP_WORDS, sizeof OP_WORDS / sizeof OP_WORDS[0], w[at]);
	if (op < 0 || !sim_parse_number(w[at + 1], time_units, &e->value)) {
		return 0;
	}
	e->op = (sim_op)op;
	return 1;
}

/* delivered|messages <direction> <stream> <op> <n> */
static int parse_stream_predicate(char **w, int n, sim_expect *e)
{
	uint64_t stream;
	int side;

	if (n != 5 || (side = receiver_of(w[1])) < 0 || !sim_parse_number(w[2], 0, &stream) || stream > 1u) {
		return 0;
	}
	e->side = (uint32_t)side;
	e->stream = (uint32_t)stream;
	return parse_compare(w, n, 3, 0, e);
}

/* ended <side> <how> [<reason>] */
static int parse_ended(char **w, int n, sim_expect *e)
{
	int side;
	int how;

	if (n < 3 || n > 4 || (side = side_of(w[1])) < 0) {
		return 0;
	}
	how = word_index(END_WORDS, sizeof END_WORDS / sizeof END_WORDS[0], w[2]);
	if (how < 0) {
		return 0;
	}
	e->kind = SIM_X_ENDED;
	e->side = (uint32_t)side;
	e->end = (sim_end)how;
	if (n == 4) {
		e->has_reason = 1;
		return sim_parse_number(w[3], 0, &e->reason);
	}
	return 1;
}

static int find_stat(const char *name, uint32_t *out)
{
	uint32_t i;

	for (i = 0u; i < STAT_FIELD_COUNT; i++) {
		if (strcmp(name, STAT_FIELDS[i].name) == 0) {
			*out = i;
			return 1;
		}
	}
	return 0;
}

/* stats.<c|s>.<a> <op> <n>  or  stats.<c|s>.<a> + <b> <op> <n> */
static int parse_stat(char **w, int n, sim_expect *e)
{
	int side;
	uint32_t first;
	uint32_t second;

	if ((n != 3 && n != 5) || strncmp(w[0], "stats.", 6) != 0) {
		return 0;
	}
	if (w[0][6] == 'c') {
		side = 0;
	} else if (w[0][6] == 's') {
		side = 1;
	} else {
		return 0;
	}
	if (w[0][7] != '.' || !find_stat(w[0] + 8, &first)) {
		return 0;
	}
	e->kind = SIM_X_STAT;
	e->side = (uint32_t)side;
	e->stat = first;
	if (n == 5) {
		if (strcmp(w[1], "+") != 0 || !find_stat(w[2], &second)
			|| STAT_FIELDS[first].is_time != STAT_FIELDS[second].is_time) {
			return 0;
		}
		e->has_stat2 = 1;
		e->stat2 = second;
		return parse_compare(w, n, 3, STAT_FIELDS[first].is_time, e);
	}
	return parse_compare(w, n, 1, STAT_FIELDS[first].is_time, e);
}

int sim_expect_parse(char **w, int n, sim_expect *e, char *err, size_t errsize)
{
	int ok = 0;
	int side;

	memset(e, 0, sizeof *e);
	if (n >= 1 && strcmp(w[0], "delivered") == 0) {
		e->kind = SIM_X_DELIVERED;
		ok = parse_stream_predicate(w, n, e);
	} else if (n >= 1 && strcmp(w[0], "messages") == 0) {
		e->kind = SIM_X_MESSAGES;
		ok = parse_stream_predicate(w, n, e);
	} else if (n == 4 && strcmp(w[0], "direct") == 0 && (side = receiver_of(w[1])) >= 0) {
		e->kind = SIM_X_DIRECT;
		e->side = (uint32_t)side;
		ok = parse_compare(w, n, 2, 0, e);
	} else if (n >= 1 && strcmp(w[0], "ended") == 0) {
		ok = parse_ended(w, n, e);
	} else if (n == 4 && strcmp(w[0], "ended-at") == 0 && (side = side_of(w[1])) >= 0) {
		e->kind = SIM_X_ENDED_AT;
		e->side = (uint32_t)side;
		ok = parse_compare(w, n, 2, 1, e);
	} else if (n >= 1 && strncmp(w[0], "stats.", 6) == 0) {
		ok = parse_stat(w, n, e);
	}
	if (!ok) {
		snprintf(err, errsize, "an expect line is not understood: %s", n >= 1 ? w[0] : "(empty)");
	}
	return ok;
}

static int holds(sim_op op, uint64_t got, uint64_t want)
{
	switch (op) {
	case SIM_OP_EQ:
		return got == want;
	case SIM_OP_GE:
		return got >= want;
	case SIM_OP_LE:
		return got <= want;
	case SIM_OP_GT:
		return got > want;
	case SIM_OP_LT:
		return got < want;
	}
	return 0;
}

/* The number a counting predicate compares. */
static uint64_t counted(const sim_expect *e, const sim_side_result *s)
{
	switch (e->kind) {
	case SIM_X_DELIVERED:
		return s->stream_bytes[e->stream];
	case SIM_X_MESSAGES:
		return s->stream_messages[e->stream];
	case SIM_X_DIRECT:
		return s->direct_handed;
	case SIM_X_ENDED_AT:
		return s->ended_at;
	case SIM_X_STAT: {
		uint64_t a = sim_stat_value(&s->stats, e->stat);
		uint64_t b = e->has_stat2 ? sim_stat_value(&s->stats, e->stat2) : 0u;

		return b > UINT64_MAX - a ? UINT64_MAX : a + b;
	}
	case SIM_X_ENDED:
		break;
	}
	return 0u;
}

static int check_ended(const sim_expect *e, const sim_side_result *s, char *msg, size_t size)
{
	if (s->end != e->end) {
		snprintf(msg, size, "side %u ended as %s, not %s", (unsigned)e->side, END_WORDS[s->end], END_WORDS[e->end]);
		return 0;
	}
	if (e->has_reason && (!s->has_reason || s->reason != e->reason)) {
		snprintf(msg, size, "side %u ended with reason %" PRIu64 ", not %" PRIu64, (unsigned)e->side, s->reason, e->reason);
		return 0;
	}
	return 1;
}

int sim_expect_check(const sim_expect *e, const sim_results *r, char *msg, size_t size)
{
	const sim_side_result *s = &r->side[e->side];
	uint64_t got;

	if (e->kind == SIM_X_ENDED) {
		return check_ended(e, s, msg, size);
	}
	got = counted(e, s);
	if (holds(e->op, got, e->value)) {
		return 1;
	}
	if (e->kind == SIM_X_STAT) {
		if (e->has_stat2) {
			snprintf(msg, size, "expected stats.%c.%s + %s %s %" PRIu64 ", got %" PRIu64,
				e->side == 0u ? 'c' : 's', sim_stat_name(e->stat), sim_stat_name(e->stat2),
				OP_WORDS[e->op], e->value, got);
		} else {
			snprintf(msg, size, "expected stats.%c.%s %s %" PRIu64 ", got %" PRIu64,
				e->side == 0u ? 'c' : 's', sim_stat_name(e->stat), OP_WORDS[e->op], e->value, got);
		}
		return 0;
	}
	snprintf(msg, size, "expected %s of side %u (stream %u) %s %" PRIu64 ", got %" PRIu64,
		e->kind == SIM_X_DELIVERED ? "delivered bytes" : e->kind == SIM_X_MESSAGES ? "messages"
			: e->kind == SIM_X_DIRECT ? "direct messages" : "ended-at",
		(unsigned)e->side, (unsigned)e->stream, OP_WORDS[e->op], e->value, got);
	return 0;
}
