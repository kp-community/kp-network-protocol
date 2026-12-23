/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.api_rec: the recorder's calls (13) through the public interface alone: kpnp_client_demo_start,
   kpnp_client_demo_take and kpnp_client_demo_stop. The arguments each refuses before it looks at its object (NULL,
   a span with a length and no pointer) are checked on an object that is no object; the results a call that passes
   those checks gives are checked on a real client, one scenario at a time, each with its want below. What a
   recording holds is unit.demo_rec's. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "api_test.h"
#include "kpnp/kpnp.h"

#define INVALID(call) EXPECT(call, KPNP_E_INVALID)

/* The result of a call whose arguments pass every check, in each scenario. */
#define WANT_START_BEFORE_CONNECTED KPNP_E_NOT_IMPLEMENTED /* a client with no connection: KPNP_E_STATE */
#define WANT_TAKE_NO_RECORDING KPNP_E_NOT_IMPLEMENTED      /* nothing was started: KPNP_E_STATE */
#define WANT_STOP_NO_RECORDING KPNP_E_NOT_IMPLEMENTED      /* nothing runs: KPNP_E_STATE */
#define WANT_TAKE_AFTER_CLOSED KPNP_E_NOT_IMPLEMENTED      /* the CLOSED event taken, nothing started: KPNP_E_STATE */
#define WANT_START_AFTER_CLOSED KPNP_E_NOT_IMPLEMENTED     /* the attempt is over: KPNP_E_CLOSED */
#define WANT_STOP_AFTER_CLOSED KPNP_E_NOT_IMPLEMENTED      /* the attempt is over: KPNP_E_CLOSED */

static const kpnp_time_us T0 = {0u};

/* kpnp/kpnp.h, Failure: an argument a call refuses is KPNP_E_INVALID before the object is read, so an object that
   is no object serves. */
static void arguments_refused_first(void)
{
	kpnp_client *c = api_client();
	uint8_t bytes[8];
	size_t len = 0u;

	INVALID(kpnp_client_demo_start(NULL, 0u, T0));
	INVALID(kpnp_client_demo_take(NULL, kpnp_mspan_of(bytes, sizeof bytes), &len));
	INVALID(kpnp_client_demo_take(c, kpnp_mspan_of(NULL, 1u), &len));
	INVALID(kpnp_client_demo_take(c, kpnp_mspan_of(bytes, sizeof bytes), NULL));
	INVALID(kpnp_client_demo_stop(NULL));
}

/* 13: on a client that is not connected, no recording runs, so each call gives its want. */
static void calls_before_connection(void)
{
	kpnp_client *c = api_real_client_fresh();
	uint8_t bytes[8];
	size_t len = 0u;

	TEST_ASSERT(c != NULL);
	EXPECT(kpnp_client_demo_start(c, 0u, T0), WANT_START_BEFORE_CONNECTED);
	EXPECT(kpnp_client_demo_start(c, 4096u, T0), WANT_START_BEFORE_CONNECTED);
	EXPECT(kpnp_client_demo_take(c, kpnp_mspan_of(bytes, sizeof bytes), &len), WANT_TAKE_NO_RECORDING);
	EXPECT(kpnp_client_demo_stop(c), WANT_STOP_NO_RECORDING);
	api_real_client_end();
}

/* 13, kpnp/kpnp.h, Attempts: kpnp_client_demo_take works until destroy, after KPNP_CEV_CLOSED was queued and after it
   was taken too, where every other call but destroy is KPNP_E_CLOSED. */
static void take_works_until_destroy(void)
{
	kpnp_client *c = api_real_client();
	kpnp_client_event ev;
	uint8_t bytes[8];
	size_t len = 0u;

	TEST_ASSERT(c != NULL);
	EXPECT(kpnp_client_close(c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), ""), KPNP_OK);
	EXPECT(kpnp_client_demo_take(c, kpnp_mspan_of(bytes, sizeof bytes), &len), WANT_TAKE_AFTER_CLOSED);
	memset(&ev, 0, sizeof ev);
	ev.size = SZ(ev);
	EXPECT(kpnp_client_next_event(c, &ev), KPNP_OK);
	TEST_CHECK(ev.kind == KPNP_CEV_CLOSED);
	EXPECT(kpnp_client_demo_take(c, kpnp_mspan_of(bytes, sizeof bytes), &len), WANT_TAKE_AFTER_CLOSED);
	EXPECT(kpnp_client_demo_stop(c), WANT_STOP_AFTER_CLOSED);
	EXPECT(kpnp_client_demo_start(c, 0u, T0), WANT_START_AFTER_CLOSED);
	api_real_client_end();
}

TEST_LIST = {
	{"arguments_refused_first", arguments_refused_first},
	{"calls_before_connection", calls_before_connection},
	{"take_works_until_destroy", take_works_until_destroy},
	{NULL, NULL}
};
