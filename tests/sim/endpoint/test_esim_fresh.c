/* SPDX-License-Identifier: GPL-2.0-or-later */
/* esim.fresh: the judge's rule of fresh fields (esim_fresh.h), without the encoder: an entity that stays has the
   value its base holds, an entity new to the client the world's, a class change makes an entity new, and a value
   that is not what the rule gives is found by its field. */

#include "acutest.h"
#include "esim_fresh.h"

#define NF 3u

/* A base of 10, 20, 30 and a world of 11, 21, 31, for an entity the base holds with class 1. */
static esim_fresh_entry entry_of(const uint64_t *held)
{
	static const uint64_t base[NF] = {10u, 20u, 30u};
	static const uint64_t world[NF] = {11u, 21u, 31u};
	esim_fresh_entry e;

	e.nfresh = NF;
	e.in_base = true;
	e.cls = 1u;
	e.base_cls = 1u;
	e.held = held;
	e.base = base;
	e.world = world;
	return e;
}

/* An entity that stays with its base's values: no field is wrong; with a field the world's value instead, that field
   is. */
static void a_staying_entity_keeps_its_bases_values(void)
{
	const uint64_t same[NF] = {10u, 20u, 30u};
	const uint64_t moved[NF] = {10u, 21u, 30u};
	esim_fresh_entry e = entry_of(same);

	TEST_CHECK(!esim_fresh_new(&e) && esim_fresh_wrong(&e) == ESIM_FRESH_NONE);
	e.held = moved;
	TEST_CHECK(esim_fresh_wrong(&e) == 1u);
}

/* An entity new to the client has the world's values: the base's are no answer for it. */
static void a_new_entity_has_the_worlds_values(void)
{
	const uint64_t world[NF] = {11u, 21u, 31u};
	const uint64_t stale[NF] = {11u, 21u, 30u};
	const uint64_t basal[NF] = {10u, 20u, 30u};
	esim_fresh_entry e = entry_of(world);

	e.in_base = false;
	TEST_CHECK(esim_fresh_new(&e) && esim_fresh_wrong(&e) == ESIM_FRESH_NONE);
	e.held = stale;
	TEST_CHECK(esim_fresh_wrong(&e) == 2u);
	e.held = basal;
	TEST_CHECK(esim_fresh_wrong(&e) == 0u); /* the first field named */
}

/* An entity the base holds with another class is new: its values are the world's. */
static void a_class_change_makes_an_entity_new(void)
{
	const uint64_t world[NF] = {11u, 21u, 31u};
	esim_fresh_entry e = entry_of(world);

	e.base_cls = 2u;
	TEST_CHECK(esim_fresh_new(&e) && esim_fresh_wrong(&e) == ESIM_FRESH_NONE);
	e.held = e.base;
	TEST_CHECK(esim_fresh_wrong(&e) == 0u);
}

/* A class with no fresh field has nothing to be wrong. */
static void no_fresh_field_is_never_wrong(void)
{
	esim_fresh_entry e = entry_of(NULL);

	e.nfresh = 0u;
	TEST_CHECK(esim_fresh_wrong(&e) == ESIM_FRESH_NONE);
	e.in_base = false;
	TEST_CHECK(esim_fresh_new(&e) && esim_fresh_wrong(&e) == ESIM_FRESH_NONE);
}

TEST_LIST = {
	{ "a_staying_entity_keeps_its_bases_values", a_staying_entity_keeps_its_bases_values },
	{ "a_new_entity_has_the_worlds_values", a_new_entity_has_the_worlds_values },
	{ "a_class_change_makes_an_entity_new", a_class_change_makes_an_entity_new },
	{ "no_fresh_field_is_never_wrong", no_fresh_field_is_never_wrong },
	{ NULL, NULL }
};
