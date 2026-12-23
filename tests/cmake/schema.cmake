# SPDX-License-Identifier: GPL-2.0-or-later
# unit.schema: the schema of a level (sm/kpnp_schema.h), white-box: the rules across messages, the limits, the
# baselines, the staging of a CLASSDEF and an allocation sweep of every declaration.
# unit.session_decl: a client's declarations through its session (conn/kpnp_session_decl.h), with a pair of
# sessions joined in memory, and the reference model as the oracle of a record read through its classes.
kpnp_add_test(NAME unit.schema SOURCES unit/test_schema.c LABELS "unit;schema" INTERNAL)
kpnp_add_test(NAME unit.session_decl SOURCES unit/test_session_decl.c support/kpnp_test_session_pair.c
	LABELS "unit;session" INTERNAL LINK kpnp_test_refmodel)
