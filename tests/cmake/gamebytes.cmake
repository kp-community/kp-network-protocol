# SPDX-License-Identifier: GPL-2.0-or-later
# unit.gamebytes: the stuffed-text splitter (9.4, 16), the first-byte test of a game unit (9.2, 9.3) and the items of a
# GAMEDATA body (9.3), through kpnp/codec/gamebytes.h.
kpnp_add_test(NAME unit.gamebytes SOURCES unit/test_gamebytes.c LABELS "unit;gamebytes")
target_include_directories(t_unit_gamebytes PRIVATE "${PROJECT_SOURCE_DIR}/src")
