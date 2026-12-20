/* SPDX-License-Identifier: GPL-2.0-or-later */
/* What the tests of the public API share about the library as it stands: the result a call gives when its
   arguments pass every check, and the endpoint objects the calls are given, which the stubs never read through.
   When the endpoints are built, this file changes and the tests that include it follow. Include it after
   acutest.h. */

#ifndef KPNP_TESTS_API_TEST_H
#define KPNP_TESTS_API_TEST_H

#include <stdint.h>
#include <string.h>

#include "kpnp/kpnp.h"

/* The result of a call whose arguments pass its checks. */
#define API_PASSED KPNP_E_NOT_IMPLEMENTED

/* The size member of a struct, as a caller sets it. */
#define SZ(x) ((uint32_t)sizeof(x))

#define EXPECT(call, want) TEST_CHECK_((call) == (want), "%s", #call)
#define PASSES(call) EXPECT(call, API_PASSED)

/* With the size of obj set to 0 and to one more than it is, the call refuses it; restored, it gives `want`. */
#define SIZE_CHECK(obj, call, want) 	do { 		uint32_t keep_ = (obj).size; 		(obj).size = 0u; 		TEST_CHECK_((call) == KPNP_E_STRUCT_SIZE, "size 0 of %s: %s", #obj, #call); 		(obj).size = keep_ + 1u; 		TEST_CHECK_((call) == KPNP_E_STRUCT_SIZE, "size + 1 of %s: %s", #obj, #call); 		(obj).size = keep_; 		TEST_CHECK_((call) == (want), "restored size of %s: %s", #obj, #call); 	} while (0)
#define BAD_SIZE(obj, call) SIZE_CHECK(obj, call, API_PASSED)

/* With member `member` of obj set to `bad` the call is KPNP_E_INVALID; with the member as it was, it gives `want`. */
#define BAD_VALUE_CHECK(obj, member, bad, call, want) 	do { 		unsigned char keep_[sizeof((obj).member)]; 		memcpy(keep_, &(obj).member, sizeof keep_); 		(obj).member = (bad); 		TEST_CHECK_((call) == KPNP_E_INVALID, "%s.%s = %s: %s", #obj, #member, #bad, #call); 		memcpy(&(obj).member, keep_, sizeof keep_); 		TEST_CHECK_((call) == (want), "restored %s.%s: %s", #obj, #member, #call); 	} while (0)
#define BAD_VALUE(obj, member, bad, call) BAD_VALUE_CHECK(obj, member, bad, call, API_PASSED)

/* A struct the library fills: its pad is the library's to write, not the caller's to set. With the pad of obj set to
   1 the call still gives `want`; the pad is 0 again afterwards. */
#define PAD_IGNORED_CHECK(obj, call, want) \
	do { \
		(obj).pad = 1u; \
		TEST_CHECK_((call) == (want), "pad of %s: %s", #obj, #call); \
		(obj).pad = 0u; \
	} while (0)
#define PAD_IGNORED(obj, call) PAD_IGNORED_CHECK(obj, call, API_PASSED)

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
