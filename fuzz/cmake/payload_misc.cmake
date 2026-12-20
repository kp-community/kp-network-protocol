# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of the bodies of LEGACY, GAMEDATA, FILEREQ and FILEDATA (fuzz_payload_misc.c): fuzz_payload_misc
# (clang-fuzz) and fuzz.payload_misc.smoke (every preset) over fuzz/corpus/payload_misc/seeds.txt. tools/check.py
# gives fuzz_payload_misc the dictionary fuzz/dict/payload_misc.txt.
kpnp_add_fuzz(NAME payload_misc SOURCES fuzz_payload_misc.c CORPUS corpus/payload_misc/seeds.txt LABELS payload)
