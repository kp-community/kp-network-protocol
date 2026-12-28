/* SPDX-License-Identifier: GPL-2.0-or-later */
/* kpnp-esim: runs a scenario of the endpoint simulator (esim_scenario.h describes the file, esim_world.h the run
   and its oracles).

     kpnp-esim run <scenario> [--trace <file>] [--update-hash] [--due-only] [--wake-oracle <n>]
     kpnp-esim lab <scenario> [--json <file>] [--ticks <file>] [--capture <file> --capture-peers <n>]
                              [--time 0|1] [--judge 0|1] [--trace 0|1] [--alloc plain|test] [--pin <cpu>]

   "run" exits 0 when every oracle, every expect line and the hash line hold, 1 when one does not, and 2 for a bad
   command or scenario. A scenario whose hash is pending fails and prints the hash of its run. --trace writes the
   trace (and, when the hash differs and the file held an earlier trace, prints the first line that changed).
   --update-hash writes the hash of a run that passed into the scenario file. --due-only polls only the server's
   connections its due list names, with no probe of the others, against the same hash. --wake-oracle <n> compares the
   server's wake time and due list with a scan of every connection each n of the server's polls, datagrams, events
   taken, closes and cancels (0, the default: never); a difference fails the run, and the hash is the one a run
   without it has.

   "lab" runs the scenario to measure the library (esim_lab.h): it checks the oracles and the expect lines, prints
   the hash of the trace when the trace is on, and does not compare it with the hash line (a lab scene may say
   "hash: pending"). It exits 0 when they hold, 1 when one does not (a results or side file that cannot be written
   is one), 2 for a bad command or scenario, a pin the system refuses or --ticks without --time 1. By default the
   calls are not timed, the judge and the trace are on, the test allocator is used and the process is not pinned.
   --json writes the figures of the run (tests/perf/lab/results-schema.md), --ticks the per-tick side file. */

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esim_lab.h"
#include "esim_world.h"
#include "sim_file.h"
#include "sim_hashline.h"

#define EXIT_USAGE 2
#define USAGE \
	"usage: kpnp-esim run <scenario> [--trace <file>] [--update-hash] [--due-only] [--wake-oracle <n>]\n" \
	"       kpnp-esim lab <scenario> [--json <file>] [--ticks <file>] [--capture <file> --capture-peers <n>]\n" \
	"                                [--time 0|1] [--judge 0|1] [--trace 0|1] [--alloc plain|test] [--pin <cpu>]\n"

