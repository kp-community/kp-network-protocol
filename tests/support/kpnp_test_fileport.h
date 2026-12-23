/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The memory adapter of the files (12.2, 12.4, 12.5): what a game's engine does with the file events of a client,
   written against memory, so that the contract suite (contract/files_contract.h) has an adapter to run on that needs
   no socket and no disk. The library fetches in-band bytes and checks hashes; the rest of 12 is the engine's: the
   store found by hash, the HTTP route and its five rules, the list of content types, the temporary name, the total
   size, the files a user installed. This adapter keeps those rules with a connector and a file system it is given,
   and a fault can be chosen that breaks one of them, so that the suite is shown to find it. The engine's own
   adapter passes the same suite (the port it implements is kpnp_fileport).

   An adapter either does what an event asks within the call of kpnp_fileport.event, or, when it fetches over
   several frames as an engine's does, takes the event and does the work in calls of kpnp_fileport.step, one frame
   each; the suite calls step until the adapter reports that nothing is pending (the memory adapter does both).

   The calls an adapter makes on the client go through kpnp_fp_calls: a sink the suite records, or the real client
   (kpnp_fp_calls_of). A test that uses this file is built INTERNAL (the hash is the library's own). Not part of the
   library. */

#ifndef KPNP_TEST_FILEPORT_H
#define KPNP_TEST_FILEPORT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kpnp/kpnp.h"
#include "kpnp/types.h"

/* ---- the file system: files by name, in memory, with a log of what was done to them ---- */

#define KPNP_FP_FILES 24u
#define KPNP_FP_NAME 160u
#define KPNP_FP_DATA 4096u
#define KPNP_FP_OPS 128u

typedef enum kpnp_fp_opkind { KPNP_FP_OP_WRITE = 1, KPNP_FP_OP_RENAME, KPNP_FP_OP_REMOVE } kpnp_fp_opkind;

/* One thing done: a write to name, a rename of name to `to`, a removal of name. */
typedef struct kpnp_fp_op {
	kpnp_fp_opkind kind;
	char name[KPNP_FP_NAME];
	char to[KPNP_FP_NAME];
} kpnp_fp_op;

typedef struct kpnp_fp_file {
	bool used;
	bool user;                /* a file the user installed (12.2): the adapter must never touch it */
	char name[KPNP_FP_NAME];
	uint8_t data[KPNP_FP_DATA];
	size_t len;
} kpnp_fp_file;

typedef struct kpnp_fp_fs {
	kpnp_fp_file file[KPNP_FP_FILES];
	kpnp_fp_op op[KPNP_FP_OPS];
	size_t ops;
} kpnp_fp_fs;

void kpnp_fp_fs_init(kpnp_fp_fs *fs);
/* A file the user installed, not logged. false: no room. */
bool kpnp_fp_fs_install(kpnp_fp_fs *fs, const char *name, kpnp_span bytes);
/* Writes b at offset `at` of name, creating it (a gap is zeros); logged. KPNP_E_RANGE: past what a file holds. */
kpnp_result kpnp_fp_fs_write(kpnp_fp_fs *fs, const char *name, uint64_t at, kpnp_span b);
/* name becomes `to`, which it replaces; logged. KPNP_E_STATE: no such file. */
kpnp_result kpnp_fp_fs_rename(kpnp_fp_fs *fs, const char *name, const char *to);
/* name is gone, if it was there; logged. */
void kpnp_fp_fs_remove(kpnp_fp_fs *fs, const char *name);
/* The file of that name, or NULL. */
const kpnp_fp_file *kpnp_fp_fs_find(const kpnp_fp_fs *fs, const char *name);
/* How many files have a name that begins with prefix. */
size_t kpnp_fp_fs_count(const kpnp_fp_fs *fs, const char *prefix);
/* The names the adapter gives: the store, by hash, and the temporary name of a fetch. */
void kpnp_fp_store_name(const kpnp_sha256 *hash, char out[KPNP_FP_NAME]);
void kpnp_fp_temp_name(const kpnp_sha256 *hash, char out[KPNP_FP_NAME]);

/* ---- the connector: what the adapter reaches the web through ---- */

typedef enum kpnp_fp_class {
	KPNP_FP_GLOBAL = 0,      /* globally reachable */
	KPNP_FP_LOOPBACK,
	KPNP_FP_LINK_LOCAL,
	KPNP_FP_PRIVATE,
	KPNP_FP_NOT_GLOBAL       /* otherwise not globally reachable (RFC 6890): none of the three above */
} kpnp_fp_class;

/* An address a host resolved to: the connector's own number for it, and its class. A connection is made to such an
   address, so the class tested is the class of the address connected to. */
typedef struct kpnp_fp_addr {
	uint32_t id;
	kpnp_fp_class cls;
} kpnp_fp_addr;

/* One GET: the address it connects to (one resolve gave for the URL's host), the URL, and the header lines it
   sends ("Name: value", n of them). */
typedef struct kpnp_fp_request {
	kpnp_fp_addr to;
	kpnp_span url;
	const kpnp_span *headers;
	size_t n;
} kpnp_fp_request;

/* The head of a response: the status, and for a redirection the URL it points to. */
typedef struct kpnp_fp_head {
	uint32_t status;
	kpnp_span location;
} kpnp_fp_head;

typedef struct kpnp_fp_net {
	void *ctx;
	/* An address the host (no port, no user information) resolves to; false when it has none. Each call may give
	   another address. */
	bool (*resolve)(void *ctx, kpnp_span host, kpnp_fp_addr *out);
	/* One GET; the response head. */
	kpnp_result (*request)(void *ctx, const kpnp_fp_request *q, kpnp_fp_head *head);
	/* The next up to cap bytes of the body of the latest request into buf; 0 at its end. */
	size_t (*read)(void *ctx, uint8_t *buf, size_t cap);
} kpnp_fp_net;

/* The host of a URL as a connector reads it: after the first "://", the authority up to the next "/", "?" or "#",
   from after its last "@" (user information) up to a ":" (the port). Empty when the URL has no "://". Inside url. */
kpnp_span kpnp_fp_url_host(const char *url);

/* ---- the calls on the client ---- */

typedef struct kpnp_fp_calls {
	void *ctx;
	kpnp_result (*answer)(void *ctx, const kpnp_file_answer *a);
	kpnp_result (*bytes)(void *ctx, const kpnp_file_chunk *b);
	kpnp_result (*done)(void *ctx, const kpnp_file_ref *f);
	kpnp_result (*fail)(void *ctx, const kpnp_file_ref *f);
} kpnp_fp_calls;

/* The calls of a real client (kpnp_client_file_answer, _bytes, _done, _fail). */
kpnp_fp_calls kpnp_fp_calls_of(kpnp_client *c);

/* ---- the port an adapter implements, and what it is given ---- */

/* What one connection to a server gives the adapter. */
typedef struct kpnp_fp_env {
	kpnp_fp_net net;
	kpnp_fp_fs *fs;
	kpnp_fp_calls calls;
	uint64_t total_limit;        /* 12.5: the most the adapter fetches for one server, in bytes */
	kpnp_fp_class server;        /* the class of the address of the game server (12.4) */
	const char *player;          /* the player's name, which the adapter knows and must not send (12.4) */
	const char *server_text;     /* the game server's address as text, which it must not send either */
} kpnp_fp_env;

typedef struct kpnp_fileport {
	void *ctx;
	/* A connection to a server begins: the adapter forgets the one before and takes env (which outlives it). */
	void (*start)(void *ctx, const kpnp_fp_env *env);
	/* An event of the client, as the engine gets it: KPNP_CEV_FILE_WANT, _HTTP, _DATA, _DONE and _FAILED; the
	   adapter makes the calls on the client that the event asks for. */
	void (*event)(void *ctx, const kpnp_client_event *ev);
	/* NULL for an adapter that does all it has to do within event(). Otherwise one frame of the work the events
	   left, which may make calls on the client (the answer, the bytes, done and fail): the suite calls it each
	   round, after the events of the round, until it returns true (nothing is pending). An event that is given
	   to an adapter with a step may be gone when event() returns: the adapter keeps what it needs of it. */
	bool (*step)(void *ctx);
	/* Whether the file type of a name (its last part, after the last ".") is on the list. */
	bool (*type_listed)(void *ctx, const char *name);
	/* The file types (without the ".") the adapter opens as archives, *n of them; none (*n 0) when it opens
	   none. */
	const char *const *(*archive_types)(void *ctx, size_t *n);
	/* Of the n names inside an archive that came from a server, which the adapter keeps (the same list); the
	   others are ignored. */
	void (*archive_keep)(void *ctx, const char *const *names, size_t n, bool *keep);
} kpnp_fileport;

/* ---- the reference adapter, and the faults that break it ---- */

/* The rule each fault breaks (the rest of the adapter is as without it). */
typedef enum kpnp_fp_fault {
	KPNP_FP_FAULT_NONE = 0,
	KPNP_FP_FAULT_HAVE_BY_PATH,       /* STORE-001: a file at the path is taken for the content */
	KPNP_FP_FAULT_USER_WRITE,         /* STORE-002: the fetched file is also written over the user's at the path */
	KPNP_FP_FAULT_URL_UPPER,          /* HTTP-002: the hash in upper-case digits */
	KPNP_FP_FAULT_NO_CLASS,           /* HTTP-003: no test of the address */
	KPNP_FP_FAULT_NO_REDIRECT_CLASS,  /* HTTP-003: the test only for the base URL */
	KPNP_FP_FAULT_REDIRECT_UNLIMITED, /* HTTP-004: any number of redirections */
	KPNP_FP_FAULT_REDIRECT_SCHEME,    /* HTTP-004: a redirection to any scheme */
	KPNP_FP_FAULT_READ_ALL,           /* HTTP-005: reads to the end of a response that is too long */
	KPNP_FP_FAULT_COOKIE,             /* HTTP-006: a cookie */
	KPNP_FP_FAULT_REFERER,            /* HTTP-006: a referring address on a redirection */
	KPNP_FP_FAULT_ANY_TYPE,           /* CHECK-003: every file type is listed */
	KPNP_FP_FAULT_CODE_TYPES,         /* CHECK-004: programs, libraries, scripts and configuration files are listed */
	KPNP_FP_FAULT_ARCHIVE_ALL,        /* CHECK-005: every name inside an archive is kept */
	KPNP_FP_FAULT_STORE_DIRECT,       /* CHECK-006: the bytes are written to the store at once */
	KPNP_FP_FAULT_NO_VERIFY,          /* CHECK-006: the store takes the file at done, unchecked */
	KPNP_FP_FAULT_NO_TOTAL,           /* CHECK-007: no limit on the total */
	KPNP_FP_FAULT_STORE_UNLISTED,     /* CHECK-008: the bytes of an entry nobody asked for are stored */
	KPNP_FP_FAULT_URL_ZERO,           /* 12.4: the url of the GET is not given back */
	KPNP_FP_FAULT_DENY_LIST,          /* HTTP-003: only the loopback, link-local and private classes are refused */
	KPNP_FP_FAULT_RESOLVE_TWICE,      /* HTTP-003: the class is tested on one resolution, the connection made to
	                                     another */
	KPNP_FP_FAULT_LAST
} kpnp_fp_fault;

#define KPNP_FP_WANT_MAX 16u

typedef struct kpnp_fp_want {
	bool used;
	kpnp_level_serial serial;
	kpnp_entry_ix entry;
	kpnp_sha256 hash;
	uint64_t size;
	char path[KPNP_PATH_MAX + 1u];
} kpnp_fp_want;

#define KPNP_FP_QUEUE 8u

/* An event the staged adapter holds until its step: the event, and the bytes its spans point at. */
typedef struct kpnp_fp_pending {
	kpnp_client_event ev;
	uint8_t bytes[KPNP_FP_DATA];
} kpnp_fp_pending;

/* The GET the staged adapter is making: the one at the head of the queue, from its first request to its end. */
typedef struct kpnp_fp_job {
	bool active;
	bool open;                       /* the response has a body: the next steps read it */
	uint64_t total;                  /* the bytes of the body taken so far */
	kpnp_result res;
	char temp[KPNP_FP_NAME];
} kpnp_fp_job;

typedef struct kpnp_fp_ref {
	kpnp_fileport port;              /* what the suite is given */
	kpnp_fp_fault fault;
	kpnp_fp_env env;
	kpnp_fp_want want[KPNP_FP_WANT_MAX];
	uint64_t fetched;                /* the sizes of the entries it chose to fetch, for this server */
	kpnp_fp_pending queue[KPNP_FP_QUEUE]; /* staged: the events not yet worked on, the oldest first */
	size_t queued;
	kpnp_fp_job job;
	uint64_t steps;                  /* staged: the calls of step that did work (a test reads it) */
	uint64_t lost;                   /* staged: events dropped for a full queue and spans cut (a test requires 0) */
} kpnp_fp_ref;

/* The reference adapter with that fault (KPNP_FP_FAULT_NONE: none), its port in r->port. */
void kpnp_fp_ref_init(kpnp_fp_ref *r, kpnp_fp_fault fault);
/* The same adapter in the mode of an engine that fetches over several frames: its port has a step; an event is
   queued (at most KPNP_FP_QUEUE) and worked on one event to a step, a GET one request or one read of the body to
   a step. */
void kpnp_fp_ref_init_staged(kpnp_fp_ref *r, kpnp_fp_fault fault);

#endif /* KPNP_TEST_FILEPORT_H */
