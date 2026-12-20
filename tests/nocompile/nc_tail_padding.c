/* SPDX-License-Identifier: GPL-2.0-or-later */
/* nc_tail_padding: the assert tools/gen_layout_asserts.py writes for every public struct, KPNP_LAYOUT_ENDS_AT,
   refuses a struct with padding after its last member, on every target. The breach is on line 9000. */

#include <stddef.h>
#include <stdint.h>

#include "layout_asserts.h"

/* Six bytes of members in eight: two bytes of padding after the last. */
typedef struct nc_padded {
	uint32_t first;
	uint16_t last;
} nc_padded;

/* The same with the room named. */
typedef struct nc_fitted {
	uint32_t first;
	uint16_t last;
	uint16_t pad;
} nc_fitted;

void nc_entry(void);

void nc_entry(void)
{
#ifdef KPNP_NC_BREACH
#line 9000
	KPNP_LAYOUT_ENDS_AT(nc_padded, last);
#else
	KPNP_LAYOUT_ENDS_AT(nc_fitted, pad);
#endif
}
