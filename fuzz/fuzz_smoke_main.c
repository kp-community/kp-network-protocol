/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The smoke run of a fuzz target, for every preset, and the writer of its libFuzzer corpus.

     t_fuzz_<name>_smoke SEEDS...                      run the target over the seeds, mutations of them and
                                                       generated inputs from a fixed seed (the same on every
                                                       compiler); a target that breaks a rule aborts
     t_fuzz_<name>_smoke --write-corpus DIR SEEDS...   write each seed to DIR (which must exist) as a binary file,
                                                       seed-000, seed-001, ..., for libFuzzer to start from

   A seed file is text: one input a line as hex digits; spaces and '|' (which a seed file uses to show where the
   data ends and the operations begin) are ignored, '#' starts a comment, and '-' alone is the empty input. A line
   that is not that, or longer than the line buffer, is refused. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kpnp_test_hex.h"
#include "kpnp_test_rand.h"

#define MAX_SEEDS 256u
#define SEED_CAP 4096u
#define LINE_CAP (3u * SEED_CAP + 256u)
#define PATH_CAP 1024u
#define RANDOM_INPUTS 200000u
#define RANDOM_SEED UINT64_C(0x4B504E5046555A5A)

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

typedef struct seed {
	uint8_t b[SEED_CAP];
	size_t n;
} seed;

static seed g_seeds[MAX_SEEDS];
static size_t g_nseeds;

static bool is_blank(char ch)
{
	return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '|';
}

/* One line of hex into the next seed; false for a line that is not valid. Blank and comment lines add nothing. */
static bool parse_line(const char *line)
{
	seed *s = &g_seeds[g_nseeds];
	int high = -1;
	bool empty_input = false;

	s->n = 0u;
	for (; *line != '\0' && *line != '#'; line++) {
		int v = kpnp_test_hex_value((unsigned char)*line);

		if (is_blank(*line)) {
			continue;
		}
		if (*line == '-' && !empty_input && s->n == 0u && high < 0) {
			empty_input = true;
		} else if (v < 0 || empty_input || s->n >= SEED_CAP) {
			return false;
		} else if (high < 0) {
			high = v;
		} else {
			s->b[s->n++] = (uint8_t)(high * 16 + v);
			high = -1;
		}
	}
	if (high >= 0) {
		return false;
	}
	if (s->n > 0u || empty_input) {
		g_nseeds++;
	}
	return true;
}

/* A line that fgets cut at the end of the buffer: no line feed, and the file goes on. */
static bool line_cut(const char *line, FILE *f)
{
	return strchr(line, '\n') == NULL && !feof(f);
}

static bool load_seeds(const char *path)
{
	char line[LINE_CAP];
	FILE *f = fopen(path, "r");
	bool ok = true;

	if (f == NULL) {
		(void)fprintf(stderr, "fuzz smoke: cannot open %s\n", path);
		return false;
	}
	while (ok && fgets(line, (int)sizeof line, f) != NULL) {
		if (line_cut(line, f)) {
			(void)fprintf(stderr, "fuzz smoke: a line longer than %u bytes in %s\n", LINE_CAP - 2u, path);
			ok = false;
		} else if (g_nseeds >= MAX_SEEDS || !parse_line(line)) {
			(void)fprintf(stderr, "fuzz smoke: bad or surplus line in %s: %s", path, line);
			ok = false;
		}
	}
	if (ok && ferror(f)) {
		(void)fprintf(stderr, "fuzz smoke: cannot read %s\n", path);
		ok = false;
	}
	(void)fclose(f);
	return ok;
}

/* Each seed as the binary file DIR/seed-NNN. */
static bool write_corpus(const char *dir)
{
	char path[PATH_CAP];
	size_t i;

	for (i = 0u; i < g_nseeds; i++) {
		int len = snprintf(path, sizeof path, "%s/seed-%03u", dir, (unsigned)i);
		FILE *f;
		bool ok;

		if (len < 0 || (size_t)len >= sizeof path) {
			(void)fprintf(stderr, "fuzz smoke: corpus path too long: %s\n", dir);
			return false;
		}
		f = fopen(path, "wb");
		if (f == NULL) {
			(void)fprintf(stderr, "fuzz smoke: cannot write %s\n", path);
			return false;
		}
		ok = fwrite(g_seeds[i].b, 1u, g_seeds[i].n, f) == g_seeds[i].n;
		ok = fclose(f) == 0 && ok;
		if (!ok) {
			(void)fprintf(stderr, "fuzz smoke: cannot write %s\n", path);
			return false;
		}
	}
	(void)printf("fuzz smoke: %zu seeds written to %s\n", g_nseeds, dir);
	return true;
}

/* The values a codec's edge cases sit on, drawn more often than chance would. */
static uint8_t edge_byte(kpnp_test_rand *rng)
{
	static const uint8_t edges[] = {0x00, 0x01, 0x7F, 0x80, 0x81, 0xFF, 0xFE};
	uint64_t v = kpnp_test_rand_next(rng);

	if ((v & 3u) == 0u) {
		return edges[(v >> 8) % sizeof edges];
	}
	return (uint8_t)(v >> 16);
}

static size_t random_input(kpnp_test_rand *rng, uint8_t *buf)
{
	uint64_t v = kpnp_test_rand_next(rng);
	size_t n = (size_t)(v % 80u);
	size_t i;

	if ((v >> 32) % 16u == 0u) {
		n = (size_t)((v >> 40) % SEED_CAP);
	}
	for (i = 0u; i < n; i++) {
		buf[i] = edge_byte(rng);
	}
	return n;
}

/* A seed with one to three bytes changed, or cut short. */
static size_t mutated_input(kpnp_test_rand *rng, uint8_t *buf)
{
	uint64_t v = kpnp_test_rand_next(rng);
	const seed *s = &g_seeds[v % g_nseeds];
	size_t n = s->n;
	size_t k;

	memcpy(buf, s->b, n);
	if (n == 0u) {
		return 0u;
	}
	for (k = 1u + (size_t)((v >> 20) % 3u); k > 0u; k--) {
		uint64_t w = kpnp_test_rand_next(rng);

		buf[w % n] = edge_byte(rng);
	}
	if ((v >> 24) % 4u == 0u) {
		n = (size_t)((v >> 28) % n);
	}
	return n;
}

static void smoke_run(void)
{
	kpnp_test_rand rng = kpnp_test_rand_seed(RANDOM_SEED);
	uint8_t buf[SEED_CAP];
	size_t i;

	for (i = 0u; i < g_nseeds; i++) {
		(void)LLVMFuzzerTestOneInput(g_seeds[i].b, g_seeds[i].n);
	}
	for (i = 0u; i < RANDOM_INPUTS; i++) {
		size_t n = (i % 2u == 0u) ? random_input(&rng, buf) : mutated_input(&rng, buf);

		(void)LLVMFuzzerTestOneInput(buf, n);
	}
	(void)printf("fuzz smoke: %zu seeds and %u generated inputs\n", g_nseeds, RANDOM_INPUTS);
}

int main(int argc, char **argv)
{
	const char *corpus = NULL;
	int a = 1;

	if (argc > 2 && strcmp(argv[1], "--write-corpus") == 0) {
		corpus = argv[2];
		a = 3;
	}
	for (; a < argc; a++) {
		if (!load_seeds(argv[a])) {
			return 1;
		}
	}
	if (g_nseeds == 0u) {
		(void)fprintf(stderr, "fuzz smoke: no seed corpus given\n");
		return 1;
	}
	if (corpus != NULL) {
		return write_corpus(corpus) ? 0 : 1;
	}
	smoke_run();
	return 0;
}
