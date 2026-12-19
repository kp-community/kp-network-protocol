# SPDX-License-Identifier: GPL-2.0-or-later
# Toolchain file of the clang preset: the compiler named by the environment variable KPNP_CLANG when it is set
# (clang is not always on PATH on Windows), else clang from PATH. clang++ is taken from the same folder; when there
# is none, the C++ header checks are turned off (KPNP_NO_CXX_HEADER_CHECK) rather than run with another compiler.
if(DEFINED ENV{KPNP_CLANG} AND NOT "$ENV{KPNP_CLANG}" STREQUAL "")
	file(TO_CMAKE_PATH "$ENV{KPNP_CLANG}" kpnp_clang)
	set(CMAKE_C_COMPILER "${kpnp_clang}")
	get_filename_component(kpnp_clang_dir "${kpnp_clang}" DIRECTORY)
	find_program(kpnp_clangxx NAMES clang++ PATHS "${kpnp_clang_dir}" NO_DEFAULT_PATH NO_CACHE)
	if(kpnp_clangxx)
		set(CMAKE_CXX_COMPILER "${kpnp_clangxx}")
	else()
		message(STATUS "kpnp: no clang++ beside ${kpnp_clang}: the header_cxx.* checks are off")
		set(KPNP_NO_CXX_HEADER_CHECK ON)
	endif()
else()
	set(CMAKE_C_COMPILER clang)
	set(CMAKE_CXX_COMPILER clang++)
endif()
