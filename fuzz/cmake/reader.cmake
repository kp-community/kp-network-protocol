# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of the bounded reader (fuzz_reader.c): fuzz_reader (clang-fuzz) and fuzz.reader.smoke (every
# preset) over fuzz/corpus/reader/seeds.txt; fuzz.reader.seeds checks that every primitive vector of the RFC's
# Appendix A.2 is one of those seeds. tools/check.py gives fuzz_reader the dictionary fuzz/dict/reader.txt.
kpnp_add_fuzz(NAME reader SOURCES fuzz_reader.c CORPUS corpus/reader/seeds.txt LABELS bytes)
if(KPNP_BUILD_TESTS)
	kpnp_add_py_test(NAME fuzz.reader.seeds SCRIPT check_seeds.py
		ARGS "${PROJECT_SOURCE_DIR}/rfcs/kp-rfc-0003-kingpin-network-protocol.txt"
			"${CMAKE_CURRENT_SOURCE_DIR}/corpus/reader/seeds.txt"
		LABELS "fuzz;bytes")
endif()
