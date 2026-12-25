# SPDX-License-Identifier: GPL-2.0-or-later
"""The runner of libkpnp's performance lab: runs scenes under `kpnp-esim lab`, merges the repeats, writes the results
and their tables, compares two results, alternates two builds, joins an engine's results and takes profiles.

    kpnp_lab.py run --suite quick|baseline|aa|crowd|twin|cliff|wire|link|soak --preset P --out DIR [--repeat N]
                    [--cpu N] [--sibling N] [--requiet N]
    kpnp_lab.py ab BUILD_A BUILD_B --suite S --out DIR [--repeat N] [--cpu N] [--sibling N] [--requiet N] [--floor F]
    kpnp_lab.py ab BUILD_A BUILD_B --benches --out DIR [--cpu N] [--sibling N]
    kpnp_lab.py table FILE [--out FILE]
    kpnp_lab.py compare A B [--floor A1 A2 | --floor FLOOR] [--cross-host] [--all]
    kpnp_lab.py join ENGINE [--lab FILE] [--cross-host]
    kpnp_lab.py same FILE FILE...            counted figures equal in every file (the same work on every preset)
    kpnp_lab.py validate FILE [--merged]
    kpnp_lab.py profile --scene S --clients N --preset P [--link L] [--limits lab|engine|twin] [--out DIR]
    kpnp_lab.py fill --scene S --clients N [--link L] [--limits lab|engine|twin] [--seconds T] --out FILE
    kpnp_lab.py smoke --esim EXE --out DIR [--scene S] [--clients N] [--seconds T]

The files are described in tests/perf/lab/results-schema.md and the way of working in tests/perf/lab/README.md. A
build is the name of a preset (its folder is build/<preset>-<host> under the repository: a name is looked up there
first) or a build folder (one that holds a CMakeCache.txt); its `bin` folder holds `kpnp-esim` and `lab_load`.

A case runs once with the trace and the judge on and the timing off (the hash, the verdict and the counted figures),
then, when the suite times it, once to warm up and N times with the timing on, the trace and the judge off, pinned to
one processor. The counted figures of every repeat must equal the first's, and the memory figures too; a case that
breaks either rule fails the run. The per-tick side files of the timed repeats give each tick's median across the
repeats, so that a tick an interruption spoiled in one repeat is voted out. The runner waits for a quiet machine
before each case and takes the machine lock of tools/check.py for the whole run, so that no check builds beside it.
A timed repeat that ran beside a load above the limits is run again, up to --requiet times (default 3); a case that
still has a repeat beside such a load is marked not_quiet, and compare gives no verdict on its timed figures. `ab`
refuses to start on a machine that is not quiet. `ab A A'` on two folders of one commit is the A/A step: the largest
difference it shows for each figure is written to floor.json, which `ab` and `compare` take with --floor.
The wire suite runs the wire accountant (tools/kpnp_lab_wire.py --source lib) on each capture it writes and keeps its
result beside the capture. `fill` writes one filled template; `smoke` runs one filled scene untimed and validates the
file it wrote (the ctest lab.esim_smoke).

Exit status: 0 done, 1 a finding (a determinism failure, a case that failed, a problem in a file), 2 a wrong command
line or a refusal (files that must not be compared, a collector that is not installed). Standard library only.
"""

import argparse
import contextlib
import copy
import csv
import glob
import io
import json
import math
import os
import platform
import re
import shutil
import statistics
import subprocess
import sys
import time

SCHEMA = "kpnp-lab/1"
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
EXE = ".exe" if os.name == "nt" else ""

EXIT_FINDING = 1
EXIT_REFUSED = 2

SCENES_DIR = os.path.join(ROOT, "tests", "perf", "lab", "scenes")
DEFAULT_CPU = 2  # a performance core other than core 0 of the machine the lab was written on; recorded in every result
DEFAULT_REPEATS = 5
QUIET_CPU_PCT = 3
QUIET_MACHINE_PCT = 10
LOAD_MS = 5000
LOAD_WAIT_S = 600
CASE_TIMEOUT_S = 8 * 3600
MIN_THRESHOLD = 0.03  # a figure changes only beyond this fraction, and beyond the noise measured
SCENE_STAT_LIMIT = 0.05
PROFILE_TOP = 20
MAX_TICK_RECORDS = 50_000_000  # a side file is input: no more records than this are read

DIRS = ("s2c", "c2s")
WINDOWS = ("level", "steady", "run")
CAUSES = {
    "s2c": ("close", "snap", "snap_part", "stream", "unit", "ack", "other"),
    "c2s": ("close", "input_cmd", "input_ack", "stream", "ack", "cevent", "other"),
}
SERVER_PHASES = ("s.tick", "s.due", "s.snap", "s.event_out", "s.level", "s.poll", "s.recv", "s.events", "s.due_list")
CLIENT_PHASES = ("c.recv", "c.read", "c.cmd", "c.poll", "c.events")
TOTAL = "total"  # the runner's own phase: the sum of a side's phases tick by tick
TOTAL_NO_POLL = "total_less_poll"  # the server's total without the phases whose calls follow the simulator's turns
TURN_PHASES = ("s.poll", "s.due_list")  # ... those phases
# the micro benches' phases, by bench (results-schema.md): a bench's case names its scene after the bench
BENCH_PHASES = {
    "snap_clock": {"server": ("tickstore", "encode"), "client": ()},
    "client_clock": {"server": (), "client": ("decode", "read")},
}
SUMMARY_KEYS = ("n", "sum", "min", "median", "p90", "p99", "max")
WORK_MEMBERS = {  # the members of a case's `work`, by group: a summary, or a count
    "tick_store": (
        "rows_packed",
        "rows_copied",
        "rows_compared",
        "rows_compare_skipped",
        "bytes_compared",
        "rows_read",
        "evictions",
    ),
    "encoder": ("rows_unpacked", "records_encoded", "records_remembered", "held", "records_staged", "records_direct"),
    "snapshots": ("made", "completed", "parts", "held_per_snapshot", "held_snapshots"),
    "level_change": ("starts", "time_us", "to_based_us"),
    "client": ("reads", "rows_per_read", "class_runs_per_read"),
}
# members a results file written before they were counted does not have: absent is accepted, so that such files
# still validate and compare (their table cells are empty)
WORK_LATER = {
    ("tick_store", "rows_compared"),
    ("tick_store", "rows_compare_skipped"),
    ("encoder", "records_staged"),
    ("encoder", "records_direct"),
}
FLOOR_SCHEMA = "kpnp-lab-floor/1"  # what `ab` writes for two folders of one commit: the A/A differences, in ppm
BENCH_PAIRS = 5  # the pairs of runs of `ab --benches`
QUIET_REPEATS = 3  # the most times one timed repeat is run again for a load beside it
# equal on every repeat; equal on every preset, but memory (which differs between pointer widths)
COUNTED = (
    "bytes",
    "datagrams",
    "level",
    "memory",
    "latency",
    "link",
    "work",
    "encoder_direct",  # files written before work.encoder held the direct records
    "polls",
    "refused",
    "steady_from_us",
    "steady_us",
)
MIX_TYPES = ("EVENT", "LEGACY")  # bytes.s2c.steady.messages_per_snapshot: the types counted per snapshot interval
COUNTED_PRESET = tuple(m for m in COUNTED if m != "memory")
SUMMARY_EXTRA = ("dropped", "stride")  # written beside the summary's members only when the series dropped or strode
SCENE_SOURCES = ("provisional", "measured", "synthetic")
SCENE_SOURCE_LINE = re.compile(r"^# scene_source: *(\S+) *$", re.M)
MAX_REFUSED_LISTED = 16
WIRE_TOOL = os.path.join(HERE, "kpnp_lab_wire.py")
WIRE_TIMEOUT_S = 3600
RUN_KEYS = (
    "side",
    "commit",
    "dirty",
    "preset",
    "compiler",
    "build_type",
    "c_flags",
    "pointer_bits",
    "machine",
    "power_plan",
    "pinned_cpu",
    "sibling_cpu",
    "priority",
    "clock_resolution_ns",
    "clock_overhead_ns",
    "phase_overhead_ns",
    "repeats",
    "warmup",
    "started",
    "session_id",
)


class LabError(Exception):
    """A refusal or a failure the user must read; main prints it and exits with EXIT_REFUSED (or EXIT_FINDING)."""

    def __init__(self, message, code=EXIT_REFUSED):
        super().__init__(message)
        self.code = code


# ---------------------------------------------------------------------------------------------------------------
# Numbers: nearest-rank summaries as the C side computes them, integer medians


def nearest_rank(sorted_values, p):
    if not sorted_values:
        return 0
    return sorted_values[max(0, math.ceil(p * len(sorted_values)) - 1)]


def summarise(values):
    """The SUMMARY of a list of integers: n, sum, min, median, p90, p99, max (nearest rank; all 0 when empty)."""
    v = sorted(values)
    return {
        "n": len(v),
        "sum": sum(v),
        "min": v[0] if v else 0,
        "median": nearest_rank(v, 0.5),
        "p90": nearest_rank(v, 0.9),
        "p99": nearest_rank(v, 0.99),
        "max": v[-1] if v else 0,
    }


def median_int(values):
    """The median of integers, an integer (the lower middle of an even count)."""
    return statistics.median_low(values)


def dig(obj, *keys):
    """obj[k1][k2]... or None when any step is missing."""
    for key in keys:
        in_dict = isinstance(obj, dict) and key in obj
        in_list = isinstance(obj, list) and isinstance(key, int) and 0 <= key < len(obj)
        if not (in_dict or in_list):
            return None
        obj = obj[key]
    return obj


def _no_floats(text):
    raise ValueError(f"{text} is not an integer: the results hold integers only")


def load_json(path):
    """A results file: integers only. LabError when it cannot be read."""
    try:
        with open(path, encoding="utf-8") as f:
            data = json.loads(f.read(), parse_float=_no_floats)
    except (OSError, ValueError) as err:
        raise LabError(f"{path}: {err}", EXIT_FINDING) from err
    if not isinstance(data, dict):
        raise LabError(f"{path}: not a results file (no object at the top)", EXIT_FINDING)
    return data


def write_json(path, data):
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    tmp = path + ".part"
    with open(tmp, "w", encoding="utf-8", newline="\n") as f:
        json.dump(data, f, indent=1, sort_keys=False)
        f.write("\n")
    os.replace(tmp, path)


# ---------------------------------------------------------------------------------------------------------------
# The per-tick side files (kpnp-lab-ticks/1) and the median across repeats, tick by tick


class Ticks:
    """One repeat's side file: server[i] = (n, wall, thread, interrupted, [phase sums]) and
    frames[peer] = [(n, [phase sums])]."""

    def __init__(self, server_phases, client_phases):
        self.server_phases = server_phases
        self.client_phases = client_phases
        self.server = []
        self.frames = {}


def _ints(fields, where):
    try:
        return [int(x, 10) for x in fields]
    except ValueError as err:
        raise LabError(f"{where}: a field is not an integer", EXIT_FINDING) from err


def parse_ticks(text, name="ticks file"):
    """A kpnp-lab-ticks/1 file. Every record is checked against the phase names of its first line; a count that
    does not fit is a refusal."""
    lines = text.splitlines()
    if not lines or not lines[0].startswith("kpnp-lab-ticks/1"):
        raise LabError(f"{name}: not a kpnp-lab-ticks/1 file", EXIT_FINDING)
    names = lines[0].split()[1:]
    server = tuple(p for p in names if p.startswith("s."))
    client = tuple(p for p in names if p.startswith("c."))
    if not server or len(server) + len(client) != len(names):
        raise LabError(f"{name}: the first line names no phases, or a phase that is neither s. nor c.", EXIT_FINDING)
    if len(lines) > MAX_TICK_RECORDS:
        raise LabError(f"{name}: more than {MAX_TICK_RECORDS} records", EXIT_FINDING)
    ticks = Ticks(server, client)
    for number, line in enumerate(lines[1:], 2):
        where = f"{name}:{number}"
        f = line.split()
        if not f:
            continue
        if f[0] == "T" and len(f) == 5 + len(server):
            n, wall, thread, flag, *sums = _ints(f[1:], where)
            if flag not in (0, 1):
                raise LabError(f"{where}: the interrupted flag is not 0 or 1", EXIT_FINDING)
            ticks.server.append((n, wall, thread, flag, sums))
        elif f[0] == "F" and len(f) == 3 + len(client):
            peer, n, *sums = _ints(f[1:], where)
            ticks.frames.setdefault(peer, []).append((n, sums))
        else:
            raise LabError(f"{where}: a record that does not fit the phases of the first line", EXIT_FINDING)
    return ticks


def check_same_sequence(a, b, name_a, name_b):
    """Every repeat of a case makes the same ticks and frames; a repeat that differs is refused."""
    if a.server_phases != b.server_phases or a.client_phases != b.client_phases:
        raise LabError(f"{name_b}: its phases differ from {name_a}'s", EXIT_FINDING)
    if [t[0] for t in a.server] != [t[0] for t in b.server]:
        raise LabError(f"{name_b}: its ticks differ from {name_a}'s", EXIT_FINDING)
    if sorted(a.frames) != sorted(b.frames) or any(
        [x[0] for x in a.frames[p]] != [x[0] for x in b.frames[p]] for p in a.frames
    ):
        raise LabError(f"{name_b}: its client frames differ from {name_a}'s", EXIT_FINDING)


def _vote(values, flags):
    """The median of VALUES with the entries FLAGS marks left out, unless that leaves none."""
    kept = [v for v, bad in zip(values, flags, strict=True) if not bad]
    return median_int(kept or values)


def cross_repeat(repeats, names):
    """The median across repeats, tick by tick. Returns {phase: [per tick]} for the server (a repeat's interrupted
    tick voted out when another repeat's is clean), {phase: [per frame]} for the clients (every client's frames in
    turn), and {TOTAL: [...]} entries for each side from the medians' sums."""
    for k in range(1, len(repeats)):
        check_same_sequence(repeats[0], repeats[k], names[0], names[k])
    first = repeats[0]
    server = {p: [] for p in first.server_phases}
    for i in range(len(first.server)):
        flags = [r.server[i][3] for r in repeats]
        for j, phase in enumerate(first.server_phases):
            server[phase].append(_vote([r.server[i][4][j] for r in repeats], flags))
    client = {p: [] for p in first.client_phases}
    for peer in sorted(first.frames):
        for i in range(len(first.frames[peer])):
            for j, phase in enumerate(first.client_phases):
                client[phase].append(median_int([r.frames[peer][i][1][j] for r in repeats]))
    return server, client


def skipped(skip):
    """The phases SKIP names: None, one name, or a tuple of names."""
    if skip is None:
        return ()
    return (skip,) if isinstance(skip, str) else tuple(skip)


def totals(series, skip=None):
    """The per-tick (or per-frame) sums of every phase of one side but those SKIP names; the s.tick phase of the
    server is the call to kpnp_server_tick and is one of the summands."""
    kept = [v for name, v in series.items() if name not in skipped(skip)]
    if not kept:
        return []
    return [sum(vals) for vals in zip(*kept, strict=True)]


def _repeat_sums(ticks, skip=None):
    drop = {j for j, name in enumerate(ticks.server_phases) if name in skipped(skip)}
    s = sorted(sum(v for j, v in enumerate(t[4]) if j not in drop) for t in ticks.server)
    c = sorted(sum(f[1]) for peer in sorted(ticks.frames) for f in ticks.frames[peer])
    return s, c


def repeat_total_median(ticks, skip=None):
    """One repeat's median of the per-tick sums of the server's phases (but SKIP) and of the per-frame sums of the
    clients'."""
    s, c = _repeat_sums(ticks, skip)
    return (median_int(s) if s else 0), (median_int(c) if c else 0)


