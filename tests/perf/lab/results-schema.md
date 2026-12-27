<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# The lab's files

What `kpnp-esim lab`, the micro benches and the lab's Python tools write and read. Integers only: nanoseconds,
microseconds, bytes and counts; ratios, medians across repeats and percentages are computed by the reading tool. The
one exception is `judge.on`, a JSON boolean.

## Results: `kpnp-lab/1`

One JSON object per file. `kpnp-esim lab` writes it with `lab_json` (no white space, one line); a file the runner
merges may be indented. `side` is `lib` for this repository's lab and `engine` for a file an engine harness writes in
the same form.

```
{ "schema": "kpnp-lab/1",
  "run": { "side": "lib"|"engine", "commit", "dirty", "preset", "compiler", "build_type", "c_flags", "pointer_bits",
           "machine": {"cpu", "cores", "threads", "ram_mb", "os"}, "power_plan",
           "pinned_cpu", "sibling_cpu", "priority", "clock_resolution_ns", "clock_overhead_ns",
           "phase_overhead_ns" (a bench that times a phase with both clocks), "repeats", "warmup", "started",
           "session_id" },
  "cases": [ { "scene", "scene_source": "provisional"|"measured"|"synthetic", "clients", "protocol": "kpnp"|"p32",
      "link_name", "seconds", "tick_usec", "snap_usec", "fps", "hash", "pointer_bits",
      "steady_from_us", "steady_us",
      "scene_stats": { "visible_per_snapshot": SUMMARY, "changes_per_frame": SUMMARY, "events_per_snapshot": SUMMARY,
                       "units_per_snapshot": SUMMARY },
      "load": { "pinned_pct", "sibling_pct", "machine_pct", "waited_ms",
                "during_pinned_pct", "during_sibling_pct", "during_machine_pct", "not_quiet" },
      "bytes":     { "s2c"|"c2s": { WINDOW: { "total", "per_second": SUMMARY_CLIENTS, "wire_per_second": SUMMARY_CLIENTS,
                                              "per_snapshot": SUMMARY, "header", "by_type": {TYPE: {"count", "bytes"}},
                                              "messages_per_snapshot": {"EVENT": SUMMARY, "LEGACY": SUMMARY} } } },
      "datagrams": { "s2c"|"c2s": { WINDOW: { "total", "per_second": SUMMARY_CLIENTS, "by_cause": {CAUSE: N},
                                              "window_us", "clients" } } },
      "refused":   { "count", "connectionless", "listed": [ {"time_us", "dir", "peer", "len", "why"} ] },
      "level":     { "time_us": SUMMARY, "to_based_us": SUMMARY },
      "cpu":       { "server": { PHASE: TIMED, "total": TOTAL }, "client": { PHASE: TIMED, "total": TOTAL },
                     "interrupted_ticks", "noise_worst_ns" },
      "memory":    { "server"|"client_max": { "peak", "end", "per_level": [..], "slope_per_hour", "allocs_steady",
                                              "allocs_level", "allocs_last_us" },
                     "server_split": { "tick_store", "conns", "levels", "live",
                                       "conn_parts": { "s0_queue", "s1_queue", "rx_streams", "direct_queue", "session",
                                                       "delivery_other", "endpoint", "free", "block" } } },
      "work":      { "tick_store": { "rows_packed", "rows_copied", "rows_compared", "rows_compare_skipped",
                                     "bytes_compared", "rows_read", "evictions": SUMMARY },
                     "encoder": { "rows_unpacked", "records_encoded", "records_remembered", "held",
                                  "records_staged", "records_direct": SUMMARY },
                     "snapshots": { "made", "parts": SUMMARY, "held_per_snapshot": SUMMARY, "held_snapshots",
                                    "held_at_part_cap", "held_below_part_cap" },
                     "client": { "reads", "frames_with_several_reads", "rows_per_read": SUMMARY,
                                 "class_runs_per_read": SUMMARY } },
      "polls":     { "server_per_tick", "server_empty_per_tick": SUMMARY },
      "latency":   { "send_delay_us", "take_delay_us", "delivery_delay_us", "frame_phase_us", "cmd_to_state_us",
                     "base_age": SUMMARY, "cmd_unmatched", "snap_unmatched", "send_unmatched" },
      "link":      { "gap_max_ms", "gaps_over_250ms", "recover_ms": [..], "recover_based_ms": [..], "unrecovered",
                     "nobase", "nobase_bytes", "closes", "read_gone", "diag": {CODE: N},
                     "diag_server": {CODE: N} },
      "judge":     { "on": true|false, "breaches", "stepbacks", "deep_stepbacks", "judged", "new_entries" } } ] }
WINDOW          = "level" | "steady" | "run"
SUMMARY         = {"n", "sum", "min", "median", "p90", "p99", "max"}             (integers: ns, bytes, us)
                  plus, only when they apply, "dropped" (values not kept, > 0) and "stride" (every k-th value kept, k > 1;
                  "n", "sum" and the ranks are then of the values kept)
SUMMARY_CLIENTS = SUMMARY over the clients, plus {"worst_client"}
TIMED           = {"per_tick_ns" or "per_frame_ns": SUMMARY (over ticks, of the cross-repeat medians),
                   "calls", "repeat_medians": [..], "repeat_p99s": [..], "spread": max - min of repeat_medians,
                   "per_call_ns": SUMMARY or absent, "before_steady": {"calls", "sum_ns"}}
TOTAL           = {"per_tick_ns" or "per_frame_ns": SUMMARY, "repeat_medians": [..], "repeat_p99s": [..], "spread"}
```

