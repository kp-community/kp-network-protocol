/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A small writer of JSON to a stdio stream: objects, arrays, integers, booleans, strings and the summary of a
   series. Integers only (ratios and cross-repeat medians are the Python tool's), no white space, nothing buffered
   beyond the stream's own. The writer never fails loudly: a write that fails, a key given inside an array (or
   none inside an object) and nesting past LAB_JSON_DEPTH set `failed`, after which nothing more is written, and
   lab_json_finish says so.

   Used by: the endpoint simulator's results file (esim_lab.c, esim_lab_wire.c), the micro benches and the lab's
   own test. Not part of the library. */

#ifndef LAB_JSON_H
#define LAB_JSON_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "lab_stats.h"

#define LAB_JSON_DEPTH 16u

typedef struct lab_json {
	FILE *f;
	uint32_t depth;
	bool first[LAB_JSON_DEPTH]; /* the next member of the container at this depth is its first */
	bool array[LAB_JSON_DEPTH]; /* the container at this depth is an array */
	bool failed; /* a write failed, a key was given in an array, or the depth passed LAB_JSON_DEPTH */
} lab_json;

/* Starts writing to f (not closed by this writer). The first value written is the top one, an object or an array. */
void lab_json_begin(lab_json *j, FILE *f);
/* Opens an object or an array: key NULL at the top or inside an array, a name inside an object. */
void lab_json_object(lab_json *j, const char *key);
void lab_json_array(lab_json *j, const char *key);
/* Closes the container last opened. */
void lab_json_end(lab_json *j);
void lab_json_u64(lab_json *j, const char *key, uint64_t v);
void lab_json_bool(lab_json *j, const char *key, bool v);
/* A string; escapes ", \ and bytes below 0x20, and passes every other byte as it is. */
void lab_json_str(lab_json *j, const char *key, const char *v);
/* An object with the members n, sum, min, median, p90, p99 and max. */
void lab_json_summary(lab_json *j, const char *key, const lab_summary *s);
/* The stream flushed: true when nothing failed, one top value was written and every object and array was ended. */
bool lab_json_finish(lab_json *j);

#endif /* LAB_JSON_H */