def repeat_total_p99(ticks, skip=None):
    """One repeat's p99 (nearest rank) of the same sums."""
    s, c = _repeat_sums(ticks, skip)
    return nearest_rank(s, 0.99), nearest_rank(c, 0.99)


# ---------------------------------------------------------------------------------------------------------------
# Merging the repeats of one case into one case of kpnp-lab/1


def _phase_key(phase_obj):
    return "per_tick_ns" if "per_tick_ns" in phase_obj else "per_frame_ns"


def _elementwise_median(summaries):
    out = {k: median_int([s[k] for s in summaries]) for k in SUMMARY_KEYS}
    return _carry_extra(summaries[0], out)


def _carry_extra(source, summary):
    """SUMMARY with the dropped and stride members of SOURCE, when it has them."""
    for key in SUMMARY_EXTRA:
        if isinstance(source, dict) and key in source:
            summary[key] = source[key]
    return summary


def check_counted(base, other, what, members):
    """LabError when a member of the counted figures differs between two repeats' cases, or when a member the
    untimed repeat wrote is missing from a timed one."""
    for member in members:
        a, b = base.get(member), other.get(member)
        if a is not None and b is None:
            raise LabError(f"{what}: the counted figure {member} is missing from the repeat")
        if a is not None and a != b:
            raise LabError(f"{what}: the counted figure {member} differs between repeats: {_first_diff(a, b, member)}")


def _first_diff(a, b, path):
    if isinstance(a, dict) and isinstance(b, dict):
        for k in sorted(set(a) | set(b)):
            if a.get(k) != b.get(k):
                return _first_diff(a.get(k), b.get(k), f"{path}.{k}")
    if isinstance(a, list) and isinstance(b, list) and len(a) == len(b):
        for i, (x, y) in enumerate(zip(a, b, strict=True)):
            if x != y:
                return _first_diff(x, y, f"{path}[{i}]")
    return f"{path}: {a} against {b}"


def merge_cpu(timed_cases, ticks_list, names):
    """The cpu member of the merged case: each phase of the first timed repeat with its per-tick (per-frame)
    summary replaced by the summary of the cross-repeat medians, and the repeats' medians and their spread added."""
    cpu0 = timed_cases[0].get("cpu")
    if not isinstance(cpu0, dict):
        raise LabError(f"{names[0]}: a timed repeat wrote no cpu member")
    server_series, client_series = cross_repeat(ticks_list, names)
    out = {"server": {}, "client": {}}
    for side, series in (("server", server_series), ("client", client_series)):
        for phase, obj0 in (cpu0.get(side) or {}).items():
            merged = copy.deepcopy(obj0)
            key = _phase_key(obj0)
            rep = [c["cpu"][side][phase] for c in timed_cases]
            for r in rep[1:]:
                if r.get("calls") != obj0.get("calls"):
                    raise LabError(f"{names[0]}: the call count of {side}.{phase} differs between repeats")
            if phase in series:
                merged[key] = _carry_extra(obj0.get(key), summarise(series[phase]))
            medians = [r[key]["median"] for r in rep]
            merged["repeat_medians"] = medians
            merged["spread"] = max(medians) - min(medians)
            merged["repeat_p99s"] = [r[key]["p99"] for r in rep]
            if all("per_call_ns" in r for r in rep):
                merged["per_call_ns"] = _elementwise_median([r["per_call_ns"] for r in rep])
            if all("before_steady" in r for r in rep):
                merged["before_steady"] = merge_before_steady(rep, f"{names[0]}: {side}.{phase}")
            out[side][phase] = merged
        out[side][TOTAL] = total_phase(side, series, ticks_list)
        if side == "server" and "s.poll" in series:
            out[side][TOTAL_NO_POLL] = total_phase(side, series, ticks_list, skip=TURN_PHASES)
    out["interrupted_ticks"] = median_int([c["cpu"].get("interrupted_ticks", 0) for c in timed_cases])
    out["noise_worst_ns"] = max(c["cpu"].get("noise_worst_ns", 0) for c in timed_cases)
    return out


def merge_before_steady(rep, what):
    """before_steady of the repeats: the calls (equal in every repeat) and the median of the summed time."""
    calls = {r["before_steady"].get("calls") for r in rep}
    if len(calls) != 1:
        raise LabError(f"{what}: the calls before the steady window differ between repeats")
    return {"calls": calls.pop(), "sum_ns": median_int([r["before_steady"].get("sum_ns", 0) for r in rep])}


def total_phase(side, series, ticks_list, skip=None):
    """The runner's `total` phase of a side: the per-tick sum (per-frame for the clients) of the cross-repeat
    medians, with the medians, p99s and spread of the repeats' own sums. With SKIP, the phases left out of every sum
    (the server's total less those that follow the simulator's turns, TURN_PHASES)."""
    which = 0 if side == "server" else 1
    per_repeat = [repeat_total_median(t, skip)[which] for t in ticks_list]
    key = "per_tick_ns" if side == "server" else "per_frame_ns"
    return {
        key: summarise(totals(series, skip)),
        "repeat_medians": per_repeat,
        "spread": max(per_repeat) - min(per_repeat),
        "repeat_p99s": [repeat_total_p99(t, skip)[which] for t in ticks_list],
    }


class CaseRuns:
    """What the runs of one case on one build produced: the untimed repeat's case and run, and the timed ones'. DEFN
    is the case of the suite and SCENARIO its filled template."""

    def __init__(self, name, defn=None, scenario=None):
        self.name = name
        self.defn = defn
        self.scenario = scenario
        self.wall_s = 0.0
        self.timed_wall_s = None
        self.untimed = None
        self.untimed_run = None
        self.timed = []  # the case dicts
        self.timed_runs = []
        self.ticks = []
        self.tick_names = []
        self.load = {}
        self.not_quiet = False


def merge_case(runs, defn, repeats):
    """One case of the merged file from a case's repeats; LabError when a determinism rule is broken."""
    base = copy.deepcopy(runs.untimed)
    for k, timed in enumerate(runs.timed):
        what = f"{runs.name} (timed repeat {k + 1})"
        check_counted(base, timed, what, COUNTED)
        if timed.get("scene_stats") != base.get("scene_stats"):
            raise LabError(f"{what}: scene_stats differ from the untimed repeat's")
    base["scene"] = defn["scene"]
    base["link_name"] = defn["link"]
    base["scene_source"] = defn.get("scene_source", "provisional")
    base["protocol"] = base.get("protocol", "kpnp")
    base["load"] = dict(runs.load)
    if runs.timed:
        base["cpu"] = merge_cpu(runs.timed, runs.ticks, runs.tick_names)
    else:
        base.pop("cpu", None)
    return base


def check_runs_agree(untimed_run, timed_runs, name, windows=True):
    """The run members the C side writes are equal across the repeats of one case. clock_resolution_ns is the
    counter's step on Windows and the cost of one read elsewhere, which varies: it is checked on Windows only."""
    for key in ("pointer_bits", "clock_resolution_ns") if windows else ("pointer_bits",):
        for run in timed_runs:
            if key in run and key in untimed_run and run[key] != untimed_run[key]:
                raise LabError(f"{name}: run.{key} differs between repeats")


# ---------------------------------------------------------------------------------------------------------------
# Suites, scene templates and links

LINKS = {
    "clean": "link: delay 20ms",
    "loss1": "link: delay 20ms loss 10",
    "loss5": "link: delay 20ms loss 50",
    "loss10": "link: delay 20ms loss 100",
    "loss20": "link: delay 20ms loss 200",
    "burst": "link: delay 20ms loss 10 bad_loss 500 to_bad 20 to_good 200",
    "jitter": "link: delay 50ms jitter 30ms reorder 50 reorder_delay 40ms",
    "narrow": "link: delay 20ms rate 4000 queue 8192",
    "d40": "link: delay 40ms",
    "d47": "link: delay 47ms",
    "d95": "link: delay 95ms",
}
# the clients' stated limits, filled into a scene's {limits}: the lab's own, the engine's (mtu 1200, 32 parts and a
# rate of 25,000 B/s, which the server paces to), and those an engine's client states in its scripted fight (`twin`)
LIMITS = {
    "lab": "mtu 1200 max_parts 4",
    "engine": "rate 25000 mtu 1200 max_parts 32",
    "twin": "rate 40000 mtu 1200 max_parts 32",
}
COUNTS_FULL = (1, 8, 16, 32, 64)
COUNTS_FIGHT = (8, 16, 32, 64)
TIMED_SCENES = {  # scene: client counts of the baseline
    "idle": COUNTS_FULL,
    "normal": COUNTS_FULL,
    "fight": COUNTS_FIGHT,
    "stress": (64,),
    "level": (1, 8, 64),
}


def make_case(
    scene,
    clients,
    link="clean",
    timed=True,
    trace=True,
    capture=0,
    source="provisional",
    limits="lab",
    level_change=False,
):
    """One case of a suite. A case at other limits than the lab's is the scene's template under the name
    `<scene>-<limits>` (`crowd-engine`), unless the limits are named after the scene or its family (`twin` and
    `twin-fresh` at the `twin` limits)."""
    if limits not in LIMITS:
        raise LabError(f"unknown limits {limits}: {', '.join(LIMITS)}")
    named = scene if limits in ("lab", scene) or scene.startswith(f"{limits}-") else f"{scene}-{limits}"
    return {
        "scene": named,
        "template": scene,
        "limits": limits,
        "level_change": level_change,
        "clients": clients,
        "link": link,
        "timed": timed,
        "trace": trace,
        "capture": capture,
        "scene_source": source,
        "name": f"{named}-{clients}-{link}",
    }


TWIN_SCENES = ("twin", "twin-fresh", "twin-tight")  # the scene, with fresh fields, and with a tight count


def suite_cases(suite):
    """The cases of a suite, in the order they run."""
    if suite in ("quick", "aa"):
        return [make_case("normal", 8), make_case("normal", 64), make_case("fight", 16), make_case("level", 8)]
    if suite == "baseline":
        return [make_case(s, n) for s, counts in TIMED_SCENES.items() for n in counts]
    if suite == "crowd":
        lab = [("crowd", 8), ("crowd", 16), ("fight", 8), ("fight", 16), ("normal", 8), ("idle", 1)]
        engine = [("crowd", 8), ("crowd", 16), ("fight", 16)]
        return [make_case(s, n) for s, n in lab] + [make_case(s, n, limits="engine") for s, n in engine]
    if suite == "twin":
        return [make_case(s, n, limits="twin") for s in TWIN_SCENES for n in (16, 32)]
    if suite == "cliff":
        return [
            make_case("crowd-level", 30, link, timed=False, limits="engine", level_change=True)
            for link in ("loss1", "loss5", "loss10")
        ]
    if suite == "wire":
        return [
            make_case(s, n, timed=False, capture=min(2, n))
            for s, counts in TIMED_SCENES.items()
            for n in counts
            if n in (1, 8, 64)
        ]
    if suite == "link":
        cases = [make_case("link-loss", n, link, timed=False) for n in (8, 64) for link in ("loss1", "loss5", "loss20")]
        cases += [make_case("link-loss", n, "burst", timed=False) for n in (8, 64)]
        cases += [make_case("link-jitter", 8, "jitter", timed=False)]
        cases += [make_case("link-outage", 8, "clean", timed=False)]
        cases += [make_case("link-narrow", 8, "narrow", timed=False)]
        cases += [make_case("link-delay", 8, link, timed=False) for link in ("d40", "d47", "d95")]
        cases += [make_case("link-fast", 8, "clean", timed=False)]
        return cases
    if suite == "soak":
        return [make_case("soak", 16, "loss1", timed=False, trace=False)]
    raise LabError(f"unknown suite {suite}: {', '.join(SUITES)}")


SUITES = ("quick", "baseline", "aa", "crowd", "twin", "cliff", "wire", "link", "soak")
PLACEHOLDER = re.compile(r"\{(clients|connect|link|limits)\}")
# a number made from the client count: {clients*M/D+B}, each of *M, /D and +B optional, D above 0 (rounded down)
CLIENTS_EXPR = re.compile(r"\{clients(?:\*(\d{1,6}))?(?:/([1-9]\d{0,5}))?(?:\+(\d{1,6}))?\}")
LIMITS_LINE = re.compile(r"^[^#\n]*\{limits\}", re.M)


def fill_template(text, clients, link_name, limits="lab"):
    """A scene template with {clients}, {connect}, {link}, {limits} and the numbers made from the client count
    ({clients*M/D+B}) replaced outside its comment lines (a comment may name them); LabError when another placeholder
    is left, or when the limits are not the lab's and the template has no {limits} to put them in."""
    if link_name not in LINKS:
        raise LabError(f"unknown link {link_name}: {', '.join(sorted(LINKS))}")
    if limits not in LIMITS:
        raise LabError(f"unknown limits {limits}: {', '.join(LIMITS)}")
    if limits != "lab" and not LIMITS_LINE.search(text):
        raise LabError(f"the template has no {{limits}} line for the {limits} limits")
    connect = "\n".join(f"at {10 * i}ms connect c{i}" for i in range(clients))
    values = {"clients": str(clients), "connect": connect, "link": LINKS[link_name], "limits": LIMITS[limits]}
    lines = []
    for line in text.splitlines(keepends=True):
        if not line.lstrip().startswith("#"):
            line = PLACEHOLDER.sub(lambda m: values[m.group(1)], line)
            line = CLIENTS_EXPR.sub(lambda m: str(clients_expr(m, clients)), line)
            left = re.findall(r"\{[A-Za-z_][^{}\n]*\}", line)
            if left:
                raise LabError(f"the template has a placeholder the runner does not fill: {left[0]}")
        lines.append(line)
    return "".join(lines)


def clients_expr(match, clients):
    """The number a {clients*M/D+B} placeholder stands for: clients times M, divided by D (rounded down), plus B."""
    times, over, plus = (int(g) if g else d for g, d in zip(match.groups(), (1, 1, 0), strict=True))
    return clients * times // over + plus


def template_source(text, path):
    """The scene_source a template states in its "# scene_source: <value>" line; LabError when it has none."""
    found = SCENE_SOURCE_LINE.findall(text)
    if len(found) != 1 or found[0] not in SCENE_SOURCES:
        raise LabError(
            f"{path}: a scene template states its source once, as '# scene_source: "
            f"{'|'.join(SCENE_SOURCES)}' (found {found or 'none'})"
        )
    return found[0]


def set_seconds(text, seconds):
    """The scenario with its one `run until` line set to SECONDS."""
    out, n = re.subn(r"^run until \S+$", f"run until {seconds}s", text, flags=re.M)
    if n != 1:
        raise LabError(f"the template has {n} 'run until' lines: --seconds needs exactly one")
    return out


def write_scenario(case, scenes_dir, out_dir, target=None, seconds=None):
    """Fills the case's template into TARGET (default: out_dir/scenes/<case>.txt); sets case["scene_source"] from
    the template and returns the path written."""
    template = case.get("template", case["scene"])
    path = os.path.join(scenes_dir, template + ".txt")
    if not os.path.isfile(path):
        raise LabError(f"no scene template {path} (this tree has none for the scene {template})")
    with open(path, encoding="utf-8") as f:
        text = f.read()
    case["scene_source"] = template_source(text, path)
    filled = fill_template(text, case["clients"], case["link"], case.get("limits", "lab"))
    if seconds is not None:
        filled = set_seconds(filled, seconds)
    target = target or os.path.join(out_dir, "scenes", case["name"] + ".txt")
    os.makedirs(os.path.dirname(os.path.abspath(target)), exist_ok=True)
    with open(target, "w", encoding="utf-8", newline="\n") as f:
        f.write(filled)
    return target


# ---------------------------------------------------------------------------------------------------------------
# The host: processes, builds and what is known about the machine


