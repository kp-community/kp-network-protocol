# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of the game bytes (fuzz_gamebytes.c): the stuffed-text splitter, GAMEDATA items and the first-byte
# tests. fuzz_gamebytes (clang-fuzz) and fuzz.gamebytes.smoke (every preset) over fuzz/corpus/gamebytes/seeds.txt.
kpnp_add_fuzz(NAME gamebytes SOURCES fuzz_gamebytes.c CORPUS corpus/gamebytes/seeds.txt LABELS gamebytes)
