<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# The lab's files

What `kpnp-esim lab`, the micro benches and the lab's Python tools write and read. Integers only: nanoseconds,
microseconds, bytes and counts; ratios, medians across repeats and percentages are computed by the reading tool.

## Results: `kpnp-lab/1`

One JSON object per file, written by `lab_json` (no white space, one line). `side` is `lib` for this repository's lab
and `engine` for a file an engine harness writes in the same form.

```
{ "schema": "kpnp-lab/1",
  "run": { "side": "lib"|"engine", "commit", "dirty", "preset", "compiler", "build_type", "c_flags", "pointer_bits",
           "machine": {"cpu", "cores", "threads", "ram_mb", "os"}, "power_plan",
           "pinned_cpu", "sibling_cpu", "priority", "clock_resolution_ns", "clock_overhead_ns",
           "repeats", "warmup", "started", "session_id" },
  "cases": [ { "scene", "scene_source": "provisional"|"measured", "clients", "protocol": "kpnp"|"p32", "link",
      "seconds", "tick_usec", "snap_usec", "fps", "hash",
      "scene_stats": { "visible_per_snapshot": SUMMARY, "changes_per_frame": SUMMARY, "events_per_snapshot": SUMMARY },
      "load": { "pinned_pct", "sibling_pct", "machine_pct", "waited_ms" },
      "bytes":     { "s2c"|"c2s": { WINDOW: { "total", "per_second": SUMMARY_CLIENTS, "wire_per_second": SUMMARY_CLIENTS,
                                              "per_snapshot": SUMMARY, "header", "by_type": {TYPE: {"count", "bytes"}} } } },
      "datagrams": { "s2c"|"c2s": { WINDOW: { "total", "per_second": SUMMARY_CLIENTS, "by_cause": {CAUSE: N} } } },
      "level":     { "time_us": SUMMARY, "to_based_us": SUMMARY },
      "cpu":       { "server": { PHASE: TIMED }, "client": { PHASE: TIMED }, "interrupted_ticks", "noise_worst_ns" },
      "memory":    { "server"|"client_max": { "peak", "end", "per_level": [..], "slope_per_hour", "allocs_steady" },
                     "server_split": { "tick_store", "conns", "levels" } },
      "latency":   { "send_delay_us", "take_delay_us", "delivery_delay_us", "frame_phase_us", "cmd_to_state_us",
                     "base_age": SUMMARY },
      "link":      { "gap_max_ms", "gaps_over_250ms", "recover_ms": [..], "nobase", "nobase_bytes", "closes",
                     "diag": {CODE: N} },
      "judge":     { "on", "breaches" } } ] }
WINDOW          = "level" | "steady" | "run"
SUMMARY         = {"n", "sum", "min", "median", "p90", "p99", "max"}             (integers: ns, bytes, us)
SUMMARY_CLIENTS = SUMMARY over the clients, plus {"worst_client"}
TIMED           = {"per_tick_ns" or "per_frame_ns": SUMMARY (over ticks, of the cross-repeat medians),
                   "calls", "repeat_medians": [..], "spread": max - min of repeat_medians, "per_call_ns": SUMMARY or absent}
```

What the members mean:

- `run.clock_resolution_ns` is the smallest non-zero step of the clock (`lab_clock_grain_ns`); `clock_overhead_ns` the
  cost of one begin/end pair, from 100,000 empty pairs. Figures are given raw, never corrected by it.
- `run.pinned_cpu`, `sibling_cpu` and `priority` record where the process ran; `load` the processor load over the 5 s
  before the case and during it, and how long the runner waited for it to fall.
- `scene_source` is `provisional` for a scene whose values are first estimates and `measured` once an engine's own
  capture replaced them. `scene_stats` describes the scene itself, so that two cases compared have the same scene.
- `bytes` counts payload bytes of the datagrams (type, length and body of each message, header bytes apart); the
  `wire_` members add 28 bytes of IPv4 and UDP headers per datagram. `s2c` is server to client, `c2s` the reverse.
  A datagram is counted where it enters a link, lost ones included.
- `by_type` keys are the message types by name (`SNAP`, `INPUT`, `STREAM`, `EVENT`, `LEGACY`, `GAMEDATA`, ...) and
  `other` for what the codec refuses; `by_cause` keys are, server to client, `close`, `snap` (a first part), `snap_part`,
  `stream`, `unit`, `ack`, `other`, and, client to server, `close`, `input_cmd`, `input_ack` (a count of 0 and nothing
  else), `stream`, `ack`, `cevent`, `other`. A datagram has one cause, the first that applies.
