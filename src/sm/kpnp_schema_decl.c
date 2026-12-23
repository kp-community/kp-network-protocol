/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A schema's declarations as a kpnp_decl_set (kpnp_schema.h). Until the stage that builds it, the set is empty
   and no baseline is held. */

#include <string.h>

#include "sm/kpnp_schema.h"

/* 7.2, 7.5, 8.5 */
void kpnp_schema_decl_set(const kpnp_schema *sc, void *owner, uint64_t max_entities, kpnp_schema_walks *u,
	kpnp_decl_set *set)
{
	(void)sc;
	(void)owner;
	(void)max_entities;
	memset(u, 0, sizeof *u);
	memset(set, 0, sizeof *set);
	set->size = (uint32_t)sizeof *set;
}

/* 8.5, 7.6 */
bool kpnp_schema_baseline_held(uint64_t max_entities, kpnp_entity e, const kpnp_class *c, const kpnp_wval *row)
{
	(void)max_entities;
	(void)e;
	(void)c;
	(void)row;
	return false;
}
