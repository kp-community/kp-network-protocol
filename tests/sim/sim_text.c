/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The words of a scenario file (sim_text.h). */

#include "sim_text.h"

#include <string.h>

#define HASH_HEX_DIGITS 64u

static const char *const OP_WORDS[] = {"=", ">=", "<=", ">", "<"};

int sim_text_blank(char ch)
{
	return ch == ' ' || ch == '\t' || ch == '\r';
}

void sim_text_uncomment(char *line)
{
	char *p = strchr(line, '#');

	if (p != NULL) {
		*p = '\0';
	}
}

int sim_text_words(char *line, char **w, int max)
{
	int n = 0;
	char *p = line;

	while (*p != '\0') {
		while (sim_text_blank(*p)) {
			*p++ = '\0';
		}
		if (*p == '\0') {
			break;
		}
		if (n == max) {
			return -1;
		}
		w[n++] = p;
		while (*p != '\0' && !sim_text_blank(*p)) {
			p++;
		}
	}
	return n;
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

int sim_op_parse(const char *w, sim_op *out)
{
	size_t i;

	for (i = 0u; i < sizeof OP_WORDS / sizeof OP_WORDS[0]; i++) {
		if (strcmp(OP_WORDS[i], w) == 0) {
			*out = (sim_op)i;
			return 1;
		}
	}
	return 0;
}

const char *sim_op_word(sim_op op)
{
	return (size_t)op < sizeof OP_WORDS / sizeof OP_WORDS[0] ? OP_WORDS[op] : "?";
}

int sim_op_holds(sim_op op, uint64_t got, uint64_t want)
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

int sim_text_hash(const char *w, char out[SIM_HASH_TEXT_BYTES])
{
	size_t i;

	if (strcmp(w, "pending") == 0) {
		out[0] = '\0';
		return 1;
	}
	if (strlen(w) != HASH_HEX_DIGITS) {
		return 0;
	}
	for (i = 0u; i < HASH_HEX_DIGITS; i++) {
		if (!((w[i] >= '0' && w[i] <= '9') || (w[i] >= 'a' && w[i] <= 'f'))) {
			return 0;
		}
	}
	memcpy(out, w, HASH_HEX_DIGITS + 1u);
	return 1;
}
