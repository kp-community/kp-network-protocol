/* SPDX-License-Identifier: GPL-2.0-or-later */
/* kpnp-testee: libkpnp behind the pipe protocol of vectors/README.md. Reads requests from standard input, one at a
   time, and answers each on standard output, flushed. It links kpnp and uses only public headers. A result of
   KPNP_E_NOT_IMPLEMENTED anywhere is the answer "unsupported". */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include "testee.h"
#include "testee_io.h"

#ifndef TV_DRAFT
#error "TV_DRAFT is the draft the vectors name in their README: tests/cmake/vectors.cmake defines it"
#endif

#define LIMITS_MAX 32u
#define LIMIT_NAME_MAX 32u
#define ARENA_BYTES (4u << 20)
#define PARAMS_MAX 65536u

struct tv_ctx {
	uint64_t level;
	size_t nlimits;
	char limit_name[LIMITS_MAX][LIMIT_NAME_MAX];
	uint64_t limit_value[LIMITS_MAX];
	kpnp_arena arena;
	struct tv_rec *rec;
};

static uint8_t arena_block[ARENA_BYTES];

static const tv_route *const tables[] = {
	tv_prim_routes,   tv_header_routes,      tv_frame_routes,   tv_connect_routes, tv_stuffed_routes,
	tv_gamebytes_routes, tv_demo_routes,     tv_control_routes, tv_decl_level_routes,
	tv_payload_misc_routes, tv_record_routes, tv_decl_class_routes, tv_payload_routes,
};

const tv_route *tv_route_find(const char *kind, const char *type)
{
	size_t t;

	for (t = 0; t < TV_COUNT(tables); t++) {
		const tv_route *r;

		for (r = tables[t]; r->kind != NULL; r++) {
			if (strcmp(r->kind, kind) == 0 && (r->type == NULL || (type != NULL && strcmp(r->type, type) == 0))) {
				return r;
			}
		}
	}
	return NULL;
}

/* ---- the context ---- */

kpnp_arena *tv_arena(tv_ctx *c)
{
	return &c->arena;
}

uint64_t tv_level(const tv_ctx *c)
{
	return c->level;
}

struct tv_rec *tv_rec(tv_ctx *c)
{
	return c->rec;
}

void tv_rec_set(tv_ctx *c, struct tv_rec *rec)
{
	c->rec = rec;
}

/* The default of the HELLO parameter of that name (4.5), or 0. */
static uint64_t default_of(const char *name)
{
	size_t i;

	for (i = 0; i < kpnp_reg_param_count(); i++) {
		const kpnp_reg_param *p = kpnp_reg_param_at(i);

		if (p->name != NULL && strcmp(p->name, name) == 0) {
			return p->has_def ? p->def : 0u;
		}
	}
	return 0u;
}

uint64_t tv_limit(const tv_ctx *c, const char *name)
{
	size_t i;

	for (i = 0; i < c->nlimits; i++) {
		if (strcmp(c->limit_name[i], name) == 0) {
			return c->limit_value[i];
		}
	}
	return default_of(name);
}

static void ctx_reset(tv_ctx *c)
{
	c->level = 1u;
	c->nlimits = 0;
	c->rec = NULL;
	kpnp_arena_reset(&c->arena);
}

static bool ctx_open(tv_ctx *c)
{
	kpnp_arena_config cfg;

	memset(c, 0, sizeof *c);
	TV_INIT(&cfg);
	cfg.first = kpnp_mspan_of(arena_block, sizeof arena_block);
	TV_INIT(&c->arena);
	if (kpnp_arena_init(&c->arena, &cfg) != KPNP_OK) {
		return false;
	}
	ctx_reset(c);
	return true;
}

