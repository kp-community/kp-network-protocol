/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.api_events: kpnp_server_send_event and kpnp_client_cevent through the public interface alone (9.1, 9.5):
   the arguments each refuses before it looks at its object. What the calls do on a connection is
   unit.server_send's. */

#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "api_test.h"
#include "kpnp/kpnp.h"

static const kpnp_conn_id C1 = {1u};

static kpnp_event_out event_out(const void *row)
{
	kpnp_event_out e;

	memset(&e, 0, sizeof e);
	e.size = SZ(e);
	e.cls = kpnp_class_id_of(3u);
	e.tick = kpnp_tick_of(7u);
	e.row = row;
	return e;
}

static kpnp_cevent_out cevent_out(const void *row)
{
	kpnp_cevent_out e;

	memset(&e, 0, sizeof e);
	e.size = SZ(e);
	e.cls = kpnp_class_id_of(5u);
	e.row = row;
	return e;
}

/* tb:TB7: a NULL object or argument, an id of none, a size not the library's, a class 0, a flag above 1 and a pad
   not zero are KPNP_E_INVALID (the size KPNP_E_STRUCT_SIZE), and the object is not read. */
static void arguments_refused_before_the_object(void)
{
	uint8_t row[16];
	kpnp_event_out e;
	kpnp_cevent_out c;

	memset(row, 0, sizeof row);
	e = event_out(row);
	EXPECT(kpnp_server_send_event(NULL, C1, &e), KPNP_E_INVALID);
	EXPECT(kpnp_server_send_event(api_server(), C1, NULL), KPNP_E_INVALID);
	EXPECT(kpnp_server_send_event(api_server(), kpnp_conn_id_of(0u), &e), KPNP_E_INVALID);
	e.size = SZ(e) - 4u;
	TEST_CHECK(kpnp_server_send_event(api_server(), C1, &e) != KPNP_OK);
	e = event_out(row);
	e.cls = kpnp_class_id_of(0u);
	EXPECT(kpnp_server_send_event(api_server(), C1, &e), KPNP_E_INVALID);
	e = event_out(row);
	e.reliable = 2u;
	EXPECT(kpnp_server_send_event(api_server(), C1, &e), KPNP_E_INVALID);
	e = event_out(row);
	e.pad = 1u;
	EXPECT(kpnp_server_send_event(api_server(), C1, &e), KPNP_E_INVALID);
	e = event_out(row);
	e.pad_end = 1u;
	EXPECT(kpnp_server_send_event(api_server(), C1, &e), KPNP_E_INVALID);
	c = cevent_out(row);
	EXPECT(kpnp_client_cevent(NULL, &c), KPNP_E_INVALID);
	EXPECT(kpnp_client_cevent(api_client(), NULL), KPNP_E_INVALID);
	c.size = SZ(c) - 4u;
	TEST_CHECK(kpnp_client_cevent(api_client(), &c) != KPNP_OK);
	c = cevent_out(row);
	c.cls = kpnp_class_id_of(0u);
	EXPECT(kpnp_client_cevent(api_client(), &c), KPNP_E_INVALID);
	c = cevent_out(row);
	c.reliable = 2u;
	EXPECT(kpnp_client_cevent(api_client(), &c), KPNP_E_INVALID);
	c = cevent_out(row);
	c.pad = 1u;
	EXPECT(kpnp_client_cevent(api_client(), &c), KPNP_E_INVALID);
}

TEST_LIST = {
	{"arguments_refused_before_the_object", arguments_refused_before_the_object},
	{NULL, NULL}
};
