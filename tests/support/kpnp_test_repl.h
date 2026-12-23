/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A replication pair for the endpoint tests (tests/unit/server_harness.h, client_harness.h): a real server and a
   real client joined in memory (KPNP_AF_LOCAL), signed on to a level of the classic profile (kpnp_test_classic.h)
   and entered, with the profile's world beside them. The server declares the profile's tables and classes. The
   datagram sequence each side's session orders its messages by is delivery's, which the endpoints pass on. Next
   levels, a client that connects again and a server datagram held back to be given later are there for the tests
   of a level change; none of them changes what krepl_pump carries unless a test asks for it. Not part of the
   library. */

#ifndef KPNP_TEST_REPL_H
#define KPNP_TEST_REPL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "client_harness.h"
#include "kpnp/kpnp.h"
#include "kpnp_test_classic.h"
#include "server_harness.h"

#define KREPL_SEV 16u
#define KREPL_CEV 24u

/* An allocator both sides of a pair use (krepl_open_alloc): its port, and clean, which says whether nothing it
   handed out is left and it saw no misuse (ctx is its argument). */
typedef struct krepl_alloc {
	const kpnp_allocator *port;
	bool (*clean)(void *ctx);
	void *ctx;
} krepl_alloc;

typedef struct krepl {
	sh s;
	ch c;
	kpnp_addr from;          /* the client's address as the server sees it */
	kpnp_conn_id cid;
	kc_world *world;         /* the profile's world, one client */
	uint64_t datagrams;      /* the datagrams carried, both ways */
	size_t sev[KREPL_SEV];   /* the server's events taken, by kind */
	size_t cev[KREPL_CEV];   /* the client's */
	kpnp_snap_num snap;      /* the number of the client's latest KPNP_CEV_SNAPSHOT */
	size_t entities;         /* and its entities */
	uint64_t cev_n;          /* the client's events taken */
	uint64_t cev_at[KREPL_CEV]; /* where the latest of each kind was among them (1 the first; 0: none) */
	kpnp_level_serial level; /* the serial of the client's latest KPNP_CEV_LEVEL */
	kpnp_ev_param param;     /* the client's latest KPNP_CEV_PARAM */
	kpnp_ev_closed closed;   /* the client's KPNP_CEV_CLOSED (its text and summary are not kept) */
	kpnp_ev_closed server_closed; /* the server's latest KPNP_SEV_CLOSED, kept as closed is */
	uint32_t mtu;            /* the client's "mtu" (4.5); 0: the client harness's */
	uint32_t max_parts;      /* the client's "max_parts" (4.5); 0: the client harness's */
	const krepl_alloc *alloc; /* the allocator of both sides (krepl_open_alloc); NULL: each harness's own */
	bool level_default;      /* the server's level arena has the library's default budget (krepl_open_level_default);
	                            false: the server harness's */
	bool each;               /* krepl_pump takes the events after each datagram it gives; false: after each round */
	bool hold;               /* the next datagram of the server is kept in held, not given (krepl_hold_next) */
	bool has_held;
	sh_out held;
} krepl;

/* The profile both sides use (static storage), filled at the first call. */
const kc_profile *krepl_profile(void);

/* The pair at the client's ENTER of the first level (KPNP_SEV_ENTER taken), the world at tick 0. KPNP_OK, or the
   first result that stopped it (KPNP_E_STATE when a side did not get as far). */
kpnp_result krepl_open(krepl *r, uint64_t seed);

/* As krepl_open, the client stating mtu (KPNP_MTU_MIN to KPNP_MTU_MAX; 0: the client harness's), so that a
   snapshot of the small world takes more parts; a client of krepl_reconnect states it too. */
kpnp_result krepl_open_mtu(krepl *r, uint64_t seed, uint32_t mtu);

/* As krepl_open_mtu, both sides on the allocator a, whose port each side's configuration is given in place of its
   harness's own, and the client stating max_parts (1 to KPNP_MAX_PARTS_MAX; 0: the client harness's); a client of
   krepl_reconnect is made the same way. a is the caller's and outlives the pair; krepl_close checks it with its
   clean. */
kpnp_result krepl_open_alloc(krepl *r, uint64_t seed, uint32_t mtu, uint32_t max_parts, const krepl_alloc *a);

/* As krepl_open, the server's level arena on the library's default budget (level_arena_budget 0), as an engine's
   would be, so that a level declares as many table entries as its limits allow. */
kpnp_result krepl_open_level_default(krepl *r, uint64_t seed);

/* rounds steps of 10 ms: every datagram each side has is given to the other, then the events are taken. */
void krepl_pump(krepl *r, size_t rounds);

/* The world's next tick given to the server: kpnp_server_tick's result. */
kpnp_result krepl_tick(krepl *r);

/* The client's view of the world's newest tick given to the server: kpnp_server_snapshot's result. */
kpnp_result krepl_snapshot(krepl *r);

/* The server's next level, the profile's with a tick of tick_usec (0: the profile's), sent to the connection, its
   READY taken by the client, entered, and the ENTER taken by the server. KPNP_OK, or the first result that stopped
   it (KPNP_E_STATE when a side did not get as far). The world goes on as it was. */
kpnp_result krepl_level(krepl *r, uint64_t tick_usec);

/* The client destroyed (it must have nothing left allocated: KPNP_E_STATE otherwise) and a new one connected from
   the same address, sent the server's current level and entered, as krepl_open does: an engine that connects again
   after a CLOSE with reason 6 (11.3). The counters of events go on. */
kpnp_result krepl_reconnect(krepl *r);

/* The next datagram the server gives in krepl_pump is kept, not given to the client. */
void krepl_hold_next(krepl *r);

/* The datagram kept is given to the client now, and the events are taken: the client's result, or KPNP_EMPTY when
   none is kept. */
kpnp_result krepl_release(krepl *r);

/* Both sides destroyed and the world freed; true when neither allocator has anything left or saw a misuse: each
   harness's own, and the allocator krepl_open_alloc gave. */
bool krepl_close(krepl *r);

/* For the second codec's tests: body written to <dir>/<name>-<n>.bin; false when the file cannot be written. */
bool krepl_dump(const char *dir, const char *name, uint64_t n, kpnp_span body);

#endif /* KPNP_TEST_REPL_H */
