/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.version: the version functions agree with the macros of kpnp/version.h, and kpnp_api_compatible (kpnp/kpnp.h)
   makes the start-up check. */

#include <stdint.h>

#include "acutest.h"
#include "kpnp/kpnp.h"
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

/* The same interface version and a revision at least the headers': a newer library keeps the promise, an older one
   or another version does not; the library this test runs with does. */
static void api_compatible(void)
{
	TEST_CHECK(kpnp_api_compatible(KPNP_API_VERSION, KPNP_API_REVISION));
	TEST_CHECK(kpnp_api_compatible(KPNP_API_VERSION, KPNP_API_REVISION + 1u));
	TEST_CHECK(kpnp_api_compatible(KPNP_API_VERSION, UINT32_MAX));
	TEST_CHECK(!kpnp_api_compatible(KPNP_API_VERSION, KPNP_API_REVISION - 1u));
	TEST_CHECK(!kpnp_api_compatible(KPNP_API_VERSION + 1u, KPNP_API_REVISION));
	TEST_CHECK(!kpnp_api_compatible(0u, KPNP_API_REVISION));
	TEST_CHECK(kpnp_api_compatible(kpnp_api_version(), kpnp_api_revision()));
}

_Static_assert(KPNP_API_REVISION >= 1u, "an older revision is one below the headers'");
_Static_assert(KPNP_API_VERSION >= 1u, "the interface version starts at 1");

TEST_LIST = {
	{ "version_matches_macros", version_matches_macros },
	{ "api_version", api_version },
	{ "api_compatible", api_compatible },
	{ NULL, NULL }
};
