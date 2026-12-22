/* SPDX-License-Identifier: GPL-2.0-or-later */
/* kpnp-sim: runs a scenario of the delivery simulator (tests/sim/sim_scenario.h describes the file).

     kpnp-sim run <scenario> [--trace <file>] [--update-hash]
     kpnp-sim bench <scenario> [<runs>]

   run: exits 0 when every oracle, every expect line and the hash line hold, 1 when one does not, 2 for a bad
   command or scenario, and 77 when the delivery object cannot run yet. A scenario whose hash line says pending,
   or that has none, fails and prints its hash: the lead fixes it at merge. --trace writes the trace; when the hash differs and the file was there before the
   run, the first line at which the new trace differs from the old one is printed. --update-hash writes the hash of
   a run that passed into the scenario file: only the lead does this, after reading the difference of the traces. */

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "sim_file.h"
#include "sim_hashline.h"
#include "sim_world.h"

#define EXIT_USAGE 2
#define DEFAULT_BENCH_RUNS 10u

typedef struct options {
	const char *scenario;
	const char *trace_path;
	int update_hash;
	unsigned runs;
} options;

static int load(const char *path, sim_scenario *sc)
{
	char err[256];

	if (!sim_scenario_load(path, sc, err, sizeof err)) {
		fprintf(stderr, "kpnp-sim: %s: %s\n", path, err);
		return 0;
	}
	return 1;
}

static int cmd_run(const options *opt)
{
	sim_scenario sc;
	sim_report rep;
	uint8_t *old = NULL;
	size_t old_len = 0u;
	int code;

	if (!load(opt->scenario, &sc)) {
		return EXIT_USAGE;
	}
	if (opt->trace_path != NULL) {
		old = sim_file_read(opt->trace_path, &old_len);
	}
	sim_execute(&sc, &rep);
	if (opt->trace_path != NULL && rep.trace != NULL && !sim_file_write(opt->trace_path, rep.trace, rep.trace_len)) {
		fprintf(stderr, "kpnp-sim: cannot write %s\n", opt->trace_path);
	}
	if (rep.advisories != 0u) {
		printf("sim %s: note: %zu SHOULD not kept, the first: %s\n", sc.name, rep.advisories, rep.advisory);
	}
	if (rep.status == SIM_SKIPPED) {
		printf("sim %s: skipped: %s\n", sc.name, rep.text);
		code = SIM_SKIPPED;
	} else if (rep.status != SIM_OK) {
		printf("sim %s: FAILED: %s\n  hash %s, %" PRIu64 " events, %" PRIu64 " datagrams\n", sc.name, rep.text, rep.hash,
			rep.events, rep.datagrams);
		code = SIM_FAILED;
	} else {
		sim_hash_run h;

		h.scenario = opt->scenario;
		h.want = sc.hash;
		h.got = rep.hash;
		h.update = opt->update_hash;
		h.old = old;
		h.old_len = old_len;
		h.now = rep.trace;
		h.now_len = rep.trace_len;
		code = sim_hash_judge(&h) ? 0 : SIM_FAILED;
		printf("sim %s: %s (%" PRIu64 " events, %" PRIu64 " datagrams)\n", sc.name, code == 0 ? "ok" : "FAILED", rep.events,
			rep.datagrams);
	}
	free(old);
	free(rep.trace);
	return code;
}

/* Runs the scenario several times and says how long that took (the only use of a real clock, outside the run). */
static int cmd_bench(const options *opt)
{
	sim_scenario sc;
	sim_report rep;
	clock_t begin;
	unsigned i;
	uint64_t events = 0u;
	long ms;

	if (!load(opt->scenario, &sc)) {
		return EXIT_USAGE;
	}
	begin = clock();
	for (i = 0u; i < opt->runs; i++) {
		sim_execute(&sc, &rep);
		events += rep.events;
		free(rep.trace);
		if (rep.status != SIM_OK) {
			printf("sim %s: %s: %s\n", sc.name, rep.status == SIM_SKIPPED ? "skipped" : "FAILED", rep.text);
			return rep.status;
		}
	}
	ms = (long)((clock() - begin) * 1000 / CLOCKS_PER_SEC);
	printf("sim %s: %u runs, %" PRIu64 " events, %ld ms\n", sc.name, opt->runs, events, ms);
	return 0;
}

static int parse_options(int argc, char **argv, options *opt)
{
	int i;

	memset(opt, 0, sizeof *opt);
	opt->runs = DEFAULT_BENCH_RUNS;
	for (i = 2; i < argc; i++) {
		if (strcmp(argv[i], "--trace") == 0 && i + 1 < argc) {
			opt->trace_path = argv[++i];
		} else if (strcmp(argv[i], "--update-hash") == 0) {
			opt->update_hash = 1;
		} else if (opt->scenario == NULL) {
			opt->scenario = argv[i];
		} else if (atoi(argv[i]) > 0) {
			opt->runs = (unsigned)atoi(argv[i]);
		} else {
			return 0;
		}
	}
	return opt->scenario != NULL;
}

int main(int argc, char **argv)
{
	options opt;

	if (argc < 3 || !parse_options(argc, argv, &opt)) {
		fprintf(stderr, "usage: kpnp-sim run <scenario> [--trace <file>] [--update-hash]\n"
			"       kpnp-sim bench <scenario> [<runs>]\n");
		return EXIT_USAGE;
	}
	if (strcmp(argv[1], "run") == 0) {
		return cmd_run(&opt);
	}
	if (strcmp(argv[1], "bench") == 0) {
		return cmd_bench(&opt);
	}
	fprintf(stderr, "kpnp-sim: unknown command %s\n", argv[1]);
	return EXIT_USAGE;
}
