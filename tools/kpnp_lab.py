# SPDX-License-Identifier: GPL-2.0-or-later
"""The runner of libkpnp's performance lab: runs scenes under `kpnp-esim lab`, merges the repeats, writes the results
and their tables, compares two results, alternates two builds, joins an engine's results and takes profiles.

    kpnp_lab.py run --suite quick|baseline|aa|wire|link|soak --preset P --out DIR [--repeat N] [--cpu N] [--sibling N]
    kpnp_lab.py ab BUILD_A BUILD_B --suite S --out DIR [--repeat N] [--cpu N] [--sibling N]
    kpnp_lab.py table FILE [--out FILE]
    kpnp_lab.py compare A B [--floor A1 A2] [--cross-host] [--all]
    kpnp_lab.py join ENGINE [--lab FILE] [--cross-host]
    kpnp_lab.py same FILE FILE...            counted figures equal in every file (the same work on every preset)
    kpnp_lab.py validate FILE [--merged]
    kpnp_lab.py profile --scene S --clients N --preset P [--link L] [--out DIR]
    kpnp_lab.py fill --scene S --clients N [--link L] [--seconds T] --out FILE
    kpnp_lab.py smoke --esim EXE --out DIR [--scene S] [--clients N] [--seconds T]

The files are described in tests/perf/lab/results-schema.md and the way of working in tests/perf/lab/README.md. A
build is a build folder (or the name of a preset, whose folder is build/<preset>-<host>); its `bin` folder holds
`kpnp-esim` and `lab_load`.

A case runs once with the trace and the judge on and the timing off (the hash, the verdict and the counted figures),
then, when the suite times it, once to warm up and N times with the timing on, the trace and the judge off, pinned to
one processor. The counted figures of every repeat must equal the first's, and the memory figures too; a case that
breaks either rule fails the run. The per-tick side files of the timed repeats give each tick's median across the
repeats, so that a tick an interruption spoiled in one repeat is voted out. The runner waits for a quiet machine
before each case and takes the machine lock of tools/check.py for the whole run, so that no check builds beside it.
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
SERVER_PHASES = ("s.tick", "s.due", "s.snap", "s.event_out", "s.level", "s.poll", "s.recv", "s.events")
CLIENT_PHASES = ("c.recv", "c.read", "c.cmd", "c.poll", "c.events")
TOTAL = "total"  # the runner's own phase: the sum of a side's phases tick by tick
# the micro benches' phases, by bench (results-schema.md): a bench's case names its scene after the bench
BENCH_PHASES = {
    "snap_clock": {"server": ("tickstore", "encode"), "client": ()},
    "client_clock": {"server": (), "client": ("decode", "read")},
}
SUMMARY_KEYS = ("n", "sum", "min", "median", "p90", "p99", "max")
# equal on every repeat; equal on every preset, but memory (which differs between pointer widths)
COUNTED = ("bytes", "datagrams", "level", "memory", "latency", "link", "refused", "steady_from_us", "steady_us")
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


def totals(series):
    """The per-tick (or per-frame) sums of every phase of one side; the s.tick phase of the server is the call to
    kpnp_server_tick and is one of the summands."""
    if not series:
        return []
    return [sum(vals) for vals in zip(*series.values(), strict=True)]


def _repeat_sums(ticks):
    s = sorted(sum(t[4]) for t in ticks.server)
    c = sorted(sum(f[1]) for peer in sorted(ticks.frames) for f in ticks.frames[peer])
    return s, c


def repeat_total_median(ticks):
    """One repeat's median of the per-tick sums of the server's phases and of the per-frame sums of the clients'."""
    s, c = _repeat_sums(ticks)
    return (median_int(s) if s else 0), (median_int(c) if c else 0)


def repeat_total_p99(ticks):
    """One repeat's p99 (nearest rank) of the same sums."""
    s, c = _repeat_sums(ticks)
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
    out["interrupted_ticks"] = median_int([c["cpu"].get("interrupted_ticks", 0) for c in timed_cases])
    out["noise_worst_ns"] = max(c["cpu"].get("noise_worst_ns", 0) for c in timed_cases)
    return out


def merge_before_steady(rep, what):
    """before_steady of the repeats: the calls (equal in every repeat) and the median of the summed time."""
    calls = {r["before_steady"].get("calls") for r in rep}
    if len(calls) != 1:
        raise LabError(f"{what}: the calls before the steady window differ between repeats")
    return {"calls": calls.pop(), "sum_ns": median_int([r["before_steady"].get("sum_ns", 0) for r in rep])}


