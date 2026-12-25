/* SPDX-License-Identifier: GPL-2.0-or-later */
/* kpnp-peer's roles as objects a loop can step: a server and a client (peer_server.c, peer_client.c), which
   peer_serve, peer_connect and peer_pair run, one process each or all in one, and the world they share. Not part of
   the library. Like peer.h it takes nothing from src/. */

#ifndef KPNP_PEER_ROLES_H
#define KPNP_PEER_ROLES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kpnp_test_classic.h"
#include "kpnp_test_kpclasses.h"
#include "lab_clock.h"
#include "peer.h"

/* The world every role knows by its seed: the players are entities 1 to PEER_SLOTS (peer.h), and the entity numbers
   run to 127, so that a client stating 64 entities or fewer sees a server cut its view. */
#define PEER_TICK_US 50000u
#define PEER_FILE_CHUNK 16384u

/* The roles' clock: the wall clock in microseconds. */
static inline uint64_t peer_clock_us(void)
{
	return lab_wall_ns() / UINT64_C(1000);
}

/* A row of any class of either profile: the size the judge reads rows at, and a slot that holds any of them. */
typedef union peer_row {
	gs_entity classic_entity;
	gs_player classic_player;
	kk_entity kingpin_entity;
	kk_player kingpin_player;
} peer_row;

/* A class profile as the roles use it (peer_classes.c): the server's declarations, the client's bindings, the
   classes of the world's rows, the fields the judge compares, and the world's rows made in its shapes. */
typedef struct peer_classes {
	const kpnp_class_desc *cls; /* in the order they are declared */
	const kpnp_class_bind *cbind;
	size_t class_count;
	const kpnp_table_desc *table;
	size_t table_count;
	const kpnp_level_desc *level;
	kpnp_class_id entity_class;
	kpnp_class_id beam_class;   /* the class of an entity drawn as a beam; zero when the profile has none */
	kpnp_class_id player_class;
	size_t entity_size; /* the size of a row of the entity class (and of the beam class) */
	bool fresh_old_origin; /* old_origin of the entity class is fresh (8.2); the beam class's is not */
	const kc_field *(*fields)(size_t k, size_t *count); /* class k by the classic index (KC_ENTITY ...) */
	void (*entity_row)(const gs_entity *s, void *out);   /* the world's entity row in this profile's shape */
	void (*player_row)(const gs_player *p, void *out);   /* the world's player row in this profile's shape */
} peer_classes;

/* The profile, made on first use. */
const peer_classes *peer_classes_of(peer_classes_kind kind);

/* The class of entity e of the world under the profile: none for an entity not in use; the beam class for one in eight
   of the world's movers (entities that are not players), chosen by the world's seed again every 8 ticks, when the
   profile has one; else the entity class. */
kpnp_class_id peer_entity_class(const peer_classes *pc, const kc_world *w, uint32_t e);

/* The rows of one tick as a server hands them to the library: the classic profile's are the world's own rows; the
   kingpin profile's are made here from them. */
typedef struct peer_stage {
	peer_row player[PEER_SLOTS];
	kpnp_class_id class_of[KC_MAX_EDICTS];
	kk_entity entity[KC_MAX_EDICTS];
} peer_stage;

/* The tick's rows, and what client i sees, in the profile's shapes; the pointers are into the stage or the world,
   valid until the world's next step or the next call. */
void peer_stage_rows(peer_stage *st, const peer_classes *pc, const kc_world *w, kpnp_rows *out);
void peer_stage_view(peer_stage *st, const peer_classes *pc, const kc_world *w, uint32_t i, kpnp_view *out);

/* The world's configuration: the same for the server and for the judge of each client. */
static inline void peer_world_config(uint64_t seed, kc_world_config *cfg)
{
	cfg->seed = seed;
	cfg->clients = PEER_SLOTS;
	cfg->present = 24u;
	cfg->visible = 10u;
	cfg->edicts = 128u;
}

/* The in-band files of a level: file i has the bytes kpnp_test_file_bytes gives for (peer_file_seed, i). */
static inline uint32_t peer_file_seed(uint64_t seed)
{
	return (uint32_t)(seed ^ (seed >> 32));
}

static inline uint64_t peer_file_size(uint32_t i)
{
	static const uint64_t sizes[3] = {0u, 16385u, 100000u};

	return sizes[i % 3u];
}

/* The server (peer_server.c). */
typedef struct peer_srv peer_srv;
/* Binds 127.0.0.1:port (0: any) and begins the level; NULL when it cannot. */
peer_srv *peer_srv_open(const peer_opts *o, peer_log *l, uint16_t port);
uint16_t peer_srv_port(const peer_srv *s);
/* One round: takes what arrived (waiting up to wait_us for the first), the events, the tick and the datagrams. */
void peer_srv_step(peer_srv *s, uint64_t now_us, uint64_t wait_us);
/* Whether the server saw no fault of its own or of a client's, and (need_client) took a client to its ENTER. */
bool peer_srv_ok(const peer_srv *s, bool need_client, const char **why);
void peer_srv_close(peer_srv *s);

/* A client (peer_client.c). */
typedef struct peer_cli peer_cli;
/* A client numbered index that connects to 127.0.0.1:port and is judged against the world of o->seed. */
peer_cli *peer_cli_open(const peer_opts *o, peer_log *l, uint32_t index, uint16_t port);
void peer_cli_step(peer_cli *c, uint64_t now_us, uint64_t wait_us);
/* Asks it to end the connection; it is over once it has taken its CLOSED event. */
void peer_cli_finish(peer_cli *c);
bool peer_cli_over(const peer_cli *c);
/* Whether the run was good: connected, levels entered, rows equal the world's, files done with equal bytes, no fault,
   a clean end. */
bool peer_cli_ok(const peer_cli *c, const char **why);
void peer_cli_close(peer_cli *c);
/* After a run that recorded o->demo: the file played through the demo player, every snapshot it reads judged as the
   live ones were, to the record that ends it; false with the reason in *why. */
bool peer_cli_replay(const peer_opts *o, const char **why);

#endif /* KPNP_PEER_ROLES_H */