static int op_limits(tv_ctx *c, const tv_req *r, const char **outcome)
{
	size_t i;

	for (i = 0; i < r->nparams; i++) {
		const char *name = r->params[i].path;
		size_t k;

		if (r->params[i].lit.form != TV_UINT || strlen(name) >= LIMIT_NAME_MAX) {
			return tv_errf(outcome, "limits: %s is not a name = number", name);
		}
		for (k = 0; k < c->nlimits && strcmp(c->limit_name[k], name) != 0; k++) {
		}
		if (k == c->nlimits) {
			if (c->nlimits == LIMITS_MAX) {
				return tv_errf(outcome, "limits: too many");
			}
			c->nlimits++;
			memcpy(c->limit_name[k], name, strlen(name) + 1u);
		}
		c->limit_value[k] = r->params[i].lit.u;
	}
	return TV_OK;
}

static int op_level(tv_ctx *c, const tv_req *r, const char **outcome)
{
	uint64_t serial;

	if (!tv_get_u(r, "serial", &serial)) {
		return tv_errf(outcome, "level: no serial");
	}
	c->level = serial;
	return TV_OK;
}

static int op_hello(tv_out *o)
{
	static const uint8_t name[] = "kpnp-testee";
	static const uint8_t draft[] = TV_DRAFT;

	tv_put_str(o, "testee", kpnp_span_of(name, sizeof name - 1u));
	tv_put_str(o, "draft", kpnp_span_of(draft, sizeof draft - 1u));
	return TV_OK;
}

static int op_code(const tv_req *r, tv_out *o, const char **outcome)
{
	const tv_route *route = r->kind != NULL ? tv_route_find(r->kind, r->type) : NULL;
	tv_fn fn;

	if (route == NULL) {
		return tv_errf(outcome, "no vector of kind %s %s", r->kind != NULL ? r->kind : "(none)",
		               r->type != NULL ? r->type : "");
	}
	fn = strcmp(r->op, "decode") == 0 ? route->decode : route->encode;
	return fn == NULL ? TV_UNSUPPORTED : fn(r, o, outcome);
}

static int run(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome)
{
	if (strcmp(r->op, "hello") == 0) {
		return op_hello(o);
	}
	if (strcmp(r->op, "reset") == 0) {
		ctx_reset(c);
		return TV_OK;
	}
	if (strcmp(r->op, "limits") == 0) {
		return op_limits(c, r, outcome);
	}
	if (strcmp(r->op, "level") == 0) {
		return op_level(c, r, outcome);
	}
	if (strcmp(r->op, "declare") == 0) {
		return tv_ctx_declare(c, r, o, outcome);
	}
	if (strcmp(r->op, "start") == 0) {
		return tv_ctx_start(c, r, o, outcome);
	}
	if (strcmp(r->op, "decode") == 0 || strcmp(r->op, "encode") == 0) {
		return op_code(r, o, outcome);
	}
	return tv_errf(outcome, "unknown op %s", r->op);
}

/* ---- the pipe ---- */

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
	static const char *const words[] = {"ok", "reject ", "unsupported", "error "};
	size_t n;
	const char *body = tv_out_text(o, &n);

	fputs(words[status], stdout);
	if (status == TV_REJECT || status == TV_ERROR) {
		fputs(text, stdout);
	}
	fputs("\n", stdout);
	if (status == TV_OK) {
		(void)fwrite(body, 1, n, stdout);
	}
	fputs("end\n", stdout);
	(void)fflush(stdout);
}

static int serve(tv_ctx *c)
{
	char *buf = NULL;
	size_t cap = 0;
	tv_out *o = tv_out_open();
	char *line;

	if (o == NULL) {
		return 2;
	}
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

int main(void)
{
	static tv_ctx ctx;

#ifdef _WIN32
	(void)_setmode(_fileno(stdin), _O_BINARY);
	(void)_setmode(_fileno(stdout), _O_BINARY);
#endif
	if (!ctx_open(&ctx)) {
		fputs("kpnp-testee: cannot start\n", stderr);
		return 2;
	}
	return serve(&ctx);
}