- `window` `level` runs from a client's `kpnp_server_level` to its first `KPNP_CEV_SNAPSHOT`; `steady` from 2 s after
  the last client's first snapshot to the settle; `run` is everything. Client to server datagrams by cause in the
  `level` window are the declaration stream's acknowledgements.
- `level.time_us` is the virtual time of the level window per client; `to_based_us` the time to the first snapshot
  with a base.
- `cpu` phases are named as in `esim_phase`: `s.tick s.due s.snap s.event_out s.level s.poll s.recv s.events` and
  `c.recv c.read c.cmd c.poll c.events`. A phase near the clock's grain (`s.due`, `s.events`, `c.poll`, `c.events`) has
  per-tick sums and call counts only, no `per_call_ns`. `interrupted_ticks` counts ticks whose wall time passed their
  thread time by more than 10 % and 50 us (on Windows the thread's cycle count includes interrupt and deferred-call
  time taken while the thread ran, so this catches a switch away, not an interrupt: the cross-repeat median is the
  defence for those); `noise_worst_ns` is the raw worst per-tick value of any repeat.
- `memory` figures are bytes; they are compared only between files with the same `pointer_bits`. `allocs_steady` counts
  allocation calls in the steady window.
- `latency` figures are SUMMARYs in virtual microseconds; `send_delay_us`, `take_delay_us` and `delivery_delay_us` are
  the library's own delays, `frame_phase_us` the client's frame wait, `cmd_to_state_us` the time from a command to
  the first snapshot read that covers it, `base_age` RFC 8.1's `base` field of each completed snapshot.
- `link` figures are per client, summarised over clients; `recover_ms` has one entry per outage.

## What one run writes

`kpnp-esim lab --json F` runs one scenario once and writes a `kpnp-lab/1` file of one case with one repeat. The merged
file above is the runner's. Member by member:

| Member | One run | The runner |
|---|---|---|
| `run.side` | `lib` | - |
| `run.pointer_bits`, `clock_resolution_ns`, `clock_overhead_ns` | written (measured at the start) | checks them equal across repeats |
| `run.pinned_cpu`, `priority` | written when `--pin` was given (`priority` is `high`), else absent | records `sibling_cpu` and the power plan |
| `run.repeats`, `warmup` | 1 and 0 | the real counts |
| `run.commit`, `dirty`, `preset`, `compiler`, `build_type`, `c_flags`, `machine`, `power_plan`, `sibling_cpu`, `started`, `session_id` | absent (the C side does not know them) | adds them |
| `cases[0].scene`, `clients`, `protocol`, `seconds`, `tick_usec`, `snap_usec`, `fps` | written from the scenario (`scene` is its name, `protocol` is `kpnp`) | adds `scene_source` and `link`, and the case's own name for the scene |
| `hash` | the trace's hash; absent with `--trace 0` | takes it from the untimed repeat and checks it equal across presets |
| `scene_stats` | written | checks it against the case it is joined with |
| `load` | absent | adds it (see below) |
| `bytes`, `datagrams`, `level` | written (the wire part) | takes them from the untimed repeat and checks every repeat equal |
| `cpu` | with `--time 1`: each phase's `per_tick_ns` or `per_frame_ns` is the summary over this repeat's ticks or frames, with `calls`; `per_call_ns` where the phase allows; no `repeat_medians` or `spread`; `interrupted_ticks` and `noise_worst_ns` of this repeat. Absent with `--time 0` | replaces `per_tick_ns` by the median across repeats tick by tick (from the `--ticks` files), adds `repeat_medians` and `spread` |
| `memory` | with `--alloc plain`: all members; with `--alloc test`: `peak` and `end` only | checks equal across repeats of one preset |
| `latency`, `link` | written | takes them from the untimed repeat |
| `judge` | `on` and `breaches` | - |

The micro benches' `--json` (`snap_clock`, `client_clock`) writes the same schema: `run` as above, and one case for
each configuration they time, with `scene` the bench's name (`snap_clock`, `client_clock`), `clients` and the
configuration in `scene_stats`, and `cpu.server` (or `cpu.client`) holding one phase for each part timed (for
example `tickstore` and `encode`) as `TIMED` with this run's `per_tick_ns` and `calls`. They write no `bytes`,
`datagrams`, `latency` or `link`.

