<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# The performance lab

`tools/kpnp_lab.py` runs scenes under `kpnp-esim lab`, merges the repeats into one results file (`kpnp-lab/1`, see
`results-schema.md`), writes a table, compares two results, alternates two builds, joins an engine's results and
takes profiles. Python standard library only. The library is timed at its public call boundaries and counted from its
datagrams; nothing in `src/` or `include/` is touched.

## Building

The lab's programs build with the perf presets (configure and build only, no workflow, so no check builds them):

```
cmake --preset perf-msvc-x86 && cmake --build --preset perf-msvc-x86     # primary
cmake --preset perf-msvc-x64 && cmake --build --preset perf-msvc-x64
```

On a Linux host (a quiet machine for timed runs) the presets are Release with the flags an engine's Linux build uses
(`-O2 -fno-strict-aliasing -fwrapv`, and `-DNDEBUG`), with gcc or clang:

```
cmake --preset perf-linux-gcc && cmake --build --preset perf-linux-gcc
cmake --preset perf-linux-clang && cmake --build --preset perf-linux-clang
cmake --preset perf-linux-profile && cmake --build --preset perf-linux-profile  # for profiles only
```

A preset's tools are in `build/<preset>-<host>/bin`: `kpnp-esim`, `lab_load` (the load of a processor, its sibling and
the machine), and the micro benches `snap_clock` (the tick store and the encoder at 64 clients) and `client_clock` (a
client's SNAP decode and full read at 80, 200 and 600 visible, `--world stress|play`). Each bench runs a case once
to warm up and then five times in the process, and writes `--json` in the results schema. The existing check
presets can be timed too (`--preset msvc-x64`); they are
RelWithDebInfo, so say so beside their figures.

## Running

```
python tools/kpnp_lab.py run --suite quick --preset perf-msvc-x86 --out out/lab-quick
python tools/kpnp_lab.py ab build/perf-msvc-x86-Windows build/other-build --suite quick --out out/lab-ab
python tools/kpnp_lab.py ab build/A/build/perf-msvc-x86-Windows build/A2/build/perf-msvc-x86-Windows --suite crowd --out out/lab-aa
python tools/kpnp_lab.py ab A B --benches --out out/lab-benches
python tools/kpnp_lab.py table results.json
python tools/kpnp_lab.py compare before.json after.json [--floor aa1.json aa2.json | --floor floor.json]
python tools/kpnp_lab.py same x86.json x64.json clang.json
python tools/kpnp_lab.py join engine.json [--lab lab.json]
python tools/kpnp_lab.py validate results.json [--merged]
python tools/kpnp_lab.py profile --scene normal --clients 64 --preset perf-linux-profile [--limits engine] --out DIR
python tools/kpnp_lab.py fill --scene normal --clients 8 --seconds 10 [--limits engine] --out normal-8.txt
python tools/kpnp_lab.py smoke --esim build/msvc-x64-Windows/bin/kpnp-esim --out DIR
python tools/kpnp_lab_wire.py capture.txt --json capture.wire.json --source lib
```

The examples write under `out/` in the tree, which git ignores. Results and captures stay out of commits: a capture
holds every byte of a session, and an engine's capture holds player names.

Suites: `quick` is `normal` at 8 and 64, `fight` at 16 and `level` at 8; `baseline` is every timed scene at its client
counts (`idle`, `normal` 1 to 64, `fight` 8 to 64, `stress` 64, `level` 1, 8 and 64); `aa` repeats `quick` hours later
for the noise floor; `crowd` is the crowded fight: `crowd` 8 and 16, `fight` 8 and 16, `normal` 8 and `idle` 1 at the
lab's limits, and `crowd` 8 and 16 and `fight` 16 again at the engine's (the scenes `crowd-engine` and `fight-engine`:
the template's clients state `rate 25000 mtu 1200 max_parts 32`, where the lab's state `mtu 1200 max_parts 4` and a rate
of 1,000,000 B/s); `twin` is the scene shaped like an engine's scripted fight, `twin` at 16 and 32 clients, its clients
stating the limits named `twin` (`rate 40000 mtu 1200 max_parts 32`): about 65 and 100 entities a client, sounds and
temporary-entity units alternating (the table's "Events and units"), a snapshot of one part at 32 (fitted at 16 and
32 clients only: other counts have no engine figure behind them); the suite also runs `twin-fresh` (`twin` with the entity
class's old_origin fields declared fresh, 8.2, and every snapshot judged by this library's rule for them) and
`twin-tight` (`twin` with the level stating its entity numbers as its capacity and each tick giving the rows up to the
highest entity in use, plus one), each at 16 and 32 clients, to be read beside `twin`: the bytes a snapshot, the
entities new to the client a snapshot (the "Snapshot loss" table's "new to the client per snapshot (judge)", counted
by the judge in the untimed repeat: the records with head bit 1 by this library's rule, not counted on the wire), the
server's time a tick; `twin-tight`'s world numbers at most 1,024 entities, so its rows skipped are fewer than an
engine's at 2,048 entity numbers, and its saving scales with the rows a tick no longer walks; `cliff` runs
`crowd-level-engine` untimed at 30 clients on the links `loss1`, `loss5` and `loss10`
(a level change at 30 s in a 70 s run; the case fails if no level start falls inside the steady window) for the
snapshot loss figures: made and completed in the window against what the link's loss alone leaves ((1-p)^parts), the
parts, the records held back (and those made after a level start), the step-backs, and the time from a level start in
the window to the client's first snapshot and first based snapshot; `wire` runs every scene at 1, 8 and 64 clients once, writes a capture of clients 0 and 1 and runs the wire accountant
on it (`kpnp_lab_wire.py --source lib`, its result kept beside the capture as `capture.wire.json`); `link` runs the link
scenes untimed; `soak` runs the two-hour scene untimed with the trace off. The scenes are the templates in
`tests/perf/lab/scenes/` (`{clients}`, `{connect}`, `{link}`, in the scenes whose clients can state the engine's
limits `{limits}`, and numbers made from the client count, `{clients*M/D+B}`, filled by the runner outside comment
lines); the links
are named in `kpnp_lab.py` (`clean`, `loss1`, `loss5`, `loss10`, `loss20`, `burst`, `jitter`, `narrow`). Each template states its
values' source in one line, `# scene_source: provisional` (first estimates, to be replaced by measured play) or
`# scene_source: synthetic` (the classic stress world); the runner copies it into the case and refuses a template
without it.

`fill` writes one filled template (with `--seconds`, its `run until` line set). `smoke` fills one, runs it once
untimed through `kpnp-esim lab` and validates the file it wrote: the ctest `lab.esim_smoke` (label perf). The ctest
`lab.wire_live` (label perf) runs a scenario with every client captured and checks that the simulator's own counters
and the accountant's agree.

### What a case does

1. Waits until the pinned processor and its sibling are under 3 % and the machine under 10 % over 5 s (`lab_load`), up
   to `--load-wait` seconds. It records the load in `load` (`pinned_pct`, `sibling_pct`, `machine_pct`, `waited_ms`) and,
   from a second `lab_load` that runs beside each timed repeat for about the length of the repeat before it, the
   highest load seen during them (`during_*`). The pinned processor's figure is the case itself, and the machine's
   includes the case's one processor (5 % of a 20-thread machine): read `during_machine_pct` less that share. A
   machine that never quieted is marked `not_quiet` and the run goes on.
2. One untimed repeat with the trace and the judge on: the hash, the verdict and every counted figure.
3. A warm-up and then `--repeat` timed repeats (default 5), pinned to `--cpu` (default 2) with its sibling
   `--sibling` (default the other processor of the pair, 3), with the trace and the judge off. The simulator then makes
   no per-turn statistics reads (they feed oracles that are off: the simulator makes none whenever the judge and the
   trace are both off, so a profile, which runs so, sees the library's work and not the lab's); and a client with frames reads, in the frame after each snapshot event, the snapshot that event named
   (`c.read` is the cost of one read, `per_frame_ns` the sum over a frame, which most frames give 0), as an engine
   reads once at its event. A repeat that ran beside a load above the limits (the sibling at 3 % or more, or the
   machine at 10 % or more beyond the case's own processor) is run again, up to `--requiet` times (default 3); a case
   whose repeat is still loaded is marked `not_quiet` in `load`, and `compare` and `ab` give no verdict on its timed
   figures. The defaults fit a
   machine whose performance cores are the first logical processors, in pairs; on another layout give both. The file
   records `pinned_cpu` and `sibling_cpu`, never assuming them; a suite that pins nothing (`wire`, `link`, `soak`)
   records neither.
4. Bytes, datagrams, level figures, latency, link figures, refused datagrams, the steady window and memory of every
   timed repeat must equal the untimed repeat's, and a member the untimed repeat wrote must be in every timed one; a
   case that breaks that fails the run and the others go on. `pointer_bits` must be equal across the repeats, and
   `clock_resolution_ns` too on Windows (elsewhere it is the cost of one read, which varies). The same must hold across presets
   (`same` checks it for the counted figures and the hash; memory differs between pointer widths).
5. For each tick (and client frame) the median across the timed repeats of the phase sums in the side files; a tick a
   repeat flagged as interrupted is voted out unless every repeat flagged it. The figure's summary is over those
   medians. `repeat_medians`, `repeat_p99s` and `spread` keep what the repeats said; `before_steady` keeps the calls
   and the median summed time outside the steady window. The runner adds a `total` phase for each side: the per-tick
   sum of the server's phases and the per-frame sum of the clients'. Each repeat's call counts carry the clock's own
   begin/end cost; the server table prints it per tick (`clock cost us`: calls times `clock_overhead_ns`), so that a
   total made of many short calls is read for what it is.

A summary that could not hold every value says so (`dropped`, `stride`); the table lists each under "Dropped values",
and any is a finding. The c>s rates of the table are per client (a window's count over the clients' time in it,
`window_us`), the level figures per level start (over `level.time_us.n`). The library's own delays (send, take,
delivery) are printed for the clean link only: on another link the configured delay, jitter and queue are in them.
The per-client processor time of the clients is not summarised; the side files' `F` lines hold it by peer.

The server and the clients run in one process on one core, so the server's absolute time carries the clients' cache
traffic. Take processor figures on a quiet machine, alone: the runner holds the machine lock of `tools/check.py` for
the whole run (`--no-lock` skips it), so no check builds beside it.

A Linux machine shared with other work through its job runner `kp-run` (as a quiet test box may be) has its own
queue: work run beside it, outside the queue, would run over the other jobs there, and they over it. On such a host
`run`, `ab` and `profile` refuse unless they run under the runner, with the weight for timed runs (it takes both of
the runner's slots, so nothing it runs is beside the case) and a memory cap (which makes the work stop when the ssh
session that started it ends):

```
kp-run hold --weight quiet --name kpnp-lab --memory 6G -- python3 tools/kpnp_lab.py ab A B --suite twin --out DIR
```

Building there goes through the runner too (`kp-run hold --weight light --name kpnp-build --memory 3G -- cmake
--build --preset perf-linux-gcc`). The command waits its turn and says what it waits for; `kp-run status` lists the
queue.

The case's link is named in `link_name`; `link` holds the link figures the library writes (the schema uses the one word
for both, so the name had to go somewhere else).

## Comparing

`compare A B` lists, for each case in both files, every counted figure that differs or is in one file only (shown
"absent", read as 0: any difference is a change, the same work gives the same bytes) and each timed figure's change,
"CHANGED" only beyond the largest of 3 %, either side's spread across its repeats (the medians' spread for a median,
the p99s' for a p99), and the difference an A/A pair showed for that figure (`--floor`, two files of two sessions).
Without `--floor`, two files of different sessions get provisional timed verdicts, and `--fail-on-change` fails on a
counted figure or a hash, never on a provisional timed one. A changed trace hash is listed first. Files from different
machines are refused (`--cross-host` overrides); memory is compared only at equal `pointer_bits`.

`ab` runs two builds alternately in one session, the order alternating within each pair (A B, B A, ...), so that
drift in the machine falls on both; use it for a processor-time before and after, and prefer a counted figure where
one exists. It does not start on a machine that is not quiet. A build is a preset name (looked up under `build/` first)
or a folder with a `CMakeCache.txt`. Given two folders of one commit (the same folder twice is allowed), `ab` is the
A/A step: the two builds are named `<name>-1` and `<name>-2`, and the difference each timed figure shows between them,
the least that figure's own noise can be, is written to `floor.json` (integers, parts per million) with the largest
said; `ab` and `compare` take it with `--floor floor.json` as the floor of every timed verdict. `ab --benches` runs
`snap_clock` (the tick store and the encoder) of the two builds alternately, five pairs, and tables each phase's
median over the pairs and the spread of the pairs.

`join ENGINE` validates a file an engine harness wrote in the same schema (`run.side` is `engine`) and gives, per case,
the engine's KPNP over its protocol 32. It refuses a pair whose scene statistics differ by more than 5 % or have no
values, or whose tick, snapshot interval, frame rate or length differ, and leaves memory out of a ratio when the
pointer widths differ. A figure one side lacks is listed as missing (the processor ratios need `cpu.server.total` and
`cpu.client.total` in the engine's file); a processor ratio within the larger of 3 % and either side's spread is marked
"within noise". With `--lab` the library's figures for the nearest scene stand beside the ratio and never inside it.

## Profiles

`profile` runs one case, timing off, under the collector that fits the build and says which it used. It keeps the raw
profile, the report and `profile-<case>.md`. Two limits hold for every summary: only self time is summed (inclusive
time per component needs the call stacks, which no summary here reads), and a function is mapped to its component
through its source file (files mapped through `tools/model.json` and `tools/model.d`).

- **Windows builds:** the Windows Performance Toolkit (`wpr.exe`, `xperf.exe`, from the Windows SDK; it needs
  administrator approval to install and an elevated prompt to record). The command first asks `wpr -status` and
  refuses while any recording runs (it never cancels anyone's), then `wpr -start CPU -filemode`, the case, `wpr -stop`,
  then `xperf -i trace.etl -symbols -a profile -detail`, with the symbols searched beside the program (the perf
  presets keep `/Zi` and `/DEBUG`). When the toolkit is missing the command stops and says what to install. Where the
  Visual Studio collector of the Build Tools takes no processor profile, it is not used. The export step is written
  from the tools' documentation and has never been run against a real trace, so `profile-<case>.md` gives no summary:
  it keeps the `.etl` and the raw export, and a trial reading goes to `profile-<case>.unverified.md`, marked so, until
  a real export is stored as a test fixture. An export gives a module and a function, not a source file; the trial
  reading maps a function to its file from the definitions under `src/`.
- **Linux builds:** on a Linux host, `--preset perf-linux-profile` (or any Linux build) records with `perf record -g
  -F 4999` into the output folder and reports with `perf report --no-children --sort symbol,srcfile`, which gives each
  function's source file. A Linux build's profile is refused on Windows: take it on the Linux host, under `kp-run
  hold --weight quiet` where the host has that runner (see above). Where the installed `perf` does not match the
  kernel, kernel-side symbols and some events may be missing; user-space sampling of the library is what it is for.
  Profiles are never timed tables.
