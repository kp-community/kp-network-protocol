/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The private state of the lab mode's timing, latency, link, memory and work figures (esim_lab.c, esim_lab_mem.c
   and esim_lab_work.c share it; esim_lab.h holds the contract the rest of the simulator sees). esim_lab_mem.c and
   esim_lab_work.c alone read the server's internals; esim_lab.c reads the client's (its held snapshots and its
   delivery's diagnostic counts). Not part of the library. */

#ifndef ESIM_LAB_PRIV_H
#define ESIM_LAB_PRIV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "esim_lab.h"
#include "lab_stats.h"

#define LAB_SPH ((unsigned)ESIM_PH_S_DUE_LIST + 1u)                 /* the server's phases */
#define LAB_CPH ((unsigned)ESIM_PH_COUNT - (unsigned)ESIM_PH_C_RECV) /* the client's */
#define LAB_SERIES_MAX ((size_t)1u << 20) /* values one series keeps; above its estimate it keeps every k-th */
#define LAB_STEADY_DELAY_US UINT64_C(2000000) /* the steady window begins this long after the last first snapshot */
#define LAB_LEVEL_AGE_US UINT64_C(60000000)   /* the live bytes are read this long after a level's start */
#define LAB_CONN_PARTS 9u         /* the parts of a connection's block that the memory figures name */
#define LAB_PEND_MAX 32u          /* the snapshots a frame client can have waiting: its history, at most */
#define LAB_PENDING 64u           /* level starts whose live bytes wait for LAB_LEVEL_AGE_US */

/* A command or a snapshot noted by number (a ring slot holds the newest of its residue). */
typedef struct lab_stamp {
	uint64_t key; /* the command's number or the snapshot's server tick; 0: none */
	uint64_t at;  /* the virtual time it was given or made */
} lab_stamp;

/* One timed phase. acc is the sum of its calls since the last tick (server) or frame (client, kept in lab_peer);
   calls, per_tick and per_call cover the steady window, pre_calls and pre_ns the time before it. */
typedef struct lab_timed {
	uint64_t calls;
	uint64_t acc;
	uint64_t pre_calls, pre_ns;
	lab_series per_tick; /* the phase's sum in each tick (server) or frame (client, every client's) */
	lab_series per_call; /* each call; empty for a phase near the clock's grain or one that follows the turns */
} lab_timed;

typedef struct lab_peer {
	uint64_t csum[LAB_CPH];  /* the client's phase sums in the frame under way */
	uint64_t frame_n;        /* the frame under way (fps above 0) */
	bool frame_open;
	bool initial;            /* connected by the scenario before any other step: the steady window waits for it */
	bool has_first;          /* a snapshot was read */
	bool lvl_wait;           /* a level begun inside the steady window: its first snapshot is awaited */
	bool pend;               /* (fps above 0) a snapshot taken and not yet read by a frame */
	uint32_t reads_in_frame; /* the snapshots the frame under way has read */
	uint64_t pend_at[LAB_PEND_MAX]; /* (fps above 0) the datagram times of the snapshots a frame has yet to read */
	uint32_t pend_n;
	uint64_t lvl_start;      /* a level start inside the window: when it began */
	bool lvl_open;           /* ... and its first snapshot, or first based one, is awaited */
	bool lvl_snap;           /* ... the first snapshot was read */
	bool last_nobase;        /* the newest snapshot made for it had no base */
	uint64_t pend_input;     /* ... and the newest command it covers */
	uint64_t recv_at;        /* the client's newest kpnp_client_datagram call */
	uint64_t recv_transit;   /* ... and the transit of the datagram it took (UINT64_MAX: not known) */
	uint64_t srecv_at;       /* the server's newest kpnp_server_datagram call about this peer */
	uint64_t srecv_transit;  /* ... and the transit of that datagram (UINT64_MAX: not known) */
	uint64_t last_snap_at;   /* the newest snapshot read */
	uint64_t gap_max, gaps_over;
	uint64_t events;         /* KPNP_CEV_EVENT events since the last snapshot */
	uint64_t units;          /* units of KPNP_CEV_GAME_BYTES events since the last snapshot */
	uint64_t state_done;     /* the newest command whose time to a state was taken */
	uint64_t last_cmd;       /* the newest command given */
	uint64_t cmd_open;       /* ... when the steady window opened: older ones are not the window's */
	uint64_t made_nobase;    /* the connection's no-base count at the last snapshot made */
	uint32_t nobase_cid;     /* the connection that count is of */
	size_t out_next;         /* the first outage of this peer not yet answered */
} lab_peer;

/* A link's return after an outage of a peer, and how long the client then took. */
typedef struct lab_outage {
	uint32_t peer;
	uint64_t back_at;
	uint64_t snap_us;  /* to the first complete snapshot; UINT64_MAX: not yet */
	uint64_t based_us; /* to the first with a base */
} lab_outage;

typedef struct lab_latency {
	lab_series send, take, delivery, frame, state, base_age;
	uint64_t cmd_unmatched, snap_unmatched, send_unmatched; /* lookups whose time had left its ring */
} lab_latency;

/* Allocation calls of one allocator, by part of the steady window, as of the last tick. */
typedef struct lab_allocs {
	uint64_t seen;    /* calls since the mark when last read */
	uint64_t steady;  /* in the steady window outside a later level start */
	uint64_t level;   /* during a level start inside the window */
	uint64_t last_us; /* the tick that saw the last of the steady ones; 0: none */
} lab_allocs;

typedef struct lab_mem {
	uint64_t next_us;               /* the next sample */
	uint64_t gen_seen;              /* the levels begun when last sampled */
	uint64_t pend_at[LAB_PENDING];  /* the level starts waiting, oldest first */
	size_t npend;
	lab_series server_lvl, client_lvl, lvl_at; /* live bytes (server, the most of a client) and when */
	size_t split_live;              /* the server's live bytes at the sample the split was read */
	uint64_t split[3];              /* tick store, connections, levels */
	lab_allocs server;              /* the server's allocation calls */
	lab_allocs client[ESIM_MAX_PEERS];
	uint64_t conn_parts[LAB_CONN_PARTS]; /* a connection's block by part (esim_lab_mem.c), as the split was read */
} lab_mem;

/* The counted work of the steady window (esim_lab_work.c): what the library did, read from its own counts, so that a
   change of the work shows as a change of a figure and not of a clock. The first seven are the tick store's (two
   of them the server's walk over it: the rows compared with the shadow and those packed with no compare), the
   next four the encoder's; each is summarised over the ticks of the window. */
#define LAB_WORK 11u

typedef struct lab_work {
	uint64_t seen[LAB_WORK];         /* each count as of the last tick */
	lab_series per_tick[LAB_WORK];   /* each count's growth in a tick of the window */
	lab_series parts, held;          /* per snapshot made in the window: its parts, the records held back */
	lab_series rows;                 /* per frame read in the window: the entities it gave */
	lab_series runs;                 /* ... and the runs of one class among its rows, the player's included */
	uint64_t snapshots, held_snaps;  /* snapshots made, and those that held records back */
	uint64_t by_parts, by_credit;    /* of those: made with the most parts the snapshot may have, or fewer */
	uint64_t held_snaps_lvl, held_records_lvl; /* of those, and their records: made while a level start of the
	                                              window awaited the client's first based snapshot */
	uint64_t completed;              /* snapshots clients completed that were made inside the window */
	lab_series level_us, based_us;   /* a level start inside the window: to the first snapshot, to the first with a base */
	uint64_t level_starts;           /* those level starts */
	uint64_t reads;                  /* frame reads */
	uint64_t multi_frames;           /* frames that read two snapshots or more (events came in faster than frames) */
} lab_work;

struct esim_lab {
	esim_lab_cfg cfg;
	bool ready;           /* the series are reserved (the first tick) */
	bool failed;          /* a series could not be reserved or a file could not be written */
	bool steady;          /* the steady window is open */
	bool settled;         /* ... and has ended (the engines stopped) */
	bool all_first;       /* every initial client has read a snapshot */
	bool lvl_busy;        /* a level begun inside the window has not yet settled: allocations go to its count */
	uint64_t steady_at;   /* when the window opens (or opened) */
	uint64_t steady_end;  /* when it ended */
	uint64_t lvl_until;   /* lvl_busy ends here (UINT64_MAX: clients still wait for their first snapshot) */
	uint32_t lvl_waiting; /* clients waiting for their first snapshot of that level */
	uint32_t clients;     /* the KPNP peers */
	uint32_t initial;     /* ... connected before the scenario's first other step */
	uint32_t firsts;
	uint32_t fps;         /* the highest of the clients' */
	uint64_t tick_us;     /* the tick in force when the window opened */
	uint64_t n;           /* esim_lab_tick calls so far: the run's own tick count */
	uint64_t grain_ns, overhead_ns;
	uint64_t outage_max_us; /* the scenario's longest outage */
	FILE *ticks;
	lab_timed sph[LAB_SPH];
	lab_timed cph[LAB_CPH];
	uint64_t interrupted, worst_ns;
	lab_series visible, changes, events, units;
	lab_series direct;    /* the encoder's records written straight into parts, in each tick of the window */
	uint64_t direct_seen; /* ... its count as of the last tick */
	lab_latency lat;
	lab_peer peer[ESIM_MAX_PEERS];
	lab_stamp *cmds;      /* [clients][cmd_cap] */
	lab_stamp *made;      /* [clients][made_cap] */
	size_t cmd_cap, made_cap;
	lab_outage *out;
	size_t nout;
	uint64_t closes, nobase, nobase_bytes, enc_bytes;
	lab_mem mem;
	lab_work work;
};

_Static_assert(ESIM_PH_S_DUE_LIST + 1 == ESIM_PH_C_RECV, "the server's phases come first, then the client's");
_Static_assert(LAB_SPH == 9u && LAB_CPH == 5u, "the side file's T and F lines name nine and five phases");

/* esim_lab_mem.c: called by esim_lab.c. */
bool esim_lab_mem_reserve(struct esim_lab *l, uint64_t seconds);
void esim_lab_mem_free(struct esim_lab *l);
/* The steady window opened: every allocator counts its calls from here. */
void esim_lab_mem_steady(esim_world *w);
/* The "memory" member of the case (nothing without a world). */
void esim_lab_mem_json(const esim_world *w, lab_json *j);
/* esim_lab_work.c: called by esim_lab.c. The series for about ticks server ticks and snaps snapshots in the window;
   false when one cannot be reserved. */
bool esim_lab_work_reserve(lab_work *k, uint64_t ticks, uint64_t snaps);
void esim_lab_work_free(lab_work *k);
/* The "work" member of the case (nothing without a world). */
void esim_lab_work_json(const esim_world *w, lab_json *j);
/* A server tick is over (its snapshots made): the library's counts are read, and in the steady window their growth
   in the tick is added to the figures. */
void esim_lab_work_tick(esim_world *w, struct esim_lab *l);
/* The server connection of peer: its count of snapshots made with no base, and the bytes the server's encoder has
   copied so far (white-box); false when the peer has no live connection on the server. */
bool esim_lab_mem_nobase(const esim_world *w, uint32_t peer, uint64_t *no_base, uint64_t *enc_bytes);
/* The server's encoder: its count of records written straight into parts, with no staging (white-box; 0 without an
   encoder, and until the encoder counts them). */
uint64_t esim_lab_mem_direct(const esim_world *w);
/* The server's diagnostic counts by code, added to sum[1 .. codes - 1], from its connections that hold memory
   (white-box; a connection that has ended is no longer counted). */
void esim_lab_mem_server_diag(const esim_world *w, uint64_t *sum, size_t codes);

#endif /* ESIM_LAB_PRIV_H */