**Who measures the load.** `kpnp-esim` measures none. The runner runs `lab_load <cpu> <sibling> <ms>` (built with the
lab's tools; it prints `<cpu %> <sibling %> <machine %>`) for 5000 ms before each case, repeats it until the pinned
processor and its sibling are below 3 % and the machine below 10 % (or a stated time passes), and records the wait in
`load.waited_ms`. It runs a second `lab_load` for the length of the case, beside it, and records that as the load
during the case.

## Wire accounting: `kpnp-lab-wire/1`

Written by `tools/kpnp_lab_wire.py` from a capture. One JSON object:

```
{ "schema": "kpnp-lab-wire/1",
  "capture": { "peers", "datagrams", "malformed", "streams": {PEER: {"gaps", "bytes"}} },
  "snap":  { "head": {FIELD: {"count", "bytes"}}, "player": {...}, "entity": {...},
             "fields": {NAME: {"records", "bytes", "mean", "from_baseline", "from_zero", "removals"}},
             "parts_per_snapshot": SUMMARY, "base_age": SUMMARY },
  "level": { "messages": {TYPE: {"count", "bytes"}}, "tableset": {TABLE: {"count", "bytes"}},
             "baselines": {"count", "bytes"}, "stream_framing": {"count", "bytes"} },
  "input": { "head": {FIELD: {"count", "bytes"}}, "commands_per_input": SUMMARY, "bytes_per_command": SUMMARY,
             "repeated_commands": N },
  "whatifs": { NAME: {"bytes_before", "bytes_after", "datagrams_before", "datagrams_after"} } }
```

A malformed datagram, a gap in a reassembled stream and a truncated line are findings in `capture`, never trusted.
What-ifs are computed from decoded values only: `hdr-compact`, `hdr-s2c-noid`, `hdr-ack-omit`, `last-nolen`,
`snap-rel`, `input-rel`, `tableset-batch`, `baseline-batch`, `classdef-profile`, `level-keep`, `order=<file>`,
`enc=<field>:<form>/<enc>/<param>`, `repeats-acked`.

## Capture format

`kpnp-esim lab ... --capture FILE --capture-peers N` writes the datagrams of the first N clients, both ways, one line
each, in the order they entered a link:

```
<time_us> <dir> <peer> <len> <hex>
```

`time_us` is the virtual time in microseconds, `dir` is `c>s` or `s>c`, `peer` the client's index from 0, `len` the
datagram's length in bytes and `hex` its bytes in lower-case hexadecimal pairs, no prefix. Fields are separated by one
space and each line ends with LF. A line that begins with `#` is a comment. A reader checks `len` against the
hexadecimal and refuses a line that does not fit.

## Per-tick side file: `kpnp-lab-ticks/1`

`--ticks FILE` writes, for one repeat, the phase sums of every server tick and every client frame, so that the runner
can take the median across repeats tick by tick. Text, one record per LF-terminated line, fields separated by one
space, integers in nanoseconds:

```
kpnp-lab-ticks/1 s.tick s.due s.snap s.event_out s.level s.poll s.recv s.events c.recv c.read c.cmd c.poll c.events
T <n> <wall_ns> <thread_ns> <interrupted 0|1> <s.tick> <s.due> <s.snap> <s.event_out> <s.level> <s.poll> <s.recv> <s.events>
F <peer> <n> <c.recv> <c.read> <c.cmd> <c.poll> <c.events>
```

The first line names the phases. `T` is the server's tick number `n` of the run (counted from 0 over every level; the
writer counts it, since the engine's own tick count starts again at each level) with
the engine's whole-tick wall and thread time and the sum of each server phase's calls since the previous `T`. `F` is
frame `n` of client `peer`, the sums of its phases during that frame. A client with `fps 0` has no frames: it gets one
`F` line for each server tick (`n` is then that tick's `n`), with the sums of its phases during the tick. The same scenario produces the same `T` and `F`
sequence in every repeat; a repeat that differs is refused.

## Scene templates

A scene template (`tests/perf/lab/scenes/*.txt`) is a scenario file with three placeholders that the runner fills,
each alone on its line:

| Placeholder | Replaced by |
|---|---|
| `{clients}` | the client count |
| `{connect}` | one `at <t> connect c<i>` line for each client, 10 ms apart |
| `{link}` | the link line of the case |

## Scenario lines the lab adds

- `world: play present <n> seed <n> [movers <pm>] [animated <pm>] [events <pm>] [churn <pm>] [moving <pm>] [speed <u>]
  [turn <deg>] [radius <u>] [crowd 1] [entries <n>] [entry_len <n>]`: a world of standing and smoothly moving entities
  (per-mille keys) that each client sees within a radius of its player.
- client key `fps <n>`: the client's engine runs frames at n a second (arrived datagrams, poll, one command, a full
  read of the newest snapshot, poll); 0, the default, keeps one command a tick and no read.
- link keys `rate <bytes/s>` and `queue <bytes>`: a bottleneck and the bytes it holds.
- `hash: pending` in a lab scene; `kpnp-esim lab` does not compare the hash.

A build that does not give these an effect refuses a scenario that sets them, with a message, instead of running it as
something else.