What the members mean:

- `run.clock_resolution_ns` is the smallest non-zero step of the clock (`lab_clock_grain_ns`); `clock_overhead_ns` the
  cost of one timed begin and end of the wall clock, from 100,000 pairs, of which about half falls inside each timed
  value (the simulator's own pair, and the benches': `snap_clock` writes the same). `phase_overhead_ns`, in the file of
  a bench that times a phase with both clocks (`snap_clock`), is the cost of that pair, which also reads the thread's
  clock. Figures are
  given raw, never corrected by it. The runner checks `clock_resolution_ns` equal across repeats on Windows only
  (elsewhere it is the cost of one read and varies).
- `run.pinned_cpu`, `sibling_cpu` and `priority` record where the process ran, and are absent for a suite that pins
  nothing. `load` is the processor load over the 5 s before the case (`pinned_pct`, `sibling_pct`, `machine_pct`) and
  the highest load during the timed repeats (`during_*`; `during_pinned_pct` is the case itself, and
  `during_machine_pct` includes it); `waited_ms` is how long the runner waited for a quiet machine, and `not_quiet` is
  1 when the wait ended without one (absent otherwise).
- `scene_source` comes from the template's `# scene_source:` line: `provisional` for a scene whose values are first
  estimates, `measured` once an engine's own capture replaced them, `synthetic` for the classic stress world (never
  calibrated against play). `scene_stats` describes the scene itself, so that two cases compared have the same scene:
  per snapshot a client completed in the steady window, the entities it holds, the sound events (`KPNP_CEV_EVENT`)
  and the temporary-entity units (in the `KPNP_CEV_GAME_BYTES` events of LEGACY bodies) it took since the snapshot
  before (`units_per_snapshot` is 0 in a scene without units, and absent from files written before it was counted,
  which still validate); and the entities that changed in each tick (`changes_per_frame`).
- `link_name` is the case's link as the runner named it; `link` is the object of link figures.
- `pointer_bits` in a case (optional) overrides `run.pointer_bits` for that case; `join` reads it first.
- `steady_from_us` and `steady_us` are the steady window's virtual start and length. The window opens 2 s after the
  first snapshot of every client that connects before the scenario's first step of another kind (every client of a
  template; the first 16 of the soak) and closes at the settle. In a scene with `newlevel` it holds the later level
  starts by design; their allocations are counted apart (`allocs_level`). With `--time 1` a run whose window never
  opened fails; both members are 0 when it never opened.
- `bytes` counts whole datagrams: `total` and the rates are `header` plus every `by_type` entry's bytes (type, length
  and body of each message); the `wire_` members add 28 bytes of IPv4 and UDP headers per datagram. `s2c` is server to
  client, `c2s` the reverse. A datagram is counted where it enters a link, lost ones included; a datagram a
  scenario's drop rule takes before the link is not counted. Datagrams of a protocol 32 peer and of a sealed
  connection are not counted.
