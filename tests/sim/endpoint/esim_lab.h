/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The lab mode of the endpoint simulator ("kpnp-esim lab", kpnp_esim.c): one scenario run to measure the library
   rather than to judge it. The calls the simulator makes into the library are timed at their public boundaries
   (ESIM_TIMED), every datagram is classified and counted where it enters a link, the server and the clients get
   counting allocators, and the judge and the trace can be switched off for the timed repeats. Off (w->lab NULL), a
   timed call costs one test and the run is the same as without this file.

   Four files hold the parts: esim_lab.c (the timing, the latency, the link figures and the results file),
   esim_lab_mem.c (the memory samples, read white-box from the server's internals), esim_lab_work.c (the counted
   work, read the same way) and esim_lab_wire.c (the datagram counts and the capture). Every function here returns
   at once when w, or the part it works on (w->lab or w->wire), is NULL. The owner of a part may add a private
   header of its own for its structure (struct esim_lab is defined in esim_lab.c, so esim_lab_mem.c and
   esim_lab_work.c need one); that is not a change of this header.

   Three forwards from esim_lab.c to esim_lab_wire.c are part of the contract, and esim_lab.c keeps them:
     esim_lab_level          calls esim_lab_wire_window(w, peer, ESIM_WIN_LEVEL): the level window of that client begins
     esim_lab_client_event   calls esim_lab_wire_client_event(w, peer, ev) for every client event
     esim_lab_finish         calls esim_lab_wire_window(w, ESIM_LAB_SERVER, ESIM_WIN_END): every window ends
   Only esim_lab.c calls ESIM_WIN_STEADY and ESIM_WIN_SETTLE (it alone knows the clients' first snapshots and the
   time the engines stop).
   esim_lab_wire.c ends a client's level window itself, on that client's first KPNP_CEV_SNAPSHOT (and notes the first
   one with a base) in esim_lab_wire_client_event.

   Fields of the world these files may read and that are not renamed (esim_world.h, esim_scenario.h, esim_repl.h):
     w->sc               the scenario: ->npeers, ->peer[i] (the line: .name, .kind, .fps, .link[2], .history,
                         .max_parts, .mtu), ->nsteps, ->step[k] (.at, .kind, .peer, .dir, .all, .arg), ->run_until,
                         ->seed, ->world (the replicated world's configuration, with ->scene)
     w->now, w->clock    the virtual time in microseconds, and the clock
     w->s                the server
     w->peer[i]          the peer: .cfg (its scenario line, .cfg->kind among it), .index, .c (its client), .cid,
                         .live, .srv_live,
                         .srv_connected, .link[2] (the two directions: .cfg is the link's configuration, .counts its
                         totals), .sent (what each side's engine sent the other)
     w->repl             the replicated world: ->tick, ->tick_us, ->cfg, ->stop_at (the engines stop here),
                         ->peer[i] (the engine's side of peer i: .level, .ready, .lim)
     w->trace_off, w->judge_off, w->plain_alloc   the switches of the run (esim_world.h)

   Used by: kpnp_esim.c (the lab command) and the hooks in esim_world.c, esim_server.c, esim_client.c and
   esim_repl.c. Not part of the library. */

#ifndef ESIM_LAB_H
#define ESIM_LAB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esim_world.h"
#include "lab_clock.h"
#include "lab_json.h"
#include "sim_link.h"

/* The timed phases, the server's first. S_EVENT_OUT times kpnp_server_send_event and kpnp_server_game_bytes;
   S_DUE_LIST times kpnp_server_due (the connections that have work), whose calls follow the simulator's turns, as
   S_POLL's do. */
typedef enum esim_phase {
	ESIM_PH_S_TICK, ESIM_PH_S_DUE, ESIM_PH_S_SNAP, ESIM_PH_S_EVENT_OUT, ESIM_PH_S_LEVEL, ESIM_PH_S_POLL,
	ESIM_PH_S_RECV, ESIM_PH_S_EVENTS, ESIM_PH_S_DUE_LIST, ESIM_PH_C_RECV, ESIM_PH_C_READ, ESIM_PH_C_CMD,
	ESIM_PH_C_POLL, ESIM_PH_C_EVENTS, ESIM_PH_COUNT
} esim_phase;

/* LEVEL: a client's level window begins; STEADY: the steady window begins; SETTLE: it ends (the engines stopped);
   END: every window ends (the run is over). */
typedef enum esim_window { ESIM_WIN_LEVEL, ESIM_WIN_STEADY, ESIM_WIN_SETTLE, ESIM_WIN_END } esim_window;

#define ESIM_LAB_SERVER UINT32_MAX /* the peer of a server phase no connection owns */

typedef struct esim_lab_cfg {
	const char *json_path;    /* NULL: no results file */
	const char *ticks_path;   /* NULL: no per-tick side file (the runner's cross-repeat median reads it) */
	const char *capture_path; /* NULL: no capture */
	uint32_t capture_peers;   /* the first n clients are captured */
	uint32_t pin_cpu;         /* a logical processor, or UINT32_MAX: not pinned */
	bool time;                /* the calls are timed */
	bool judge;               /* the replication judge runs */
	bool trace;               /* the trace is written and hashed */
	bool plain_alloc;         /* lab_alloc for every side; false: the test adapter */
} esim_lab_cfg;

struct esim_lab;      /* esim_lab.c, esim_lab_mem.c, esim_lab_work.c */
struct esim_lab_wire; /* esim_lab_wire.c */

/* ---- esim_lab.c ---- */

/* esim_lab_create sets w->lab and calls esim_lab_wire_create, which sets w->wire; esim_lab_destroy calls
   esim_lab_wire_destroy. false when memory runs out or a file cannot be opened (the run then does not start). */
bool esim_lab_create(esim_world *w, const esim_lab_cfg *cfg);
void esim_lab_destroy(esim_world *w);
/* The end of a timed call: phase ph of peer (ESIM_LAB_SERVER for a phase no connection owns), begun at begun_ns. */
void esim_lab_end(esim_world *w, esim_phase ph, uint32_t peer, uint64_t begun_ns);
/* The end of the server engine's tick (the world stepped, the call made, the clients' commands given), with the wall
   and the thread time read at its start. */
void esim_lab_tick(esim_world *w, uint64_t tick, uint64_t wall_begun_ns, uint64_t thread_begun_ns);
/* A client's engine frame is about to run (the frame phase of a latency starts and ends here). */
void esim_lab_frame(esim_world *w, uint32_t peer);
/* kpnp_server_level returned KPNP_OK for peer. */
void esim_lab_level(esim_world *w, uint32_t peer);
/* kpnp_server_snapshot returned KPNP_OK for peer's connection, at server tick tick. */
void esim_lab_made(esim_world *w, uint32_t peer, uint64_t tick);
/* kpnp_client_command returned KPNP_OK for peer's client and gave command number num. */
void esim_lab_command(esim_world *w, uint32_t peer, uint64_t num);
/* An event an engine took (peer is ESIM_LAB_SERVER for a server event no connection owns). */
void esim_lab_server_event(esim_world *w, uint32_t peer, const kpnp_server_event *ev);
void esim_lab_client_event(esim_world *w, uint32_t peer, const kpnp_client_event *ev);
/* The end of the run: writes the files; false when one could not be written. */
bool esim_lab_finish(esim_world *w);
/* Whether the oracles that read the connections' statistics each turn cannot run: the judge is off and so is the
   trace (a timed repeat, and a profile). The simulator then does not make those reads, which a profile of the library
   would count. */
bool esim_lab_pulls_idle(const esim_world *w);
/* Whether a results file is written, so that the tick records (the oracle's digests of each tick) feed the scene's
   changes per frame even with the judge off. */
bool esim_lab_records(const esim_world *w);
/* Whether the steady window is open (the figures of the judge's that the results file gives count in it). */
bool esim_lab_steady(const esim_world *w);
/* The server made a snapshot for peer's connection (kpnp_server_snapshot returned KPNP_OK): the parts it has, the
   records it held back, and the client's stated max_parts (a snapshot with a base has at most the least of that and
   the encoder's four; one with no base, max_parts). In the steady window
   it adds to the counted work (esim_lab_work.c). */
void esim_lab_snapshot(esim_world *w, uint32_t peer, uint64_t parts, uint64_t held, uint64_t max_parts);
/* The server polled a connection its due list named at a turn (as an engine polls), until it gave nothing; sent:
   it gave a datagram. */
void esim_lab_poll(esim_world *w, bool sent);
/* A client's frame read a snapshot in full into out (a client with frames): its entities, and the runs of one class
   among its rows, go into the counted work. */
void esim_lab_read(esim_world *w, uint32_t peer, const kpnp_rows_out *out);

/* ---- esim_lab_mem.c ---- */

/* The memory samples of the run (once a virtual second) and the server's split (white-box); called by esim_lab.c. */
void esim_lab_mem_sample(esim_world *w);

/* ---- esim_lab_wire.c ---- */

bool esim_lab_wire_create(esim_world *w, const esim_lab_cfg *cfg);
void esim_lab_wire_destroy(esim_world *w);
/* A datagram entered the link of peer in direction dir (0 c>s, 1 s>c) with the fate o (the link's outcome: lost
   ones count as sent). A datagram a scenario's drop rule removes never reaches the link and is not counted; a lab
   scene uses link loss instead. */
void esim_lab_sent(esim_world *w, uint32_t peer, uint32_t dir, const uint8_t *b, size_t n, const sim_link_out *o);
/* A datagram left the link, to the endpoint on the other end: its own transit is noted, for the latency figures
   (esim_lab_wire_arrived). */
void esim_lab_arrived(esim_world *w, uint32_t peer, uint32_t dir, const uint8_t *b, size_t n);
/* An event a client's engine took, forwarded by esim_lab_client_event: the first KPNP_CEV_SNAPSHOT ends the level
   window and the first with a base gives the level's time to a based snapshot. */
void esim_lab_wire_client_event(esim_world *w, uint32_t peer, const kpnp_client_event *ev);
/* The counters of peer's windows: window which begins (or ends). esim_lab.c calls it with ESIM_WIN_LEVEL from
   esim_lab_level, with ESIM_LAB_SERVER and ESIM_WIN_STEADY when the steady window begins, ESIM_WIN_SETTLE when it
   ends, and ESIM_WIN_END from esim_lab_finish (every window ends). A level window begun again before it ended
   starts anew. */
void esim_lab_wire_window(esim_world *w, uint32_t peer, esim_window which);
/* The "bytes", "datagrams" and "level" members of a case in the results file (lab_json.h). */
void esim_lab_wire_json(const esim_world *w, lab_json *j);
/* The transit in microseconds of the datagram with that header sequence that way (from its sim_link_out), 0 when
   not known; the ring per peer and direction is sized from the link's datagrams in 2 s. Read by esim_lab.c. */
uint64_t esim_lab_wire_transit(const esim_world *w, uint32_t peer, uint32_t dir, uint16_t seq);
/* The transit in microseconds of the newest datagram that left peer's link that way (from the time it entered
   the link), UINT64_MAX when not known (a datagram the codec refused, or one sent before the lab began). The
   endpoint takes a datagram in the turn it arrives, so this is the transit of the datagram its call took. */
uint64_t esim_lab_wire_arrived(const esim_world *w, uint32_t peer, uint32_t dir);
/* true when the capture could not be written in full (the run then fails). */
bool esim_lab_wire_failed(const esim_world *w);

/* Calls statement stmt and times it as phase ph of peer when the lab is on; stmt is evaluated once. It tests
   w->lab, not the time switch, so a run with timing off still reads the clock twice a call; esim_lab_end drops
   what it should not keep. */
#define ESIM_TIMED(w, ph, peer, stmt) \
	do { \
		uint64_t esim_t0_ = (w)->lab != NULL ? lab_wall_ns() : 0u; \
		stmt; \
		esim_lab_end((w), (ph), (peer), esim_t0_); \
	} while (0)

#endif /* ESIM_LAB_H */