typedef struct args {
	const char *scenario;
	const char *trace;
	int update;
	bool due_only;
	uint32_t wake_oracle;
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
	esim_execute(&sc, a->due_only, a->wake_oracle, &rep);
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

/* ---- lab ---- */

/* A switch's value, 0 or 1: false (with a message) for anything else. */
static bool flag_of(const char *name, const char *v, bool *out)
{
	if (strcmp(v, "0") != 0 && strcmp(v, "1") != 0) {
		fprintf(stderr, "kpnp-esim: %s takes 0 or 1, not %s\n", name, v);
		return false;
	}
	*out = v[0] == '1';
	return true;
}

static bool count_of(const char *name, const char *v, uint32_t *out)
{
	char *end = NULL;
	unsigned long n = strtoul(v, &end, 10);

	if (v[0] == '\0' || *end != '\0' || n >= UINT32_MAX) {
		fprintf(stderr, "kpnp-esim: %s takes a number, not %s\n", name, v);
		return false;
	}
	*out = (uint32_t)n;
	return true;
}

/* One option of the lab command and its value (the next word) into cfg: false when it is not one or its value is
   bad (a message is printed). */
static bool lab_option(esim_lab_cfg *cfg, const char *name, const char *v)
{
	if (strcmp(name, "--json") == 0) {
		cfg->json_path = v;
	} else if (strcmp(name, "--ticks") == 0) {
		cfg->ticks_path = v;
	} else if (strcmp(name, "--capture") == 0) {
		cfg->capture_path = v;
	} else if (strcmp(name, "--capture-peers") == 0) {
		return count_of(name, v, &cfg->capture_peers);
	} else if (strcmp(name, "--pin") == 0) {
		return count_of(name, v, &cfg->pin_cpu);
	} else if (strcmp(name, "--time") == 0) {
		return flag_of(name, v, &cfg->time);
	} else if (strcmp(name, "--judge") == 0) {
		return flag_of(name, v, &cfg->judge);
	} else if (strcmp(name, "--trace") == 0) {
		return flag_of(name, v, &cfg->trace);
	} else if (strcmp(name, "--alloc") == 0) {
		bool plain = strcmp(v, "plain") == 0;

		cfg->plain_alloc = plain;
		if (!plain && strcmp(v, "test") != 0) {
			fprintf(stderr, "kpnp-esim: --alloc takes plain or test, not %s\n", v);
			return false;
		}
	} else {
		fprintf(stderr, "kpnp-esim: unknown option %s\n", name);
		return false;
	}
	return true;
}

static bool lab_args(int argc, char **argv, const char **scenario, esim_lab_cfg *cfg)
{
	int i;

	memset(cfg, 0, sizeof *cfg);
	cfg->pin_cpu = UINT32_MAX;
	cfg->judge = true;
	cfg->trace = true;
	*scenario = NULL;
	for (i = 2; i < argc; i++) {
		if (argv[i][0] != '-' && *scenario == NULL) {
			*scenario = argv[i];
		} else if (i + 1 < argc && argv[i][0] == '-') {
			if (!lab_option(cfg, argv[i], argv[i + 1])) {
				return false;
			}
			i++;
		} else {
			return false;
		}
	}
	return *scenario != NULL && (cfg->capture_path == NULL || cfg->capture_peers != 0u);
}

static int lab_scenario(const char *path, const esim_lab_cfg *cfg)
{
	static esim_scenario sc;
	esim_report rep;
	char err[256];
	int code;

	if (!esim_scenario_load(path, &sc, err, sizeof err)) {
		fprintf(stderr, "kpnp-esim: %s: %s\n", path, err);
		return EXIT_USAGE;
	}
	if (cfg->plain_alloc && sc.world.on == 0u) {
		fprintf(stderr, "kpnp-esim: --alloc plain needs a scenario with a world: line\n");
		return EXIT_USAGE;
	}
	if (cfg->ticks_path != NULL && !cfg->time) {
		fprintf(stderr, "kpnp-esim: --ticks needs --time 1 (the side file holds the timed phases)\n");
		return EXIT_USAGE;
	}
	if (cfg->pin_cpu != UINT32_MAX && !lab_pin_to_cpu(cfg->pin_cpu)) {
		fprintf(stderr, "kpnp-esim: cannot pin to processor %u\n", (unsigned)cfg->pin_cpu);
		return EXIT_USAGE;
	}
	esim_execute_lab(&sc, cfg, &rep);
	if (rep.status != ESIM_OK) {
		printf("esim %s: FAILED: %s\n", sc.name, rep.text);
	}
	if (cfg->trace) {
		printf("esim %s: hash %s\n", sc.name, rep.hash);
	}
	code = rep.status == ESIM_OK ? 0 : 1;
	printf("esim %s: %s (%" PRIu64 " events, %" PRIu64 " datagrams)\n", sc.name, code == 0 ? "ok" : "FAILED",
		rep.events, rep.datagrams);
	free(rep.trace);
	return code;
}

/* ---- run ---- */

static int run_command(int argc, char **argv)
{
	args a;
	int i;

	memset(&a, 0, sizeof a);
	for (i = 2; i < argc; i++) {
		if (strcmp(argv[i], "--trace") == 0 && i + 1 < argc) {
			a.trace = argv[++i];
		} else if (strcmp(argv[i], "--update-hash") == 0) {
			a.update = 1;
		} else if (strcmp(argv[i], "--due-only") == 0) {
			a.due_only = true;
		} else if (strcmp(argv[i], "--wake-oracle") == 0 && i + 1 < argc) {
			if (!count_of(argv[i], argv[i + 1], &a.wake_oracle)) {
				return EXIT_USAGE;
			}
			i++;
		} else if (a.scenario == NULL) {
			a.scenario = argv[i];
		} else {
			a.scenario = NULL;
			break;
		}
	}
	if (argc < 3 || a.scenario == NULL) {
		fputs(USAGE, stderr);
		return EXIT_USAGE;
	}
	return run_scenario(&a);
}

int main(int argc, char **argv)
{
	esim_lab_cfg cfg;
	const char *scenario;

	if (argc >= 3 && strcmp(argv[1], "run") == 0) {
		return run_command(argc, argv);
	}
	if (argc >= 3 && strcmp(argv[1], "lab") == 0 && lab_args(argc, argv, &scenario, &cfg)) {
		return lab_scenario(scenario, &cfg);
	}
	fputs(USAGE, stderr);
	return EXIT_USAGE;
}
