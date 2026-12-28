# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of the tick store's presence (fuzz_presence.c): the store's answer to "was the entity missing from a
# snapshot kept after this base" against a model, over runs of one set, skips of numbers and resets. fuzz_presence
# (clang-fuzz) and fuzz.presence.smoke (every preset) over fuzz/corpus/presence/seeds.txt, on the classic classes
# of tests/support.
kpnp_add_fuzz(NAME presence SOURCES fuzz_presence.c ../tests/support/kpnp_test_classic.c
	CORPUS corpus/presence/seeds.txt LABELS "presence;tickstore" LINK kpnp_test_refmodel)
foreach(tgt IN ITEMS fuzz_presence t_fuzz_presence_smoke)
	if(TARGET ${tgt})
		target_include_directories(${tgt} PRIVATE "${PROJECT_SOURCE_DIR}/tests/api")
	endif()
endforeach()
