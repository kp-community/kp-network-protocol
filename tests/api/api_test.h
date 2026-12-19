/* SPDX-License-Identifier: GPL-2.0-or-later */
/* What the tests of the public API share about the library as it stands: the result a call gives when its
   arguments pass every check, and the endpoint objects the calls are given, which the stubs never read through.
   When the endpoints are built, this file changes and the tests that include it follow. Include it after
   acutest.h. */

#ifndef KPNP_TESTS_API_TEST_H
#define KPNP_TESTS_API_TEST_H

#include "kpnp/kpnp.h"

/* The result of a call whose arguments pass its checks. */
#define API_PASSED KPNP_E_NOT_IMPLEMENTED

#define EXPECT(call, want) TEST_CHECK_((call) == (want), "%s", #call)
#define PASSES(call) EXPECT(call, API_PASSED)

/* The objects the endpoint functions are given: a byte each, never read through. */
static inline kpnp_server *api_server(void)
{
	static char obj;

	return (kpnp_server *)&obj;
}

static inline kpnp_client *api_client(void)
{
	static char obj;

	return (kpnp_client *)&obj;
}

static inline kpnp_demo_player *api_demo(void)
{
	static char obj;

	return (kpnp_demo_player *)&obj;
}

#endif /* KPNP_TESTS_API_TEST_H */
