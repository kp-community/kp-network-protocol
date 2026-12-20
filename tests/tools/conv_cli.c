/* SPDX-License-Identifier: GPL-2.0-or-later */
/* conv_cli: the float conversions of codec/kpnp_conv.h, for tests/unit/conv_cross.py. Reads one line a case from
   standard input and prints one line for each. A field has the form, encoding enc and param given.
     T form enc param ctype wire     to a float member: "<result> <binary32 bits in hex>", or "<result> -"
     F form enc param ctype bits     from a float member given as binary32 bits in hex: "<result> <wire>", or
                                     "<result> -"
   Numbers are decimal (ctype is a KPNP_CT_* value; wire is an unsigned 64-bit number) except bits. The result is a
   KPNP_E_* value of kpnp/types.h. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "base/kpnp_f32.h"
#include "codec/kpnp_conv.h"

static bool read_u64(const char **p, int base, uint64_t *v)
{
	char *end;

	while (**p == ' ') {
		(*p)++;
	}
	*v = strtoull(*p, &end, base);
	if (end == *p) {
		return false;
	}
	*p = end;
	return true;
}

/* The common head: the field and ctype; false for a line it cannot read. */
static bool read_head(const char **p, kpnp_lfield *f, uint32_t *ctype)
{
	uint64_t form, enc, param, ct;

	if (!read_u64(p, 10, &form) || !read_u64(p, 10, &enc) || !read_u64(p, 10, &param) || !read_u64(p, 10, &ct)) {
		return false;
	}
	memset(f, 0, sizeof *f);
	f->form = form;
	f->enc = enc;
	f->param = param;
	f->known = true;
	*ctype = (uint32_t)ct;
	return true;
}

static bool run_to(const char *p)
{
	kpnp_lfield f;
	uint32_t ctype;
	uint64_t wire;
	float out = 0.0f;
	kpnp_result r;

	if (!read_head(&p, &f, &ctype) || !read_u64(&p, 10, &wire)) {
		return false;
	}
	r = kpnp_conv_to_f32(&f, wire, ctype, &out);
	if (r == KPNP_OK) {
		printf("%d %08x\n", (int)r, (unsigned)kpnp_f32_bits(out));
	} else {
		printf("%d -\n", (int)r);
	}
	return true;
}

static bool run_from(const char *p)
{
	kpnp_lfield f;
	uint32_t ctype;
	uint64_t bits;
	uint64_t wire = 0u;
	kpnp_result r;

	if (!read_head(&p, &f, &ctype) || !read_u64(&p, 16, &bits)) {
		return false;
	}
	r = kpnp_conv_from_f32(&f, kpnp_f32_from_bits((uint32_t)bits), ctype, &wire);
	if (r == KPNP_OK) {
		printf("%d %llu\n", (int)r, (unsigned long long)wire);
	} else {
		printf("%d -\n", (int)r);
	}
	return true;
}

int main(void)
{
	char line[256];

	while (fgets(line, (int)sizeof line, stdin) != NULL) {
		bool ok = false;

		if (line[0] == 'T' && line[1] == ' ') {
			ok = run_to(line + 2);
		} else if (line[0] == 'F' && line[1] == ' ') {
			ok = run_from(line + 2);
		}
		if (!ok) {
			fprintf(stderr, "conv_cli: a line it cannot read\n");
			return 2;
		}
	}
	return 0;
}
