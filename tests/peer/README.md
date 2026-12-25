<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# kpnp-peer

A known-good KPNP server and client over UDP, for the tests of this repository and for an engine that implements
the protocol and wants a peer to try itself against. A test program: it is not part of the library, and its own
sources use only the public headers of `include/kpnp` and the headers of `tests/support` and `tests/sim`.

Sockets are bound and connected on 127.0.0.1 only; any other address is refused.

## Roles

| Command | What it does |
|---|---|
| `kpnp-peer serve --port P [--files N] [--seconds S] [--classes C]` | A server for an engine's client. It answers the connect exchange (KPNP clients only: its level is not open), sends the level of its class profile and the seeded world, a snapshot of every tick when one is due (each client's view cut to the entities below the `max_entities` its HELLO stated), and N in-band files. |
| `kpnp-peer connect --port P --judge connection [--seconds S]` | A client for an engine's server started with `+set ip 127.0.0.1`. It enters each level, fetches the files it is offered and ends the connection after S seconds. It judges the connection only: the sign-on, a level entered and a snapshot after each, every file offered done or still moving (below), and a clean end. |
| `kpnp-peer connect --port P [--files N] [--demo F] [--seconds S]` | The same client judging the world (the default, `--judge world`): every row it reads must equal the classic world of `--seed`, and the bytes of N files those of the seed. Only a server that serves the classic level and the seeded world passes it: `kpnp-peer serve` with the same `--seed`. `--demo F` records the run. |
| `kpnp-peer pair [--clients N] [--link NAME] [--seconds S] [--seed X]` | A server and N clients in one process, the clients judging the world. With a link profile each client reaches the server through a relay that applies the profile in both directions. |

Other options: `--classes classic|kingpin` (below; `classic` when not given), `--files N` (files of the level,
in-band, their bytes a function of the seed; at most 16),
`--level-change` (a second level halfway through), `--restart` (the server closes with reason 6 halfway and the
clients connect again), `--judge-seed X` (the clients judge against the world of X, not of `--seed`: a run that
must fail), `--judge-shift N`, `--rate N` and `--starve` (below), `--log F` (JSON lines, standard output if not
given). A server takes at most 8 connections and a pair
runs at most 8 clients.

The limits a client states in its HELLO (`connect` and `pair`): `--max-entities N` and `--max-classes N` (1 to
4294967295; 2048 and 256 when not given), `--history N` (16 to 1024; 32) and `--max-parts N` (1 to 255; 32). A value
outside the range 4.5 gives it is refused. The world numbers its entities up to 127, so a client stating
`--max-entities 64` or fewer sees the server cut its view, and the judge expects that cut. Exit status 0 passes, 1 fails, 2 is a command line the program refuses and 3 a run that
could not start (a socket, the log file or memory).

## Class profiles

`classic` is the classic level of `tests/support/kpnp_test_classic.h`. `kingpin` declares the classes Community
Kingpin's server declares (`tests/support/kpnp_test_kpclasses.h`): the same field names, forms, encodings and
parameters, the class numbers and declaration order, and the tables; its "parts" and "lighting" runs are made from
the seeded world's bytes in the form that engine's client reads. A client of that engine can hold it, so
`kpnp-peer serve --classes kingpin` lets it play the level and fetch its files. `connect --classes kingpin` binds the
same profile, so the peer runs against itself.

The `kingpin` profile declares `old_origin.x`, `.y` and `.z` of `kp.entity` as fresh fields (KP-RFC 0003, 8.2: a record
from the base leaves them out) and declares the class `kp.beam` beside it: the same fields, the old origin not fresh,
as the other end of a beam changes while the entity stays. The server gives `kp.beam` to one entity in eight of the
world's movers (entities that are not players), chosen by the seed again every 8 ticks, so that an entity in view
becomes a beam and stops being one, and `kp.entity` to the rest; the world draws a moving far end for every such
entity, as the old origin it keeps. `classic` declares neither, and is unchanged.