class Host:
    """Runs programs. The tests replace it with one that writes the files a program would write."""

    def run(self, argv, timeout, env=None):
        """(returncode, stdout, stderr) of a program."""
        try:
            done = subprocess.run(argv, capture_output=True, text=True, timeout=timeout, env=env, check=False)
        except subprocess.TimeoutExpired as err:
            raise LabError(f"{argv[0]}: still running after {timeout} s", EXIT_FINDING) from err
        except OSError as err:
            raise LabError(f"{argv[0]}: cannot be run: {err}") from err
        return done.returncode, done.stdout, done.stderr

    def start(self, argv):
        """A running program: an object with wait(timeout) -> (returncode, stdout)."""
        try:
            return _Running(subprocess.Popen(argv, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True))
        except OSError as err:
            raise LabError(f"{argv[0]}: cannot be run: {err}") from err

    def sleep(self, seconds):
        time.sleep(seconds)

    def clock(self):
        return time.monotonic()


class _Running:
    def __init__(self, proc):
        self.proc = proc

    def wait(self, timeout):
        try:
            out, _ = self.proc.communicate(timeout=timeout)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.communicate()
            return 1, ""
        return self.proc.returncode, out


class Build:
    """A build folder with the programs the lab runs."""

    def __init__(self, folder, name=None, preset=None):
        self.folder = folder
        self.bin = os.path.join(folder, "bin")
        self.name = name or os.path.basename(os.path.normpath(folder))
        self.preset = preset or re.sub(r"-(Windows|Linux|Darwin)$", "", self.name)
        ext = "" if self.name.endswith(("-Linux", "-Darwin")) else EXE
        self.windows = ext == ".exe"
        self.esim = os.path.join(self.bin, "kpnp-esim" + ext)
        self.load = os.path.join(self.bin, "lab_load" + ext)

    def check(self):
        for tool in (self.esim, self.load):
            if not os.path.isfile(tool):
                raise LabError(
                    f"{tool} is not built: build the lab's tools first (cmake --build --preset {self.preset} "
                    "builds the kpnp_lab_tools target)"
                )


def find_build(spec, root=ROOT):
    """A build from a preset name or a build folder. A name is a preset first: the folder build/<spec>-<host> under
    the repository, whatever the current directory holds. Otherwise a path is a build only when it holds a
    CMakeCache.txt."""
    hosts = [{"nt": "Windows"}.get(os.name, platform.system()), "Linux"]
    bare = not any(c in spec for c in (os.sep, os.altsep or os.sep, ":"))
    for host in hosts if bare else ():
        folder = os.path.join(root, "build", f"{spec}-{host}")
        if os.path.isdir(folder):
            return Build(folder, preset=spec)
    if os.path.isfile(os.path.join(spec, "CMakeCache.txt")):
        return Build(spec)
    raise LabError(
        f"no build {spec}: not a preset with a folder {os.path.join(root, 'build', spec + '-' + hosts[0])}, and not "
        "a build folder (one with a CMakeCache.txt)"
    )


def read_cache(build):
    cache = {}
    try:
        with open(os.path.join(build.folder, "CMakeCache.txt"), encoding="utf-8", errors="replace") as f:
            for line in f:
                m = re.match(r"([A-Za-z0-9_]+):[A-Z]+=(.*)$", line.strip())
                if m:
                    cache[m.group(1)] = m.group(2)
    except OSError:
        pass
    return cache


def compiler_of(build):
    for path in glob.glob(os.path.join(build.folder, "CMakeFiles", "*", "CMakeCCompiler.cmake")):
        try:
            with open(path, encoding="utf-8", errors="replace") as f:
                text = f.read()
        except OSError:
            continue
        ident = re.search(r'set\(CMAKE_C_COMPILER_ID "([^"]*)"', text)
        version = re.search(r'set\(CMAKE_C_COMPILER_VERSION "([^"]*)"', text)
        if ident:
            return f"{ident.group(1)} {version.group(1) if version else ''}".strip()
    return "unknown"


def git_state(folder, host):
    """(commit, dirty) of the source tree a build came from; ('unknown', True) when git cannot say."""
    try:
        rc, out, _ = host.run(["git", "-C", folder, "rev-parse", "--short=12", "HEAD"], 30)
        if rc != 0:
            return "unknown", True
        commit = out.strip()
        rc, out, _ = host.run(["git", "-C", folder, "status", "--porcelain", "--untracked-files=no"], 60)
        return commit, bool(out.strip()) if rc == 0 else True
    except LabError:
        return "unknown", True


def machine_description():
    """cpu, cores, threads, ram_mb and os of this machine; a member that cannot be read is left out."""
    info = {"cpu": platform.processor() or platform.machine(), "threads": os.cpu_count() or 1}
    info["os"] = f"{platform.system()} {platform.release()} {platform.version()}"
    if os.name == "nt":
        with contextlib.suppress(Exception):
            info.update(_windows_machine())
    else:
        with contextlib.suppress(OSError, ValueError):
            with open("/proc/meminfo", encoding="utf-8") as f:
                info["ram_mb"] = int(f.readline().split()[1]) // 1024
            with open("/proc/cpuinfo", encoding="utf-8") as f:
                for line in f:
                    if line.startswith("model name"):
                        info["cpu"] = line.split(":", 1)[1].strip()
                        break
    return info


def _windows_machine():  # pragma: no cover - needs Windows
    import ctypes
    import winreg

    out = {}
    with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"HARDWARE\DESCRIPTION\System\CentralProcessor\0") as key:
        out["cpu"] = winreg.QueryValueEx(key, "ProcessorNameString")[0].strip()

    class MemoryStatus(ctypes.Structure):
        _fields_ = [
            ("length", ctypes.c_uint32),
            ("load", ctypes.c_uint32),
            ("total_phys", ctypes.c_uint64),
            ("avail_phys", ctypes.c_uint64),
            ("total_page", ctypes.c_uint64),
            ("avail_page", ctypes.c_uint64),
            ("total_virtual", ctypes.c_uint64),
            ("avail_virtual", ctypes.c_uint64),
            ("avail_ext", ctypes.c_uint64),
        ]

    status = MemoryStatus()
    status.length = ctypes.sizeof(status)
    if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status)):
        out["ram_mb"] = status.total_phys // (1024 * 1024)
    size = ctypes.c_uint32(0)
    ctypes.windll.kernel32.GetLogicalProcessorInformationEx(0, None, ctypes.byref(size))  # RelationProcessorCore
    buf = ctypes.create_string_buffer(size.value)
    if size.value and ctypes.windll.kernel32.GetLogicalProcessorInformationEx(0, buf, ctypes.byref(size)):
        cores, pos = 0, 0
        while pos + 8 <= size.value:
            relationship, length = (
                int.from_bytes(buf[pos : pos + 4], "little"),
                int.from_bytes(buf[pos + 4 : pos + 8], "little"),
            )
            cores += relationship == 0
            pos += max(length, 8)
        out["cores"] = cores
    return out


def power_plan(host):
    if os.name != "nt":
        return "unknown"
    try:
        rc, out, _ = host.run(["powercfg", "/getactivescheme"], 30)
    except LabError:
        return "unknown"
    m = re.search(r"\(([^)]*)\)", out)
    return m.group(1) if rc == 0 and m else "unknown"


def sibling_of(cpu):
    """The other logical processor of a core, on a machine whose cores come in pairs (cpu 2 and 3); --sibling gives
    it where the pairs are laid out otherwise."""
    return cpu ^ 1


def opts_sibling(opts):
    """The sibling of the pinned processor: --sibling when given, else the pair's other processor."""
    sib = opts.get("sibling")
    return sibling_of(opts["cpu"]) if sib is None else sib


def run_header(build, host, opts):
    """The run members the C side does not know."""
    cache = read_cache(build)
    kind = cache.get("CMAKE_BUILD_TYPE", "unknown")
    flags = " ".join(
        x for x in (cache.get("CMAKE_C_FLAGS", ""), cache.get("CMAKE_C_FLAGS_" + kind.upper(), "")) if x
    ).strip()
    commit, dirty = git_state(cache.get("CMAKE_HOME_DIRECTORY", ROOT), host)
    head = {
        "commit": commit,
        "dirty": dirty,
        "preset": build.preset,
        "compiler": compiler_of(build),
        "build_type": kind,
        "c_flags": flags,
        "machine": machine_description(),
        "power_plan": power_plan(host),
        "started": time.strftime("%Y-%m-%dT%H:%M:%S", time.localtime()),
        "session_id": opts["session_id"],
    }
    if opts.get("repeats"):  # a suite that pins nothing records no processor
        head["sibling_cpu"] = opts_sibling(opts)
    return head


# ---------------------------------------------------------------------------------------------------------------
# Running a case


class Session:
    """What every run of a session shares: the host that runs programs, the options, the output folder and the log."""

    def __init__(self, host, opts, out_dir, log=print):
        self.host = host
        self.opts = opts
        self.out_dir = out_dir
        self.log = log
        self.threads = machine_description()["threads"]

    def raw(self, build, runs):
        """The folder of one case's files on one build."""
        folder = os.path.join(self.out_dir, "raw", build.name, runs.name)
        os.makedirs(folder, exist_ok=True)
        return folder


def untimed_flags(trace=True):
    """The untimed repeat: the judge on and, unless TRACE is false, the trace."""
    return ["--time", "0", "--judge", "1", "--trace", "1" if trace else "0"]


def timed_flags(cpu):
    """A timed repeat: the timing on, the judge and the trace off, pinned to CPU."""
    return ["--time", "1", "--judge", "0", "--trace", "0", "--pin", str(cpu)]


def esim_argv(build, scenario, json_path, flags):
    """The command of one repeat of `kpnp-esim lab`, with FLAGS (untimed_flags or timed_flags, and more)."""
    return [build.esim, "lab", scenario, "--json", json_path, "--alloc", "plain", *flags]


def read_case_file(path, what):
    data = load_json(path)
    cases = data.get("cases")
    if data.get("schema") != SCHEMA or not isinstance(cases, list) or len(cases) != 1:
        raise LabError(f"{what}: the file {path} is not a {SCHEMA} file of one case", EXIT_FINDING)
    return data.get("run") or {}, cases[0]


def run_esim(host, build, argv, what, timeout):
    rc, out, err = host.run(argv, timeout)
    if rc != 0:
        text = (out + err).strip().splitlines()
        tail = " | ".join(text[-3:])
        raise LabError(f"{what}: kpnp-esim exited {rc}: {tail}", EXIT_FINDING)
    return out


def wait_quiet(host, build, opts, log):
    """Wait until the pinned processor and its sibling are below 3 % and the machine below 10 % over 5 s, for at most
    the time given; returns the last load read and the time waited, in milliseconds, and whether it ever was quiet."""
    cpu, sib = opts["cpu"], opts_sibling(opts)
    began = host.clock()
    while True:
        rc, out, _ = host.run([build.load, str(cpu), str(sib), str(opts["load_ms"])], opts["load_ms"] / 1000 + 120)
        if rc != 0:
            raise LabError("lab_load cannot read the processor load on this machine", EXIT_FINDING)
        try:
            c, s, m = (int(x) for x in out.split())
        except ValueError as err:
            raise LabError(f"lab_load printed {out.strip()!r}", EXIT_FINDING) from err
        waited = int((host.clock() - began) * 1000)
        quiet = c < QUIET_CPU_PCT and s < QUIET_CPU_PCT and m < QUIET_MACHINE_PCT
        if quiet or host.clock() - began >= opts["load_wait"]:
            return {
                "pinned_pct": c,
                "sibling_pct": s,
                "machine_pct": m,
                "waited_ms": max(0, waited - opts["load_ms"]),
            }, quiet
        log(f"waiting for a quiet machine: pinned {c} %, sibling {s} %, machine {m} %")


def run_case_on(sess, build, runs):
    """The untimed repeat of a case on one build (the timed repeats come after, for every build). A case that
    captures has the wire accountant run on its capture."""
    raw = sess.raw(build, runs)
    defn = runs.defn
    extra = []
    capture = os.path.join(raw, "capture.txt")
    if defn["capture"]:
        extra = ["--capture", capture, "--capture-peers", str(defn["capture"])]
    path = os.path.join(raw, "untimed.json")
    argv = esim_argv(build, runs.scenario, path, untimed_flags(defn["trace"]) + extra)
    begun = sess.host.clock()
    run_esim(sess.host, build, argv, f"{runs.name} on {build.name} (untimed)", sess.opts["case_timeout"])
    runs.wall_s = sess.host.clock() - begun
    runs.untimed_run, runs.untimed = read_case_file(path, runs.name)
    if defn.get("level_change") and not dig(runs.untimed, "work", "level_change", "starts"):
        raise LabError(
            f"{runs.name} on {build.name}: no level start fell inside the steady window (the window opened after the "
            "scene's level change, or the run ended before it): the figures after a level change are not measured"
        )
    if defn["capture"]:
        account_capture(sess.host, capture, f"{runs.name} on {build.name}")


def account_capture(host, capture, what):
    """Runs the wire accountant on a capture of the lab; its result is kept beside it (<capture>.wire.json)."""
    out = os.path.splitext(capture)[0] + ".wire.json"
    argv = [sys.executable, WIRE_TOOL, capture, "--json", out, "--source", "lib"]
    rc, text, err = host.run(argv, WIRE_TIMEOUT_S)
    if rc != 0:
        raise LabError(f"{what}: the wire accountant exited {rc}: {(text + err).strip()[-300:]}", EXIT_FINDING)
    return out


class Repeat:
    """One timed repeat's files read: its case and run, its side file, and the load that ran beside it (None when
    lab_load gave none)."""

    def __init__(self, case, run, ticks, name, during):
        self.case, self.run, self.ticks, self.name, self.during = (case, run, ticks, name, during)


