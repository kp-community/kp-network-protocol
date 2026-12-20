# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of the control bodies (fuzz_control.c): fuzz_control (clang-fuzz) and fuzz.control.smoke (every
# preset) over fuzz/corpus/control/seeds.txt. tools/check.py gives fuzz_control the dictionary fuzz/dict/control.txt.
kpnp_add_fuzz(NAME control SOURCES fuzz_control.c CORPUS corpus/control/seeds.txt LABELS control)
