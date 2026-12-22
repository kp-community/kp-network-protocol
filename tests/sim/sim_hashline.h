/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The hash line of a scenario, for both simulators' command lines: judging a run's hash against the line, writing
   the run's hash into the file, and showing where a trace changed. */

#ifndef SIM_HASHLINE_H
#define SIM_HASHLINE_H

#include <stddef.h>
#include <stdint.h>

/* A run that passed every oracle and expect line, and the hash line it is judged against. */
typedef struct sim_hash_run {
	const char *scenario;  /* the scenario file, written again by update */
	const char *want;      /* the scenario's hash: empty when it has no hash line or says pending */
	const char *got;       /* the run's hash */
	int update;            /* write got into the scenario instead of judging */
	const uint8_t *old;    /* the trace of the last run, or NULL */
	size_t old_len;
	const uint8_t *now;    /* the trace of this run */
	size_t now_len;
} sim_hash_run;

/* 1 when the hash line holds, or update wrote it; else 0, with the reason printed and, when an old trace was
   given, its first line that changed. */
int sim_hash_judge(const sim_hash_run *h);

/* Writes the file at path again with "hash: <hex>" in place of its hash line, or at its end: 1, or 0. */
int sim_hash_line_write(const char *path, const char *hex);

/* Prints line number (from 1) of buf after label, cut at 200 bytes. */
void sim_hash_show_line(const char *label, const uint8_t *buf, size_t len, size_t number);

#endif /* SIM_HASHLINE_H */
