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
#include "sim_hashline.h"

#define EXIT_USAGE 2

typedef struct args {
	const char *scenario;
	const char *trace;
	int update;
} args;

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
	} else {
		sim_hash_run h;

		h.scenario = a->scenario;
		h.want = sc.hash;
		h.got = rep.hash;
		h.update = a->update;
		h.old = old;
		h.old_len = old_len;
		h.now = rep.trace;
		h.now_len = rep.trace_len;
		code = sim_hash_judge(&h) ? 0 : 1;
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
