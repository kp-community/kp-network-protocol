/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A small writer of JSON (lab_json.h). */

#include "lab_json.h"

#include <string.h>

static void put(lab_json *j, const char *s)
{
	if (!j->failed && fputs(s, j->f) == EOF) {
		j->failed = true;
	}
}

static void put_char(lab_json *j, char c)
{
	if (!j->failed && fputc(c, j->f) == EOF) {
		j->failed = true;
	}
}

static void put_string(lab_json *j, const char *s)
{
	put_char(j, '"');
	for (; *s != '\0' && !j->failed; s++) {
		unsigned char c = (unsigned char)*s;

		if (c == '"' || c == '\\') {
			put_char(j, '\\');
			put_char(j, (char)c);
		} else if (c < 0x20u) {
			if (fprintf(j->f, "\\u%04x", (unsigned)c) < 0) {
				j->failed = true;
			}
		} else {
			put_char(j, (char)c);
		}
	}
	put_char(j, '"');
}

/* What goes before a value: the comma, and the key when the container is an object. */
static void before_value(lab_json *j, const char *key)
{
	bool in_array = j->depth != 0u && j->array[j->depth - 1u];
	bool in_object = j->depth != 0u && !in_array;

	if (j->failed) {
		return;
	}
	if ((key != NULL && !in_object) || (key == NULL && in_object)) {
		j->failed = true; /* a key in an array or at the top, or a member of an object without one */
		return;
	}
	if (j->depth == 0u && !j->first[0]) {
		j->failed = true; /* a second top value */
		return;
	}
	if (!j->first[j->depth]) {
		put_char(j, ',');
	}
	j->first[j->depth] = false;
	if (key != NULL) {
		put_string(j, key);
		put_char(j, ':');
	}
}

static void open_container(lab_json *j, const char *key, bool is_array)
{
	before_value(j, key);
	if (j->failed) {
		return;
	}
	if (j->depth + 1u >= LAB_JSON_DEPTH) {
		j->failed = true;
		return;
	}
	put_char(j, is_array ? '[' : '{');
	j->depth++;
	j->first[j->depth] = true;
	j->array[j->depth - 1u] = is_array;
}

void lab_json_begin(lab_json *j, FILE *f)
{
	memset(j, 0, sizeof *j);
	j->f = f;
	j->first[0] = true;
}

void lab_json_object(lab_json *j, const char *key)
{
	open_container(j, key, false);
}

void lab_json_array(lab_json *j, const char *key)
{
	open_container(j, key, true);
}

void lab_json_end(lab_json *j)
{
	if (j->failed) {
		return;
	}
	if (j->depth == 0u) {
		j->failed = true; /* nothing is open */
		return;
	}
	put_char(j, j->array[j->depth - 1u] ? ']' : '}');
	j->depth--;
	if (j->depth == 0u) {
		put_char(j, '\n');
	}
}

void lab_json_u64(lab_json *j, const char *key, uint64_t v)
{
	before_value(j, key);
	if (!j->failed && fprintf(j->f, "%llu", (unsigned long long)v) < 0) {
		j->failed = true;
	}
}

void lab_json_bool(lab_json *j, const char *key, bool v)
{
	before_value(j, key);
	put(j, v ? "true" : "false");
}

void lab_json_str(lab_json *j, const char *key, const char *v)
{
	before_value(j, key);
	if (!j->failed) {
		put_string(j, v != NULL ? v : "");
	}
}

void lab_json_summary(lab_json *j, const char *key, const lab_summary *s)
{
	lab_json_object(j, key);
	lab_json_u64(j, "n", s->n);
	lab_json_u64(j, "sum", s->sum);
	lab_json_u64(j, "min", s->min);
	lab_json_u64(j, "median", s->median);
	lab_json_u64(j, "p90", s->p90);
	lab_json_u64(j, "p99", s->p99);
	lab_json_u64(j, "max", s->max);
	if (s->dropped != 0u) {
		lab_json_u64(j, "dropped", s->dropped);
	}
	if (s->stride > 1u) {
		lab_json_u64(j, "stride", s->stride);
	}
	lab_json_end(j);
}

bool lab_json_finish(lab_json *j)
{
	if (!j->failed && fflush(j->f) != 0) {
		j->failed = true;
	}
	return !j->failed && j->depth == 0u && !j->first[0];
}
