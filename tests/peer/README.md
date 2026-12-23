<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# kpnp-peer

A known-good KPNP server and client over UDP, for the tests of this repository and for an engine that implements
the protocol and wants a peer to try itself against. A test program: it is not part of the library, and its own
sources use only the public headers of `include/kpnp` and the headers of `tests/support` and `tests/sim`.

Sockets are bound and connected on 127.0.0.1 only; any other address is refused.

## Roles

| Command | What it does |
|---|---|
| `kpnp-peer serve --port P [--files N] [--seconds S]` | A server for an engine's client. It answers the connect exchange (KPNP clients only: its level is not open), sends the classic level and the seeded world, a snapshot of every tick when one is due, and N in-band files. |
| `kpnp-peer connect --port P --judge connection [--seconds S]` | A client for an engine's server started with `+set ip 127.0.0.1`. It enters each level, fetches the files it is offered and ends the connection after S seconds. It judges the connection only: the sign-on, a level entered and a snapshot after each, every file offered done, and a clean end. |
| `kpnp-peer connect --port P [--files N] [--demo F] [--seconds S]` | The same client judging the world (the default, `--judge world`): every row it reads must equal the classic world of `--seed`, and the bytes of N files those of the seed. Only a server that serves the classic level and the seeded world passes it: `kpnp-peer serve` with the same `--seed`. `--demo F` records the run. |
| `kpnp-peer pair [--clients N] [--link NAME] [--seconds S] [--seed X]` | A server and N clients in one process, the clients judging the world. With a link profile each client reaches the server through a relay that applies the profile in both directions. |

Other options: `--files N` (files of the level, in-band, their bytes a function of the seed; at most 16),
`--level-change` (a second level halfway through), `--restart` (the server closes with reason 6 halfway and the
clients connect again), `--judge-seed X` (the clients judge against the world of X, not of `--seed`: a run that
must fail), `--log F` (JSON lines, standard output if not given). A server takes at most 8 connections and a pair
runs at most 8 clients. Exit status 0 passes, 1 fails, 2 is a command line the program refuses and 3 a run that
could not start (a socket, the log file or memory).

## Link profiles

`wan`, `loss`, `lossy` and `loss20` are the links of the endpoint simulator's scenarios (delay, jitter, loss,
reordering, duplicates); `lan`, `jitter` and `burst` are the peer's own (`peer_links.c`).

## What judges a run

With `--judge world` the world is a function of its seed. Each client keeps its own copy, steps it to the tick of
every snapshot it completes, and requires the entities it sees to be those the world shows it and every row it
reads to equal the world's row at that tick (the "event" field, which a held back record loses, is left out). A
server may hold entities back when room or credit is short (8.4): such an entity is left out or shown with an older
row the world gave it. The judge accepts that while the entity is shown with the tick's row at least once in any 40
snapshots in a row (two seconds of the peer's ticks, well beyond a round trip on every link profile).
Both modes also require: no protocol error or fault of either side, a level entered on every connection and a
snapshot after each level entered, each file done (with the bytes its seed gives, when the world is judged), and an
end that is clean (its own close, or the peer's with reason 0 or 6). No hash is pinned: the run is judged by the
world and the connection.

## Tests

`peer.pair.clean`, `.loss`, `.loss20`, `.files`, `.level_change`, `.restart`, `.demo` (the run recorded and
played back, every snapshot judged), `.wrong_seed` and `.wrong_files` (which must fail for the reason they name),
and `peer.connect` (a server and a client as two processes, in both judge modes) are labelled `peer;slow` and run
one at a time. `ctest -L peer` runs them with `peer.usage` and `peer.loop`.
