/* SPDX-License-Identifier: GPL-2.0-or-later */
/* kpnp-peer's command line (peer.h):
     kpnp-peer serve   [--port N] [--seconds N] [--files N] [--seed N] [--classes classic|kingpin] [--log FILE]
                       [--level-change] [--restart] [--starve]
     kpnp-peer connect [--port N] [--seconds N] [--files N] [--seed N] [--classes classic|kingpin]
                       [--judge world|connection] [--judge-seed N] [--judge-shift N] [--rate N] [--max-entities N]
                       [--max-classes N] [--history N] [--max-parts N] [--log FILE] [--demo FILE] [--level-change]
                       [--restart]
     kpnp-peer pair    [--clients N] [--seconds N] [--files N] [--seed N] [--classes classic|kingpin] [--judge-seed N]
                       [--judge-shift N] [--rate N] [--max-entities N] [--max-classes N] [--history N]
                       [--max-parts N] [--link NAME] [--log FILE] [--demo FILE] [--level-change] [--restart]
                       [--starve]
   --classes kingpin declares old_origin of "kp.entity" a fresh field and one entity in eight of the world's movers,
   chosen by the seed, as the class "kp.beam"; classic (the default) declares neither.
   The limits a client states are refused outside the range 4.5 gives them: --max-entities and --max-classes 1 to
   4294967295, --history 16 to 1024, --max-parts 1 to 255.
   Exit status: 0 pass, 1 fail, 2 a command line refused, 3 a run that could not start (a socket, the log
   file or memory). The log is JSON lines, on standard
   output unless --log names a file. */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "peer.h"

#define DEFAULT_PORT 31510u
#define DEFAULT_SECONDS 10u
#define SECONDS_MAX 86400u

/* The options each role takes, as flag bits. */
enum {
	OPT_PORT = 1u << 0,
	OPT_CLIENTS = 1u << 1,
	OPT_SECONDS = 1u << 2,
	OPT_FILES = 1u << 3,
	OPT_SEED = 1u << 4,
	OPT_LINK = 1u << 5,
	OPT_DEMO = 1u << 6,
	OPT_LOG = 1u << 7,
	OPT_LEVEL_CHANGE = 1u << 8,
	OPT_RESTART = 1u << 9,
	OPT_JUDGE = 1u << 10,
	OPT_JUDGE_SEED = 1u << 11,
	OPT_JUDGE_SHIFT = 1u << 12,
	OPT_RATE = 1u << 13,
	OPT_STARVE = 1u << 14,
	OPT_CLASSES = 1u << 15,
	OPT_MAX_ENTITIES = 1u << 16,
	OPT_MAX_CLASSES = 1u << 17,
	OPT_HISTORY = 1u << 18,
	OPT_MAX_PARTS = 1u << 19
};

/* The options of a client's stated limits (4.5). */
#define OPT_LIMITS (OPT_MAX_ENTITIES | OPT_MAX_CLASSES | OPT_HISTORY | OPT_MAX_PARTS)

static const struct opt_def {
	const char *name;
	uint32_t bit;
	bool takes_value;
} opt_defs[] = {
	{ "--port", OPT_PORT, true },
	{ "--clients", OPT_CLIENTS, true },
	{ "--seconds", OPT_SECONDS, true },
	{ "--files", OPT_FILES, true },
	{ "--seed", OPT_SEED, true },
	{ "--link", OPT_LINK, true },
	{ "--demo", OPT_DEMO, true },
	{ "--log", OPT_LOG, true },
	{ "--level-change", OPT_LEVEL_CHANGE, false },
	{ "--restart", OPT_RESTART, false },
	{ "--judge", OPT_JUDGE, true },
	{ "--judge-seed", OPT_JUDGE_SEED, true },
	{ "--judge-shift", OPT_JUDGE_SHIFT, true },
	{ "--rate", OPT_RATE, true },
	{ "--starve", OPT_STARVE, false },
	{ "--classes", OPT_CLASSES, true },
	{ "--max-entities", OPT_MAX_ENTITIES, true },
	{ "--max-classes", OPT_MAX_CLASSES, true },
	{ "--history", OPT_HISTORY, true },
	{ "--max-parts", OPT_MAX_PARTS, true }
};

