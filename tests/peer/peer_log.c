/* SPDX-License-Identifier: GPL-2.0-or-later */
/* kpnp-peer's log (peer.h): JSON lines, one object per event and a last one for the summary, each flushed as it is
   written so that a killed run leaves what it did. */

#include <stdio.h>
#include <stdlib.h>

#include "peer.h"

struct peer_log {
	FILE *f;
	bool own; /* the file is ours to close */
};

peer_log *peer_log_open(const char *path)
{
	peer_log *l = (peer_log *)calloc(1u, sizeof *l);

	if (l == NULL) {
		return NULL;
	}
	if (path == NULL) {
		l->f = stdout;
		return l;
	}
	l->f = fopen(path, "wb");
	if (l->f == NULL) {
		free(l);
		return NULL;
	}
	l->own = true;
	return l;
}

/* The JSON string of s, quoted; a byte below 0x20 or above 0x7E as \u00xx (so that the line is ASCII), a null
   pointer as "". */
static void put_string(FILE *f, const char *s)
{
	(void)fputc('"', f);
	for (; s != NULL && *s != '\0'; s++) {
		unsigned char ch = (unsigned char)*s;

		if (ch == '"' || ch == '\\') {
			(void)fprintf(f, "\\%c", (char)ch);
		} else if (ch < 0x20u || ch > 0x7Eu) {
			(void)fprintf(f, "\\u%04x", (unsigned)ch);
		} else {
			(void)fputc((int)ch, f);
		}
	}
	(void)fputc('"', f);
}

void peer_log_event(peer_log *l, uint64_t t_us, const char *side, uint32_t conn, const char *what,
	const char *detail)
{
	if (l == NULL) {
		return;
	}
	(void)fprintf(l->f, "{\"t_us\":%llu,\"side\":", (unsigned long long)t_us);
	put_string(l->f, side);
	(void)fprintf(l->f, ",\"conn\":%u,\"what\":", (unsigned)conn);
	put_string(l->f, what);
	(void)fputs(",\"detail\":", l->f);
	put_string(l->f, detail);
	(void)fputs("}\n", l->f);
	(void)fflush(l->f);
}

void peer_log_close(peer_log *l, bool ok, const char *why)
{
	if (l == NULL) {
		return;
	}
	(void)fprintf(l->f, "{\"summary\":true,\"ok\":%s,\"why\":", ok ? "true" : "false");
	put_string(l->f, why);
	(void)fputs("}\n", l->f);
	(void)fflush(l->f);
	if (l->own) {
		(void)fclose(l->f);
	}
	free(l);
}
