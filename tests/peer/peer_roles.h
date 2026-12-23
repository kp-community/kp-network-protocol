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
#include "lab_clock.h"
#include "peer.h"

/* The world every role knows by its seed: the players are entities 1 to PEER_SLOTS (peer.h). */
#define PEER_TICK_US 50000u
#define PEER_FILE_CHUNK 16384u

/* The roles' clock: the wall clock in microseconds. */
static inline uint64_t peer_clock_us(void)
{
	return lab_wall_ns() / UINT64_C(1000);
}

/* The classic profile every role uses (its classes, tables and level), made on first use. */
static inline const kc_profile *peer_profile(void)
{
	static kc_profile profile;
	static bool made;

	if (!made) {
		kc_profile_init(&profile);
		made = true;
	}
	return &profile;
}

/* The world's configuration: the same for the server and for the judge of each client. */
static inline void peer_world_config(uint64_t seed, kc_world_config *cfg)
{
	cfg->seed = seed;
	cfg->clients = PEER_SLOTS;
	cfg->present = 24u;
	cfg->visible = 10u;
	cfg->edicts = 64u;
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
