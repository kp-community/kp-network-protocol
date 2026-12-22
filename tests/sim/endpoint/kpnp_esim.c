/* SPDX-License-Identifier: GPL-2.0-or-later */
/* kpnp-esim: runs a scenario of the endpoint simulator (esim_scenario.h describes the file, esim_world.h the run
   and its oracles).

     kpnp-esim run <scenario> [--trace <file>] [--update-hash]

   Exits 0 when every oracle, every expect line and the hash line hold, 1 when one does not, and 2 for a bad
   command or scenario. A scenario whose hash is pending fails and prints the hash of its run. --trace writes the
   trace (and, when the hash differs and the file held an earlier trace, prints the first line that changed).
   --update-hash writes the hash of a run that passed into the scenario file. */

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esim_world.h"
#include "sim_file.h"

#define EXIT_USAGE 2
#define SHOWN 200

typedef struct args {
	const char *scenario;
	const char *trace;
	int update;
} args;

/* Line number (from 1) of buf, printed after label. */
static void show(const char *label, const uint8_t *buf, size_t len, size_t number)
{
	size_t at = 0u;
	size_t end;

	for (; number > 1u && at < len; at++) {
		number -= buf[at] == '\n' ? 1u : 0u;
	}
	for (end = at; end < len && buf[end] != '\n'; end++) {
	}
	printf("  %s: %.*s\n", label, end - at > SHOWN ? SHOWN : (int)(end - at), (const char *)buf + at);
}

/* Writes the scenario again with "hash: <hex>" in place of its hash line, or at its end. */
static int write_hash(const char *path, const char *hex)
{
	size_t len = 0u;
	uint8_t *text = sim_file_read(path, &len);
	char *copy;
	size_t keep;
	size_t after;
	size_t n = 0u;
	int ok;

	if (text == NULL) {
		return 0;
	}
	for (keep = 0u; keep < len; keep++) {
		if ((keep == 0u || text[keep - 1u] == '\n') && strncmp((const char *)text + keep, "hash:", 5u) == 0) {
			break;
		}
	}
	for (after = keep; after < len && text[after] != '\n'; after++) {
	}
	copy = malloc(len + ESIM_HASH_BYTES + 16u);
	if (copy == NULL) {
		free(text);
		return 0;
	}
	memcpy(copy, text, keep);
	n = keep;
	if (keep == len && len != 0u && text[len - 1u] != '\n') {
		copy[n++] = '\n';
	}
	n += (size_t)snprintf(copy + n, ESIM_HASH_BYTES + 8u, "hash: %s", hex);
	if (after < len) {
		memcpy(copy + n, text + after, len - after);
		n += len - after;
	} else {
		copy[n++] = '\n';
	}
	ok = sim_file_write(path, (const uint8_t *)copy, n);
	free(copy);
	free(text);
	return ok;
}

static int hash_holds(const args *a, const esim_scenario *sc, const esim_report *rep, const uint8_t *old,
	size_t old_len)
{
	size_t at;

	if (a->update) {
		printf("hash: %s\n", rep->hash);
		return write_hash(a->scenario, rep->hash);
	}
	if (sc->hash[0] == '\0') {
		printf("hash pending: the run gives %s\n", rep->hash);
		return 0;
	}
	if (strcmp(sc->hash, rep->hash) == 0) {
		return 1;
	}
	printf("hash differs: the scenario has %s, the run gives %s\n", sc->hash, rep->hash);
	if (old != NULL && sim_trace_first_diff(old, old_len, rep->trace, rep->trace_len, &at)) {
		printf(" the trace differs from the last one at line %zu:\n", at);
		show("was", old, old_len, at);
		show("now", rep->trace, rep->trace_len, at);
	}
	return 0;
}

static int run_scenario(const args *a)
{
	static esim_scenario sc;
	esim_report rep;
	char err[256];
	uint8_t *old = NULL;
	size_t old_len = 0u;
	int code = 1;

	if (!esim_scenario_load(a->scenario, &sc, err, sizeof err)) {
		fprintf(stderr, "kpnp-esim: %s: %s\n", a->scenario, err);
		return EXIT_USAGE;
	}
	if (a->trace != NULL) {
		old = sim_file_read(a->trace, &old_len);
	}
	esim_execute(&sc, &rep);
	if (a->trace != NULL && rep.trace != NULL && !sim_file_write(a->trace, rep.trace, rep.trace_len)) {
		fprintf(stderr, "kpnp-esim: cannot write %s\n", a->trace);
	}
	if (rep.status != ESIM_OK) {
		printf("esim %s: FAILED: %s\n  hash %s\n", sc.name, rep.text, rep.hash);
	} else if (hash_holds(a, &sc, &rep, old, old_len)) {
		code = 0;
	}
	printf("esim %s: %s (%" PRIu64 " events, %" PRIu64 " datagrams)\n", sc.name, code == 0 ? "ok" : "FAILED",
		rep.events, rep.datagrams);
	free(old);
	free(rep.trace);
	return code;
}

int main(int argc, char **argv)
{
	args a;
	int i;

	memset(&a, 0, sizeof a);
	for (i = 2; i < argc; i++) {
		if (strcmp(argv[i], "--trace") == 0 && i + 1 < argc) {
			a.trace = argv[++i];
		} else if (strcmp(argv[i], "--update-hash") == 0) {
			a.update = 1;
		} else if (a.scenario == NULL) {
			a.scenario = argv[i];
		} else {
			a.scenario = NULL;
			break;
		}
	}
	if (argc < 3 || strcmp(argv[1], "run") != 0 || a.scenario == NULL) {
		fprintf(stderr, "usage: kpnp-esim run <scenario> [--trace <file>] [--update-hash]\n");
		return EXIT_USAGE;
	}
	return run_scenario(&a);
}