def total_phase(side, series, ticks_list):
    """The runner's `total` phase of a side: the per-tick sum (per-frame for the clients) of the cross-repeat
    medians, with the medians, p99s and spread of the repeats' own sums."""
    which = 0 if side == "server" else 1
    per_repeat = [repeat_total_median(t)[which] for t in ticks_list]
    key = "per_tick_ns" if side == "server" else "per_frame_ns"
    return {
        key: summarise(totals(series)),
        "repeat_medians": per_repeat,
        "spread": max(per_repeat) - min(per_repeat),
        "repeat_p99s": [repeat_total_p99(t)[which] for t in ticks_list],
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
    "loss20": "link: delay 20ms loss 200",
    "burst": "link: delay 20ms loss 10 bad_loss 500 to_bad 20 to_good 200",
    "jitter": "link: delay 50ms jitter 30ms reorder 50 reorder_delay 40ms",
    "narrow": "link: delay 20ms rate 4000 queue 8192",
    "d40": "link: delay 40ms",
    "d47": "link: delay 47ms",
    "d95": "link: delay 95ms",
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


def make_case(scene, clients, link="clean", timed=True, trace=True, capture=0, source="provisional"):
    return {
        "scene": scene,
        "clients": clients,
        "link": link,
        "timed": timed,
        "trace": trace,
        "capture": capture,
        "scene_source": source,
        "name": f"{scene}-{clients}-{link}",
    }


def suite_cases(suite):
    """The cases of a suite, in the order they run."""
    if suite in ("quick", "aa"):
        return [make_case("normal", 8), make_case("normal", 64), make_case("fight", 16), make_case("level", 8)]
    if suite == "baseline":
        return [make_case(s, n) for s, counts in TIMED_SCENES.items() for n in counts]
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
    raise LabError(f"unknown suite {suite}: quick, baseline, aa, wire, link or soak")


SUITES = ("quick", "baseline", "aa", "wire", "link", "soak")
PLACEHOLDER = re.compile(r"\{(clients|connect|link)\}")


def fill_template(text, clients, link_name):
    """A scene template with {clients}, {connect} and {link} replaced outside its comment lines (a comment may name
    them); LabError when another placeholder is left."""
    if link_name not in LINKS:
        raise LabError(f"unknown link {link_name}: {', '.join(sorted(LINKS))}")
    connect = "\n".join(f"at {10 * i}ms connect c{i}" for i in range(clients))
    values = {"clients": str(clients), "connect": connect, "link": LINKS[link_name]}
    lines = []
    for line in text.splitlines(keepends=True):
        if not line.lstrip().startswith("#"):
            line = PLACEHOLDER.sub(lambda m: values[m.group(1)], line)
            left = re.findall(r"\{[A-Za-z_]+\}", line)
            if left:
                raise LabError(f"the template has a placeholder the runner does not fill: {left[0]}")
        lines.append(line)
    return "".join(lines)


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
    path = os.path.join(scenes_dir, case["scene"] + ".txt")
    if not os.path.isfile(path):
        raise LabError(f"no scene template {path} (this tree has none for the scene {case['scene']})")
    with open(path, encoding="utf-8") as f:
        text = f.read()
    case["scene_source"] = template_source(text, path)
    filled = fill_template(text, case["clients"], case["link"])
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
    """A build from a folder or a preset name."""
    if os.path.isdir(spec):
        return Build(spec)
    hosts = [{"nt": "Windows"}.get(os.name, platform.system()), "Linux"]
    for host in hosts:
        folder = os.path.join(root, "build", f"{spec}-{host}")
        if os.path.isdir(folder):
            return Build(folder, preset=spec)
    raise LabError(f"no build folder {spec} or {os.path.join(root, 'build', spec + '-' + hosts[0])}")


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


def timed_repeat(sess, build, runs, label):
    """One timed repeat ("warmup" or "repeat<n>"), with lab_load running beside it; the repeat's files are kept
    under raw. lab_load runs for the length of the last timed repeat (the untimed one's before the first), so the
    repeat seldom waits for it; its machine figure includes the case's own processor."""
    raw = sess.raw(build, runs)
    path, ticks = os.path.join(raw, f"{label}.json"), os.path.join(raw, f"{label}.ticks")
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
        return
    run, case = read_case_file(path, runs.name)
    with open(ticks, encoding="utf-8") as f:
        runs.ticks.append(parse_ticks(f.read(), ticks))
    runs.tick_names.append(os.path.basename(ticks))
    runs.timed.append(case)
    runs.timed_runs.append(run)
    if rc == 0:
        with contextlib.suppress(ValueError):
            c, s, m = (int(x) for x in out.split())
            during = runs.load
            for key, value in (("during_pinned_pct", c), ("during_sibling_pct", s), ("during_machine_pct", m)):
                during[key] = max(during.get(key, 0), value)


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
            timed_repeat(sess, b, per[b.name], "warmup" if index < 0 else f"repeat{index + 1}")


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
            ["median us", "p99 us", "median us per client", "interrupted ticks", "spread us", "clock cost us"],
            _row_server,
        ),
        ("Client processor time per frame", ["median us", "p99 us"], _row_client),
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
    calls = sum(p.get("calls", 0) for name, p in phases.items() if name != TOTAL and isinstance(p, dict))
    if overhead is None or not ticks:
        return None
    return calls * overhead // ticks


