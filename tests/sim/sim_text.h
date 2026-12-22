/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The words of a scenario file, read the same way by the delivery simulator and the endpoint simulator: a line
   without its comment cut into words, numbers and times, the comparison of an expect line, and the hash line. */

#ifndef SIM_TEXT_H
#define SIM_TEXT_H

#include <stddef.h>
#include <stdint.h>

/* 64 lower-case hex digits and the terminating zero: the hash of a run's trace. */
#define SIM_HASH_TEXT_BYTES 65u

typedef enum sim_op {
	SIM_OP_EQ,
	SIM_OP_GE,
	SIM_OP_LE,
	SIM_OP_GT,
	SIM_OP_LT
} sim_op;

/* 1 for a blank between words: space, tab or carriage return. */
int sim_text_blank(char ch);

/* Cuts the line at its "#", if it has one. */
void sim_text_uncomment(char *line);

/* Cuts the line into words in place (blanks are space, tab and carriage return) and puts the first max of them
   in w: the number of words, or -1 when the line has more than max. */
int sim_text_words(char *line, char **w, int max);

/* A time or a count as scenario text gives it ("20ms", "3s", "1500", "20us"): 1 and the value in microseconds or
   units, or 0. Without time_units only a plain number is read. */
int sim_parse_number(const char *s, int time_units, uint64_t *out);

/* An operator word ("=", ">=", "<=", ">", "<"): 1 and the operator, or 0. */
int sim_op_parse(const char *w, sim_op *out);

/* The word of an operator. */
const char *sim_op_word(sim_op op);

/* 1 when got op want holds. */
int sim_op_holds(sim_op op, uint64_t got, uint64_t want);

/* The value of a hash line: 64 lower-case hex digits, copied into out with the zero, or "pending", which leaves
   out empty. 1, or 0 for any other word. */
int sim_text_hash(const char *w, char out[SIM_HASH_TEXT_BYTES]);

#endif /* SIM_TEXT_H */
