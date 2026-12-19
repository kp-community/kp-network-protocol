/* SPDX-License-Identifier: MIT */
#ifndef KPNP_KPNP_H
#define KPNP_KPNP_H

#include "kpnp/types.h"

typedef struct kpnp_server kpnp_server;
typedef struct kpnp_server_config { uint32_t size; uint32_t pad; size_t max_connections; } kpnp_server_config;

kpnp_result kpnp_server_create(const kpnp_server_config *cfg, kpnp_server **out);

#endif