- `per_snapshot` exists server to client only: the bytes of every datagram from one first part to the next, for each
  client, leaving out each client's last interval; an interval is credited to the windows open when it ends, and one
  that spans a level start includes the level's declarations. `messages_per_snapshot`, server to client in the
  steady window only, counts the EVENT and the LEGACY messages of the same intervals (a message whose datagram the
  codec refused is not counted; a sound sent reliably travels in a STREAM, not an EVENT); absent from files written
  before it was counted, which still validate.
- `by_type` keys are the message types seen, by name (`SNAP`, `INPUT`, `STREAM`, `EVENT`, `LEGACY`, `GAMEDATA`, ...),
  and `other` for what the codec refuses; a type not seen is absent (a reader takes it as 0). `by_cause` always has
  its seven keys: server to client `close`, `snap` (a first part), `snap_part`, `stream` (a STREAM and no EVENT,
  LEGACY or GAMEDATA), `unit` (EVENT, LEGACY or GAMEDATA without SNAP, with or without a STREAM), `ack` (no
  message), `other`; client to server `close`, `input_cmd`, `input_ack` (an INPUT with a count of 0 and nothing
  else), `stream`, `ack`, `cevent`, `other`. A datagram has one cause, taken in the order `close`, then the list's
  order with `unit` before `stream`. A connectionless datagram of a KPNP client is `other`.
- `datagrams.*.*.window_us` is the sum over clients of their time in the window and `clients` the clients with a time
  in it: a count over `window_us` / 10^6 is a rate per client. The `level` window's counters are sums over every
  level start of every client; `level.time_us.n` is the number of level windows that ended.
- `refused` lists datagrams the codec refused (at most 16 listed, all counted): a counted figure, compared like
  `bytes`.
- `window` `level` runs from a client's `kpnp_server_level` to its first `KPNP_CEV_SNAPSHOT` (a second
  `kpnp_server_level` while it is open starts it again); `steady` as above; `run` is everything. Client to server
  datagrams by cause in the `level` window are the declaration stream's acknowledgements.
- `level.time_us` is the virtual time of the level window per client; `to_based_us` the time to the first snapshot
  with a base.
- `cpu` phases are named as in `esim_phase`: `s.tick s.due s.snap s.event_out s.level s.poll s.recv s.events
  s.due_list` and `c.recv c.read c.cmd c.poll c.events`. `s.event_out` holds the calls that send the tick's events and
  units (`kpnp_server_send_event`, `kpnp_server_game_bytes`); `s.due_list` the calls of `kpnp_server_due` (the
  connections that have work), reported apart from `s.snap` and `s.poll`, with no calls where the simulator does not
  make that call (the runner and the table take a phase with no calls). The runner adds `total` for each side and,
  for the server, `total_less_poll` (the per-tick sum without `s.poll` and `s.due_list`, whose calls follow the
  simulator's turns, so that the figure is one an engine's tick could be compared to). A phase near the clock's grain
  (`s.due`, `s.events`, `c.poll`, `c.events`) and a phase whose call count follows the simulator's turns rather than
  the ticks (`s.poll`, `s.due_list`, `c.poll`) has per-tick sums and call counts only, no `per_call_ns`. With clients at `fps`, `s.poll` and `c.poll` sums are the simulator's,
  not an engine's: the simulator polls in each turn it runs. `before_steady` is each phase's calls and summed time
  before the steady window (the level start, the first snapshots with no base, the handshake); the runner keeps the
  median of `sum_ns` across repeats. `total` is the merging side's per-tick (per-frame) sum of the side's phases; an
  engine's file carries it for `join` to give processor ratios. `c.read` holds the client engine's frame reads only;
  the judge's reads are timed only for a client without frames. A client with frames reads in the frame after a
  snapshot event the snapshot that event named (an engine reads once, at its event; a snapshot the library gave up
  before its frame is `read_gone`, not a breach), so `c.read` has `calls` reads, `per_call_ns` the cost of one and
  `per_frame_ns` the sum over every frame, most of which read nothing: its mean is the cost per frame. A timed
  repeat (`--time 1`) with the judge off makes none of the simulator's per-turn statistics reads and keeps no
  oracle records unless a results file is written (its `changes_per_frame` needs them).
