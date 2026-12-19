/* SPDX-License-Identifier: GPL-2.0-or-later */
/* names_cli: the parsers of the names component, for tests/unit/names_cross.py. Reads lines "<kind> <hex>" from
   standard input (the text is hex, so the text mode of a stream changes nothing) and prints one line for each:
   the result code; for E, then the draft flag and the prefix length; for P, then the file type in hex, or "-"
   when the path was refused. Kinds: N a name (6.1), E an extension name (4.7), G a game directory (7.1), P a
   manifest path (12.1) and then the checks of 12.5. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "base/kpnp_names.h"
#include "kpnp_test_hex.h"

#define TEXT_MAX 512u

/* The bytes of the hex text (an even number of digits); false when it is not that or too long. */
static bool unhex(const char *hex, uint8_t *out, size_t *n)
{
	size_t len = strcspn(hex, "\r\n");
	size_t i;

	if (len % 2u != 0u || len / 2u > TEXT_MAX) {
		return false;
	}
	for (i = 0; i < len / 2u; i++) {
		int hi = kpnp_test_hex_value((unsigned char)hex[2u * i]);
		int lo = kpnp_test_hex_value((unsigned char)hex[2u * i + 1u]);

		if (hi < 0 || lo < 0) {
			return false;
		}
		out[i] = (uint8_t)(hi * 16 + lo);
	}
	*n = len / 2u;
	return true;
}

static void print_hex(kpnp_span s)
{
	size_t i;

	for (i = 0; i < s.n; i++) {
		printf("%02x", (unsigned)s.p[i]);
	}
}

static void run_ext(kpnp_span s)
{
	kpnp_ext_name e;
	kpnp_result r = kpnp_ext_name_parse(s, &e);

	if (r == KPNP_OK) {
		printf("%d %u %u\n", (int)r, (unsigned)e.draft, (unsigned)e.prefix_len);
	} else {
		printf("%d\n", (int)r);
	}
}

static void run_path(kpnp_span s)
{
	kpnp_manifest_path m;
	kpnp_path p;
	kpnp_span type = kpnp_span_of(NULL, 0);
	kpnp_result r = kpnp_manifest_path_parse(s, &m);

	if (r == KPNP_OK) {
		r = kpnp_path_check(&m, &p);
	}
	if (r == KPNP_OK) {
		r = kpnp_path_file_type(&p, &type);
	}
	printf("%d ", (int)r);
	if (r == KPNP_OK) {
		print_hex(type);
	} else {
		printf("-");
	}
	printf("\n");
}

static bool run_line(const char *line)
{
	uint8_t text[TEXT_MAX];
	size_t n = 0;
	kpnp_span s;
	kpnp_name name;
	kpnp_gamedir dir;

	if (line[0] == '\0' || line[1] != ' ' || !unhex(line + 2, text, &n)) {
		return false;
	}
	s = kpnp_span_of(text, n);
	switch (line[0]) {
	case 'N':
		printf("%d\n", (int)kpnp_name_parse(s, &name));
		return true;
	case 'E':
		run_ext(s);
		return true;
	case 'G':
		printf("%d\n", (int)kpnp_gamedir_parse(s, &dir));
		return true;
	case 'P':
		run_path(s);
		return true;
	default:
		return false;
	}
}

int main(void)
{
	char line[2u * TEXT_MAX + 8u];

	while (fgets(line, (int)sizeof line, stdin) != NULL) {
		if (!run_line(line)) {
			fprintf(stderr, "names_cli: a line it cannot read\n");
			return 2;
		}
	}
	return 0;
}