def _row_server(c, run=None):
    med = server_tick(c, "median")
    if med is None:
        return None
    n = max(1, c.get("clients", 1))
    total = dig(c, "cpu", "server", TOTAL) or {}
    return [
        us(med),
        us(server_tick(c, "p99")),
        us(med // n),
        dig(c, "cpu", "interrupted_ticks"),
        us(total.get("spread")),
        us(clock_cost_ns(c, run)),
    ]


def _row_client(c, run=None):
    med = client_frame(c, "median")
    return None if med is None else [us(med), us(client_frame(c, "p99"))]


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


def aa_floor(floor_files):
    """{(case key, figure): relative difference} between the two files of an A/A pair, or None when no pair is given.
    The two files must come from two sessions (hours apart), or they say nothing about the noise between sessions."""
    if not floor_files:
        return None
    data = [load_json(floor_files[0]), load_json(floor_files[1])]
    sessions = [dig(d, "run", "session_id") for d in data]
    if sessions[0] is not None and sessions[0] == sessions[1]:
        raise LabError(f"--floor: both files come from session {sessions[0]}: an A/A pair is two sessions")
    first, second = by_key(data[0]), by_key(data[1])
    out = {}
    for key in first.keys() & second.keys():
        fa, fb = timed_figures(first[key]), timed_figures(second[key])
        for name in fa.keys() & fb.keys():
            if fa[name].value:
                out[(key, name)] = abs(fb[name].value - fa[name].value) / fa[name].value
    return out


class Change:
    """One figure before and after. ABSENT names the side that lacks it ("before" or "after", read as 0); a
    PROVISIONAL timed change was judged without an A/A floor between two sessions."""

    def __init__(self, key, name, before, after, limit, kind, absent=None, provisional=False):
        self.key, self.name, self.before, self.after, self.limit, self.kind = key, name, before, after, limit, kind
        self.absent = absent
        self.provisional = provisional
        self.delta = after - before
        self.rel = (self.delta / before) if before else (math.inf if after else 0.0)

    def line(self):
        pct = "new" if math.isinf(self.rel) else f"{self.rel * 100:+.1f} %"
        verdict = "CHANGED" if self.changed else "within noise"
        limit = "" if self.kind == "counted" else f" (threshold {self.limit * 100:.1f} %)"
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
        if self.delta == 0:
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
    floor = floor or {}
    ca, cb = by_key(a), by_key(b)
    notes, hashes, changes = [], [], []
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
            changes.append(Change(key, name, ta[name].value, tb[name].value, limit, "timed", None, provisional))
    for key in sorted(ca.keys() ^ cb.keys(), key=str):
        notes.append(f"{key_text(key)}: only in {'the first' if key in ca else 'the second'} file")
    return hashes, changes, notes


def render_compare(hashes, changes, notes, show_all):
    lines = []
    for key, before, after in hashes:
        lines.append(f"HASH CHANGED  {key_text(key)}: {before} -> {after}")
    changed = [c for c in changes if c.changed]
    lines += [c.line() for c in changed]
    if show_all:
        lines += [c.line() for c in changes if not c.changed and c.delta != 0]
    lines += [f"note: {n}" for n in notes]
    lines.append(
        f"{len(changed)} figure(s) changed, {sum(1 for c in changes if not c.changed and c.delta)} within noise, "
        f"{sum(1 for c in changes if c.delta == 0)} equal; {len(hashes)} hash change(s)"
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


def _cpu_problems(case, where, problems):
    bench = BENCH_PHASES.get(case.get("scene"))
    for side, sim in (("server", SERVER_PHASES), ("client", CLIENT_PHASES)):
        known = bench[side] if bench is not None else sim
        for phase, obj in ((case.get("cpu") or {}).get(side) or {}).items():
            if phase not in known and phase != TOTAL:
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
        problems += [f"run.{k}: missing" for k in RUN_KEYS if k not in run]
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


def find_perf(host):
    rc, out, _ = host.run(
        ["wsl", "-e", "sh", "-c", "command -v perf || ls /usr/lib/linux-tools/*/perf 2>/dev/null | tail -1"], 60
    )
    path = out.strip().splitlines()[-1] if rc == 0 and out.strip() else ""
    return path or None


def profile_with_perf(host, build, scenario, out, name, opts):
    perf = find_perf(host)
    if not perf:
        raise LabError("WSL has no perf: install linux-tools for the WSL kernel (it is not a Windows tool)")
    data = to_wsl_path(os.path.join(out, f"profile-{name}.perf"))
    exe = to_wsl_path(build.esim) if os.name == "nt" else build.esim
    scen = to_wsl_path(scenario) if os.name == "nt" else scenario
    prefix = ["wsl", "-e"] if os.name == "nt" else []
    run = [*prefix, perf, "record", "-g", "-F", "4999", "-o", data, "--", *profile_argv(exe, scen)]
    run_esim(host, build, run, name, opts["case_timeout"])
    report = os.path.join(out, f"profile-{name}.txt")
    rc, text, err = host.run(
        [*prefix, perf, "report", "-i", data, "--no-children", "--sort", "symbol,srcfile", "--stdio", "-g", "none"],
        1800,
    )
    if rc != 0:
        raise LabError(f"perf report failed: {err.strip()}", EXIT_FINDING)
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
    case = make_case(args.scene, args.clients, args.link)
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
        "repeats": args.repeat if args.suite not in ("link", "soak", "wire") else 0,
        "scenes": args.scenes,
        "load_ms": args.load_ms,
        "load_wait": args.load_wait,
        "case_timeout": CASE_TIMEOUT_S,
        "session_id": f"{int(time.time()):x}-{os.getpid():x}",
    }


def command_run(args, host=None):
    builds = [find_build(args.preset) if args.build_dir is None else Build(args.build_dir, preset=args.preset)]
    return run_command(args, builds, host)


def command_ab(args, host=None):
    builds = [find_build(args.build_a), find_build(args.build_b)]
    if builds[0].name == builds[1].name:
        raise LabError("ab needs two different builds")
    args.suite = args.suite or "quick"
    return run_command(args, builds, host)


def run_command(args, builds, host):
    for b in builds:
        b.check()
    opts = session_options(args)
    cases = suite_cases(args.suite)
    out = os.path.abspath(args.out)
    os.makedirs(out, exist_ok=True)
    lock = None if args.no_lock else hold_machine_lock(args.lock_timeout)
    try:
        results = run_session(builds, cases, opts, out, host)
    finally:
        if lock:
            lock.release()
    for name, res in results.items():
        print(f"{name}: {len(res['cases'])} case(s) in {os.path.join(out, name if len(builds) > 1 else '')}")
    if len(builds) == 2:
        a, b = (results[x.name] for x in builds)
        text = render_compare(*compare_results(a, b), show_all=False)
        with open(os.path.join(out, "compare.txt"), "w", encoding="utf-8", newline="\n") as f:
            f.write(text + "\n")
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
    if args.floor and len(args.floor) != 2:
        raise LabError("--floor takes the two files of an A/A pair")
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
            fa, fb = counted_figures(first[key], False), counted_figures(other[key], False)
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
    case = make_case(args.scene, args.clients, args.link)
    write_scenario(case, args.scenes, os.path.dirname(os.path.abspath(args.out)), args.out, args.seconds)
    print(f"{args.out}: {args.scene} at {args.clients} clients, link {args.link}, source {case['scene_source']}")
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
    problems = validate_results(load_json(path))
    if problems:
        print("\n".join(f"{path}: {p}" for p in problems))
        return EXIT_FINDING
    print(f"{path}: ok ({case['name']}, source {case['scene_source']})")
    return 0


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
    pr.add_argument("--out", required=True)
    pr.add_argument("--scenes", default=SCENES_DIR)
    pr.set_defaults(func=lambda a: do_profile(a))
    f = sub.add_parser("fill", help="write one filled scene template")
    f.add_argument("--scene", required=True)
    f.add_argument("--clients", type=int, required=True)
    f.add_argument("--link", default="clean")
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