- `interrupted_ticks` counts ticks whose wall time passed their thread time by more than 10 % and 50 us. The bracket
  covers the server engine's tick only; the phases that run in the turns between ticks (`s.poll`, `s.recv`, `c.recv`,
  `c.poll`, the event phases) are not covered by it, and the cross-repeat median is their defence. On Windows the
  thread's cycle count includes interrupt and deferred-call time taken while the thread ran, so this catches a switch
  away, not an interrupt. `noise_worst_ns` is the largest per-tick sum of the server's phases of any repeat. In a merged file `interrupted_ticks` is the median of the repeats' and `noise_worst_ns` the
  largest; `per_call_ns` is the member-wise median of the repeats' and `repeat_p99s` each repeat's p99, whose spread
  judges a p99 figure.
- `memory` figures are bytes; they are compared only between files with the same `pointer_bits`. `allocs_steady`
  counts allocation calls in the steady window outside a level start, `allocs_level` those from a level begun inside
  the window until 2 s after every connected client's first snapshot of it, and `allocs_last_us` is the virtual time of
  the last allocation call in the window (0 when none), so warm-up and steady allocation can be told apart (a call is counted, with its time, at the server tick after
  it). In `client_max` each count is the largest of any client, so the members may come from different clients. A
  tick store that is still filling its pages, or a client's decoder whose held snapshots reach a new high, allocates
  inside the window: read `allocs_last_us` beside `allocs_steady`.
  `slope_per_hour` is absent with fewer than two readings; readings are taken at a server tick, so a level begun in
  the last 60 s before the settle gives none. `server_split.live` is the server's live bytes when the split was read;
  what it holds beyond the three members is the server's own block. `conn_parts` is one connection's block by part, in
  bytes, as the split was read: stream 0's send queue and stream 1's, the receive streams (ring, bitmap and message
  buffer), the direct queue, the session (its scratch, hold queue and parameters at their most, which also holds an
  EVENT body joined across calls), the rest of delivery (the send streams' segment tables, the acknowledgement window,
  pacing, counts), the endpoint's own (the datagram buffer and the peer's limits), what the block has left (`free`)
  and the block (`block`, the sum of the others).
- `work` is what the library did, counted in the steady window, equal on every repeat and on every preset: the tick
  store's and the encoder's own counts, the growth of each in every server tick as a SUMMARY (`rows_packed`,
  `rows_copied`, `rows_compared` and `rows_compare_skipped` (the server's: the rows its tick compared with the bytes
  it kept of the tick before, and the rows it packed with no compare because their entity had changed on the ticks
  before and rests; absent from results written before they were counted, which still validate and compare),
  `bytes_compared`, `rows_read` (the rows the encoder read from the store), `evictions`;
  `rows_unpacked`, `records_encoded`, `records_remembered`, `held`);
  `snapshots` the snapshots made in the window (`made`), their parts and the records each held back as SUMMARYs over
  the snapshots, how many held any (`held_snapshots`) and whether such a snapshot had as many parts as it may (a
  snapshot with a base at most the client's `max_parts` or 4, one with no base `max_parts`) (`held_at_part_cap`: the
  part count stopped it) or fewer (`held_below_part_cap`: the client's rate credit, or the room left in the datagrams,
  did), and how many of them, and how many records, were made while a level start of the window awaited the client's
  first based snapshot (`held_snapshots_after_level_start`, `held_records_after_level_start`). `completed` is the
  snapshots made inside the window that a client completed, counted when it completes, even after the window closes:
  `completed / made` is the complete-snapshot rate over one set of snapshots. It is a rate of complete snapshots, not of
  datagrams the link lost: where the client's rate binds, a part replaced in the queue also makes a snapshot
  incomplete. With a link that loses a fraction p of datagrams and no other cause it is about (1-p)^parts.
  `level_change` is the level starts that began inside the steady window (`level_starts`): `time_us` and
  `to_based_us` the time from each, as the server's `kpnp_server_level` call returned OK, to the client's first
  snapshot and to its first with a base. `level.time_us`, which holds every level start (the first, at connect, too),
  is not this. `client` has the frame reads, the frames that read two snapshots or more (events came in faster than
  frames), the entities each read gave and the runs of one class among each read's rows (the player's row first; a
  row whose class differs from the row before begins a run). The client's read looks a class up once a run, not
  once a row.
