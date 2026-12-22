# SPDX-License-Identifier: GPL-2.0-or-later
# api.binding_shape: the binding structs of kpnp/kpnp.h against rows shaped as RFC Section 16 describes them
# (tests/api/game_shapes.h), the server's declarations made by a real server (api_real.c). The registered fields
# come from the library's registry (kpnp/registry.h).
kpnp_add_test(NAME api.binding_shape SOURCES api/test_binding_shape.c api/api_real.c LABELS "api;binding"
	LINK kpnp_test_support)
target_include_directories(t_api_binding_shape PRIVATE "${PROJECT_SOURCE_DIR}/tests/api")
