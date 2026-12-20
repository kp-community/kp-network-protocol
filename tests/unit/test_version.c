/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.version: the version functions agree with the macros of kpnp/version.h. */

#include "acutest.h"
#include "kpnp/version.h"

static void version_matches_macros(void)
{
	uint32_t v = kpnp_version();

	TEST_CHECK((v >> 16) == KPNP_VERSION_MAJOR);
	TEST_CHECK(((v >> 8) & 0xFFu) == KPNP_VERSION_MINOR);
	TEST_CHECK((v & 0xFFu) == KPNP_VERSION_PATCH);
}

static void api_version(void)
{
	TEST_CHECK(kpnp_api_version() == KPNP_API_VERSION);
	TEST_CHECK(kpnp_api_revision() == KPNP_API_REVISION);
}

_Static_assert(KPNP_API_VERSION >= 1u, "the interface version starts at 1");

TEST_LIST = {
	{ "version_matches_macros", version_matches_macros },
	{ "api_version", api_version },
	{ NULL, NULL }
};