- `polls` is the server's connection polls in each server tick of the steady window, as the simulator makes them
  (each connection the server's due list names at a turn, polled until it gives nothing), and those that gave no
  datagram. Absent from files written before they were counted.
- `work.encoder.records_direct` is the encoder's count of records written straight into a snapshot's parts, with
  no staging, and `records_staged` its count of records staged for a rank, in the snapshots it kept, each as its
  growth in each server tick of the steady window, as the other encoder counts. With every record of every snapshot
  sent, `records_staged` is 0 and `records_direct` is the records written. Both are absent from files written before
  they were counted; a file of the lab before them may hold `encoder_direct.records_direct` instead, which the runner
  still reads.
- `latency` figures are SUMMARYs in virtual microseconds; `send_delay_us`, `take_delay_us` and `delivery_delay_us` are
  the library's own delays, `frame_phase_us` the wait from the datagram that completed a snapshot to the client frame
  that reads it (up to one client frame; one value for each snapshot a frame reads, so a frame that reads two gives
  two), `cmd_to_state_us` the time from a command to the first client frame that
  reads a snapshot covering it, `base_age` RFC 8.1's `base` field of each completed snapshot. A client without frames
  reads at the event, so its frame phase is 0. The send and delivery delays are the library's own: each subtracts the
  transit of the datagram concerned as the link drew it (the link's configured delay stands in only when that transit
  is not known), so a link that delays, jitters or reorders adds nothing to them, and a value above 0 is a finding on
  any link; a datagram that waited behind a bottleneck or was lost and resent is the library's wait as seen from the
  link's input. The runner's table prints the three for the clean link only.
  `*_unmatched` count the lookups that found no stamp (a command, a made snapshot or a send older than the ring):
  a value above 0 means the summary lost its oldest values.
- `judge.stepbacks` (written with the judge on, in the untimed repeat) counts the entities shown at an older version than
  a snapshot before showed and `deep_stepbacks` those deeper than the base distance allows (RFC 8.4), over the clients.
  `judge.judged` is the snapshots the judge judged in the steady window and `judge.new_entries` the entities of them
  that were new to their client (not in the snapshot's base, in it with another class, or in a snapshot with no base), over
  the clients: a proxy for the records with head bit 1, equal to them by this library's server's rule (which sends
  fresh values for no other entity), not counted on the wire (the runner's "Snapshot loss" table gives
  `new_entries / judged` as "new to the client per snapshot (judge)"). Both are absent from files written before
  they were counted.
- `link` figures are scalars over the clients: `gap_max_ms` the longest virtual gap between two snapshots read by any
  client, from its first snapshot to the end (in a scene with `newlevel` that is usually the level change),
  `gaps_over_250ms` the sum over clients; `recover_ms` and `recover_based_ms` have one entry per outage that recovered
  (to the first complete snapshot, and to the first with a base), and `unrecovered` counts those that did not;
  `nobase` and `nobase_bytes` the snapshots made with no base after an acknowledgement; `closes` the connections
  closed (no causes); `read_gone` the frame reads that found their snapshot already released, and the snapshot events that found no
  room in the client's queue (0 on a link with no loss, no
  burst, no bottleneck and no outage, which the simulator checks); `diag` the clients' deliveries' diagnostic counts and `diag_server` the server's, both from the connections
  that still hold memory at the end (a connection that ended is counted on neither side).
  Protocol 32 peers are left out.

## What one run writes

`kpnp-esim lab --json F` runs one scenario once and writes a `kpnp-lab/1` file of one case with one repeat. The merged
file above is the runner's. Member by member:

| Member | One run | The runner |
|---|---|---|
| `run.side` | `lib` | - |
| `run.pointer_bits`, `clock_resolution_ns`, `clock_overhead_ns` | written (measured at the start) | checks them equal across repeats (`clock_resolution_ns` on Windows only) |
| `run.pinned_cpu`, `priority` | written when `--pin` was given (`priority` is `high`), else absent | records `sibling_cpu` and the power plan; leaves them out for a suite that pins nothing |
| `run.repeats`, `warmup` | 1 and 0 | the real counts |
| `run.commit`, `dirty`, `preset`, `compiler`, `build_type`, `c_flags`, `machine`, `power_plan`, `sibling_cpu`, `started`, `session_id` | absent (the C side does not know them) | adds them |
| `cases[0].scene`, `clients`, `protocol`, `seconds`, `tick_usec`, `snap_usec`, `fps` | written from the scenario (`scene` is its name, `protocol` is `kpnp`; `tick_usec` and `snap_usec` are those in force when the steady window opened) | adds `scene_source` and `link_name`, and the case's own name for the scene |
| `steady_from_us`, `steady_us` | written | checks every repeat equal |
| `hash` | the trace's hash; absent with `--trace 0` | takes it from the untimed repeat and checks it equal across presets |
| `scene_stats` | written | checks it against the case it is joined with |
| `load` | absent | adds it (see below) |
| `bytes`, `datagrams`, `level`, `refused` | written (the wire part) | takes them from the untimed repeat and checks every repeat equal; a member in one file and not the other is reported as absent |
| `cpu` | with `--time 1`: each phase's `per_tick_ns` or `per_frame_ns` is the summary over this repeat's ticks or frames, with `calls` and `before_steady`; `per_call_ns` where the phase allows; no `repeat_medians` or `spread`; `interrupted_ticks` and `noise_worst_ns` of this repeat. Absent with `--time 0` | replaces `per_tick_ns` by the median across repeats tick by tick (from the `--ticks` files), adds `repeat_medians`, `repeat_p99s`, `spread` and `total` |
| `memory` | with `--alloc plain`: all members; with `--alloc test`: `peak` and `end` only | checks equal across repeats of one preset |
| `latency`, `link` | written | takes them from the untimed repeat |
| `judge` | `on` and `breaches` | - |

The micro benches' `--json` (`snap_clock`, `client_clock`) writes the same schema: `schema` and `run` as above, with
`repeats` (5 unless `--repeats` says otherwise) and `warmup` (1), `clock_overhead_ns` the cost of the benches' own
timed pair (`lab_phase_begin` and `lab_phase_end`), and one case for each configuration they time: `scene` the
bench's name (`snap_clock`, `client_clock`), `protocol` `kpnp`, `clients`, and in `scene_stats` the configuration
(`present`, `visible`, `ticks`, and `direct_max` or `world` and `entries_read`) and the work the encoder did over the
timed ticks of one repeat, equal on every repeat: `parts`, `records` (written, removals included), `held` (left out:
above 0 means the view did not fit the parts a snapshot with a base may have, so the case measured a capped
snapshot) and `bytes`. `cpu.server` (`tickstore`, `encode`) or `cpu.client` (`decode`, `read`) holds each part
timed as `TIMED`: `per_tick_ns` the summary over ticks of each tick's median across the repeats (an interrupted
tick left out unless every repeat of it is), `calls`, `repeat_medians`, `repeat_p99s` and `spread`;
`interrupted_ticks` is the median across repeats of the ticks interrupted in any part, each tick counted once.
`client_clock` writes `memory.client_max.peak`, the counting allocator's peak in its first kept repeat. They write
no `bytes`, `datagrams`, `latency` or `link`.

