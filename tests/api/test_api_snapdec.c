/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.api_snapdec: kpnp_client_snapshot_read's refusals of its arguments (8.1), which come before it looks at the
   client: a NULL client or output, an output of another size, the number 0, and a capacity with no entity or class
   array. The reads of a real client's snapshots are unit.client_snap's. */

#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "api_test.h"
#include "kpnp/kpnp.h"

typedef struct fixture {
	uint8_t row[16];
	kpnp_entity ents[1];
	kpnp_class_id cls[1];
	kpnp_rows_out out;
} fixture;

static void fixture_init(fixture *v)
{
	memset(v, 0, sizeof *v);
	v->out.size = SZ(v->out);
	v->out.entities = v->ents;
	v->out.class_of = v->cls;
	v->out.rows = v->row;
	v->out.row_stride = sizeof v->row;
	v->out.capacity = 1u;
}

static void refusals_before_the_client(void)
{
	fixture v;
	kpnp_snap_num one = kpnp_snap_num_of(1u);

	fixture_init(&v);
	EXPECT(kpnp_client_snapshot_read(NULL, one, &v.out), KPNP_E_INVALID);
	EXPECT(kpnp_client_snapshot_read(api_client(), one, NULL), KPNP_E_INVALID);
	EXPECT(kpnp_client_snapshot_read(api_client(), kpnp_snap_num_of(0u), &v.out), KPNP_E_INVALID);
	v.out.size = 0u;
	EXPECT(kpnp_client_snapshot_read(api_client(), one, &v.out), KPNP_E_STRUCT_SIZE);
	v.out.size = SZ(v.out) + 1u;
	EXPECT(kpnp_client_snapshot_read(api_client(), one, &v.out), KPNP_E_STRUCT_SIZE);
	fixture_init(&v);
	v.out.entities = NULL;
	EXPECT(kpnp_client_snapshot_read(api_client(), one, &v.out), KPNP_E_INVALID);
	fixture_init(&v);
	v.out.class_of = NULL;
	EXPECT(kpnp_client_snapshot_read(api_client(), one, &v.out), KPNP_E_INVALID);
	fixture_init(&v);
	v.out.rows = NULL;
	EXPECT(kpnp_client_snapshot_read(api_client(), one, &v.out), KPNP_E_INVALID);
}

TEST_LIST = {
	{"refusals_before_the_client", refusals_before_the_client},
	{NULL, NULL}
};
