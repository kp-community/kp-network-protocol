/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The hash line of a scenario (sim_hashline.h). */

#include "sim_hashline.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sim_file.h"
#include "sim_trace.h"

#define LINE_SHOWN 200u
#define HASH_HEAD "hash: "
#define HASH_HEAD_BYTES 6u

void sim_hash_show_line(const char *label, const uint8_t *buf, size_t len, size_t number)
{
	size_t at = 0u;
	size_t end;

	for (; number > 1u && at < len; at++) {
		number -= buf[at] == '\n' ? 1u : 0u;
	}
	for (end = at; end < len && buf[end] != '\n'; end++) {
	}
	printf("  %s: %.*s\n", label, end - at > LINE_SHOWN ? (int)LINE_SHOWN : (int)(end - at), (const char *)buf + at);
}

/* Where the hash line begins (len when there is none) and where it ends. */
static void hash_line_at(const uint8_t *text, size_t len, size_t *start, size_t *end)
{
	size_t keep;
	size_t after;

	for (keep = 0u; keep < len; keep++) {
		if ((keep == 0u || text[keep - 1u] == '\n') && len - keep >= 5u && memcmp(text + keep, "hash:", 5u) == 0) {
			break;
		}
	}
	for (after = keep; after < len && text[after] != '\n'; after++) {
	}
	*start = keep;
	*end = after;
}

int sim_hash_line_write(const char *path, const char *hex)
{
	size_t len = 0u;
	uint8_t *text = sim_file_read(path, &len);
	size_t hex_n = strlen(hex);
	size_t keep;
	size_t after;
	size_t n;
	uint8_t *copy;
	int ok;

	if (text == NULL) {
		return 0;
	}
	hash_line_at(text, len, &keep, &after);
	copy = malloc(len + HASH_HEAD_BYTES + hex_n + 2u);
	if (copy == NULL) {
		free(text);
		return 0;
	}
	memcpy(copy, text, keep);
	n = keep;
	if (keep == len && len != 0u && text[len - 1u] != '\n') {
		copy[n++] = '\n';
	}
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): file bytes, written with their length */
	memcpy(copy + n, HASH_HEAD, HASH_HEAD_BYTES);
	n += HASH_HEAD_BYTES;
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): file bytes, as above */
	memcpy(copy + n, hex, hex_n);
	n += hex_n;
	if (after < len) {
		memcpy(copy + n, text + after, len - after);
		n += len - after;
	} else {
		copy[n++] = '\n';
	}
	ok = sim_file_write(path, copy, n);
	free(copy);
	free(text);
	return ok;
}

int sim_hash_judge(const sim_hash_run *h)
{
	size_t at;

	if (h->update) {
		printf("hash: %s\n", h->got);
		return sim_hash_line_write(h->scenario, h->got);
	}
	if (h->want[0] == '\0') {
		printf("hash pending: the run gives %s; fix it with --update-hash after reading the trace\n",
			h->got);
		return 0;
	}
	if (strcmp(h->want, h->got) == 0) {
		printf("hash: %s\n", h->got);
		return 1;
	}
	printf("hash differs: the scenario says %s, the run gives %s\n", h->want, h->got);
	if (h->old != NULL && sim_trace_first_diff(h->old, h->old_len, h->now, h->now_len, &at)) {
		printf(" first difference from the trace of the last run, line %zu:\n", at);
		sim_hash_show_line("was", h->old, h->old_len, at);
		sim_hash_show_line("now", h->now, h->now_len, at);
	}
	return 0;
}
