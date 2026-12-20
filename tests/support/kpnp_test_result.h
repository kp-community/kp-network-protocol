/* SPDX-License-Identifier: GPL-2.0-or-later */
/* CHECK_R for the acutest programs: a call must give the result wanted, and the failure says both by name. Include
   it after acutest.h. Not part of the library. */

#ifndef KPNP_TEST_RESULT_H
#define KPNP_TEST_RESULT_H

#include "kpnp/types.h"

#define CHECK_R(call, want) \
	do { \
		kpnp_result got_ = (call); \
		TEST_CHECK_(got_ == (want), "%s gave %s, not %s", #call, kpnp_result_name(got_), kpnp_result_name(want)); \
	} while (0)

#endif /* KPNP_TEST_RESULT_H */
