/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The pipe of the testees (vectors/README.md): reads requests from standard input, one at a time, and answers each on
   standard output, flushed. The two testees, kpnp-testee and kpnp-dtestee, give it the function that serves one
   request. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include "testee.h"
#include "testee_io.h"

#define PARAMS_MAX 65536u

/* One line of standard input without its line end (a CR before the LF goes too); NULL at the end of the input. The
   buffer is the caller's, grown as needed. */
static char *read_line(char **buf, size_t *cap)
{
	size_t n = 0;
	int ch;

	while ((ch = getchar()) != EOF) {
		if (n + 2u > *cap) {
			size_t ncap = *cap == 0 ? 4096u : *cap * 2u;
			char *nb = realloc(*buf, ncap);

			if (nb == NULL) {
				return NULL;
			}
			*buf = nb;
			*cap = ncap;
		}
		if (ch == '\n') {
			break;
		}
		(*buf)[n++] = (char)ch;
	}
	if (ch == EOF && n == 0) {
		return NULL;
	}
	if (n > 0 && (*buf)[n - 1u] == '\r') {
		n--;
	}
	(*buf)[n] = '\0';
	return *buf;
}

typedef struct request {
	tv_req req;
	char *op_line; /* owns the words of req */
	tv_param *params;
	size_t cap;
	char error[160]; /* a fault in the request, which is answered as an error; empty when there is none */
} request;

static void request_free(request *q)
{
	size_t i;

	for (i = 0; i < q->req.nparams; i++) {
		free(q->params[i].path);
		tv_lit_free(&q->params[i].lit);
	}
	free(q->params);
	free(q->op_line);
	memset(q, 0, sizeof *q);
}

static void request_fault(request *q, const char *text)
{
	if (q->error[0] == '\0') {
		(void)snprintf(q->error, sizeof q->error, "%s", text);
	}
}

/* The words of the op line: op, then kind and type, from= and in=. */
static void parse_op_line(request *q, const char *line)
{
	char *save;
	size_t n = 0;

	q->op_line = malloc(strlen(line) + 1u);
	if (q->op_line == NULL) {
		request_fault(q, "out of memory");
		return;
	}
	memcpy(q->op_line, line, strlen(line) + 1u);
	save = q->op_line;
	while (*save != '\0') {
		char *end = strchr(save, ' ');

		if (end != NULL) {
			*end = '\0';
		}
		if (n == 0 && strcmp(save, "op") != 0) {
			request_fault(q, "a request starts with op");
		} else if (n == 1) {
			q->req.op = save;
		} else if (n > 1 && strncmp(save, "from=", 5) == 0) {
			q->req.from = save + 5;
		} else if (n > 1 && strncmp(save, "in=", 3) == 0) {
			q->req.in = save + 3;
		} else if (n > 1 && q->req.kind == NULL) {
			q->req.kind = save;
		} else if (n > 1 && q->req.type == NULL) {
			q->req.type = save;
		} else if (n > 1) {
			request_fault(q, "too many words on the op line");
		}
		n++;
		save = end != NULL ? end + 1 : save + strlen(save);
	}
	if (q->req.op == NULL) {
		request_fault(q, "no op");
	}
}

static void add_param(request *q, const char *line)
{
	const char *eq = strstr(line, " = ");
	size_t plen;
	tv_param *p;

	if (eq == NULL) {
		request_fault(q, "a parameter is path = literal");
		return;
	}
	if (q->req.nparams == PARAMS_MAX) {
		request_fault(q, "too many parameters");
		return;
	}
	if (q->req.nparams == q->cap) {
		size_t ncap = q->cap == 0 ? 64u : q->cap * 2u;
		tv_param *np = realloc(q->params, ncap * sizeof *np);

		if (np == NULL) {
			request_fault(q, "out of memory");
			return;
		}
		q->params = np;
		q->cap = ncap;
	}
	plen = (size_t)(eq - line);
	p = &q->params[q->req.nparams];
	p->path = malloc(plen + 1u);
	if (p->path == NULL) {
		request_fault(q, "out of memory");
		return;
	}
	memcpy(p->path, line, plen);
	p->path[plen] = '\0';
	if (!tv_lit_parse(eq + 3, &p->lit)) {
		free(p->path);
		request_fault(q, "a parameter holds no literal");
		return;
	}
	q->req.nparams++;
	q->req.params = q->params;
}

static void respond(int status, const char *text, const tv_out *o)
{
	static const char *const words[] = {"ok", "reject ", "unsupported", "error ", ""};
	size_t n;
	const char *body = tv_out_text(o, &n);

	fputs(words[status], stdout);
	if (status == TV_REJECT || status == TV_ERROR || status == TV_LINE) {
		fputs(text, stdout);
	}
	fputs("\n", stdout);
	if (status == TV_OK || status == TV_LINE) {
		(void)fwrite(body, 1, n, stdout);
	}
	fputs("end\n", stdout);
	(void)fflush(stdout);
}

int tv_pipe_serve(tv_ctx *c, tv_run_fn run)
{
	char *buf = NULL;
	size_t cap = 0;
	tv_out *o = tv_out_open();
	char *line;

	if (o == NULL) {
		return 2;
	}
#ifdef _WIN32
	(void)_setmode(_fileno(stdin), _O_BINARY);
	(void)_setmode(_fileno(stdout), _O_BINARY);
#endif
	while ((line = read_line(&buf, &cap)) != NULL) {
		request q;
		const char *outcome = "";
		int status;

		if (line[0] == '\0') {
			continue;
		}
		memset(&q, 0, sizeof q);
		parse_op_line(&q, line);
		q.req.ctx = c;
		while ((line = read_line(&buf, &cap)) != NULL && strcmp(line, "end") != 0) {
			add_param(&q, line);
		}
		tv_out_clear(o);
		status = q.error[0] != '\0' ? tv_errf(&outcome, "%s", q.error) : run(c, &q.req, o, &outcome);
		respond(status, outcome, o);
		request_free(&q);
		if (line == NULL) {
			break;
		}
	}
	free(buf);
	tv_out_close(o);
	return 0;
}

