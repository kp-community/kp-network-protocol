/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The real endpoint objects of api_test.h. Not part of the library. */

#include <stddef.h>
#include <string.h>

#include "api_test.h"
#include "kpnp_malloc_alloc.h"
#include "kpnp_test_random.h"

static kpnp_allocator g_alloc;
static kpnp_test_random g_random;
static kpnp_limits g_limits;
static kpnp_server *g_server;
static kpnp_allocator g_client_alloc;
static kpnp_test_random g_client_random;
static kpnp_limits g_client_limits;
static kpnp_proto_ver g_version;
static kpnp_client *g_client;

kpnp_server *api_real_server(void)
{
	kpnp_server_config c;

	if (g_server != NULL) {
		return g_server;
	}
	kpnp_malloc_alloc_init(&g_alloc);
	kpnp_test_random_init(&g_random, 1u, 0u);
	memset(&g_limits, 0, sizeof g_limits);
	g_limits.size = SZ(g_limits);
	g_limits.mtu = 1200u;
	g_limits.rate = kpnp_rate_of(25000u);
	g_limits.window = 65536u;
	g_limits.max_message = 65536u;
	g_limits.max_table_bytes = 65536u;
	g_limits.max_manifest = 4096u;
	g_limits.ack_delay = kpnp_dur_of_ms(25u);
	memset(&c, 0, sizeof c);
	c.size = SZ(c);
	c.limits = &g_limits;
	c.alloc = &g_alloc;
	c.random = &g_random.port;
	c.max_connections = 1u;
	c.level_arena_budget = 0u; /* the default: the floor counts the table values (kpnp/kpnp.h) */
	if (kpnp_server_create(&c, &g_server) != KPNP_OK) {
		g_server = NULL;
	}
	return g_server;
}

void api_real_server_end(void)
{
	kpnp_server_destroy(g_server);
	g_server = NULL;
}

kpnp_client *api_real_client_fresh(void)
{
	kpnp_client_config c;

	api_real_client_end();
	kpnp_malloc_alloc_init(&g_client_alloc);
	kpnp_test_random_init(&g_client_random, 1u, 0u);
	memset(&g_client_limits, 0, sizeof g_client_limits);
	g_client_limits.size = SZ(g_client_limits);
	g_client_limits.mtu = 1200u;
	g_client_limits.rate = kpnp_rate_of(25000u);
	g_client_limits.window = 65536u;
	g_client_limits.max_message = 65536u;
	g_client_limits.max_table_bytes = 65536u;
	g_client_limits.max_manifest = 4096u;
	g_client_limits.max_entities = 2048u;
	g_client_limits.max_classes = 256u;
	g_client_limits.max_tables = 64u;
	g_client_limits.max_table_entries = 65536u;
	g_client_limits.ack_delay = kpnp_dur_of_ms(25u);
	g_client_limits.history = 32u;
	g_client_limits.max_parts = 32u;
	g_version = kpnp_proto_ver_of(1u);
	memset(&c, 0, sizeof c);
	c.size = SZ(c);
	c.limits = &g_client_limits;
	c.alloc = &g_client_alloc;
	c.random = &g_client_random.port;
	c.level_arena_budget = 1048576u;
	c.versions = &g_version;
	c.version_count = 1u;
	if (kpnp_client_create(&c, &g_client) != KPNP_OK) {
		g_client = NULL;
	}
	return g_client;
}

kpnp_client *api_real_client(void)
{
	kpnp_word w;
	kpnp_client *c = api_real_client_fresh();

	memset(&w, 0, sizeof w);
	w.size = SZ(w);
	if (c != NULL && kpnp_client_connect_word(c, 100u, &w) != KPNP_OK) {
		api_real_client_end();
	}
	return g_client;
}

void api_real_client_end(void)
{
	kpnp_client_destroy(g_client);
	g_client = NULL;
}
