# SPDX-License-Identifier: GPL-2.0-or-later
# unit.signon: the level sign-on state machine (white-box): the HELLO order on stream 0, LEVEL serial and game
# directory, the classes READY needs, READY and ENTER ordering, and the send gates.
kpnp_add_test(NAME unit.signon SOURCES unit/test_signon.c LABELS "unit;signon" INTERNAL)