def during_quiet(during, threads):
    """Whether the load beside a repeat is within the limits. The pinned processor is the case itself; the machine's
    figure includes it (one processor of THREADS), which is not counted against the machine."""
    if during is None:
        return False  # lab_load gave nothing readable: the machine is not known to be quiet
    _, sibling, machine = during
    own = -(-100 // max(1, threads))
    return sibling < QUIET_CPU_PCT and machine - own < QUIET_MACHINE_PCT


def timed_repeat(sess, build, runs, label):
    """One timed repeat ("warmup" or "repeat<n>"), with lab_load running beside it; the repeat's files are kept
    under raw. lab_load runs for the length of the last timed repeat (the untimed one's before the first), so the
    repeat seldom waits for it; its machine figure includes the case's own processor. Returns the Repeat (None for the
    warm-up), which the caller keeps or runs again."""
    raw = sess.raw(build, runs)
    path, ticks = (os.path.join(raw, f"{label}.json"), os.path.join(raw, f"{label}.ticks"))
    wall = runs.timed_wall_s if runs.timed_wall_s is not None else runs.wall_s
    ms = int(min(max(wall * 1000 + 500, 1000), 3_600_000))
    cpu = sess.opts["cpu"]
    beside = sess.host.start([build.load, str(cpu), str(opts_sibling(sess.opts)), str(ms)])
    begun = sess.host.clock()
    try:
        argv = esim_argv(build, runs.scenario, path, [*timed_flags(cpu), "--ticks", ticks])
        run_esim(sess.host, build, argv, f"{runs.name} on {build.name} ({label})", sess.opts["case_timeout"])
    finally:
        runs.timed_wall_s = sess.host.clock() - begun
        rc, out = beside.wait(ms / 1000 + 60)
    if label == "warmup":
        return None
    run, case = read_case_file(path, runs.name)
    with open(ticks, encoding="utf-8") as f:
        parsed = parse_ticks(f.read(), ticks)
    during = None
    if rc == 0:
        with contextlib.suppress(ValueError):
            c, s, m = (int(x) for x in out.split())
            during = (c, s, m)
    return Repeat(case, run, parsed, os.path.basename(ticks), during)


def keep_repeat(runs, rep, quiet):
    """The repeat joins the case's; the highest load beside any of them is the case's, and a repeat that never ran
    beside a quiet machine marks the case."""
    runs.timed.append(rep.case)
    runs.timed_runs.append(rep.run)
    runs.ticks.append(rep.ticks)
    runs.tick_names.append(rep.name)
    if rep.during is not None:
        for key, value in zip(
            ("during_pinned_pct", "during_sibling_pct", "during_machine_pct"), rep.during, strict=True
        ):
            runs.load[key] = max(runs.load.get(key, 0), value)
    if not quiet:
        runs.not_quiet = True
        runs.load["not_quiet"] = 1


def new_results(build, host, opts, repeats):
    head = {"side": "lib", **run_header(build, host, opts), "repeats": repeats, "warmup": 1 if repeats else 0}
    return {"schema": SCHEMA, "run": head, "cases": []}


def finish_run_members(results, untimed_run, timed_runs, opts):
    """Fills the run members the C side wrote from the first repeat that wrote them, in schema order."""
    run = results["run"]
    for key in ("pointer_bits", "clock_resolution_ns", "clock_overhead_ns", "pinned_cpu", "priority"):
        for source in [*timed_runs, untimed_run]:
            if key in source:
                run[key] = source[key]
                break
    if opts.get("repeats"):  # a suite that pins nothing records no processor
        run.setdefault("pinned_cpu", opts["cpu"])
    results["run"] = {k: run[k] for k in RUN_KEYS if k in run}


def one_repeat(sess, build, runs, label):
    """A timed repeat, run again (up to --requiet times) while the load beside it is over the limits; kept as the
    last run, with the case marked not_quiet when that one was loaded too."""
    for attempt in range(sess.opts.get("requiet", QUIET_REPEATS) + 1):
        rep = timed_repeat(sess, build, runs, label)
        if rep is None:
            return
        quiet = during_quiet(rep.during, sess.threads)
        if quiet or attempt == sess.opts.get("requiet", QUIET_REPEATS):
            keep_repeat(runs, rep, quiet)
            return
        sess.log(f"{runs.name} on {build.name} ({label}): load beside it {rep.during}: waiting, then run again")
        wait_quiet(sess.host, build, sess.opts, sess.log)


def timed_repeats(sess, builds, per, case):
    """The warm-up and the timed repeats of one case, the builds alternating; the order within a pair alternates
    too (A B, B A, ...), so that a drift inside a pair does not always fall on the same build."""
    for b in builds:
        per[b.name].load, quiet = wait_quiet(sess.host, b, sess.opts, sess.log)
        per[b.name].not_quiet = not quiet
        if not quiet:
            per[b.name].load["not_quiet"] = 1
            sess.log(f"{case['name']}: the machine did not quiet within {sess.opts['load_wait']} s on {b.name}")
    for index in range(-1, sess.opts["repeats"]):
        order = builds if (index + 1) % 2 == 0 else builds[::-1]
        for b in order:
            one_repeat(sess, b, per[b.name], "warmup" if index < 0 else f"repeat{index + 1}")


def run_one_case(sess, builds, case, results):
    """Every repeat of one case on every build; the merged case is added to each build's results and written."""
    scenario = write_scenario(case, sess.opts["scenes"], sess.out_dir)
    per = {b.name: CaseRuns(case["name"], case, scenario) for b in builds}
    for b in builds:
        run_case_on(sess, b, per[b.name])
    if case["timed"] and sess.opts["repeats"]:
        timed_repeats(sess, builds, per, case)
    for b in builds:
        runs = per[b.name]
        check_runs_agree(runs.untimed_run, runs.timed_runs, case["name"], b.windows)
        results[b.name]["cases"].append(merge_case(runs, case, sess.opts["repeats"]))
        finish_run_members(results[b.name], runs.untimed_run, runs.timed_runs, sess.opts)
        write_outputs(results[b.name], os.path.join(sess.out_dir, b.name if len(builds) > 1 else ""))


def run_session(builds, cases, opts, out_dir, host=None, log=print):
    """Runs every case on every build, the timed repeats of one case alternating between the builds. Returns {build
    name: results}; each is also written to its folder under out_dir as results.json and table.md."""
    sess = Session(host or Host(), opts, out_dir, log)
    results = {b.name: new_results(b, sess.host, opts, opts["repeats"]) for b in builds}
    failures = []
    for case in cases:
        try:
            run_one_case(sess, builds, dict(case), results)
            log(f"{case['name']}: done")
        except LabError as err:
            failures.append(f"{case['name']}: {err}")
            log(f"{case['name']}: FAILED: {err}")
    if failures:
        raise LabError("\n".join(["cases that failed:", *failures]), EXIT_FINDING)
    return results


def write_outputs(results, folder):
    write_json(os.path.join(folder, "results.json"), results)
    with open(os.path.join(folder, "table.md"), "w", encoding="utf-8", newline="\n") as f:
        f.write(make_tables(results))


# ---------------------------------------------------------------------------------------------------------------
# Tables


def fmt(value):
    if value is None:
        return "-"
    if isinstance(value, float):
        return f"{value:,.1f}"
    if isinstance(value, int):
        return f"{value:,}"
    return str(value)


def md_table(headers, rows):
    if not rows:
        return ""
    out = ["| " + " | ".join(headers) + " |", "|" + "|".join("---" for _ in headers) + "|"]
    out += ["| " + " | ".join(fmt(x) for x in row) + " |" for row in rows]
    return "\n".join(out) + "\n"


def us(ns):
    return None if ns is None else round(ns / 1000, 1)


def server_tick(case, stat):
    phases = dig(case, "cpu", "server")
    if not phases:
        return None
    phase = phases.get(TOTAL) or phases.get("s.tick")
    return dig(phase, "per_tick_ns", stat) if phase else None


def client_frame(case, stat):
    phase = dig(case, "cpu", "client", TOTAL)
    return dig(phase, "per_frame_ns", stat) if phase else None


def label(case):
    return [case.get("scene"), case.get("clients"), case_link(case)]


def make_tables(results):
    """One table for each row of the goal table, a row to each case that has the figures. Server figures come from
    one process on one core: the clients' work shares the cache (said once, under the first table that has them)."""
    cases = results.get("cases", [])
    run = results.get("run", {})
    out = [
        f"# {run.get('preset', '?')}, {run.get('compiler', '')}, {run.get('build_type', '')}, "
        f"{run.get('pointer_bits', '?')}-bit, commit {run.get('commit', '?')}{' (dirty)' if run.get('dirty') else ''}\n"
    ]
    head = ["scene", "clients", "link"]
    sections = (
        (
            "Server to client bytes (steady window)",
            ["B/s median", "B/s p99", "B/s worst client", "B per snapshot median", "B per snapshot p99"],
            _row_s2c,
        ),
        (
            "Client to server bytes and datagrams (steady window, per client)",
            ["c>s B/s", "c>s dgram/s", "s>c dgram/s", "input_ack/s per client", "input_cmd/s per client"],
            _row_dgrams,
        ),
        (
            "Level start (per level start)",
            ["s>c bytes per level start", "time ms (median)", "to first based ms", "c>s dgrams per level start"],
            _row_level,
        ),
        (
            "Server processor time per tick (one process, one core: the clients' work shares the cache)",
            [
                "median us",
                "p99 us",
                "median us per client",
                "median us less s.poll and s.due_list",
                "p99 us less s.poll and s.due_list",
                "s.due_list median us",
                "s.due_list calls",
                "interrupted ticks",
                "spread us",
                "clock cost us",
            ],
            _row_server,
        ),
        (
            "Client processor time per frame (a frame reads only the snapshots its events named: c.read per read "
            "and the mean of a frame, most of which give 0)",
            ["median us", "p99 us", "c.read per read median us", "c.read per read p99 us", "c.read per frame mean us"],
            _row_client,
        ),
        (
            "Counted work (steady window: per tick the tick store's and the encoder's, per snapshot what it held back)",
            [
                "rows packed/tick",
                "rows copied/tick",
                "rows compared/tick",
                "compares skipped/tick",
                "bytes compared/tick",
                "rows read/tick",
                "evictions",
                "rows unpacked/tick",
                "records encoded/tick",
                "records remembered/tick",
                "held/tick",
                "parts/snapshot median",
                "held/snapshot median",
                "held/snapshot p99",
                "snapshots that held",
                "held at the part cap",
                "held below it",
                "rows/read",
                "class runs/read",
            ],
            _row_work,
        ),
        (
            "Events and units (steady window: the mean per snapshot of a client; the encoder's direct records a tick)",
            ["sounds", "units", "EVENT messages", "LEGACY messages", "records direct/tick"],
            _row_mix,
        ),
        (
            "Snapshot loss (counted: what clients completed of what the server made in the steady window; "
            "(1-p)^parts is what the link's loss alone leaves complete)",
            [
                "made",
                "completed",
                "complete %",
                "(1-p)^parts %",
                "parts (mean)",
                "base age median",
                "base age p99",
                "step-backs",
                "deep step-backs",
                "snapshots that held",
                "of them after a level start",
                "records held",
                "of them after a level start",
                "level starts in the window",
                "to first snapshot ms (median)",
                "to first based ms (median)",
                "new to the client per snapshot (judge)",
            ],
            _row_loss,
        ),
        (
            "Memory",
            ["server peak B", "server end B", "client max peak B", "allocs in steady window", "allocs in level starts"],
            _row_memory,
        ),
        (
            "Latency (virtual time, us; the library's delays on the clean link only, where the link adds none)",
            [
                "send delay p99",
                "take delay p99",
                "delivery delay median",
                "delivery delay p99",
                "frame phase median",
                "command to state median",
                "base age median",
                "unmatched",
            ],
            _row_latency,
        ),
        (
            "Link behaviour",
            [
                "longest gap ms",
                "gaps over 250 ms",
                "no-base snapshots",
                "closes",
                "recoveries ms",
                "unrecovered",
                "reads of a gone snapshot",
            ],
            _row_link,
        ),
    )
    for title, columns, row in sections:
        rows = [label(c) + r for c in cases if (r := row(c, run)) is not None]
        table = md_table(head + columns, rows)
        if table:
            out.append(f"\n## {title}\n\n{table}")
    dropped = [[*label(c), path, d, st] for c in cases for path, d, st in dropped_values(c)]
    if dropped:
        out.append(
            "\n## Dropped values (a finding: these summaries do not hold every value)\n\n"
            + md_table([*head, "summary", "dropped", "stride"], dropped)
        )
    hashes = [[*label(c), str(c["hash"])[:16]] for c in cases if c.get("hash")]
    if hashes:
        out.append("\n## Trace hashes\n\n" + md_table([*head, "hash"], hashes))
    return "".join(out)


def dropped_values(case):
    """(path, dropped, stride) of every summary of a case that dropped values or kept every k-th."""
    out = []

    def walk(obj, path):
        if isinstance(obj, dict):
            if "n" in obj and "median" in obj and (obj.get("dropped") or obj.get("stride", 1) > 1):
                out.append((path, obj.get("dropped", 0), obj.get("stride", 1)))
            for k, v in obj.items():
                walk(v, f"{path}.{k}" if path else k)

    walk(case, "")
    return out


def _row_s2c(c, run=None):
    s = dig(c, "bytes", "s2c", "steady")
    if not s:
        return None
    per = s.get("per_second") or {}
    snap = s.get("per_snapshot") or {}
    return [per.get("median"), per.get("p99"), per.get("worst_client"), snap.get("median"), snap.get("p99")]


def per_client_rate(count, window_us):
    """A count over all clients in a window as a rate per client a second: window_us is the sum over the clients of
    their time in the window, so count over it is the clients' mean rate."""
    if count is None or not window_us:
        return None
    return round(count * 1_000_000 / window_us, 1)


def _row_dgrams(c, run=None):
    b = dig(c, "bytes", "c2s", "steady", "per_second")
    d_c = dig(c, "datagrams", "c2s", "steady")
    d_s = dig(c, "datagrams", "s2c", "steady")
    if b is None and d_c is None:
        return None
    cause = (d_c or {}).get("by_cause") or {}
    window = (d_c or {}).get("window_us")
    per_s = lambda n: per_client_rate(n, window)  # noqa: E731
    return [
        b and b.get("median"),
        dig(d_c, "per_second", "median"),
        dig(d_s, "per_second", "median"),
        per_s(cause.get("input_ack")),
        per_s(cause.get("input_cmd")),
    ]


def _row_level(c, run=None):
    lv = c.get("level")
    if not lv:
        return None
    ms = lambda v: None if v is None else round(v / 1000, 1)  # noqa: E731
    starts = dig(lv, "time_us", "n")
    each = lambda v: None if v is None or not starts else round(v / starts, 1)  # noqa: E731
    return [
        each(dig(c, "bytes", "s2c", "level", "total")),
        ms(dig(lv, "time_us", "median")),
        ms(dig(lv, "to_based_us", "median")),
        each(dig(c, "datagrams", "c2s", "level", "total")),
    ]


def clock_cost_ns(case, run):
    """The begin/end cost the server's phases carry per tick: their calls over the ticks, times clock_overhead_ns."""
    phases = dig(case, "cpu", "server") or {}
    overhead = (run or {}).get("clock_overhead_ns")
    ticks = dig(phases, TOTAL, "per_tick_ns", "n") or dig(phases, "s.tick", "per_tick_ns", "n")
    calls = sum(
        p.get("calls", 0) for name, p in phases.items() if name not in (TOTAL, TOTAL_NO_POLL) and isinstance(p, dict)
    )
    if overhead is None or not ticks:
        return None
    return calls * overhead // ticks


def _row_server(c, run=None):
    med = server_tick(c, "median")
    if med is None:
        return None
    n = max(1, c.get("clients", 1))
    total = dig(c, "cpu", "server", TOTAL) or {}
    less = dig(c, "cpu", "server", TOTAL_NO_POLL, "per_tick_ns") or {}
    return [
        us(med),
        us(server_tick(c, "p99")),
        us(med // n),
        us(less.get("median")),
        us(less.get("p99")),
        us(dig(c, "cpu", "server", "s.due_list", "per_tick_ns", "median")),
        dig(c, "cpu", "server", "s.due_list", "calls"),
        dig(c, "cpu", "interrupted_ticks"),
        us(total.get("spread")),
        us(clock_cost_ns(c, run)),
    ]


def _row_client(c, run=None):
    med = client_frame(c, "median")
    if med is None:
        return None
    read = dig(c, "cpu", "client", "c.read") or {}
    each = read.get("per_call_ns") or {}
    frames = read.get("per_frame_ns") or {}
    mean = frames["sum"] / frames["n"] if frames.get("n") else None
    return [
        us(med),
        us(client_frame(c, "p99")),
        us(each.get("median")),
        us(each.get("p99")),
        None if mean is None else round(mean / 1000, 2),
    ]


def _row_work(c, run=None):
    w = c.get("work")
    if not w:
        return None
    ts, en, sn = (w.get("tick_store") or {}, w.get("encoder") or {}, w.get("snapshots") or {})
    stat = lambda obj, key, which="median": dig(obj.get(key) or {}, which)  # noqa: E731
    return [
        stat(ts, "rows_packed"),
        stat(ts, "rows_copied"),
        stat(ts, "rows_compared"),
        stat(ts, "rows_compare_skipped"),
        stat(ts, "bytes_compared"),
        stat(ts, "rows_read"),
        dig(ts, "evictions", "sum"),
        stat(en, "rows_unpacked"),
        stat(en, "records_encoded"),
        stat(en, "records_remembered"),
        stat(en, "held"),
        stat(sn, "parts"),
        stat(sn, "held_per_snapshot"),
        stat(sn, "held_per_snapshot", "p99"),
        sn.get("held_snapshots"),
        sn.get("held_at_part_cap"),
        sn.get("held_below_part_cap"),
        dig(w, "client", "rows_per_read", "median"),
        dig(w, "client", "class_runs_per_read", "median"),
    ]


def mean_of(summary):
    """The mean of a summary (its sum over its count) as text with two places, as the bands of a scene are read;
    None without values."""
    if not isinstance(summary, dict) or not summary.get("n"):
        return None
    return f"{summary['sum'] / summary['n']:.2f}"


def _row_mix(c, run=None):
    stats = c.get("scene_stats") or {}
    mix = dig(c, "bytes", "s2c", "steady", "messages_per_snapshot")
    if "units_per_snapshot" not in stats and mix is None:
        return None
    mix = mix or {}
    return [
        mean_of(stats.get("events_per_snapshot")),
        mean_of(stats.get("units_per_snapshot")),
        *(mean_of(mix.get(t)) for t in MIX_TYPES),
        mean_of(dig(c, "work", "encoder", "records_direct") or dig(c, "encoder_direct", "records_direct")),
    ]


LOSS_WORD = re.compile(r"\bloss (\d+)\b")


def link_loss(case):
    """The link's loss as a fraction (its configured per-mille rate; None for a link with a burst or a name the
    runner does not know)."""
    line = LINKS.get(case_link(case), "")
    found = LOSS_WORD.search(line)
    if "bad_loss" in line:
        return None
    return int(found.group(1)) / 1000 if found else 0.0


def _row_loss(c, run=None):
    """The figures of the loss cliff, for a case that made snapshots: completed against made (both counted over the
    one window) and against what the link's loss alone leaves, and the level starts inside the window."""
    sn = dig(c, "work", "snapshots") or {}
    made = sn.get("made")
    if not made:
        return None
    done = sn.get("completed")
    parts = sn.get("parts") or {}
    mean = parts["sum"] / parts["n"] if parts.get("n") else None
    loss = link_loss(c)
    expect = None if mean is None or loss is None else round(100 * (1 - loss) ** mean, 1)
    lv = dig(c, "work", "level_change") or {}
    ms = lambda v: None if v is None else round(v / 1000, 1)  # noqa: E731
    return [
        made,
        done,
        None if done is None else round(100 * done / made, 1),
        expect,
        None if mean is None else round(mean, 2),
        dig(c, "latency", "base_age", "median"),
        dig(c, "latency", "base_age", "p99"),
        dig(c, "judge", "stepbacks"),
        dig(c, "judge", "deep_stepbacks"),
        sn.get("held_snapshots"),
        sn.get("held_snapshots_after_level_start"),
        dig(sn, "held_per_snapshot", "sum"),
        sn.get("held_records_after_level_start"),
        lv.get("starts"),
        ms(dig(lv, "time_us", "median")),
        ms(dig(lv, "to_based_us", "median")),
        new_per_snapshot(c),
    ]


def new_per_snapshot(c):
    """The entities new to their client in each snapshot the judge judged in the steady window: the records with head
    bit 1 of this library's server, which sends fresh values for no other (None without the judge's figures)."""
    judged, new = dig(c, "judge", "judged"), dig(c, "judge", "new_entries")
    return None if not judged or new is None else round(new / judged, 2)


def _row_memory(c, run=None):
    m = c.get("memory")
    if not m:
        return None
    return [
        dig(m, "server", "peak"),
        dig(m, "server", "end"),
        dig(m, "client_max", "peak"),
        dig(m, "server", "allocs_steady"),
        dig(m, "server", "allocs_level"),
    ]


def _row_latency(c, run=None):
    lat = c.get("latency")
    if not lat:
        return None
    clean = case_link(c) == "clean"
    own = lambda *path: dig(lat, *path) if clean else None  # noqa: E731
    unmatched = [lat.get(k) for k in ("cmd_unmatched", "snap_unmatched", "send_unmatched") if k in lat]
    return [
        own("send_delay_us", "p99"),
        own("take_delay_us", "p99"),
        own("delivery_delay_us", "median"),
        own("delivery_delay_us", "p99"),
        dig(lat, "frame_phase_us", "median"),
        dig(lat, "cmd_to_state_us", "median"),
        dig(lat, "base_age", "median"),
        sum(unmatched) if unmatched else None,
    ]


def _stat(value, stat):
    """A figure that the schema gives as a summary over clients, or as a bare number."""
    return value.get(stat) if isinstance(value, dict) else value


def _row_link(c, run=None):
    lk = c.get("link") if isinstance(c.get("link"), dict) else None
    if not lk:
        return None
    rec = lk.get("recover_ms")
    return [
        _stat(lk.get("gap_max_ms"), "max"),
        _stat(lk.get("gaps_over_250ms"), "sum"),
        lk.get("nobase"),
        lk.get("closes"),
        ",".join(str(x) for x in rec) if isinstance(rec, list) else None,
        lk.get("unrecovered"),
        lk.get("read_gone"),
    ]


# ---------------------------------------------------------------------------------------------------------------
# compare


def case_key(case):
    return (case.get("scene"), case.get("clients"), case.get("protocol", "kpnp"), case_link(case))


def case_link(case):
    """The name of the case's link. The schema gives `link` both to the name and to the link figures; the runner
    keeps the name in `link_name` and the figures in `link`, and reads a file that has the name in `link` too."""
    name = case.get("link_name")
    if isinstance(name, str):
        return name
    link = case.get("link")
    return link if isinstance(link, str) else "clean"


def by_key(results):
    return {case_key(c): c for c in results.get("cases", [])}


def key_text(key):
    return f"{key[0]} x{key[1]} {key[2]} {key[3]}"


def flatten(obj, prefix=""):
    """{dotted path: integer} of every integer leaf below obj."""
    out = {}
    if isinstance(obj, bool):
        return out
    if isinstance(obj, int):
        out[prefix] = obj
    elif isinstance(obj, dict):
        for k, v in obj.items():
            out.update(flatten(v, f"{prefix}.{k}" if prefix else k))
    elif isinstance(obj, list):
        for i, v in enumerate(obj):
            out.update(flatten(v, f"{prefix}[{i}]"))
    return out


class Figure:
    def __init__(self, value, noise=0.0):
        self.value = value
        self.noise = noise  # the spread of the repeats, as a fraction of the figure; 0 for a counted figure


def counted_figures(case, memory=True):
    members = COUNTED if memory else COUNTED_PRESET
    return {path: Figure(v) for m in members if m in case for path, v in flatten(case[m], m).items()}


def _noise(values, spread=None):
    """The spread of the repeats' values as a fraction of their median (0 when there are none)."""
    if not values:
        return 0.0
    centre = median_int(values)
    width = (max(values) - min(values)) if spread is None else spread
    return (width / centre) if centre else 0.0


def timed_figures(case):
    """The timed figures of a case; the median is judged by the spread of the repeats' medians and the p99 by the
    spread of their p99s (a p99 moves more than a median)."""
    out = {}
    for side in ("server", "client"):
        for phase, obj in (dig(case, "cpu", side) or {}).items():
            key = _phase_key(obj) if isinstance(obj, dict) else None
            summary = obj.get(key) if key else None
            if not isinstance(summary, dict):
                continue
            noise_median = _noise(obj.get("repeat_medians") or [], obj.get("spread", 0))
            p99s = obj.get("repeat_p99s")
            noise_p99 = _noise(p99s) if p99s else noise_median
            out[f"cpu.{side}.{phase}.{key}.median"] = Figure(summary["median"], noise_median)
            out[f"cpu.{side}.{phase}.{key}.p99"] = Figure(summary["p99"], noise_p99)
    return out


def refuse_hosts(a, b, cross_host):
    ma, mb = dig(a, "run", "machine"), dig(b, "run", "machine")
    if not cross_host and ma != mb:
        raise LabError(
            "the two files were written on different machines (run.machine differs): the figures are not comparable; "
            "pass --cross-host to compare hosts on purpose"
        )


def threshold(fig_a, fig_b, floor):
    return max(MIN_THRESHOLD, fig_a.noise, fig_b.noise, floor)


class Floor(dict):
    """{(case key, figure): relative difference}, with what it was made of (machine, preset, session, repeats) in
    IDENT when it came from a file."""

    ident = None


def not_quiet_case(case):
    return bool(dig(case, "load", "not_quiet"))


def floor_of_pair(a, b, skipped=None):
    """{(case key, figure): relative difference of the timed figures} between two results of one scene set. A case
    that ran on a machine that was not quiet is left out (its name goes to SKIPPED). One draw of |A - A'| is a poor
    estimate of a figure's noise (half of them fall below it), so each figure's is the larger of its own and the
    median over the suite of the same statistic (median or p99)."""
    first, second = by_key(a), by_key(b)
    raw = {}
    for key in first.keys() & second.keys():
        if not_quiet_case(first[key]) or not_quiet_case(second[key]):
            if skipped is not None:
                skipped.append(key_text(key))
            continue
        fa, fb = timed_figures(first[key]), timed_figures(second[key])
        for name in fa.keys() & fb.keys():
            if fa[name].value:
                raw[(key, name)] = abs(fb[name].value - fa[name].value) / fa[name].value
    typical = {}
    for stat in ("median", "p99"):
        drawn = sorted(v for (_, name), v in raw.items() if name.endswith("." + stat))
        typical[stat] = drawn[len(drawn) // 2] if drawn else 0.0
    out = Floor()
    for (key, name), diff in raw.items():
        out[(key, name)] = max(diff, typical[name.rsplit(".", 1)[-1]])
    return out


def floor_ident(result):
    run = result.get("run", {})
    return {k: run.get(k) for k in ("machine", "preset", "session_id", "repeats", "commit")}


def refuse_floor(floor, a, b, cross_host):
    """The notes of a floor for these two files; LabError when it was made on another machine or preset."""
    ident = getattr(floor, "ident", None)
    if not ident:
        return []
    notes = []
    run = a.get("run", {})
    if not cross_host and ident.get("machine") != run.get("machine"):
        raise LabError("--floor: the floor was made on another machine than these files (--cross-host overrides)")
    if ident.get("preset") != run.get("preset"):
        raise LabError(f"--floor: the floor is of the preset {ident.get('preset')}, the files of {run.get('preset')}")
    sessions = {dig(a, "run", "session_id"), dig(b, "run", "session_id")}
    if len(sessions) > 1:
        notes.append(
            "the floor is of one session and these files are of two: it is what that session's two builds differed by"
        )
    return notes


def floor_file(floor, ident=None, skipped=()):
    """The A/A differences as a file of integers (parts per million): `ab` writes it for two folders of one commit.
    IDENT (machine, preset, session, repeats, commit) and the cases left out are kept in it."""
    figures = [
        {"key": list(key), "figure": name, "ppm": round(diff * 1_000_000)}
        for (key, name), diff in sorted(floor.items(), key=str)
    ]
    worst = max(figures, key=lambda f: f["ppm"], default=None)
    return {
        "schema": FLOOR_SCHEMA,
        "largest_ppm": worst["ppm"] if worst else 0,
        "largest": f"{key_text(tuple(worst['key']))} {worst['figure']}" if worst else "",
        **{f"of_{k}": v for k, v in (ident or {}).items()},
        "left_out": list(skipped),
        "figures": figures,
    }


def floor_from_file(data):
    floor = Floor({(tuple(f["key"]), f["figure"]): f["ppm"] / 1_000_000 for f in data["figures"]})
    floor.ident = {k[3:]: v for k, v in data.items() if k.startswith("of_")}
    return floor


def aa_floor(floor_files):
    """{(case key, figure): relative difference} from an A/A floor file (what `ab` writes for two folders of one
    commit), or between the two files of an A/A pair; None when none is given. The two files must come from two
    sessions (hours apart), or they say nothing about the noise between sessions."""
    if not floor_files:
        return None
    if len(floor_files) > 2:
        raise LabError("--floor takes an A/A floor file, or the two files of an A/A pair")
    if len(floor_files) == 1:
        data = load_json(floor_files[0])
        if data.get("schema") != FLOOR_SCHEMA:
            raise LabError(f"--floor: {floor_files[0]} is not a {FLOOR_SCHEMA} file (or give the two files of a pair)")
        return floor_from_file(data)
    data = [load_json(floor_files[0]), load_json(floor_files[1])]
    sessions = [dig(d, "run", "session_id") for d in data]
    if sessions[0] is not None and sessions[0] == sessions[1]:
        raise LabError(f"--floor: both files come from session {sessions[0]}: an A/A pair is two sessions")
    return floor_of_pair(data[0], data[1])


class Change:
    """One figure before and after. ABSENT names the side that lacks it ("before" or "after", read as 0); a
    PROVISIONAL timed change was judged without an A/A floor between two sessions."""

    def __init__(self, key, name, before, after, limit, kind, absent=None, provisional=False, unjudged=False):
        self.key, self.name, self.before, self.after, self.limit, self.kind = (key, name, before, after, limit, kind)
        self.absent = absent
        self.provisional = provisional
        self.unjudged = unjudged
        self.delta = after - before
        self.rel = (self.delta / before) if before else (math.inf if after else 0.0)

    def line(self):
        pct = "new" if math.isinf(self.rel) else f"{self.rel * 100:+.1f} %"
        verdict = "CHANGED" if self.changed else "within noise"
        if self.unjudged:
            verdict = "not judged (the machine was not quiet)"
        limit = "" if self.kind == "counted" or self.unjudged else f" (threshold {self.limit * 100:.1f} %)"
        if self.provisional:
            limit += " (provisional: no A/A floor)"
        before = "absent" if self.absent == "before" else self.before
        after = "absent" if self.absent == "after" else self.after
        move = f"{before} -> {after}  {self.delta:+d}  {pct}"
        return f"{key_text(self.key)}  {self.name}: {move}  {verdict}{limit}"

    @property
    def fails(self):
        """Whether --fail-on-change fails on it: a changed counted figure, or a changed timed one with a floor."""
        return self.changed and not self.provisional

    @property
    def changed(self):
        if self.delta == 0 or self.unjudged:
            return False
        return True if self.kind == "counted" else abs(self.rel) > self.limit


def counted_changes(key, fa, fb):
    """Every counted figure of either side (the union: a figure in one file only is read as 0 and said absent)."""
    out = []
    for name in sorted(fa.keys() | fb.keys()):
        absent = "before" if name not in fa else ("after" if name not in fb else None)
        before = fa[name].value if name in fa else 0
        after = fb[name].value if name in fb else 0
        out.append(Change(key, name, before, after, 0.0, "counted", absent))
    return out


def compare_results(a, b, floor=None, cross_host=False):
    """(hash changes, changes, notes): per matched case every counted figure (changed when it differs, or when it is
    in one file only) and every timed figure (changed beyond the largest of 3 %, the repeats' spread on either side
    and the A/A difference). Without a floor, files of two sessions get provisional timed verdicts."""
    refuse_hosts(a, b, cross_host)
    provisional = floor is None and dig(a, "run", "session_id") != dig(b, "run", "session_id")
    has_floor = floor is not None
    floor_notes = refuse_floor(floor, a, b, cross_host) if has_floor else []
    floor = floor or {}
    ca, cb = by_key(a), by_key(b)
    notes, hashes, changes = list(floor_notes), [], []
    if provisional:
        notes.append("no A/A floor: timed verdicts are provisional (--floor A1 A2 gives one)")
    bits_equal = dig(a, "run", "pointer_bits") == dig(b, "run", "pointer_bits")
    if not bits_equal:
        notes.append(
            f"pointer_bits differ ({dig(a, 'run', 'pointer_bits')} against {dig(b, 'run', 'pointer_bits')}): "
            "memory is not compared"
        )
    for key in sorted(ca.keys() & cb.keys(), key=str):
        if ca[key].get("hash") != cb[key].get("hash"):
            hashes.append((key, ca[key].get("hash"), cb[key].get("hash")))
        changes += counted_changes(key, counted_figures(ca[key], bits_equal), counted_figures(cb[key], bits_equal))
        ta, tb = timed_figures(ca[key]), timed_figures(cb[key])
        for name in sorted(ta.keys() & tb.keys()):
            limit = threshold(ta[name], tb[name], floor.get((key, name), 0.0))
            quiet = not (dig(ca[key], "load", "not_quiet") or dig(cb[key], "load", "not_quiet"))
            unfloored = has_floor and (key, name) not in floor  # no floor for it: provisional, as with none at all
            changes.append(
                Change(
                    key, name, ta[name].value, tb[name].value, limit, "timed", None, provisional or unfloored, not quiet
                )
            )
    for key in sorted(ca.keys() ^ cb.keys(), key=str):
        notes.append(f"{key_text(key)}: only in {'the first' if key in ca else 'the second'} file")
    return hashes, changes, notes


def render_compare(hashes, changes, notes, show_all):
    lines = []
    for key, before, after in hashes:
        lines.append(f"HASH CHANGED  {key_text(key)}: {before} -> {after}")
    changed = [c for c in changes if c.changed]
    lines += [c.line() for c in changed]
    unjudged = [c for c in changes if c.unjudged and c.delta]
    if unjudged:
        cases = sorted({key_text(c.key) for c in unjudged})
        lines.append(
            f"note: no verdict on the timed figures of {len(cases)} case(s) that ran on a machine that was not quiet"
        )
        lines += [f"note:   {name}" for name in cases]
    if show_all:
        lines += [c.line() for c in changes if not c.changed and c.delta != 0]
    lines += [f"note: {n}" for n in notes]
    lines.append(
        f"{len(changed)} figure(s) changed, "
        f"{sum(1 for c in changes if not c.changed and not c.unjudged and c.delta)} within noise, "
        f"{sum(1 for c in changes if c.delta == 0)} equal, "
        f"{sum(1 for c in changes if c.unjudged and c.delta)} not judged; {len(hashes)} hash change(s)"
    )
    return "\n".join(lines)


# ---------------------------------------------------------------------------------------------------------------
# join: the engine's own KPNP and protocol 32 runs, one ratio per figure


RATIO_FIGURES = (
    ("bytes s>c per second (median)", ("bytes", "s2c", "steady", "per_second", "median")),
    ("wire bytes s>c per second (median)", ("bytes", "s2c", "steady", "wire_per_second", "median")),
    ("bytes c>s per second (median)", ("bytes", "c2s", "steady", "per_second", "median")),
    ("wire bytes c>s per second (median)", ("bytes", "c2s", "steady", "wire_per_second", "median")),
    ("datagrams s>c per second (median)", ("datagrams", "s2c", "steady", "per_second", "median")),
    ("datagrams c>s per second (median)", ("datagrams", "c2s", "steady", "per_second", "median")),
    ("level start bytes s>c", ("bytes", "s2c", "level", "total")),
    ("level start time us (median)", ("level", "time_us", "median")),
    ("server cpu per tick ns (median)", ("cpu", "server", TOTAL, "per_tick_ns", "median")),
    ("server cpu per tick ns (p99)", ("cpu", "server", TOTAL, "per_tick_ns", "p99")),
    ("client cpu per frame ns (median)", ("cpu", "client", TOTAL, "per_frame_ns", "median")),
    ("server memory peak", ("memory", "server", "peak")),
)
MEMORY_PREFIX = "memory"


def stats_differ(a, b):
    """The first scene statistic that differs by more than 5 % between two cases, or is empty, or None."""
    for name in ("visible_per_snapshot", "changes_per_frame", "events_per_snapshot"):
        sa, sb = dig(a, "scene_stats", name), dig(b, "scene_stats", name)
        if sa is None or sb is None:
            return f"{name} is missing on one side"
        if not sa.get("n") or not sb.get("n"):
            return f"{name} has no values on one side: nothing shows the scenes are alike"
        for stat in ("median", "mean"):
            x = (sa["sum"] / sa["n"]) if stat == "mean" and sa.get("n") else sa.get(stat, 0)
            y = (sb["sum"] / sb["n"]) if stat == "mean" and sb.get("n") else sb.get(stat, 0)
            top = max(abs(x), abs(y))
            if top and abs(x - y) / top > SCENE_STAT_LIMIT:
                return f"{name} {stat}: {x:.1f} against {y:.1f}"
    return None


def case_bits(results, case):
    return case.get("pointer_bits", dig(results, "run", "pointer_bits"))


def timed_noise(case, path):
    """The repeats' spread of a timed figure of the join, as a fraction (0 when it has none)."""
    obj = dig(case, *path[:-2])
    if not isinstance(obj, dict):
        return 0.0
    if path[-1] == "p99" and obj.get("repeat_p99s"):
        return _noise(obj["repeat_p99s"])
    return _noise(obj.get("repeat_medians") or [], obj.get("spread", 0))


def join_pair(engine, kpnp, p32):
    """(rows, refusals, missing, noise) of one case pair. Rows are (figure, kpnp, p32, ratio or None); MISSING names
    the figures one side lacks; NOISE names the timed ratios within max(3 %, either side's spread) of 1."""
    for member in ("tick_usec", "snap_usec", "fps", "seconds"):
        if kpnp.get(member) != p32.get(member):
            return (
                [],
                [f"{member} differs between the protocols ({kpnp.get(member)} against {p32.get(member)})"],
                [],
                [],
            )
    why = stats_differ(kpnp, p32)
    if why:
        return [], [f"the scene statistics differ by more than 5 %: {why}"], [], []
    bits_k, bits_p = case_bits(engine, kpnp), case_bits(engine, p32)
    rows, refused, missing, noise = [], [], [], []
    for name, path in RATIO_FIGURES:
        if path[0] == MEMORY_PREFIX and bits_k != bits_p:
            refused.append(f"{name}: pointer_bits differ ({bits_k} against {bits_p})")
            continue
        a, b = dig(kpnp, *path), dig(p32, *path)
        if a is None or b is None:
            side = "both" if a is None and b is None else ("kpnp" if a is None else "p32")
            missing.append(f"{name} (missing on {side})")
            continue
        rows.append((name, a, b, (a / b) if b else None))
        if path[0] == "cpu" and b:
            limit = max(MIN_THRESHOLD, timed_noise(kpnp, path), timed_noise(p32, path))
            if abs(a / b - 1) <= limit:
                noise.append(name)
    return rows, refused, missing, noise


def nearest_lab_case(lab, scene, clients):
    best = None
    for c in lab.get("cases", []):
        if c.get("scene") != scene or c.get("protocol", "kpnp") != "kpnp" or case_link(c) != "clean":
            continue
        if best is None or abs(c["clients"] - clients) < abs(best["clients"] - clients):
            best = c
    return best


def join_results(engine, lab=None, cross_host=False):
    """Per case, the engine's KPNP over its protocol 32 (never a library figure in a ratio) and the library's figures
    for the nearest lab case beside it. Returns {"pairs": [...], "refused": [...]}."""
    if dig(engine, "run", "side") != "engine":
        raise LabError("join reads an engine's results file: run.side is not 'engine'")
    problems = validate_results(engine)
    if problems:
        raise LabError("the engine's file does not follow the schema: " + "; ".join(problems[:5]), EXIT_FINDING)
    groups = {}
    for c in engine.get("cases", []):
        groups.setdefault((c.get("scene"), c.get("clients"), case_link(c)), {})[c.get("protocol", "kpnp")] = c
    pairs, refused = [], []
    for key in sorted(groups, key=str):
        text = f"{key[0]} x{key[1]} {key[2]}"
        both = groups[key]
        if "kpnp" not in both or "p32" not in both:
            refused.append(f"{text}: needs a kpnp and a p32 case of the same scene, clients and link")
            continue
        rows, why, missing, noise = join_pair(engine, both["kpnp"], both["p32"])
        if not rows and why:
            refused.append(f"{text}: {why[0]}")
            continue
        pair = {"case": text, "rows": rows, "refused": why, "missing": missing, "noise": noise, "lab": None}
        if lab:
            pair["lab"] = lab_beside(engine, lab, key, cross_host)
        pairs.append(pair)
    return {"pairs": pairs, "refused": refused}


def lab_beside(engine, lab, key, cross_host):
    near = nearest_lab_case(lab, key[0], key[1])
    if near is None:
        return {"note": "no library case of that scene"}
    if not cross_host and dig(engine, "run", "machine") != dig(lab, "run", "machine"):
        return {"note": "the library's file is from another machine (--cross-host shows it)"}
    same_bits = dig(engine, "run", "pointer_bits") == dig(lab, "run", "pointer_bits")
    figures = {}
    for name, path in RATIO_FIGURES:
        if path[0] == MEMORY_PREFIX and not same_bits:
            continue
        value = dig(near, *path)
        if value is not None:
            figures[name] = value
    return {
        "clients": near["clients"],
        "figures": figures,
        "note": "" if same_bits else "memory left out: pointer_bits differ",
    }


def render_join(joined):
    lines = []
    for pair in joined["pairs"]:
        lines.append(f"== {pair['case']}  (engine KPNP / engine protocol 32)")
        for name, a, b, ratio in pair["rows"]:
            within = "  (within noise)" if name in pair.get("noise", ()) else ""
            lines.append(f"  {name}: {a} / {b} = {'n/a' if ratio is None else f'{ratio:.3f}'}{within}")
        lines += [f"  refused: {r}" for r in pair["refused"]]
        lines += [f"  missing: {m}" for m in pair.get("missing", ())]
        lab = pair["lab"]
        if lab:
            if "figures" in lab:
                lines.append(f"  library lab, {lab['clients']} clients (beside, not in a ratio):")
                lines += [f"    {n}: {v}" for n, v in lab["figures"].items()]
            if lab.get("note"):
                lines.append(f"  library: {lab['note']}")
    lines += [f"refused: {r}" for r in joined["refused"]]
    return "\n".join(lines)


# ---------------------------------------------------------------------------------------------------------------
# validate


def _summary_problems(obj, where, problems):
    if not isinstance(obj, dict):
        problems.append(f"{where}: not a summary")
        return
    missing = [k for k in SUMMARY_KEYS if k not in obj]
    if missing:
        problems.append(f"{where}: summary without {', '.join(missing)}")
        return
    present = [k for k in (*SUMMARY_KEYS, *SUMMARY_EXTRA) if k in obj]
    if any(isinstance(obj[k], bool) or not isinstance(obj[k], int) or obj[k] < 0 for k in present):
        problems.append(f"{where}: a summary member is not a whole number")
        return
    if not obj["min"] <= obj["median"] <= obj["p90"] <= obj["p99"] <= obj["max"] and obj["n"]:
        problems.append(f"{where}: min, median, p90, p99, max are not in order")


def _walk_summaries(obj, where, problems):
    """Every object that looks like a summary (has n and median) is checked."""
    if isinstance(obj, dict):
        if "n" in obj and "median" in obj and "p99" in obj:
            _summary_problems(obj, where, problems)
            return
        for k, v in obj.items():
            _walk_summaries(v, f"{where}.{k}", problems)
    elif isinstance(obj, list):
        for i, v in enumerate(obj):
            _walk_summaries(v, f"{where}[{i}]", problems)


def _bytes_problems(case, where, problems):
    for member, causes in (("bytes", None), ("datagrams", True)):
        for d, windows in (case.get(member) or {}).items():
            if d not in DIRS:
                problems.append(f"{where}.{member}: direction {d} is not s2c or c2s")
                continue
            for w, obj in (windows or {}).items():
                if w not in WINDOWS:
                    problems.append(f"{where}.{member}.{d}: window {w} is not level, steady or run")
                if causes:
                    for cause in (obj or {}).get("by_cause") or {}:
                        if cause not in CAUSES[d]:
                            problems.append(f"{where}.{member}.{d}.{w}: cause {cause} is not one of {CAUSES[d]}")


def _case_members_problems(case, where, problems):
    """The case members whose form the schema fixes: scene_source, judge.on, refused."""
    if "scene_source" in case and case["scene_source"] not in SCENE_SOURCES:
        problems.append(f"{where}.scene_source is not one of {SCENE_SOURCES}")
    judge = case.get("judge")
    if isinstance(judge, dict) and "on" in judge and not isinstance(judge["on"], bool):
        problems.append(f"{where}.judge.on is not true or false")
    refused = case.get("refused")
    if refused is None:
        return
    listed = refused.get("listed") if isinstance(refused, dict) else None
    if not isinstance(listed, list) or any(
        not isinstance(refused.get(k), int) or isinstance(refused.get(k), bool) for k in ("count", "connectionless")
    ):
        problems.append(f"{where}.refused: not count, connectionless and listed")
    elif len(listed) > MAX_REFUSED_LISTED:
        problems.append(f"{where}.refused.listed: more than {MAX_REFUSED_LISTED}")


def _work_problems(case, where, problems):
    """The members of `work`: four groups of whole numbers and summaries."""
    work = case.get("work")
    if work is None:
        return
    if not isinstance(work, dict):
        problems.append(f"{where}.work: not an object")
        return
    for group, members in WORK_MEMBERS.items():
        obj = work.get(group)
        if not isinstance(obj, dict):
            problems.append(f"{where}.work.{group}: missing")
            continue
        for name in members:
            value = obj.get(name)
            if value is None and (group, name) in WORK_LATER:
                continue
            if isinstance(value, bool) or not isinstance(value, (dict, int)) or (isinstance(value, int) and value < 0):
                problems.append(f"{where}.work.{group}.{name}: missing or not a count or a summary")


def _mix_problems(case, where, problems):
    """The members of the events and units figures, where a file has them (one written before they were counted, or
    an engine's, may not): the messages of each MIX_TYPES type per snapshot, the units per snapshot and, in a file
    written before work.encoder held them, the encoder's direct records, each a summary."""
    mix = dig(case, "bytes", "s2c", "steady", "messages_per_snapshot")
    if mix is not None and (not isinstance(mix, dict) or sorted(mix) != sorted(MIX_TYPES)):
        problems.append(f"{where}.bytes.s2c.steady.messages_per_snapshot: not one summary for each of {MIX_TYPES}")
    units = dig(case, "scene_stats", "units_per_snapshot")
    if units is not None and not isinstance(units, dict):
        problems.append(f"{where}.scene_stats.units_per_snapshot: not a summary")
    if "encoder_direct" in case and not isinstance(dig(case, "encoder_direct", "records_direct"), dict):
        problems.append(f"{where}.encoder_direct.records_direct: missing or not a summary")


def _cpu_problems(case, where, problems):
    bench = BENCH_PHASES.get(case.get("scene"))
    for side, sim in (("server", SERVER_PHASES), ("client", CLIENT_PHASES)):
        known = bench[side] if bench is not None else sim
        for phase, obj in ((case.get("cpu") or {}).get(side) or {}).items():
            if phase not in known and phase not in (TOTAL, TOTAL_NO_POLL):
                problems.append(f"{where}.cpu.{side}: phase {phase} is not one of {known}")
            elif not isinstance(obj, dict) or not any(k in obj for k in ("per_tick_ns", "per_frame_ns")):
                problems.append(f"{where}.cpu.{side}.{phase}: neither per_tick_ns nor per_frame_ns")


def validate_results(data, merged=False):
    """The problems found in a kpnp-lab/1 file (an empty list when it is sound); MERGED also asks for the members the
    runner adds."""
    problems = []
    if data.get("schema") != SCHEMA:
        return [f"schema is {data.get('schema')!r}, not {SCHEMA!r}"]
    run = data.get("run")
    if not isinstance(run, dict):
        problems.append("run: missing")
        run = {}
    if run.get("side") not in ("lib", "engine"):
        problems.append("run.side is not lib or engine")
    for k in run:
        if k not in RUN_KEYS:
            problems.append(f"run.{k}: not a member of the schema")
    if merged:
        problems += [f"run.{k}: missing" for k in RUN_KEYS if k not in run and k != "phase_overhead_ns"]
    cases = data.get("cases")
    if not isinstance(cases, list) or not cases:
        return [*problems, "cases: none"]
    for i, case in enumerate(cases):
        where = f"cases[{i}]"
        for k in ("scene", "clients", "protocol"):
            if k not in case:
                problems.append(f"{where}.{k}: missing")
        if case.get("protocol") not in (None, "kpnp", "p32"):
            problems.append(f"{where}.protocol is not kpnp or p32")
        if merged:
            problems += [f"{where}.{k}: missing" for k in ("link_name", "scene_source", "load") if k not in case]
        _bytes_problems(case, where, problems)
        _case_members_problems(case, where, problems)
        _cpu_problems(case, where, problems)
        _work_problems(case, where, problems)
        _mix_problems(case, where, problems)
        _walk_summaries({k: v for k, v in case.items() if k != "memory"}, where, problems)
    return problems


# ---------------------------------------------------------------------------------------------------------------
# profile


WPT_DIR = r"C:\Program Files (x86)\Windows Kits\10\Windows Performance Toolkit"
WPT_MISSING = (
    "The Windows Performance Toolkit is not installed: wpr.exe and xperf.exe are on no PATH folder and not in "
    f"{WPT_DIR}. Install the 'Windows Performance Toolkit' feature of the Windows SDK (it needs administrator "
    "approval) and run again. The Visual Studio collector of the Build Tools cannot take a processor profile here. "
    "A profile of the clang build can be taken without it, in WSL: --preset perf-wsl-clang."
)


def find_tool(name, folders=(WPT_DIR,)):
    found = shutil.which(name)
    if found:
        return found
    for folder in folders:
        path = os.path.join(folder, name + (".exe" if os.name == "nt" else ""))
        if os.path.isfile(path):
            return path
    return None


def load_components(root=ROOT):
    """{file name: component} from tools/model.json and its fragments (tools/model.d/*.json)."""
    mapping = {}

    def add(component, files):
        for f in files:
            mapping[os.path.basename(f)] = component

    with open(os.path.join(root, "tools", "model.json"), encoding="utf-8") as f:
        for c in json.load(f).get("components", []):
            add(c["id"], c.get("files", []))
    for path in sorted(glob.glob(os.path.join(root, "tools", "model.d", "*.json"))):
        with open(path, encoding="utf-8") as f:
            frag = json.load(f)
        if "component" in frag:
            add(frag["component"], frag.get("files", []))
    return mapping


def parse_perf_report(text):
    """[(percent, symbol, source file)] from `perf report --no-children --sort symbol,srcfile --stdio`."""
    rows = []
    for line in text.splitlines():
        if not line.strip() or line.lstrip().startswith("#"):
            continue
        parts = re.split(r"\s{2,}", line.strip())
        m = re.match(r"^([\d.]+)%$", parts[0]) if parts else None
        if not m or len(parts) < 2:
            continue
        symbol = re.sub(r"^\[[.k]\]\s*", "", parts[1])
        source = parts[2] if len(parts) > 2 else "[unknown]"
        rows.append((float(m.group(1)), symbol, source))
    return rows


def parse_samples_csv(text):
    """[(weight, function, source)] from a CSV export with a function column and a weight or count column; the
    column names are matched loosely, and a file with none yields no rows."""
    rows = list(csv.reader(io.StringIO(text)))
    for i, head in enumerate(rows):
        low = [h.strip().lower() for h in head]
        fn = next((j for j, h in enumerate(low) if h in ("function", "symbol", "stack")), None)
        weight = next((j for j, h in enumerate(low) if h in ("weight", "count", "samples", "weight (in view)")), None)
        if fn is not None and weight is not None:
            src = next((j for j, h in enumerate(low) if "source" in h or h == "file"), None)
            out = []
            for r in rows[i + 1 :]:
                with contextlib.suppress(IndexError, ValueError):
                    out.append(
                        (float(r[weight].replace(",", "")), r[fn].strip(), r[src].strip() if src is not None else "")
                    )
            return out
    return []


FUNCTION_DEF = re.compile(r"^[A-Za-z_][\w \t\*]*?\b([A-Za-z_]\w*)\s*\([^;]*$")


def function_files(root=ROOT):
    """{function name: source file name} of the definitions under src/ (a line that starts a definition at the left
    margin), for collectors that give a function and its module but no source file."""
    out = {}
    for path in sorted(glob.glob(os.path.join(root, "src", "**", "*.c"), recursive=True)):
        with open(path, encoding="utf-8", errors="replace") as f:
            for line in f:
                m = FUNCTION_DEF.match(line)
                if m and not line.startswith(("return", "if", "for", "while", "switch")):
                    out.setdefault(m.group(1), os.path.basename(path))
    return out


def summarise_profile(rows, components, top=PROFILE_TOP, functions=None):
    """The top functions by self weight and the self weight of each component, as markdown. ROWS are
    (weight, function, source file); a row without a source file takes the file FUNCTIONS names for its function.
    Only self time is summed: inclusive time per component needs the call stacks, which no summary here reads."""
    functions = functions or {}
    total = sum(w for w, _, _ in rows) or 1.0
    funcs = {}
    comp = {}
    for weight, name, source in rows:
        known = source and source != "[unknown]"
        base = os.path.basename(source.split(":")[0].replace("\\", "/")) if known else functions.get(name, source)
        funcs[(name, base)] = funcs.get((name, base), 0.0) + weight
        c = components.get(base, "other" if base and base != "[unknown]" else "unknown")
        comp[c] = comp.get(c, 0.0) + weight
    top_rows = [
        [name, base or "-", round(100 * w / total, 2), components.get(base, "-")]
        for (name, base), w in sorted(funcs.items(), key=lambda kv: -kv[1])[:top]
    ]
    comp_rows = [[c, round(100 * w / total, 2)] for c, w in sorted(comp.items(), key=lambda kv: -kv[1])]
    return (
        f"## Top {top} functions by self time\n\n"
        + md_table(["function", "file", "self %", "component"], top_rows)
        + "\n## Self time by component\n\n"
        + md_table(["component", "self %"], comp_rows)
    )


def to_wsl_path(path):
    m = re.match(r"^([A-Za-z]):[\\/](.*)$", path)
    return f"/mnt/{m.group(1).lower()}/{m.group(2).replace(chr(92), '/')}" if m else path.replace("\\", "/")


def profile_argv(exe, scenario):
    """One case with the timing, the judge and the trace off: what a profile should see is the library's work."""
    return [exe, "lab", scenario, "--alloc", "plain", "--time", "0", "--judge", "0", "--trace", "0"]


def profile_with_wpr(host, build, scenario, out, name, opts):
    wpr, xperf = find_tool("wpr"), find_tool("xperf")
    if not wpr or not xperf:
        raise LabError(WPT_MISSING)
    etl = os.path.join(out, f"profile-{name}.etl")
    rc, text, err = host.run([wpr, "-status"], 60)
    if rc != 0 or "not recording" not in (text + err).lower():
        raise LabError(
            "wpr -status does not say it is idle: another recording may be running on this machine, and the lab "
            f"does not stop anyone's recording ({(text + err).strip()[:200]})"
        )
    rc, text, err = host.run([wpr, "-start", "CPU", "-filemode"], 120)
    if rc != 0:
        raise LabError(f"wpr -start failed (it needs an elevated prompt): {(text + err).strip()}", EXIT_FINDING)
    try:
        run_esim(host, build, profile_argv(build.esim, scenario), name, opts["case_timeout"])
    finally:
        host.run([wpr, "-stop", etl], 600)
    env = dict(os.environ, _NT_SYMBOL_PATH=build.bin)
    export = os.path.join(out, f"profile-{name}.txt")
    rc, text, err = host.run([xperf, "-i", etl, "-symbols", "-a", "profile", "-detail", "-o", export], 1800, env)
    if rc != 0:
        raise LabError(f"xperf could not export {etl}: {(text + err).strip()} (the trace is kept)", EXIT_FINDING)
    return etl, export, "wpr"


def wsl_prefix():
    """The command that runs a program in WSL, in the distribution KPNP_WSL_DISTRO names (the default distribution is
    never used: it may not be the one the build tools are installed in). Empty on Linux."""
    if os.name != "nt":
        return []
    distro = os.environ.get("KPNP_WSL_DISTRO")
    if not distro:
        raise LabError("KPNP_WSL_DISTRO is not set: name the WSL distribution that holds perf (wsl -l -q lists them)")
    return ["wsl", "-d", distro, "-e"]


def find_perf(host):
    rc, out, _ = host.run(
        [*wsl_prefix(), "sh", "-c", "command -v perf || ls /usr/lib/linux-tools/*/perf 2>/dev/null | tail -1"], 60
    )
    path = out.strip().splitlines()[-1] if rc == 0 and out.strip() else ""
    return path or None


def profile_with_perf(host, build, scenario, out, name, opts):
    """Records in the distribution's own /tmp (a record cannot write into a Windows drive), reports there, and copies
    the data file to OUT; the report text is written to OUT from what the report prints."""
    perf = find_perf(host)
    if not perf:
        raise LabError("WSL has no perf: install linux-tools for the WSL kernel (it is not a Windows tool)")
    prefix = wsl_prefix()
    work = f"/tmp/kpnp-lab-{os.getpid()}"
    scratch = f"{work}/profile-{name}.perf"
    exe = to_wsl_path(build.esim) if os.name == "nt" else build.esim
    scen = to_wsl_path(scenario) if os.name == "nt" else scenario
    data = os.path.join(out, f"profile-{name}.perf")
    report = os.path.join(out, f"profile-{name}.txt")
    host.run([*prefix, "mkdir", "-p", work], 60)
    try:
        run = [*prefix, perf, "record", "-g", "-F", "4999", "-o", scratch, "--", *profile_argv(exe, scen)]
        run_esim(host, build, run, name, opts["case_timeout"])
        rc, text, err = host.run(
            [
                *prefix,
                perf,
                "report",
                "-i",
                scratch,
                "--no-children",
                "--sort",
                "symbol,srcfile",
                "--stdio",
                "-g",
                "none",
            ],
            1800,
        )
        if rc != 0:
            raise LabError(f"perf report failed: {err.strip()}", EXIT_FINDING)
        rc, _, err = host.run([*prefix, "cp", scratch, to_wsl_path(data) if os.name == "nt" else data], 600)
        if rc != 0:
            raise LabError(f"the profile's data file could not be copied out of WSL: {err.strip()}", EXIT_FINDING)
    finally:
        host.run([*prefix, "rm", "-rf", work], 60)
    with open(report, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    return data, report, "perf"


def do_profile(args, host=None):
    host = host or Host()
    build = find_build(args.preset)
    if not os.path.isfile(build.esim):
        raise LabError(f"{build.esim} is not built")
    out = os.path.abspath(args.out)
    os.makedirs(out, exist_ok=True)
    case = make_case(args.scene, args.clients, args.link, limits=args.limits)
    scenario = write_scenario(case, args.scenes, out)
    opts = {"case_timeout": CASE_TIMEOUT_S}
    wsl = args.preset.endswith("wsl-clang") or "Linux" in os.path.basename(build.folder)
    collector = profile_with_perf if wsl else profile_with_wpr
    data, report, used = collector(host, build, scenario, out, case["name"], opts)
    with open(report, encoding="utf-8", errors="replace") as f:
        text = f.read()
    head = f"# Profile of {case['name']} on {build.preset} ({used})"
    raw = f"Raw: {os.path.basename(data)}, {os.path.basename(report)}"
    path = os.path.join(out, f"profile-{case['name']}.md")
    if used == "perf":
        rows = parse_perf_report(text)
        summary = summarise_profile(rows, load_components()) if rows else "No samples could be read from the report.\n"
        note = (
            "WSL profile: where the installed perf is older than the WSL kernel, kernel-side symbols and some events "
            "may be missing; user-space sampling of the library is what it gives. Never a timed table."
        )
        body = f"{head}\n\n{note}\n\n{raw}\n\n{summary}"
    else:
        body = f"{head}\n\n{raw}\n\n{WPR_UNVERIFIED}\n"
        write_unverified_summary(os.path.join(out, f"profile-{case['name']}.unverified.md"), head, text)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(body)
    print(f"profile by {used}: {path}")
    return 0


WPR_UNVERIFIED = (
    "Windows profile, sampled with the Windows Performance Toolkit. The .etl trace and the raw export are kept. No "
    "summary is given here: the reader of the export has never been checked against a real export (no test holds "
    "one), so its figures are not results. A trial reading is in the .unverified.md file beside this one."
)


def write_unverified_summary(path, head, text):
    """The trial reading of a Windows export, under a heading that says it is unverified."""
    rows = parse_samples_csv(text)
    body = summarise_profile(rows, load_components(), functions=function_files()) if rows else "No rows were read.\n"
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(
            f"{head}: UNVERIFIED trial reading of the export\n\nNot a result: see the profile's own file.\n\n{body}"
        )


# ---------------------------------------------------------------------------------------------------------------
# The machine lock


def hold_machine_lock(timeout, announce=print):
    """The lock of tools/check.py's machine queue, or None when it cannot be got in time (LabError)."""
    import check
    import check_lock

    path = os.path.join(check.state_dir(), check.LOCK_NAME)
    try:
        lock, waited = check_lock.acquire(path, check_lock.holder_info(ROOT), timeout, announce=announce)
    except check_lock.LockTimeout as err:
        raise LabError(str(err)) from err
    if waited > 1:
        announce(f"waited {waited:.0f} s for the machine")
    return lock


# ---------------------------------------------------------------------------------------------------------------
# Commands


def session_options(args):
    return {
        "cpu": args.cpu,
        "sibling": args.sibling,
        "repeats": args.repeat if args.suite not in ("link", "soak", "wire", "cliff") else 0,
        "scenes": args.scenes,
        "load_ms": args.load_ms,
        "load_wait": args.load_wait,
        "case_timeout": CASE_TIMEOUT_S,
        "requiet": args.requiet,
        "session_id": f"{int(time.time()):x}-{os.getpid():x}",
    }


def command_run(args, host=None):
    builds = [find_build(args.preset) if args.build_dir is None else Build(args.build_dir, preset=args.preset)]
    return run_command(args, builds, host)


def distinct_names(builds):
    """Builds of one name (two folders of one commit, or one folder twice) get numbered names, so that each has its
    own results and folder."""
    if builds[0].name == builds[1].name:
        for k, b in enumerate(builds, 1):
            b.name = f"{b.name}-{k}"
    return builds


def command_ab(args, host=None):
    host = host or Host()
    builds = distinct_names([find_build(args.build_a), find_build(args.build_b)])
    if args.benches:
        for b in builds:
            b.check()
        return run_benches(args, builds, host)
    args.suite = args.suite or "quick"
    return run_command(args, builds, host, check_quiet=True)


def refuse_loaded_machine(args, build, host):
    """ab judges two builds against each other in one session: it does not start on a machine that is not quiet."""
    opts = session_options(args)
    load, quiet = wait_quiet(host, build, opts, print)
    if not quiet:
        raise LabError(
            f"the machine is not quiet (pinned {load['pinned_pct']} %, sibling {load['sibling_pct']} %, machine "
            f"{load['machine_pct']} %) after {args.load_wait} s: ab does not start; stop what runs and try again"
        )


def aa_note(results, builds, out):
    """For two builds of one commit and one preset: the A/A differences of the timed figures, written as floor.json,
    with the largest said. Nothing for builds of two commits (an ordinary A/B); the refusal, said, for builds of one
    commit that differ in preset, compiler, build type, flags or pointer width: their difference is not noise."""
    a, b = (results[x.name] for x in builds)
    ra, rb = a.get("run", {}), b.get("run", {})
    if ra.get("commit") != rb.get("commit") or ra.get("dirty") or rb.get("dirty") or ra.get("commit") == "unknown":
        return None
    differ = [k for k in ("preset", "compiler", "build_type", "c_flags", "pointer_bits") if ra.get(k) != rb.get(k)]
    if differ:
        return f"not an A/A pair: the builds differ in {', '.join(differ)}; no floor written"
    skipped = []
    floor = floor_of_pair(a, b, skipped)
    data = floor_file(floor, floor_ident(a), skipped)
    write_json(os.path.join(out, "floor.json"), data)
    left = (
        f"; {len(skipped)} case(s) left out for a machine that was not quiet: {', '.join(skipped)}" if skipped else ""
    )
    return (
        f"A/A pair (one commit, {len(floor)} timed figures): the largest difference is "
        f"{data['largest_ppm'] / 10000:.1f} % ({data['largest']}); "
        f"{os.path.join(out, 'floor.json')} holds each figure's, for --floor{left}"
    )


def run_command(args, builds, host, check_quiet=False):
    for b in builds:
        b.check()
    opts = session_options(args)
    cases = suite_cases(args.suite)
    out = os.path.abspath(args.out)
    os.makedirs(out, exist_ok=True)
    lock = None if args.no_lock else hold_machine_lock(args.lock_timeout)
    try:
        if check_quiet:
            refuse_loaded_machine(args, builds[0], host)
        results = run_session(builds, cases, opts, out, host)
    finally:
        if lock:
            lock.release()
    for name, res in results.items():
        print(f"{name}: {len(res['cases'])} case(s) in {os.path.join(out, name if len(builds) > 1 else '')}")
    if len(builds) == 2:
        a, b = (results[x.name] for x in builds)
        floor = aa_floor(args.floor) if getattr(args, "floor", None) else None
        text = render_compare(*compare_results(a, b, floor), show_all=False)
        note = aa_note(results, builds, out)
        text = text if note is None else f"{text}\n{note}"
        with open(os.path.join(out, "compare.txt"), "w", encoding="utf-8", newline="\n") as f:
            f.write(text + "\n")
        print(text)
    return 0


def bench_exe(build):
    exe = os.path.join(build.bin, "snap_clock" + (EXE if build.windows else ""))
    if not os.path.isfile(exe):
        raise LabError(f"{exe} is not built: build the lab's tools first (the kpnp_lab_tools target)")
    return exe


def bench_run(host, build, opts, path, log=print):
    """One run of snap_clock on BUILD, pinned, its file at PATH, after the wait for a quiet machine: the file read
    and whether the machine was quiet."""
    exe = bench_exe(build)
    _, quiet = wait_quiet(host, build, opts, log)
    rc, out, err = host.run([exe, "--pin", str(opts["cpu"]), "--json", path], opts["case_timeout"])
    if rc != 0:
        raise LabError(f"snap_clock on {build.name} exited {rc}: {(out + err).strip()[-300:]}", EXIT_FINDING)
    return load_json(path), quiet


def bench_figures(data):
    """{(case, phase): median ns per tick} of a snap_clock file; a case is named by its direct_max."""
    out = {}
    for case in data.get("cases", []):
        name = f"{case.get('scene')} x{case.get('clients')} direct_max {dig(case, 'scene_stats', 'direct_max')}"
        for phase, obj in (dig(case, "cpu", "server") or {}).items():
            out[(name, phase)] = dig(obj, "per_tick_ns", "median")
    return out


def bench_table(figures):
    """Rows (case, phase, A median, B median, change %, spread A, spread B) from {build index: [figures per pair]}."""
    rows = []
    for key in sorted(figures[0][0]):
        med, spread = [], []
        for side in (0, 1):
            if any(key not in pair for pair in figures[side]):
                raise LabError(f"snap_clock: {key[0]} {key[1]} is missing from a run: the builds ran other cases")
            values = [pair[key] for pair in figures[side]]
            med.append(median_int(values))
            spread.append(max(values) - min(values))
        change = None if not med[0] else round(100 * (med[1] - med[0]) / med[0], 1)
        rows.append([key[0], key[1], med[0], med[1], change, spread[0], spread[1]])
    return rows


def run_benches(args, builds, host):
    """snap_clock (the tick store and the encoder) of two builds alternated, BENCH_PAIRS pairs, the order within a
    pair alternating: the median over the pairs of each phase's median, and the spread of the pairs."""
    opts = session_options(args)
    out = os.path.abspath(args.out)
    os.makedirs(out, exist_ok=True)
    lock = None if args.no_lock else hold_machine_lock(args.lock_timeout)
    figures = ([], [])
    loaded = 0
    try:
        for b in builds:
            bench_exe(b)
        refuse_loaded_machine(args, builds[0], host)
        for pair in range(BENCH_PAIRS):
            for side in (0, 1) if pair % 2 == 0 else (1, 0):
                path = os.path.join(out, f"snap_clock-{builds[side].name}-{pair + 1}.json")
                data, quiet = bench_run(host, builds[side], opts, path)
                figures[side].append(bench_figures(data))
                loaded += 0 if quiet else 1
    finally:
        if lock:
            lock.release()
    head = [
        "case",
        "phase",
        f"{builds[0].name} median ns",
        f"{builds[1].name} median ns",
        "change %",
        "spread A ns",
        "spread B ns",
    ]
    text = f"# snap_clock, {BENCH_PAIRS} pairs (medians over the pairs, spread = largest less least)\n\n"
    text += md_table(head, bench_table(figures))
    if loaded:
        text += f"\nnote: {loaded} of {2 * BENCH_PAIRS} runs started on a machine that was not quiet\n"
    with open(os.path.join(out, "benches.md"), "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    print(text)
    return 0


def command_table(args):
    text = make_tables(load_json(args.file))
    if args.out:
        with open(args.out, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
    else:
        print(text)
    return 0


def command_compare(args):
    if args.floor and len(args.floor) not in (1, 2):
        raise LabError("--floor takes an A/A floor file, or the two files of an A/A pair")
    a, b = load_json(args.a), load_json(args.b)
    hashes, changes, notes = compare_results(a, b, aa_floor(args.floor), args.cross_host)
    print(render_compare(hashes, changes, notes, args.all))
    return EXIT_FINDING if args.fail_on_change and (hashes or any(c.fails for c in changes)) else 0


def command_join(args):
    engine = load_json(args.engine)
    lab = load_json(args.lab) if args.lab else None
    joined = join_results(engine, lab, args.cross_host)
    print(render_join(joined))
    return EXIT_FINDING if joined["refused"] else 0


def command_same(args):
    files = [load_json(p) for p in args.files]
    problems = []
    first = by_key(files[0])
    for path, data in zip(args.files[1:], files[1:], strict=True):
        other = by_key(data)
        for key in sorted(first.keys() & other.keys(), key=str):
            fa, fb = (counted_figures(first[key], False), counted_figures(other[key], False))
            for c in counted_changes(key, fa, fb):
                if c.changed:
                    before = "absent" if c.absent == "before" else c.before
                    after = "absent" if c.absent == "after" else c.after
                    problems.append(f"{path}: {key_text(key)} {c.name}: {before} against {after}")
            if first[key].get("hash") != other[key].get("hash"):
                problems.append(f"{path}: {key_text(key)} hash differs")
        problems += [f"{path}: no case {key_text(k)} to match" for k in sorted(first.keys() ^ other.keys(), key=str)]
    print("\n".join(problems) if problems else f"{len(files)} files: the counted figures and hashes are equal")
    return EXIT_FINDING if problems else 0


def command_validate(args):
    problems = validate_results(load_json(args.file), args.merged)
    if problems:
        print("\n".join(f"{args.file}: {p}" for p in problems))
        return EXIT_FINDING
    print(f"{args.file}: ok")
    return 0


def command_fill(args):
    case = make_case(args.scene, args.clients, args.link, limits=args.limits)
    write_scenario(case, args.scenes, os.path.dirname(os.path.abspath(args.out)), args.out, args.seconds)
    print(
        f"{args.out}: {args.scene} at {args.clients} clients, link {args.link}, {args.limits} limits, "
        f"source {case['scene_source']}"
    )
    return 0


def command_smoke(args, host=None):
    """One filled scene, untimed, through kpnp-esim lab; then its file validated (the ctest lab.esim_smoke)."""
    host = host or Host()
    out = os.path.abspath(args.out)
    os.makedirs(out, exist_ok=True)
    case = make_case(args.scene, args.clients, args.link)
    scenario = write_scenario(case, args.scenes, out, os.path.join(out, case["name"] + ".txt"), args.seconds)
    path = os.path.join(out, case["name"] + ".json")
    build = Build(os.path.dirname(os.path.dirname(os.path.abspath(args.esim))))
    build.esim = os.path.abspath(args.esim)
    argv = esim_argv(build, scenario, path, untimed_flags())
    run_esim(host, build, argv, case["name"], CASE_TIMEOUT_S)
    data = load_json(path)
    problems = validate_results(data)
    if args.expect_units:
        problems += units_problems(data["cases"][0])
    if problems:
        print("\n".join(f"{path}: {p}" for p in problems))
        return EXIT_FINDING
    print(f"{path}: ok ({case['name']}, source {case['scene_source']})")
    return 0


def units_problems(case):
    """What a case of a scene that sends units lacks: units and LEGACY messages in its steady window."""
    figures = (
        ("scene_stats.units_per_snapshot", dig(case, "scene_stats", "units_per_snapshot")),
        ("bytes.s2c.steady.messages_per_snapshot.LEGACY", dig(case, "bytes", "s2c", "steady", "messages_per_snapshot")),
    )
    problems = []
    for where, value in figures:
        if where.endswith("LEGACY"):
            value = (value or {}).get("LEGACY")
        if not isinstance(value, dict) or not value.get("sum"):
            problems.append(f"{where}: none in the steady window")
    return problems


def make_parser():
    p = argparse.ArgumentParser(prog="kpnp_lab.py", description=__doc__.split("\n\n")[0])
    sub = p.add_subparsers(dest="command", required=True)

    def common(sp):
        sp.add_argument("--out", required=True, help="the folder the results, tables and raw files go to")
        sp.add_argument("--repeat", type=int, default=DEFAULT_REPEATS, help="timed repeats (default %(default)s)")
        sp.add_argument("--cpu", type=int, default=DEFAULT_CPU, help="the processor to pin to (default %(default)s)")
        sp.add_argument("--sibling", type=int, help="the other logical processor of its core (default: cpu xor 1)")
        sp.add_argument("--scenes", default=SCENES_DIR, help="the folder of scene templates")
        sp.add_argument("--load-ms", type=int, default=LOAD_MS, help="the period of one load reading")
        sp.add_argument("--load-wait", type=int, default=LOAD_WAIT_S, help="seconds to wait for a quiet machine")
        sp.add_argument(
            "--requiet",
            type=int,
            default=QUIET_REPEATS,
            help="times a timed repeat that ran beside too much load is run again (default %(default)s)",
        )
        sp.add_argument("--no-lock", action="store_true", help="do not take the machine lock of tools/check.py")
        sp.add_argument("--lock-timeout", type=int, default=3600, help="seconds to wait for the machine lock")

    run = sub.add_parser("run", help="run a suite on one build")
    run.add_argument("--suite", required=True, choices=SUITES)
    run.add_argument("--preset", required=True, help="the preset whose build folder is used")
    run.add_argument("--build-dir", help="a build folder other than build/<preset>-<host>")
    common(run)
    run.set_defaults(func=command_run)
    ab = sub.add_parser("ab", help="alternate two builds, case by case in one session, and compare them")
    ab.add_argument("build_a")
    ab.add_argument("build_b")
    ab.add_argument("--suite", choices=SUITES, default="quick")
    ab.add_argument("--benches", action="store_true", help="the micro bench snap_clock instead of a suite")
    ab.add_argument("--floor", nargs="*", metavar="FILE", help="an A/A floor file (floor.json of an earlier ab A A')")
    common(ab)
    ab.set_defaults(func=command_ab)
    t = sub.add_parser("table", help="the tables of a results file")
    t.add_argument("file")
    t.add_argument("--out")
    t.set_defaults(func=command_table)
    c = sub.add_parser("compare", help="before and after, with the noise a change must clear")
    c.add_argument("a")
    c.add_argument("b")
    c.add_argument(
        "--floor", nargs="*", metavar="FILE", help="the two files of an A/A pair: their difference is a floor"
    )
    c.add_argument("--cross-host", action="store_true", help="compare files from different machines")
    c.add_argument("--all", action="store_true", help="list the figures that differ within the noise too")
    c.add_argument("--fail-on-change", action="store_true")
    c.set_defaults(func=command_compare)
    j = sub.add_parser("join", help="the engine's KPNP over its protocol 32, case by case")
    j.add_argument("engine")
    j.add_argument("--lab", help="a library results file whose nearest cases are listed beside the ratios")
    j.add_argument("--cross-host", action="store_true")
    j.set_defaults(func=command_join)
    s = sub.add_parser("same", help="the counted figures and hashes of several files are equal")
    s.add_argument("files", nargs="+")
    s.set_defaults(func=command_same)
    v = sub.add_parser("validate", help="check a results file against the schema")
    v.add_argument("file")
    v.add_argument("--merged", action="store_true", help="a runner's file: the members it adds are required")
    v.set_defaults(func=command_validate)
    pr = sub.add_parser("profile", help="one case under the first collector that exists")
    pr.add_argument("--scene", required=True)
    pr.add_argument("--clients", type=int, required=True)
    pr.add_argument("--preset", required=True)
    pr.add_argument("--link", default="clean")
    pr.add_argument("--limits", choices=sorted(LIMITS), default="lab", help="the clients' stated limits")
    pr.add_argument("--out", required=True)
    pr.add_argument("--scenes", default=SCENES_DIR)
    pr.set_defaults(func=lambda a: do_profile(a))
    f = sub.add_parser("fill", help="write one filled scene template")
    f.add_argument("--scene", required=True)
    f.add_argument("--clients", type=int, required=True)
    f.add_argument("--link", default="clean")
    f.add_argument("--limits", choices=sorted(LIMITS), default="lab", help="the clients' stated limits")
    f.add_argument("--seconds", type=int, help="the scenario's length (default: the template's)")
    f.add_argument("--out", required=True, help="the scenario file to write")
    f.add_argument("--scenes", default=SCENES_DIR)
    f.set_defaults(func=command_fill)
    sm = sub.add_parser("smoke", help="one filled scene through kpnp-esim lab, untimed, and its file validated")
    sm.add_argument("--esim", required=True, help="the kpnp-esim program")
    sm.add_argument("--out", required=True)
    sm.add_argument("--scene", default="normal")
    sm.add_argument("--clients", type=int, default=8)
    sm.add_argument("--link", default="clean")
    sm.add_argument("--seconds", type=int, default=10)
    sm.add_argument("--scenes", default=SCENES_DIR)
    sm.add_argument("--expect-units", action="store_true", help="the case must show units and LEGACY messages")
    sm.set_defaults(func=lambda a: command_smoke(a))
    return p


def main(argv=None):
    args = make_parser().parse_args(argv)
    try:
        return args.func(args)
    except LabError as err:
        print(f"kpnp_lab: {err}", file=sys.stderr)
        return err.code


if __name__ == "__main__":
    sys.exit(main())
