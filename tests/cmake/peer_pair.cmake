# SPDX-License-Identifier: GPL-2.0-or-later
# kpnp-peer's roles (tests/peer): the server, the client, the pair and the judge, which need the classic world and
# the class profiles of tests/support. Added to the targets of peer.cmake (this file is read after it).
#   peer.pair.<name>   a server and its clients in one process over UDP on 127.0.0.1, the clients judged against the
#                      seeded world; one process, so none is left behind. Each runs alone (RUN_SERIAL), labelled
#                      peer;slow, so that a quick tier never runs it beside a build.
#   peer.pair.demo     the client records the run and the demo plays back to its end, every snapshot judged.
#   peer.pair.held, .held_wan, .wrong_base, .starved  entities held back, judged by their base (held must have held
#                                         some, and none is shown again after the client removed it); a shifted base
#                                         and a server that starves entities must be found
#   peer.pair.wrong_seed, peer.pair.wrong_files  the judge given another seed than the server's must fail, for the
#                      reason the summary names (not merely fail: a socket error would not pass).
#   peer.pair.kingpin  the classes Community Kingpin's server declares (--classes kingpin) on both sides, with files
#                      and a recording played back; fresh old origins held to the base and to the world (after a
#                      class change too) and beam rows must each have been judged.
#   peer.pair.kingpin_loss  the same classes on a lossy link: an entity that returns to a client's view after a snapshot
#                      without it shows the world's old origin, or the base's where its record was held back; and no
#                      entity is shown again as the base has it after the client's snapshot before did not show it.
#   peer.pair.cut      clients stating 64 entities against a world numbered to 127: the server cuts each view (it
#                      must have left some out) and the judge expects the cut, with no protocol error.
#   peer.pair.slow_files  files at a rate the snapshots nearly fill, judged by progress (peer_client.c): every file
#                      done or still moving at the end, at least one done and file bytes on the last level.
#   peer.connect       a server and a client as two processes (check_connect.py): the client judges the world, then
#                      the connection alone with two files (--judge connection).
target_sources(kpnp_peer_obj PRIVATE support/kpnp_test_classic.c support/kpnp_test_kpclasses.c
	support/kpnp_test_refmodel.c)
target_include_directories(kpnp_peer_obj PRIVATE "${PROJECT_SOURCE_DIR}/tests/api")
if(NOT WIN32)
	target_link_libraries(kpnp-peer PRIVATE m)
endif()

function(kpnp_add_peer_pair name)
	add_test(NAME peer.pair.${name} COMMAND kpnp-peer pair ${ARGN})
	set_tests_properties(peer.pair.${name} PROPERTIES LABELS "peer;slow" RUN_SERIAL TRUE TIMEOUT 30)
endfunction()

kpnp_add_peer_pair(clean --clients 1 --seconds 2 --seed 1)
kpnp_add_peer_pair(loss --clients 4 --seconds 3 --seed 2 --link lossy)
kpnp_add_peer_pair(loss20 --clients 2 --seconds 3 --seed 7 --link loss20)
kpnp_add_peer_pair(files --clients 2 --seconds 3 --seed 3 --files 3 --link lan)
kpnp_add_peer_pair(level_change --clients 2 --seconds 3 --seed 4 --level-change --files 1)
kpnp_add_peer_pair(restart --clients 2 --seconds 3 --seed 5 --restart)
kpnp_add_peer_pair(demo --clients 1 --seconds 2 --seed 6 --demo "${PROJECT_BINARY_DIR}/peer-pair.kpd")
kpnp_add_peer_pair(wrong_seed --clients 1 --seconds 2 --seed 8 --judge-seed 9)
set_tests_properties(peer.pair.wrong_seed PROPERTIES PASS_REGULAR_EXPRESSION "a player row that no slot")
kpnp_add_peer_pair(wrong_files --clients 1 --seconds 2 --seed 10 --judge-seed 12 --files 2 --link lan)
set_tests_properties(peer.pair.wrong_files PROPERTIES PASS_REGULAR_EXPRESSION "file bytes differ")

# a low rate makes the server hold entities back (8.4): the judge holds each to its base's row and to its turn; a judge
# that reads every base one snapshot too old must find the rows differ from the base's
kpnp_add_peer_pair(held --clients 2 --seconds 4 --seed 2 --link lan --rate 4000)
set_tests_properties(peer.pair.held PROPERTIES PASS_REGULAR_EXPRESSION "held [1-9][0-9]* rows.*\"ok\":true"
	FAIL_REGULAR_EXPRESSION "shown again [1-9]")
kpnp_add_peer_pair(held_wan --clients 2 --seconds 4 --seed 2 --link wan --rate 4000)
set_tests_properties(peer.pair.held_wan PROPERTIES PASS_REGULAR_EXPRESSION "held [1-9][0-9]* rows.*\"ok\":true"
	FAIL_REGULAR_EXPRESSION "shown again [1-9]")
kpnp_add_peer_pair(wrong_base --clients 2 --seconds 4 --seed 2 --link lan --rate 4000 --judge-shift 1)
set_tests_properties(peer.pair.wrong_base PROPERTIES PASS_REGULAR_EXPRESSION "not the base's|of the base left out")
# a server that never sends one entity of each client's view: only the turn bound finds it
kpnp_add_peer_pair(starved --clients 2 --seconds 6 --seed 2 --link lan --starve)
set_tests_properties(peer.pair.starved PROPERTIES PASS_REGULAR_EXPRESSION "past its turn")

kpnp_add_peer_pair(kingpin --clients 2 --seconds 3 --seed 14 --classes kingpin --files 2 --link lan
	--demo "${PROJECT_BINARY_DIR}/peer-pair-kingpin.kpd")
set_tests_properties(peer.pair.kingpin PROPERTIES PASS_REGULAR_EXPRESSION
	"the base's [1-9][0-9]*, the world's [1-9][0-9]* \\(a class change [1-9][0-9]*\\); beam rows [1-9][0-9]*.*\"ok\":true")
# the same classes on a link that loses and delays: an entity that returns to a client's view after the base shows the
# world's old origin, which the base's would not give, or is removed, and none is shown again as the base has it after
# the client's snapshot before did not show it; some entity returns in the run
kpnp_add_peer_pair(kingpin_loss --clients 2 --seconds 3 --seed 16 --classes kingpin --link lossy)
set_tests_properties(peer.pair.kingpin_loss PROPERTIES PASS_REGULAR_EXPRESSION
	"shown again 0[^0-9].*beam rows [1-9][0-9]*, returned [1-9][0-9]*.*\"ok\":true"
	FAIL_REGULAR_EXPRESSION "shown again [1-9]")
kpnp_add_peer_pair(cut --clients 2 --seconds 3 --seed 15 --max-entities 64)
set_tests_properties(peer.pair.cut PROPERTIES PASS_REGULAR_EXPRESSION "[1-9][0-9]* entities at or above.*\"ok\":true")
kpnp_add_peer_pair(slow_files --clients 1 --seconds 10 --seed 3 --files 3 --link lan --rate 4000)
set_tests_properties(peer.pair.slow_files PROPERTIES PASS_REGULAR_EXPRESSION
	"[1-9][0-9]* done, [0-9]+ of the last level's [0-9]+ done, [1-9][0-9]* bytes on it.*\"ok\":true")

kpnp_add_py_test(NAME peer.connect SCRIPT peer/check_connect.py ARGS "$<TARGET_FILE:kpnp-peer>" LABELS "peer;slow")
set_tests_properties(peer.connect PROPERTIES RUN_SERIAL TRUE TIMEOUT 60)
