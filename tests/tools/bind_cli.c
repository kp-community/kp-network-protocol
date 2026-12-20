/* SPDX-License-Identifier: GPL-2.0-or-later */
/* bind_cli: the integer bindings of src/codec/kpnp_bind.h, for tests/unit/bind_cross.py. Reads one case a line from
   standard input:

     kind name form enc param flags ctype scale capacity client max_entities entries value

   all in decimal but value (hex, the field's value on the wire). kind is the class kind (1 entity, 2 player, 3
   event, 4 input; the class is named as A.2's class of that kind), name the field's name, form to flags its
   declaration, ctype to capacity the member, client 0 or 1, max_entities what a client keeps, entries the entries
   of table 1 ("kp.models"). One line is printed for each:

     X <result>                    the class did not compile
     C <result>                    the binding's compile result
     C <result> T <result> <sign> <magnitude> F <result> <value> G <result> <value>
                                   when the binding holds an integer member: the wire value into the member (sign 0
                                   or 1, magnitude in hex), the member back into a wire value (hex), and the low
                                   bits of the value taken as the member, into a wire value (hex)

   A member that is not an integer, and a form 2 field, give the compile result only. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "base/kpnp_ctype.h"
#include "base/kpnp_names.h"
#include "base/kpnp_wide.h"
#include "codec/kpnp_bind.h"
#include "codec/kpnp_layout.h"
#include "kpnp/arena.h"

#define LINE_MAX_BYTES 512u
#define ARENA_BYTES 16384u
#define ROW_BYTES 128u
#define NUMBER_BASE 10
#define HEX_BASE 16
#define TABLE_NUMBER 1u
#define TABLE_LENGTH 63u

static uint8_t g_block[ARENA_BYTES];
static uint64_t g_entries;

/* The one table the classes name: table 1, "kp.models". */
static kpnp_result table_of(void *user, kpnp_table_id id, kpnp_tabledef *out)
{
	(void)user;
	if (id.v != TABLE_NUMBER) {
		return KPNP_EMPTY;
	}
	out->id = id;
	out->entries = g_entries;
	out->length = TABLE_LENGTH;
	return kpnp_name_from_cstr("kp.models", &out->name);
}

/* One line of input. */
typedef struct bind_case {
	char name[KPNP_NAME_MAX + 1u];
	unsigned long long kind, form, enc, param, flags;
	unsigned long long ctype, scale, capacity, client, max_entities, entries, value;
} bind_case;

/* The next number of the line, in the base given; false when there is none. */
static bool next_number(const char **p, int base, unsigned long long *out)
{
	char *end;

	*out = strtoull(*p, &end, base);
	if (end == *p) {
		return false;
	}
	*p = end;
	return true;
}

/* The next word of the line, as a name. */
static bool next_name(const char **p, char *out)
{
	size_t n;

	while (**p == ' ') {
		(*p)++;
	}
	n = strcspn(*p, " \r\n");
	if (n == 0u || n > KPNP_NAME_MAX) {
		return false;
	}
	memcpy(out, *p, n);
	out[n] = '\0';
	*p += n;
	return true;
}

static bool parse_case(const char *line, bind_case *c)
{
	const char *p = line;

	return next_number(&p, NUMBER_BASE, &c->kind) && next_name(&p, c->name) &&
	       next_number(&p, NUMBER_BASE, &c->form) && next_number(&p, NUMBER_BASE, &c->enc) &&
	       next_number(&p, NUMBER_BASE, &c->param) && next_number(&p, NUMBER_BASE, &c->flags) &&
	       next_number(&p, NUMBER_BASE, &c->ctype) && next_number(&p, NUMBER_BASE, &c->scale) &&
	       next_number(&p, NUMBER_BASE, &c->capacity) && next_number(&p, NUMBER_BASE, &c->client) &&
	       next_number(&p, NUMBER_BASE, &c->max_entities) && next_number(&p, NUMBER_BASE, &c->entries) &&
	       next_number(&p, HEX_BASE, &c->value);
}

static const char *class_name(unsigned long long kind)
{
	switch (kind) {
	case KPNP_KIND_ENTITY:
		return "kp.entity";
	case KPNP_KIND_PLAYER:
		return "kp.player";
	case KPNP_KIND_EVENT:
		return "kp.sound";
	default:
		return "kp.usercmd";
	}
}