static const struct role_def {
	const char *name;
	peer_role role;
	uint32_t allowed;
} role_defs[] = {
	{ "serve", PEER_SERVE,
		OPT_PORT | OPT_SECONDS | OPT_FILES | OPT_SEED | OPT_LOG | OPT_LEVEL_CHANGE | OPT_RESTART | OPT_STARVE |
			OPT_CLASSES },
	{ "connect", PEER_CONNECT,
		OPT_PORT | OPT_SECONDS | OPT_FILES | OPT_SEED | OPT_LOG | OPT_DEMO | OPT_LEVEL_CHANGE | OPT_RESTART |
			OPT_JUDGE | OPT_JUDGE_SEED | OPT_JUDGE_SHIFT | OPT_RATE | OPT_CLASSES | OPT_LIMITS },
	{ "pair", PEER_PAIR,
		OPT_CLIENTS | OPT_SECONDS | OPT_FILES | OPT_SEED | OPT_LINK | OPT_LOG | OPT_DEMO | OPT_LEVEL_CHANGE |
			OPT_RESTART | OPT_JUDGE_SEED | OPT_JUDGE_SHIFT | OPT_RATE | OPT_STARVE | OPT_CLASSES | OPT_LIMITS }
};

/* text as a whole decimal number in [lo, hi]. */
static bool number(const char *text, uint64_t lo, uint64_t hi, uint64_t *out)
{
	char *end = NULL;
	unsigned long long v;

	if (text[0] < '0' || text[0] > '9') {
		return false;
	}
	errno = 0;
	v = strtoull(text, &end, 10);
	if (errno != 0 || *end != '\0' || v < lo || v > hi) {
		return false;
	}
	*out = (uint64_t)v;
	return true;
}

/* Whether bit is one of the limits a client states; if so its value into o, *ok false when it is not a number in
   the range 4.5 gives that limit. */
static bool apply_limit(peer_opts *o, uint32_t bit, const char *value, bool *ok)
{
	static const struct limit_def {
		uint32_t bit;
		uint64_t lo;
		uint64_t hi;
	} defs[] = {
		{ OPT_MAX_ENTITIES, 1u, KPNP_CLIENT_LIMIT_MAX },
		{ OPT_MAX_CLASSES, 1u, KPNP_CLIENT_LIMIT_MAX },
		{ OPT_HISTORY, KPNP_HISTORY_MIN, KPNP_HISTORY_MAX },
		{ OPT_MAX_PARTS, 1u, KPNP_MAX_PARTS_MAX }
	};
	uint32_t *const to[] = { &o->max_entities, &o->max_classes, &o->history, &o->max_parts };
	uint64_t v = 0u;
	size_t k;

	for (k = 0u; k < sizeof defs / sizeof defs[0]; k++) {
		if (defs[k].bit == bit) {
			*ok = number(value, defs[k].lo, defs[k].hi, &v);
			*to[k] = (uint32_t)v; /* at most KPNP_CLIENT_LIMIT_MAX, which a uint32_t holds */
			return true;
		}
	}
	return false;
}

/* Whether bit is a numeric option; if so its value into o, *ok false when it is not a number in range (the parse
   then fails, so what was stored does not matter). */
static bool apply_number(peer_opts *o, uint32_t bit, const char *value, bool *ok)
{
	uint64_t v = 0u;

	*ok = true;
	switch (bit) {
	case OPT_PORT:
		/* a server asks for any port with 0; a client needs the server's */
		*ok = number(value, o->role == PEER_CONNECT ? 1u : 0u, UINT16_MAX, &v);
		o->port = (uint16_t)v;
		return true;
	case OPT_CLIENTS:
		*ok = number(value, 1u, PEER_SLOTS, &v);
		o->clients = (uint32_t)v;
		return true;
	case OPT_SECONDS:
		*ok = number(value, 1u, SECONDS_MAX, &v);
		o->seconds = (uint32_t)v;
		return true;
	case OPT_FILES:
		*ok = number(value, 0u, PEER_FILES_MAX, &v);
		o->files = (uint32_t)v;
		return true;
	case OPT_SEED:
		*ok = number(value, 0u, UINT64_MAX, &o->seed);
		return true;
	case OPT_JUDGE_SEED:
		*ok = number(value, 0u, UINT64_MAX, &o->judge_seed);
		return true;
	case OPT_RATE:
		*ok = number(value, 1u, UINT32_MAX, &v);
		o->rate = (uint32_t)v;
		return true;
	case OPT_JUDGE_SHIFT:
		*ok = number(value, 0u, 255u, &v);
		o->judge_shift = (uint32_t)v;
		return true;
	default:
		return apply_limit(o, bit, value, ok);
	}
}

/* Whether bit is an option whose value is a word; if so its value into o, *ok false with the reason in *why when it
   is not one the option takes. */
