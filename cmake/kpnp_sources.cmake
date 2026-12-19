# SPDX-License-Identifier: GPL-2.0-or-later
# kpnp_add_sources(<component> <file>...): adds the files (relative to the source root) to KPNP_SOURCES.
# Called from cmake/src/<component>.cmake, which the top-level CMakeLists.txt includes; <component> names the
# fragment's component for the reader.

function(kpnp_add_sources component)
	list(TRANSFORM ARGN PREPEND "${PROJECT_SOURCE_DIR}/" OUTPUT_VARIABLE files)
	set(KPNP_SOURCES ${KPNP_SOURCES} ${files} PARENT_SCOPE)
endfunction()