**Who measures the load.** `kpnp-esim` measures none. The runner runs `lab_load <cpu> <sibling> <ms>` (built with the
lab's tools; it prints `<cpu %> <sibling %> <machine %>`) for 5000 ms before each case, repeats it until the pinned
processor and its sibling are below 3 % and the machine below 10 % (or a stated time passes), and records the wait in
`load.waited_ms`. It runs a second `lab_load` beside each timed repeat, stopped when the repeat ends, and records the
highest as the load during the case.

## Wire accounting: `kpnp-lab-wire/1`

Written by `tools/kpnp_lab_wire.py CAPTURE [--json F] [--whatif LIST] [--source lib|engine] [--delay-us N]` from a
capture. One JSON object:

```
{ "schema": "kpnp-lab-wire/1",
  "capture": { "source": "lib"|"engine", "peers", "datagrams", "malformed", "connectionless", "connections",
               "unknown_types", "ignored", "complete",
               "snapshots": {"complete", "incomplete", "undecodable"},
               "streams": {"<peer>.<dir>.<stream>": {"gaps", "bytes"}}, "findings": [..], "findings_total" },
  "datagrams": { "c2s"|"s2c": {"count", "bytes", "header", "by_type": {TYPE: {"count", "bytes"}}, "by_cause": {CAUSE: N}} },
  "snap":  { "head": {"part0"|"later": {FIELD: {"count", "bytes"}}},
             "player": {"head", "ref", "fields"}, "entity": {"step", "head", "ref", "removals", "starts"},
             "fields": {NAME: {"records", "bytes", "from_zero", "from_baseline", "from_base"}},
             "parts_per_snapshot": SUMMARY, "base_age": SUMMARY },
  "level": { "messages": {TYPE: {"count", "bytes"}}, "tableset": {TABLE: {"count", "bytes"}},
             "baselines": {"count", "bytes"}, "stream_framing": {"count", "bytes"}, "levels", "client_messages" },
  "input": { "head": {FIELD: {"count", "bytes"}}, "fields", "commands_per_input": SUMMARY, "bytes_per_command": SUMMARY,
             "repeated_commands": N },
  "whatifs": { NAME: {"bytes_before", "bytes_after", "datagrams_before", "datagrams_after", "saved", "saved_c2s",
                      "saved_s2c", "basis": "structure"|"traffic", "bound": "upper"|"lower"|"as_computed", "trial"} } }
```

A malformed datagram, a gap in a reassembled stream and a truncated line are findings in `capture`, never trusted;
`capture.complete` is 1 only when the capture's `# end` line is present and its count matches. `source` is `lib` for
a capture the lab wrote and `engine` for one an engine wrote.

What-ifs are computed from decoded values only: `hdr-compact` (W2), `hdr-s2c-noid` (W1), `hdr-ack-omit[=N]` (W13),
`last-nolen` (W14), `part-nohead` (W12: later parts of a snapshot without what part 0 said), `snap-rel` (W5),
`input-rel` (W15), `tableset-batch` (W9), `baseline-batch` (W10), `classdef-profile` (W7), `level-keep` (W6),
`order=<file>`, `enc=<field>:<form>/<enc>/<param>`, `repeats-acked`. Each carries:

- `basis`: `structure` for those that depend on datagram counts and declarations, which the lab models (`hdr-*`,
  `last-nolen`, `part-nohead`, `tableset-batch`, `baseline-batch`, `classdef-profile`, `level-keep`), `traffic` for
  those that depend on real play (`snap-rel`, `input-rel`, `repeats-acked`, `order`, `enc=`). A traffic what-if
  computed from a `lib` capture has `"trial": 1`: a trial run of the tool, never a finding.
- `bound`: `upper` when the figure is more than a decodable form would save (`input-rel`, taken against the client's
  previous INPUT, which the server may not hold; `classdef-profile`, which replaces every `kp.` class without
  comparing it with a profile; `enc=`, which keeps the set of records that send the field), `lower` when it leaves a
  saving out (`level-keep`, `tableset-batch`, `baseline-batch`: the datagram count is kept, so headers, the 28 bytes a
  datagram and resends are not counted), `as_computed` otherwise. `repeats-acked` is `upper` with `--delay-us 0`
  (every acknowledgement taken as known at once) and `as_computed` with a delay.
- What-ifs are not additive: `hdr-compact` and `hdr-ack-omit` save out of the same acknowledgement bytes; never sum
  two figures.

## Capture format

`kpnp-esim lab ... --capture FILE --capture-peers N` writes the datagrams of the first N clients, both ways, one line
each, in the order they entered a link:

```
# kpnp-lab-capture/1
<time_us> <dir> <peer> <len> <hex>
...
# end <datagrams>
```

`time_us` is the virtual time in microseconds, `dir` is `c>s` or `s>c`, `peer` the client's index from 0, `len` the
datagram's length in bytes and `hex` its bytes in lower-case hexadecimal pairs, no prefix. Fields are separated by one
space and each line ends with LF. A line that begins with `#` is a comment, except the first line, which names the
format, and the last, which the lab writes at the end of the run with the number of datagram lines: a capture without
it was cut short. A reader checks `len` against the hexadecimal and refuses a line that does not fit, and refuses a
number of more than 20 digits. Captures may hold names and user information: they stay out of commits.

## Per-tick side file: `kpnp-lab-ticks/1`

`--ticks FILE` writes, for one repeat, the phase sums of every server tick and every client frame in the steady
window, so that the runner can take the median across repeats tick by tick. Text, one record per LF-terminated line,
fields separated by one space, integers in nanoseconds:

```
kpnp-lab-ticks/1 s.tick s.due s.snap s.event_out s.level s.poll s.recv s.events s.due_list c.recv c.read c.cmd c.poll c.events
T <n> <wall_ns> <thread_ns> <interrupted 0|1> <s.tick> <s.due> <s.snap> <s.event_out> <s.level> <s.poll> <s.recv> <s.events> <s.due_list>
F <peer> <n> <c.recv> <c.read> <c.cmd> <c.poll> <c.events>
```

The first line names the phases, and a reader takes the records by it: a file written before `s.due_list` existed
has eight server phases and reads as well. `T` is the server's tick number `n` of the run (counted from 0 over every level; the
writer counts it, since the engine's own tick count starts again at each level; the first `T` is the steady window's
first tick, not 0) with the engine's whole-tick wall and thread time and the sum of each server phase's calls since
the previous `T`. `F` is frame `n` of client `peer`, the sums of its phases during that frame; the frame still open at
the settle is not written. A client with `fps 0` has no frames: it gets one `F` line for each server tick (`n` is
then that tick's `n`), with the sums of its phases during the tick. Per-client figures of client processor time come
from the `F` lines by peer. The same scenario produces the same `T` and `F` sequence in every repeat; a repeat that
differs is refused.

## Scene templates

A scene template (`tests/perf/lab/scenes/*.txt`) is a scenario file with placeholders that the runner fills, and one
fixed comment line `# scene_source: provisional|measured|synthetic` that the runner
copies into the case (a template without it is refused). The runner fills placeholders on lines that are not
comments only:

| Placeholder | Replaced by |
|---|---|
| `{clients}` | the client count |
| `{connect}` | one `at <t> connect c<i>` line for each client, 10 ms apart |
| `{link}` | the link line of the case |
| `{limits}` | the clients' stated limits the case names (`lab`, `engine`, `twin`) |
| `{clients*M/D+B}` | a number made from the client count: times M, divided by D (rounded down), plus B; each of `*M`, `/D` and `+B` may be left out (`{clients*3+201}`, `{clients/4}`) |

## Scenario lines the lab adds

- `world: play present <n> seed <n> [movers <pm>] [animated <pm>] [events <pm>] [churn <pm>] [moving <pm>] [speed <u>]
  [turn <deg>] [radius <u>] [crowd 1] [entries <n>] [entry_len <n>] [sounds <n>] [units <n>] [unreliable 1]`: a world of
  standing and
  smoothly moving entities (per-mille keys) that each client sees within a radius of its player. A value out of range
  is refused where the line is read, naming the key. Each tick the server's engine takes, in view order, the entities
  in a client's view that fired an "event": each one's sound EVENT while the tick's `sounds` last (default 4; the
  classic world's `events`), then its temporary-entity unit while the tick's `units` last (default 0, none): protocol
  32's message 4 with an explosion at the entity's origin, 8 bytes, sent unreliably in LEGACY
  (`kpnp_server_game_bytes`), so that sounds and units alternate. A unit refused for want of room is dropped, as a
  sound is. A sound EVENT is reliable or not by the seed, or unreliable always with `unreliable 1`.
- client key `fps <n>`: the client's engine runs frames at n a second (arrived datagrams, poll, one command, a full
  read of the newest snapshot, poll); 0, the default, keeps one command a tick and no read; otherwise 4 to 1000. It
  needs a `world:` line.
- client key `rate <bytes/s>`: the rate the client states in its HELLO (RFC 5.5), which the server paces to; absent,
  the simulator's default. It needs a `world:` line.
- link keys `rate <bytes/s>` and `queue <bytes>`: a bottleneck and the bytes it holds. A scene behind a bottleneck
  states the client's `rate` too, or the server paces to a rate the path cannot carry.
- `hash: pending` in a lab scene; `kpnp-esim lab` does not compare the hash.