/* The class of the case: one field. */
static kpnp_result make_class(const bind_case *c, kpnp_arena *a, const kpnp_class **cls)
{
	kpnp_fielddef f;
	kpnp_classdef d;
	kpnp_table_env env;
	kpnp_result r;

	memset(&f, 0, sizeof f);
	f.size = (uint32_t)sizeof f;
	f.form = c->form;
	f.enc = c->enc;
	f.param = c->param;
	f.flags = c->flags;
	r = kpnp_name_from_cstr(c->name, &f.name);
	memset(&d, 0, sizeof d);
	d.size = (uint32_t)sizeof d;
	d.id = kpnp_class_id_of(1u);
	d.kind = c->kind;
	d.fields = &f;
	d.field_count = 1u;
	if (r == KPNP_OK) {
		r = kpnp_name_from_cstr(class_name(c->kind), &d.name);
	}
	memset(&env, 0, sizeof env);
	env.size = (uint32_t)sizeof env;
	env.table_of = table_of;
	return r == KPNP_OK ? kpnp_class_compile(&d, &env, a, cls) : r;
}

/* The member of the case, at offset 0 of the row. */
static kpnp_bind_elem make_elem(const bind_case *c)
{
	kpnp_bind_elem e;

	memset(&e, 0, sizeof e);
	e.ctype = (uint32_t)c->ctype;
	e.scale = c->scale;
	e.capacity = (size_t)c->capacity;
	(void)kpnp_name_from_cstr(c->name, &e.name);
	return e;
}

/* The member of the row as a wire value: prints the result, and the value when there is one. */
static void print_from_row(const kpnp_binding *b, const uint8_t *row, const char *tag)
{
	kpnp_wval w;
	kpnp_result r;

	memset(&w, 0, sizeof w);
	r = kpnp_bind_from_row(b, row, &w);
	printf(" %s %d", tag, (int)r);
	if (r == KPNP_OK) {
		printf(" %llx", (unsigned long long)w.v);
	}
}

/* The wire value in the member, and the member back as a wire value (T and F); then the low bits of the value as
   the member itself, as a wire value (G). */
static void values(const kpnp_binding *b, const bind_case *c)
{
	uint8_t row[ROW_BYTES];
	kpnp_wval w;
	kpnp_result r;
	kpnp_sm m;

	memset(row, 0, sizeof row);
	memset(&w, 0, sizeof w);
	w.v = c->value;
	r = kpnp_bind_to_row(b, &w, row);
	printf(" T %d", (int)r);
	if (r == KPNP_OK) {
		m = kpnp_sm_load(row, (uint32_t)c->ctype);
		printf(" %d %llx", m.neg ? 1 : 0, (unsigned long long)m.mag);
		print_from_row(b, row, "F");
	}
	memset(row, 0, sizeof row);
	kpnp_sm_store(row, (uint32_t)c->ctype, c->value);
	print_from_row(b, row, "G");
}

static void run_case(const bind_case *c)
{
	kpnp_arena arena;
	kpnp_arena_config cfg;
	const kpnp_class *cls = NULL;
	const kpnp_binding *b = NULL;
	kpnp_bind_elem e = make_elem(c);
	kpnp_bind_src src;
	kpnp_result r;

	memset(&arena, 0, sizeof arena);
	arena.size = (uint32_t)sizeof arena;
	memset(&cfg, 0, sizeof cfg);
	cfg.size = (uint32_t)sizeof cfg;
	cfg.first = kpnp_mspan_of(g_block, sizeof g_block);
	(void)kpnp_arena_init(&arena, &cfg);
	g_entries = c->entries;
	r = make_class(c, &arena, &cls);
	if (r != KPNP_OK) {
		printf("X %d\n", (int)r);
		return;
	}
	memset(&src, 0, sizeof src);
	src.elems = &e;
	src.count = 1u;
	src.row_size = ROW_BYTES;
	src.max_entities = c->max_entities;
	src.client = c->client != 0u;
	r = kpnp_bind_compile(cls, &src, &arena, &b);
	printf("C %d", (int)r);
	if (r == KPNP_OK && kpnp_ct_is_int((uint32_t)c->ctype) && c->form != 2u) {
		values(b, c);
	}
	printf("\n");
}

int main(void)
{
	char line[LINE_MAX_BYTES];

	while (fgets(line, sizeof line, stdin) != NULL) {
		bind_case c;

		if (line[0] == '\n' || line[0] == '\r') {
			continue;
		}
		if (!parse_case(line, &c)) {
			printf("? bad line\n");
			continue;
		}
		run_case(&c);
	}
	return 0;
}