static bool apply_word(peer_opts *o, uint32_t bit, const char *value, bool *ok, const char **why)
{
	switch (bit) {
	case OPT_JUDGE:
		*why = "--judge takes world or connection";
		o->connection_only = value != NULL && strcmp(value, "connection") == 0;
		*ok = o->connection_only || (value != NULL && strcmp(value, "world") == 0);
		return true;
	case OPT_CLASSES:
		*why = "--classes takes classic or kingpin";
		o->classes = value != NULL && strcmp(value, "kingpin") == 0 ? PEER_CLASSES_KINGPIN : PEER_CLASSES_CLASSIC;
		*ok = o->classes == PEER_CLASSES_KINGPIN || (value != NULL && strcmp(value, "classic") == 0);
		return true;
	case OPT_LINK:
		*why = "not a link profile";
		o->link = value;
		*ok = peer_link(value) != NULL;
		return true;
	default:
		return false;
	}
}

/* One option with its value (NULL for a flag) into o. */
static bool apply(peer_opts *o, const struct opt_def *d, const char *value, const char **why)
{
	bool ok = false;

	*why = "a value is not a number in range";
	if (apply_number(o, d->bit, value, &ok) || apply_word(o, d->bit, value, &ok, why)) {
		return ok;
	}
	switch (d->bit) {
	case OPT_DEMO:
		o->demo = value;
		return true;
	case OPT_LOG:
		o->log = value;
		return true;
	case OPT_LEVEL_CHANGE:
		o->level_change = true;
		return true;
	case OPT_RESTART:
		o->restart = true;
		return true;
	case OPT_STARVE:
		o->starve = true;
		return true;
	default:
		return false;
	}
}

static const struct opt_def *find_opt(const char *name)
{
	size_t k;

	for (k = 0u; k < sizeof opt_defs / sizeof opt_defs[0]; k++) {
		if (strcmp(opt_defs[k].name, name) == 0) {
			return &opt_defs[k];
		}
	}
	return NULL;
}

static const struct role_def *find_role(const char *name)
{
	size_t k;

	for (k = 0u; k < sizeof role_defs / sizeof role_defs[0]; k++) {
		if (strcmp(role_defs[k].name, name) == 0) {
			return &role_defs[k];
		}
	}
	return NULL;
}

/* The options of a role before its command line: the defaults. */
static void opts_default(peer_opts *o, peer_role role)
{
	memset(o, 0, sizeof *o);
	o->role = role;
	o->port = role == PEER_PAIR ? 0u : (uint16_t)DEFAULT_PORT;
	o->clients = 1u;
	o->seconds = DEFAULT_SECONDS;
	o->seed = 1u;
	o->max_entities = PEER_MAX_ENTITIES;
	o->max_classes = PEER_MAX_CLASSES;
	o->history = PEER_HISTORY;
	o->max_parts = PEER_MAX_PARTS;
}

bool peer_opts_parse(int argc, char **argv, peer_opts *o, const char **why)
{
	const struct role_def *role;
	uint32_t seen = 0u;
	int i;

	memset(o, 0, sizeof *o);
	if (argc < 2) {
		*why = "no command";
		return false;
	}
	role = find_role(argv[1]);
	if (role == NULL) {
		*why = "not a command: serve, connect or pair";
		return false;
	}
	opts_default(o, role->role);
	for (i = 2; i < argc; i++) {
		const struct opt_def *d = find_opt(argv[i]);
		const char *value = NULL;

		if (d == NULL || (d->bit & role->allowed) == 0u || (d->bit & seen) != 0u) {
			*why = "an option this command does not take, or one given twice";
			return false;
		}
		seen |= d->bit;
		if (d->takes_value) {
			if (++i >= argc) {
				*why = "an option has no value";
				return false;
			}
			value = argv[i];
		}
		if (!apply(o, d, value, why)) {
			return false;
		}
	}
	if ((seen & OPT_JUDGE_SEED) == 0u) {
		o->judge_seed = o->seed;
	}
	*why = "";
	return true;
}

int main(int argc, char **argv)
{
	peer_opts o;
	peer_log *l;
	const char *why = "";
	int rc;

	if (!peer_opts_parse(argc, argv, &o, &why)) {
		(void)fprintf(stderr, "kpnp-peer: %s\nusage: kpnp-peer serve|connect|pair [options]\n", why);
		return 2;
	}
	l = peer_log_open(o.log);
	if (l == NULL) {
		(void)fprintf(stderr, "kpnp-peer: the log file cannot be opened\n");
		return 3;
	}
	if (o.role == PEER_SERVE) {
		rc = peer_serve(&o, l);
	} else if (o.role == PEER_CONNECT) {
		rc = peer_connect(&o, l);
	} else {
		rc = peer_pair(&o, l);
	}
	peer_log_close(l, rc == 0, rc == 0 ? "pass" : (rc == 3 ? "could not start" : "fail"));
	return rc;
}
