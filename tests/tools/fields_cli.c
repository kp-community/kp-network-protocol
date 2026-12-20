/* SPDX-License-Identifier: GPL-2.0-or-later */
/* fields_cli: the integer fields of codec/kpnp_fields.h, for tests/unit/fields_cross.py. Reads one line a case from
   standard input and prints one line for each. A field is form 0 of encoding enc and param, with a registry entry
   of type integer that states the default, the minimum and the maximum given (a "-" for one it does not state).
     R enc param entries max_entities default min max start hex   reads the value in hex against start:
                                                                   "<result> <value>", or "<result> -"
     W enc param default min max start value                      writes value against start:
                                                                   "<result> <hex>", or "<result> -"
   Numbers are decimal; start and value are unsigned 64-bit numbers; default, min and max are signed 32-bit. The
   start of a field with a default is the caller's to give (default * d): the field only says that it has one. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "base/kpnp_bytes.h"
#include "codec/kpnp_fields.h"
#include "kpnp/registry.h"
#include "kpnp_test_hex.h"

#define HEX_MAX 64u

/* The field of the case: enc, param, entries, and the optional default and range. */
typedef struct spec {
	kpnp_reg_name reg;
	kpnp_lfield f;
} spec;

/* A signed 32-bit number, or "-" for none. */
static bool read_opt(const char **p, int32_t *v, bool *present)
{
	char *end;
	long x;

	while (**p == ' ') {
		(*p)++;
	}
	if (**p == '-' && ((*p)[1] == ' ' || (*p)[1] == '\0' || (*p)[1] == '\n')) {
		*present = false;
		*v = 0;
		(*p)++;
		return true;
	}
	x = strtol(*p, &end, 10);
	if (end == *p) {
		return false;
	}
	*present = true;
	*v = (int32_t)x;
	*p = end;
	return true;
}

static bool read_u64(const char **p, uint64_t *v)
{
	char *end;

	while (**p == ' ') {
		(*p)++;
	}
	*v = strtoull(*p, &end, 10);
	if (end == *p) {
		return false;
	}
	*p = end;
	return true;
}

/* Fills the registry entry and the field from enc, param, entries and the three optional numbers. */
static void make_spec(spec *s, uint64_t enc, uint64_t param, uint64_t entries, const int32_t opt[3], const bool has[3])
{
	memset(s, 0, sizeof *s);
	s->reg.size = (uint32_t)sizeof s->reg;
	s->reg.what = (uint32_t)KPNP_NAME_FIELD;
	s->reg.kind = (uint32_t)KPNP_KIND_EVENT;
	s->reg.type = (uint32_t)KPNP_FT_INTEGER;
	s->reg.has_default = has[0] ? 1u : 0u;
	s->reg.default_num = opt[0];
	s->reg.default_den = 1u;
	s->reg.has_min = has[1] ? 1u : 0u;
	s->reg.min = opt[1];
	s->reg.has_max = has[2] ? 1u : 0u;
	s->reg.max = opt[2];
	s->f.form = 0u;
	s->f.enc = enc;
	s->f.param = param;
	s->f.known = kpnp_reg_encoding_find(0u, enc) != NULL;
	s->f.table_entries = entries;
	if (has[0] || has[1] || has[2]) {
		s->f.reg = &s->reg;
	}
	if (has[0]) {
		s->f.has_default = true;
	}
}

static bool run_read(const char *p)
{
	uint64_t enc, param, entries, max_entities, start;
	int32_t opt[3];
	bool has[3];
	uint8_t b[HEX_MAX];
	size_t n = 0u;
	spec s;
	kpnp_reader r;
	kpnp_wval val;
	kpnp_result res;

	if (!read_u64(&p, &enc) || !read_u64(&p, &param) || !read_u64(&p, &entries) || !read_u64(&p, &max_entities) ||
	    !read_opt(&p, &opt[0], &has[0]) || !read_opt(&p, &opt[1], &has[1]) || !read_opt(&p, &opt[2], &has[2]) ||
	    !read_u64(&p, &start)) {
		return false;
	}
	while (*p == ' ') {
		p++;
	}
	if (!kpnp_test_unhex(p, strcspn(p, "\r\n"), b, sizeof b, &n)) {
		return false;
	}
	make_spec(&s, enc, param, entries, opt, has);
	val.v = start;
	val.bytes = kpnp_span_of(NULL, 0u);
	kpnp_reader_init(&r, kpnp_span_of(b, n));
	res = kpnp_field_read(&r, &s.f, max_entities, &val, NULL);
	if (res == KPNP_OK) {
		printf("%d %llu\n", (int)res, (unsigned long long)val.v);
	} else {
		printf("%d -\n", (int)res);
	}
	return true;
}

static bool run_write(const char *p)
{
	uint64_t enc, param, start, value;
	int32_t opt[3];
	bool has[3];
	uint8_t b[HEX_MAX];
	spec s;
	kpnp_writer w;
	kpnp_wval from, to;
	kpnp_result res;
	size_t i;

	if (!read_u64(&p, &enc) || !read_u64(&p, &param) || !read_opt(&p, &opt[0], &has[0]) ||
	    !read_opt(&p, &opt[1], &has[1]) || !read_opt(&p, &opt[2], &has[2]) || !read_u64(&p, &start) ||
	    !read_u64(&p, &value)) {
		return false;
	}
	make_spec(&s, enc, param, 0u, opt, has);
	from.v = start;
	from.bytes = kpnp_span_of(NULL, 0u);
	to.v = value;
	to.bytes = kpnp_span_of(NULL, 0u);
	kpnp_writer_init(&w, kpnp_mspan_of(b, sizeof b));
	kpnp_field_write(&w, &s.f, &from, &to);
	res = kpnp_writer_result(&w);
	printf("%d ", (int)res);
	if (res != KPNP_OK) {
		printf("-\n");
		return true;
	}
	for (i = 0u; i < kpnp_writer_written(&w).n; i++) {
		printf("%02x", (unsigned)b[i]);
	}
	printf("\n");
	return true;
}

int main(void)
{
	char line[512];

	while (fgets(line, (int)sizeof line, stdin) != NULL) {
		bool ok = false;

		if (line[0] == 'R' && line[1] == ' ') {
			ok = run_read(line + 2);
		} else if (line[0] == 'W' && line[1] == ' ') {
			ok = run_write(line + 2);
		}
		if (!ok) {
			fprintf(stderr, "fields_cli: a line it cannot read\n");
			return 2;
		}
	}
	return 0;
}