## Link profiles

`wan`, `loss`, `lossy` and `loss20` are the links of the endpoint simulator's scenarios (delay, jitter, loss,
reordering, duplicates); `lan`, `jitter` and `burst` are the peer's own (`peer_links.c`).

## What judges a run

With `--judge world` the world is a function of its seed. Each client keeps its own copy, steps it to the tick of
every snapshot it completes, and requires the entities it sees to be those the world shows it and every row it
reads to equal the world's row at that tick (the "event" field, which a held back record loses, is left out). A
server may hold entities back when room or credit is short (8.4): such an entity is left out or shown as the
snapshot's base has it. The client's snapshot event gives the base's number (`u.snapshot.base`), and the judge keeps
what every snapshot showed of each entity: an entity held back must be shown with the row its base showed, or be
absent when the base held none, and with no base it must be absent. It must also get its turn: it waits at most one
turn for every entity that waits, each turn as long as the base is behind (the greatest distance of a snapshot from
its base so far). That bound is the judge's own liveness check for the library's server, not 8.4's, which gives no
number; a snapshot with no base does not count towards it. `--rate N` makes the clients state a low rate (bytes a
second), which is what makes a server hold entities back; `--judge-shift N` makes the judge read every base N
snapshots too old, and `--starve` makes the server leave one entity that is not a player out of each client's views:
runs that must fail.
With `--classes kingpin` the judge holds the fresh old origin of `kp.entity` to this library's rule: the value changes
only when the entity is new to the client (not in the snapshot's base, or of another class there), and then equals the
world's; for an entity the base holds it is the base's. That is the rule of this library's server, which 8.2 allows
a server to exceed (to send the value again with head bit 1), so a failure here against another server is no breach
of the protocol. A beam's far end, its old origin, is judged in every snapshot like any other field. The client's
`fresh` line counts the old origins held to the base's value and to the world's (after a class change too) and the
beam rows read; `peer.pair.kingpin` needs each above zero.
Both modes also require: no protocol error or fault of either side, a level entered on every connection and a
snapshot after each level entered, the files (below; their bytes those its seed gives, when the world is judged),
and an end that is clean (its own close, or the peer's with reason 0 or 6). No hash is pinned: the run is judged by
the world and the connection.

Files are judged by progress, not by a deadline: every file asked for is done, or at the end of the connection its
transfer is still moving. Moving means both: stream 1, which carries the files, never went more than 3 seconds
without delivering bytes since the level's first file was asked for, the end included (a transfer that stops for
longer fails, also when it resumed: "a file stopped making progress"; at a rate where 8 datagrams of the mtu take
longer than 3 seconds, that time is the limit), and the stream 1 bytes since then are at least a quarter of what the
stated rate allows over that time less the other bytes received meanwhile, the snapshots and events among them ("a
file fell behind the rate"). When other traffic fills the rate, that second test asks for nothing and only the
first judges. The second takes the server to send at the client's stated rate: against a server that sends slower,
give `--rate` at or below what it sends. Over the run, the files done and those still moving must number at least
`--files`. Each client logs its figures in a "files" line.

## Tests

`peer.pair.clean`, `.loss`, `.loss20`, `.files`, `.level_change`, `.restart`, `.demo` (the run recorded and
played back, every snapshot judged), `.held` (entities held back, judged by their base: it must have held some),
`.kingpin` (the `kingpin` class profile on both sides, with files and a recording), `.cut` (clients stating 64
entities: the server must have cut some from their views), `.slow_files` (files at 4000 bytes a second, judged by
progress), and
`.wrong_seed`, `.wrong_files`, `.wrong_base` and `.starved` (which must fail for the reason they name),
and `peer.connect` (a server and a client as two processes, in both judge modes) are labelled `peer;slow` and run
one at a time. `ctest -L peer` runs them with `peer.usage` and `peer.loop`.
