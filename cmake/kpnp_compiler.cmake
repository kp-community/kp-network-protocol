# SPDX-License-Identifier: GPL-2.0-or-later
# Language standard, warning and code-generation flags, applied per target (never with add_compile_options: the
# library may be a subproject of another build). No warning is disabled: code that warns is changed.
# The warning options are applied only when KPNP_WARNINGS is ON (the default for a top-level build): inside another
# project they would meet that project's own, and MSVC warns D9025 when a host's /W3 is overridden by /W4. The
# standard, conformance and code-generation options (C11, /permissive-, /utf-8, /fp:precise, -ffp-contract=off) are
# always on, because they change results, not only diagnostics.

function(kpnp_target_flags tgt)
	# C11 for the library and the tests, C++11 for the C++ header checks, without compiler extensions
	set_target_properties(${tgt} PROPERTIES
		C_STANDARD 11
		C_STANDARD_REQUIRED ON
		C_EXTENSIONS OFF
		CXX_STANDARD 11
		CXX_STANDARD_REQUIRED ON
		CXX_EXTENSIONS OFF)
	if(MSVC)
		# /fp:precise is the default, stated because float results feed the test vectors and trace hashes
		target_compile_options(${tgt} PRIVATE /permissive- /utf-8 /fp:precise)
		if(KPNP_WARNINGS)
			target_compile_options(${tgt} PRIVATE /W4)
		endif()
	else()
		target_compile_options(${tgt} PRIVATE -ffp-contract=off)
		if(KPNP_WARNINGS)
			# -Wstrict-prototypes, -Wmissing-prototypes and -Wvla exist for C only; C++ sources (the header checks)
			# get the rest
			target_compile_options(${tgt} PRIVATE
				-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wcast-qual
				$<$<COMPILE_LANGUAGE:C>:-Wstrict-prototypes -Wmissing-prototypes -Wvla>)
		endif()
	endif()
endfunction()
