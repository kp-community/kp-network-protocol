/* SPDX-License-Identifier: GPL-2.0-or-later */
/* lab_load: the load of two processors and of the whole machine over a time.

     lab_load <cpu> <sibling> <ms>

   Prints three whole percentages on one line, "<cpu> <sibling> <machine>", and exits 0; exits 1 (printing nothing)
   when the load cannot be read, 2 for a bad command. The call takes ms milliseconds. The runner runs it before a
   case, to wait for a quiet processor, and beside the case, to record the load during it. Not part of the library. */

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

#include "lab_clock.h"

#define EXIT_BAD 2

static bool count_of(const char *s, uint32_t *out)
{
	char *end = NULL;
	unsigned long n = strtoul(s, &end, 10);

	if (s[0] == '\0' || *end != '\0' || n > UINT32_MAX) {
		return false;
	}
	*out = (uint32_t)n;
	return true;
}

int main(int argc, char **argv)
{
	uint32_t cpu = 0u;
	uint32_t sibling = 0u;
	uint32_t ms = 0u;
	uint32_t pct[3] = {0u, 0u, 0u};

	if (argc != 4 || !count_of(argv[1], &cpu) || !count_of(argv[2], &sibling) || !count_of(argv[3], &ms)) {
		fprintf(stderr, "usage: lab_load <cpu> <sibling> <ms>\n");
		return EXIT_BAD;
	}
	if (!lab_cpu_load(cpu, sibling, ms, &pct[0], &pct[1], &pct[2])) {
		return 1;
	}
	printf("%" PRIu32 " %" PRIu32 " %" PRIu32 "\n", pct[0], pct[1], pct[2]);
	return 0;
}
