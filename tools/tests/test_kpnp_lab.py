# SPDX-License-Identifier: GPL-2.0-or-later
"""tools.lab_runner: tools/kpnp_lab.py, the runner of the performance lab, on fixture files and a host that writes the
files `kpnp-esim lab` would write. Nothing is built or run: the cross-repeat median with an interrupted tick voted out,
the determinism rules, the noise threshold of `compare`, the pairing of `ab`, the refusals of `join`, the tables, the
validator, the scene templates and the profile summaries.
"""

import contextlib
import copy
import io
import json
import os
import platform
import re
import shutil
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
sys.path.insert(0, TOOLS)
import kpnp_lab as kl  # noqa: E402  (the module under test)

FIXTURES = os.path.join(HERE, "fixtures", "lab")
TICK_HEAD = " ".join(["kpnp-lab-ticks/1", *kl.SERVER_PHASES, *kl.CLIENT_PHASES])
# a perf preset of the host the tests run on, and the folder build/<preset>-<host> find_build looks for first
HOST_PRESET = "perf-msvc-x86" if os.name == "nt" else "perf-wsl-clang"
HOST_FOLDER = HOST_PRESET + "-" + {"nt": "Windows"}.get(os.name, platform.system())


def fixture(name):
    with open(os.path.join(FIXTURES, name), encoding="utf-8") as f:
        return f.read()


def ticks_text(snap_by_tick, interrupted=(), frames=2):
    """A side file: three server phases of interest, the rest fixed (s.due_list, the last, with no calls)."""
    lines = [TICK_HEAD]
    for n, snap in enumerate(snap_by_tick):
        flag = 1 if n in interrupted else 0
        lines.append(f"T {n} 1000 900 {flag} 10 1 {snap} 0 0 3 2 1 0")
        lines += [f"F {p} {n} 5 {20 + p} 3 1 1" for p in range(frames)]
    return "\n".join(lines) + "\n"


def summary(*values):
    return kl.summarise(list(values))


def timed_phase(median, calls=10, spread=0):
    return {
        "per_tick_ns": summary(median),
        "calls": calls,
        "repeat_medians": [median],
        "spread": spread,
    }


def make_case(clients=8, scene="normal", s2c=500, peak=4096, snap_ns=300, bits=64, hash_="ab" * 32, **extra):
    case = {
        "scene": scene,
        "clients": clients,
        "protocol": "kpnp",
        "seconds": 60,
        "tick_usec": 50000,
        "snap_usec": 100000,
        "fps": 60,
        "hash": hash_,
        "scene_stats": {
            "visible_per_snapshot": summary(40, 42, 44),
            "changes_per_frame": summary(4, 5, 5),
            "events_per_snapshot": summary(0, 1, 1),
        },
        "bytes": {"s2c": {"steady": {"total": s2c * 58, "per_second": {**summary(s2c), "worst_client": 1}}}},
        "datagrams": {"s2c": {"steady": {"total": 600, "per_second": summary(10), "by_cause": {"snap": 600}}}},
        "level": {"time_us": summary(1000), "to_based_us": summary(2000)},
        "memory": {"server": {"peak": peak, "end": peak - 8, "allocs_steady": 0}},
        "latency": {"delivery_delay_us": summary(0)},
        "judge": {"on": True, "breaches": 0},
    }
    if hash_ is None:
        del case["hash"]
    case.update(extra)
    return case


def timed_copy(untimed, tick_snap=300):
    """What a timed repeat writes: the counted members of the untimed one plus the cpu member; no hash, no judge."""
    case = copy.deepcopy(untimed)
    case.pop("hash", None)
    case.pop("judge", None)
    case["cpu"] = {
        "server": {"s.tick": timed_phase(10), "s.due": timed_phase(1), "s.snap": timed_phase(tick_snap)},
        "client": {"c.recv": {"per_frame_ns": summary(5), "calls": 4}},
        "interrupted_ticks": 0,
        "noise_worst_ns": tick_snap + 5,
    }
    return case


def run_members(timed=False):
    run = {"side": "lib", "pointer_bits": 64, "clock_resolution_ns": 100, "clock_overhead_ns": 30}
    if timed:
        run.update({"pinned_cpu": 2, "priority": "high"})
    return run


MACHINE = {"cpu": "test cpu", "cores": 8, "threads": 16, "ram_mb": 32768, "os": "test os"}


def results_of(cases, bits=64, machine=None, side="lib"):
    return {
        "schema": kl.SCHEMA,
        "run": {"side": side, "pointer_bits": bits, "machine": machine or MACHINE},
        "cases": cases,
    }


def merged_case(clients=8, median=1000, spread=0, **kw):
    """A case as the runner writes it: the cpu member has the total phase and repeat medians."""
    case = make_case(clients=clients, **kw)
    case["link_name"] = "clean"
    phase = timed_phase(median, spread=spread)
    phase["repeat_medians"] = [median - spread, median, median + spread] if spread else [median]
    phase["spread"] = spread * 2
    case["cpu"] = {"server": {"total": phase}, "client": {}}
    return case


class FakeHost(kl.Host):
    """Runs nothing: `kpnp-esim lab` writes its files from the arguments, the other programs answer fixed text."""

    def __init__(self, interrupt_repeat=None, bytes_for=None, load_script=None, beside_script=None):
        self.calls = []
        self.beside_script = list(beside_script or [])
        self.bench_runs = []
        self.timed_runs = {}
        self.interrupt_repeat = interrupt_repeat
        self.bytes_for = bytes_for or {}
        self.load_script = list(load_script or [])
        self.now = 0.0

    def clock(self):
        return self.now

    def sleep(self, seconds):
        self.now += seconds

    def run(self, argv, timeout, env=None):
        name = os.path.basename(argv[0])
        self.calls.append(argv)
        if name.startswith("kpnp-esim"):
            self.esim(argv)
            return 0, "", ""
        if name.startswith("snap_clock"):
            self.bench(argv)
            return 0, "", ""
        if name.startswith("lab_load"):
            self.now += int(argv[3]) / 1000
            return 0, self.load_script.pop(0) if self.load_script else "0 0 1\n", ""
        if argv[0] == "git":
            return 0, "abc123def456\n" if "rev-parse" in argv else "", ""
        if len(argv) > 1 and argv[1].endswith("kpnp_lab_wire.py"):
            with open(argv[argv.index("--json") + 1], "w", encoding="utf-8") as f:
                f.write('{"schema": "kpnp-lab-wire/1"}')
            return 0, "", ""
        return 1, "", ""

    def start(self, argv):
        self.calls.append(argv)
        return _Done(self.beside_script.pop(0) if self.beside_script else "0 0 2\n")

    def bench(self, argv):
        """snap_clock: the tick store's median is 1000 ns on A and 800 ns on B, the encoder's 5000 and 5000, nudged
        by the run's number so that the spread is not zero."""
        build = os.path.basename(os.path.dirname(os.path.dirname(argv[0])))
        n = len(self.bench_runs)
        self.bench_runs.append(build)
        base = {"A": (1000, 5000), "B": (800, 5000)}.get(build, (1000, 5000))
        case = make_case(scene="snap_clock", clients=64)
        case["scene_stats"] = {"direct_max": 400, "present": 600}
        case["cpu"] = {
            "server": {
                "tickstore": {"per_tick_ns": summary(base[0] + n), "calls": 1, "repeat_medians": [base[0]]},
                "encode": {"per_tick_ns": summary(base[1] + n), "calls": 1, "repeat_medians": [base[1]]},
            },
            "client": {},
        }
        self.write(argv[argv.index("--json") + 1], run_members(True), case)

    def esim(self, argv):
        opt = {argv[i]: argv[i + 1] for i in range(3, len(argv) - 1, 2)}
        scenario = os.path.basename(argv[2])
        timed = opt["--time"] == "1"
        build = os.path.basename(os.path.dirname(os.path.dirname(argv[0])))
        clients = int(re.search(r"-(\d+)-", scenario).group(1))
        untimed = make_case(clients=clients, scene="normal", s2c=self.bytes_for.get(build, 500))
        if not timed:
            self.write(opt["--json"], run_members(), untimed)
            return
        key = (build, scenario)
        index = self.timed_runs.get(key, 0)
        self.timed_runs[key] = index + 1
        case = timed_copy(untimed)
        case["cpu"]["interrupted_ticks"] = 1 if index == self.interrupt_repeat else 0
        self.write(opt["--json"], run_members(True), case)
        snaps = [100 + index, 200 + index, 300 + index]
        spoiled = index == self.interrupt_repeat
        if spoiled:
            snaps[1] = 9000
        with open(opt["--ticks"], "w", encoding="utf-8") as f:
            f.write(ticks_text(snaps, interrupted=(1,) if spoiled else ()))

    @staticmethod
    def write(path, run, case):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8") as f:
            json.dump({"schema": kl.SCHEMA, "run": run, "cases": [case]}, f)


class _Done:
    def __init__(self, out="0 0 2\n"):
        self.out = out

    def wait(self, timeout):
        return 0, self.out


class Temp(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="kpnp-lab-test-", dir=os.environ.get("KPNP_TEST_TMP") or None)
        self.addCleanup(shutil.rmtree, self.tmp, True)

    def path(self, *parts):
        return os.path.join(self.tmp, *parts)

    def build(self, name):
        folder = self.path("builds", name)
        os.makedirs(os.path.join(folder, "bin"))
        build = kl.Build(folder, preset=name)
        for tool in (build.esim, build.load):
            with open(tool, "w", encoding="utf-8") as f:
                f.write("")
        return build

    def scenes(self):
        folder = self.path("scenes")
        os.makedirs(folder)
        for scene in ("normal", "fight", "level"):
            shutil.copy(os.path.join(FIXTURES, "scene.txt"), os.path.join(folder, scene + ".txt"))
        return folder

    def opts(self, repeats=3, **extra):
        return {
            "cpu": 2,
            "repeats": repeats,
            "scenes": self.scenes(),
            "load_ms": 5000,
            "load_wait": 60,
            "case_timeout": 60,
            "session_id": "test",
            **extra,
        }


class Ticks(unittest.TestCase):
    def test_a_side_file_is_read_and_checked_against_its_phases(self):
        t = kl.parse_ticks(fixture("ticks_a.txt"))
        self.assertEqual(len(t.server), 3)
        self.assertEqual(sorted(t.frames), [0, 1])
        self.assertEqual(t.server[1][4][2], 200)

    def test_records_that_do_not_fit_are_refused(self):
        head = fixture("ticks_a.txt").splitlines()[0]
        for bad in ("T 0 1 2 0 1 2 3", "T 0 1 2 5 1 1 1 0 0 3 2 1", "F 0 0 1 2", "T 0 1 2 0 1 1 x 0 0 3 2 1", "Q 1 2"):
            with self.assertRaises(kl.LabError, msg=bad):
                kl.parse_ticks(head + "\n" + bad + "\n")
        with self.assertRaises(kl.LabError):
            kl.parse_ticks("not a ticks file\n")

    def test_the_median_across_repeats_is_taken_tick_by_tick(self):
        repeats = [kl.parse_ticks(fixture(n)) for n in ("ticks_a.txt", "ticks_b.txt", "ticks_c.txt")]
        server, client = kl.cross_repeat(repeats, ["a", "b", "c"])
        # tick 0: 100, 110, 105 -> 105; tick 2: 300, 310, 305 -> 305
        self.assertEqual(server["s.snap"][0], 105)
        self.assertEqual(server["s.snap"][2], 305)
        self.assertEqual(len(client["c.read"]), 6)  # three frames of each of two clients

    def test_an_interrupted_tick_is_voted_out(self):
        repeats = [kl.parse_ticks(fixture(n)) for n in ("ticks_a.txt", "ticks_b.txt", "ticks_c.txt")]
        server, _ = kl.cross_repeat(repeats, ["a", "b", "c"])
        # tick 1: 200, 210 and the interrupted 9000: the clean ones decide (the lower middle of two)
        self.assertEqual(server["s.snap"][1], 200)
        # without the flag the median would have been 210 only by luck of order: the flag must matter when two spoil
        flagged = kl.parse_ticks(fixture("ticks_c.txt"))
        again = kl.parse_ticks(fixture("ticks_c.txt"))
        also_clean = kl.parse_ticks(fixture("ticks_a.txt"))
        server, _ = kl.cross_repeat([flagged, again, also_clean], ["c", "c2", "a"])
        self.assertEqual(server["s.snap"][1], 200)

    def test_when_every_repeat_was_interrupted_all_count(self):
        one = kl.parse_ticks(fixture("ticks_c.txt"))
        two = kl.parse_ticks(fixture("ticks_c.txt"))
        server, _ = kl.cross_repeat([one, two], ["x", "y"])
        self.assertEqual(server["s.snap"][1], 9000)

    def test_a_repeat_with_other_ticks_is_refused(self):
        a = kl.parse_ticks(fixture("ticks_a.txt"))
        short = kl.parse_ticks(ticks_text([1, 2]))
        with self.assertRaises(kl.LabError):
            kl.cross_repeat([a, short], ["a", "short"])
        fewer_frames = kl.parse_ticks(ticks_text([1, 2, 3], frames=1))
        with self.assertRaises(kl.LabError):
            kl.cross_repeat([a, fewer_frames], ["a", "f"])

    def test_the_total_phase_sums_the_medians_tick_by_tick(self):
        repeats = [kl.parse_ticks(fixture(n)) for n in ("ticks_a.txt", "ticks_b.txt")]
        server, _ = kl.cross_repeat(repeats, ["a", "b"])
        total = kl.total_phase("server", server, repeats)
        self.assertEqual(total["per_tick_ns"]["n"], 3)
        self.assertEqual(len(total["repeat_medians"]), 2)
        self.assertEqual(total["spread"], max(total["repeat_medians"]) - min(total["repeat_medians"]))


class Numbers(unittest.TestCase):
    def test_nearest_rank_summary_as_the_c_side_gives_it(self):
        s = kl.summarise(list(range(1, 101)))
        self.assertEqual(
            (s["n"], s["sum"], s["min"], s["median"], s["p90"], s["p99"], s["max"]), (100, 5050, 1, 50, 90, 99, 100)
        )
        self.assertEqual(kl.summarise([]), dict.fromkeys(kl.SUMMARY_KEYS, 0))
        self.assertEqual(kl.summarise([7])["p99"], 7)

    def test_results_hold_integers_only(self):
        tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, tmp, True)
        path = os.path.join(tmp, "f.json")
        with open(path, "w", encoding="utf-8") as f:
            f.write('{"a": 1.5}')
        with self.assertRaises(kl.LabError):
            kl.load_json(path)


class Scenes(unittest.TestCase):
    def test_placeholders_are_filled(self):
        text = kl.fill_template(fixture("scene.txt"), 3, "loss5")
        self.assertIn("server: conns 3", text)
        self.assertIn("link: delay 20ms loss 50", text)
        self.assertEqual(re.findall(r"^at (\d+)ms connect c(\d+)$", text, re.M), [("0", "0"), ("10", "1"), ("20", "2")])
        self.assertNotIn("{", text)

    def test_comment_lines_are_left_as_they_are(self):
        template = "# fills {clients} and {connect}\nserver: conns {clients}\n{connect}\n"
        want = "# fills {clients} and {connect}\nserver: conns 2\nat 0ms connect c0\nat 10ms connect c1\n"
        self.assertEqual(kl.fill_template(template, 2, "clean"), want)

    def test_an_unknown_placeholder_or_link_is_refused(self):
        with self.assertRaises(kl.LabError):
            kl.fill_template("{clients}\n{speed}\n", 1, "clean")
        with self.assertRaises(kl.LabError):
            kl.fill_template("{link}\n", 1, "no-such-link")

    def test_the_engine_limits_fill_the_clients_line(self):
        template = "clients c {clients}: host 1 fps 60 {limits}\n{connect}\n"
        lab = kl.fill_template(template, 1, "clean")
        engine = kl.fill_template(template, 1, "clean", "engine")
        self.assertIn("fps 60 mtu 1200 max_parts 4\n", lab)
        self.assertIn("fps 60 rate 25000 mtu 1200 max_parts 32\n", engine)
        with self.assertRaises(kl.LabError):
            kl.fill_template("clients c {clients}: host 1\n", 1, "clean", "engine")  # no {limits} to fill
        with self.assertRaises(kl.LabError):
            kl.fill_template(template, 1, "clean", "no-such-limits")

    def test_the_crowd_and_cliff_suites(self):
        crowd = kl.suite_cases("crowd")
        self.assertEqual(
            [(c["scene"], c["clients"]) for c in crowd],
            [
                ("crowd", 8),
                ("crowd", 16),
                ("fight", 8),
                ("fight", 16),
                ("normal", 8),
                ("idle", 1),
                ("crowd-engine", 8),
                ("crowd-engine", 16),
                ("fight-engine", 16),
            ],
        )
        self.assertTrue(all(c["timed"] for c in crowd))
        self.assertEqual([c["limits"] for c in crowd], ["lab"] * 6 + ["engine"] * 3)
        self.assertEqual({c["template"] for c in crowd[6:]}, {"crowd", "fight"})
        cliff = kl.suite_cases("cliff")
        self.assertEqual(
            [(c["scene"], c["clients"], c["link"]) for c in cliff],
            [
                ("crowd-level-engine", 30, "loss1"),
                ("crowd-level-engine", 30, "loss5"),
                ("crowd-level-engine", 30, "loss10"),
            ],
        )
        self.assertTrue(all(not c["timed"] for c in cliff))
        self.assertIn("loss 100", kl.LINKS["loss10"])

    def test_the_scene_templates_of_the_tree_fill_at_both_limits(self):
        for scene in ("crowd", "crowd-level", "fight"):
            with open(os.path.join(kl.SCENES_DIR, scene + ".txt"), encoding="utf-8") as f:
                text = f.read()
            self.assertEqual(kl.template_source(text, scene), "provisional")
            for limits in ("lab", "engine"):
                filled = kl.fill_template(text, 4, "clean", limits)
                self.assertNotIn("{", re.sub(r"(?m)^#.*$", "", filled))
                self.assertIn(kl.LIMITS[limits], filled)

    def test_every_scene_template_fills_lines_the_simulator_reads(self):
        # kpnp-esim reads a line of at most 511 bytes and 48 words (esim_scenario.c), its comment left out
        for name in sorted(os.listdir(kl.SCENES_DIR)):
            if not name.endswith(".txt"):
                continue
            with open(os.path.join(kl.SCENES_DIR, name), encoding="utf-8") as f:
                text = f.read()
            limits = "twin" if name.startswith("twin") else "lab"
            for clients in (1, 16, 32, 64):
                for line in kl.fill_template(text, clients, "clean", limits).splitlines():
                    body = line.split("#", 1)[0]
                    self.assertLessEqual(len(line.encode("utf-8")), 511, f"{name} at {clients}: {line[:40]}")
                    self.assertLessEqual(len(body.split()), 48, f"{name} at {clients}: {line[:40]}")

    def test_the_suites(self):
        quick = [(c["scene"], c["clients"]) for c in kl.suite_cases("quick")]
        self.assertEqual(quick, [("normal", 8), ("normal", 64), ("fight", 16), ("level", 8)])
        self.assertEqual(kl.suite_cases("aa"), kl.suite_cases("quick"))
        baseline = kl.suite_cases("baseline")
        self.assertTrue(all(c["timed"] for c in baseline))
        self.assertIn(("stress", 64), [(c["scene"], c["clients"]) for c in baseline])
        self.assertNotIn(("fight", 1), [(c["scene"], c["clients"]) for c in baseline])
        wire = kl.suite_cases("wire")
        self.assertTrue(all(not c["timed"] and 1 <= c["capture"] <= 2 for c in wire))
        self.assertEqual({c["clients"] for c in wire}, {1, 8, 64})
        self.assertTrue(all(not c["timed"] for c in kl.suite_cases("link")))
        soak = kl.suite_cases("soak")
        self.assertEqual((soak[0]["scene"], soak[0]["clients"], soak[0]["trace"]), ("soak", 16, False))
        with self.assertRaises(kl.LabError):
            kl.suite_cases("nope")


class Merge(Temp):
    def test_a_run_is_merged_with_the_cross_repeat_median(self):
        build = self.build("p1")
        host = FakeHost(interrupt_repeat=1, load_script=["1 0 2\n"])
        out = self.path("out")
        case = kl.make_case("normal", 8)
        res = kl.run_session([build], [case], self.opts(), out, host, log=lambda _: None)[build.name]
        merged = res["cases"][0]
        self.assertEqual(
            (merged["scene"], merged["link_name"], merged["scene_source"]), ("normal", "clean", "provisional")
        )
        self.assertEqual(merged["hash"], "ab" * 32)
        self.assertEqual(merged["load"]["pinned_pct"], 1)
        self.assertEqual(merged["load"]["during_machine_pct"], 2)
        snap = merged["cpu"]["server"]["s.snap"]
        self.assertEqual(snap["per_tick_ns"]["n"], 3)
        # tick 1 of the first timed repeat (the warm-up is repeat 0) was interrupted: 9000 is voted out
        self.assertEqual(snap["per_tick_ns"]["max"], 302)  # tick 2: 301, 302, 303
        self.assertEqual(len(snap["repeat_medians"]), 3)
        self.assertIn("total", merged["cpu"]["server"])
        self.assertEqual(merged["cpu"]["interrupted_ticks"], 0)
        run = res["run"]
        self.assertEqual((run["side"], run["pointer_bits"], run["pinned_cpu"], run["sibling_cpu"]), ("lib", 64, 2, 3))
        self.assertEqual(
            (run["repeats"], run["warmup"], run["priority"], run["commit"]), (3, 1, "high", "abc123def456")
        )
        self.assertEqual(list(run), [k for k in kl.RUN_KEYS if k in run])
        self.assertEqual(kl.validate_results(res, merged=True), [])
        with open(os.path.join(out, "results.json"), encoding="utf-8") as f:
            self.assertEqual(json.load(f)["schema"], kl.SCHEMA)
        self.assertTrue(os.path.isfile(os.path.join(out, "table.md")))

    def test_the_command_lines_of_the_repeats(self):
        build = self.build("p1")
        host = FakeHost()
        kl.run_session(
            [build], [kl.make_case("normal", 8)], self.opts(repeats=2), self.path("out"), host, log=lambda _: None
        )
        runs = [c for c in host.calls if os.path.basename(c[0]).startswith("kpnp-esim")]
        self.assertEqual(len(runs), 1 + 1 + 2)  # untimed, warm-up, two timed
        untimed, *timed = runs
        self.assertEqual(untimed[untimed.index("--time") + 1], "0")
        self.assertEqual(untimed[untimed.index("--judge") + 1], "1")
        self.assertEqual(untimed[untimed.index("--trace") + 1], "1")
        for argv in timed:
            self.assertEqual(argv[argv.index("--time") + 1], "1")
            self.assertEqual(argv[argv.index("--judge") + 1], "0")
            self.assertEqual(argv[argv.index("--trace") + 1], "0")
            self.assertEqual(argv[argv.index("--pin") + 1], "2")
            self.assertIn("--ticks", argv)
        self.assertNotIn("--pin", untimed)

    def test_counted_figures_that_differ_between_repeats_fail_the_case(self):
        build = self.build("p1")
        host = FakeHost()
        original = host.esim

        def esim(argv):
            original(argv)
            if "--ticks" in argv and "repeat2" in argv[argv.index("--json") + 1]:
                path = argv[argv.index("--json") + 1]
                with open(path, encoding="utf-8") as f:
                    data = json.load(f)
                data["cases"][0]["bytes"]["s2c"]["steady"]["total"] += 1
                with open(path, "w", encoding="utf-8") as f:
                    json.dump(data, f)

        host.esim = esim
        with self.assertRaises(kl.LabError) as ctx:
            kl.run_session(
                [build], [kl.make_case("normal", 8)], self.opts(), self.path("out"), host, log=lambda _: None
            )
        self.assertIn("bytes", str(ctx.exception))
        self.assertIn("differs between repeats", str(ctx.exception))
        self.assertEqual(ctx.exception.code, kl.EXIT_FINDING)

    def test_memory_that_differs_between_repeats_fails_the_case(self):
        untimed = make_case()
        timed = timed_copy(untimed)
        timed["memory"]["server"]["peak"] += 8
        runs = kl.CaseRuns("x")
        runs.untimed, runs.untimed_run = untimed, run_members()
        runs.timed, runs.timed_runs = [timed], [run_members(True)]
        with self.assertRaises(kl.LabError) as ctx:
            kl.merge_case(runs, kl.make_case("normal", 8), 1)
        self.assertIn("memory", str(ctx.exception))

    def test_a_case_that_is_not_timed_has_no_cpu_and_one_run(self):
        build = self.build("p1")
        host = FakeHost()
        case = kl.make_case("normal", 8, timed=False)
        res = kl.run_session([build], [case], self.opts(), self.path("out"), host, log=lambda _: None)[build.name]
        self.assertNotIn("cpu", res["cases"][0])
        self.assertEqual(len([c for c in host.calls if "kpnp-esim" in os.path.basename(c[0])]), 1)

    def test_a_missing_template_is_said(self):
        build = self.build("p1")
        opts = self.opts()
        with self.assertRaises(kl.LabError) as ctx:
            kl.run_session([build], [kl.make_case("idle", 8)], opts, self.path("out"), FakeHost(), log=lambda _: None)
        self.assertIn("idle", str(ctx.exception))

    def test_the_wait_for_quiet_is_recorded(self):
        build = self.build("p1")
        host = FakeHost(load_script=["50 0 5\n", "10 10 20\n", "1 1 2\n"])
        load, quiet = kl.wait_quiet(host, build, self.opts(), lambda _: None)
        self.assertTrue(quiet)
        self.assertEqual((load["pinned_pct"], load["machine_pct"]), (1, 2))
        self.assertEqual(load["waited_ms"], 10000)  # two readings of 5 s were too busy

    def test_a_machine_that_never_quiets_is_recorded_not_waited_for_ever(self):
        build = self.build("p1")
        host = FakeHost(load_script=["50 0 5\n"] * 100)
        opts = self.opts(load_wait=12)
        load, quiet = kl.wait_quiet(host, build, opts, lambda _: None)
        self.assertFalse(quiet)
        self.assertEqual(load["pinned_pct"], 50)

    def esim_timed_calls(self, host):
        return [c for c in host.calls if "kpnp-esim" in os.path.basename(c[0]) and "--ticks" in c]

    def test_a_repeat_beside_a_load_is_run_again(self):
        build = self.build("p1")
        # the warm-up, then repeat 1 beside a busy sibling, then again beside a quiet machine
        host = FakeHost(beside_script=["0 0 2\n", "0 40 30\n", "0 0 2\n"])
        res = kl.run_session(
            [build], [kl.make_case("normal", 8)], self.opts(repeats=1), self.path("out"), host, log=lambda _: None
        )
        case = res[build.name]["cases"][0]
        self.assertEqual(len(self.esim_timed_calls(host)), 3)
        timed = [i for i, c in enumerate(host.calls) if c in self.esim_timed_calls(host)]
        between = [c for c in host.calls[timed[1] : timed[2]] if "lab_load" in os.path.basename(c[0])]
        self.assertTrue(between)  # the rerun waited for a quiet machine first
        self.assertNotIn("not_quiet", case["load"])
        self.assertEqual(case["load"]["during_sibling_pct"], 0)  # the loaded run was dropped, not kept

    def test_a_case_whose_repeat_is_never_quiet_is_marked_after_the_reruns(self):
        build = self.build("p1")
        host = FakeHost(beside_script=["0 0 2\n"] + ["0 40 30\n"] * 10)
        res = kl.run_session(
            [build],
            [kl.make_case("normal", 8)],
            self.opts(repeats=1, requiet=2),
            self.path("out"),
            host,
            log=lambda _: None,
        )
        self.assertEqual(len(self.esim_timed_calls(host)), 1 + 3)  # the warm-up, the repeat and two more
        self.assertEqual(res[build.name]["cases"][0]["load"]["not_quiet"], 1)

    def test_a_cliff_case_without_a_level_start_in_its_window_fails(self):
        build = self.build("p1")
        case = kl.make_case("normal", 8, timed=False, level_change=True)
        with self.assertRaises(kl.LabError) as ctx:
            kl.run_session([build], [case], self.opts(), self.path("out"), FakeHost(), log=lambda _: None)
        self.assertIn("no level start fell inside the steady window", str(ctx.exception))
        self.assertTrue(all(c["level_change"] for c in kl.suite_cases("cliff")))
        self.assertFalse(any(c["level_change"] for c in kl.suite_cases("crowd")))

    def test_the_pinned_processor_and_the_cases_own_share_of_the_machine_are_not_a_load(self):
        self.assertTrue(kl.during_quiet((100, 0, 5), 20))  # the case itself: 100 % of its processor, 5 % of 20
        self.assertFalse(kl.during_quiet((100, 4, 5), 20))  # a busy sibling
        self.assertFalse(kl.during_quiet((100, 0, 16), 20))  # others use the machine
        self.assertFalse(kl.during_quiet(None, 20))  # a load that could not be read is not a quiet one

    def test_two_folders_of_one_build_are_two_builds(self):
        a, b = self.build("same"), kl.Build(self.path("other", "same"), preset="same")
        names = [x.name for x in kl.distinct_names([a, b])]
        self.assertEqual(names, ["same-1", "same-2"])
        self.assertEqual([x.name for x in kl.distinct_names([self.build("x"), self.build("y")])], ["x", "y"])

    def test_ab_of_one_commit_writes_the_a_a_floor_and_it_is_read_back(self):
        a = kl.Build(self.path("one", "perf-x"), preset="perf-x")
        b = kl.Build(self.path("two", "perf-x"), preset="perf-x")
        for build in (a, b):
            os.makedirs(build.bin)
            for tool in (build.esim, build.load):
                with open(tool, "w", encoding="utf-8") as f:
                    f.write("")
        host = FakeHost()
        out = self.path("out")
        kl.distinct_names([a, b])
        results = kl.run_session(
            [a, b], [kl.make_case("normal", 8)], self.opts(repeats=1), out, host, log=lambda _: None
        )
        note = kl.aa_note(results, [a, b], out)
        self.assertIn("A/A pair", note)
        floor = kl.aa_floor([os.path.join(out, "floor.json")])
        self.assertTrue(floor)
        self.assertTrue(all(isinstance(k, tuple) and v >= 0 for (k, _), v in floor.items()))
        ident = kl.load_json(os.path.join(out, "floor.json"))
        self.assertEqual((ident["of_preset"], ident["of_session_id"]), ("perf-x", "test"))
        self.assertTrue(floor.ident["machine"] == kl.floor_ident(results[a.name])["machine"])
        results[b.name]["run"]["preset"] = "perf-y"
        os.remove(os.path.join(out, "floor.json"))
        refused = kl.aa_note(results, [a, b], out)  # one commit, two presets: no floor
        self.assertIn("not an A/A pair", refused)
        self.assertIn("preset", refused)
        self.assertFalse(os.path.exists(os.path.join(out, "floor.json")))
        results[b.name]["run"]["preset"] = "perf-x"
        results[b.name]["run"]["pointer_bits"] = 32
        self.assertIn("pointer_bits", kl.aa_note(results, [a, b], out))
        results[b.name]["run"]["pointer_bits"] = results[a.name]["run"]["pointer_bits"]
        results[b.name]["run"]["commit"] = "other"
        self.assertIsNone(kl.aa_note(results, [a, b], out))  # two commits are an ordinary A/B

    def test_ab_refuses_a_machine_that_is_not_quiet(self):
        a, b = self.build("A"), self.build("B")
        args = kl.make_parser().parse_args(
            ["ab", "x", "y", "--out", self.path("out"), "--load-wait", "5", "--cpu", "2"]
        )
        host = FakeHost(load_script=["50 0 50\n"] * 20)
        with self.assertRaises(kl.LabError) as ctx:
            kl.refuse_loaded_machine(args, a, host)
        self.assertIn("not quiet", str(ctx.exception))
        kl.refuse_loaded_machine(args, b, FakeHost())  # a quiet one starts

    def test_ab_benches_alternates_five_pairs_and_gives_medians_and_spread(self):
        a, b = self.build("A"), self.build("B")
        for build in (a, b):
            with open(os.path.join(build.bin, "snap_clock" + (kl.EXE if build.windows else "")), "w") as f:
                f.write("")
        host = FakeHost()
        args = kl.make_parser().parse_args(["ab", "A", "B", "--benches", "--out", self.path("out"), "--no-lock"])
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(kl.run_benches(args, [a, b], host), 0)
        self.assertEqual(host.bench_runs, ["A", "B", "B", "A", "A", "B", "B", "A", "A", "B"])
        text = out.getvalue()
        row = next(line for line in text.splitlines() if "tickstore" in line)
        self.assertIn("| 1,004 | 805 |", row)  # the median over five runs (0 to 4 added) of each build
        self.assertIn("-19.8", row)
        self.assertIn("| 8 | 8 |", row)  # the spread over the pairs
        self.assertTrue(os.path.isfile(self.path("out", "benches.md")))
        self.assertNotIn("not quiet", text)
        # a bench that is not built is said before anything runs
        os.remove(os.path.join(b.bin, "snap_clock" + (kl.EXE if b.windows else "")))
        with self.assertRaises(kl.LabError) as ctx:
            kl.run_benches(args, [a, b], FakeHost())
        self.assertIn("not built", str(ctx.exception))

    def test_ab_alternates_the_builds_within_a_case(self):
        a, b = self.build("A"), self.build("B")
        host = FakeHost(bytes_for={"B": 450})
        out = self.path("out")
        results = kl.run_session(
            [a, b], [kl.make_case("normal", 8)], self.opts(repeats=2), out, host, log=lambda _: None
        )
        timed = [
            os.path.basename(os.path.dirname(os.path.dirname(c[0])))
            for c in host.calls
            if "kpnp-esim" in os.path.basename(c[0]) and "--ticks" in c
        ]
        self.assertEqual(timed, ["A", "B", "B", "A", "A", "B"])  # warm-up pair, then two pairs, the order alternating
        self.assertEqual(results["A"]["cases"][0]["bytes"]["s2c"]["steady"]["per_second"]["median"], 500)
        self.assertEqual(results["B"]["cases"][0]["bytes"]["s2c"]["steady"]["per_second"]["median"], 450)
        for name in ("A", "B"):
            self.assertTrue(os.path.isfile(os.path.join(out, name, "results.json")))

    def test_a_template_without_its_source_is_refused(self):
        build = self.build("p1")
        opts = self.opts()
        with open(os.path.join(opts["scenes"], "normal.txt"), "w", encoding="utf-8") as f:
            f.write(fixture("scene.txt").replace("# scene_source: provisional\n", ""))
        with self.assertRaises(kl.LabError) as ctx:
            kl.run_session([build], [kl.make_case("normal", 8)], opts, self.path("out"), FakeHost(), log=lambda _: None)
        self.assertIn("scene_source", str(ctx.exception))
        self.assertEqual(kl.template_source("# scene_source: synthetic\n", "x"), "synthetic")
        with self.assertRaises(kl.LabError):
            kl.template_source("# scene_source: guessed\n", "x")

    def test_the_wire_suite_runs_the_accountant_on_each_capture(self):
        build = self.build("p1")
        host = FakeHost()
        case = kl.make_case("normal", 8, timed=False, capture=2)
        kl.run_session([build], [case], self.opts(), self.path("out"), host, log=lambda _: None)
        wire = [c for c in host.calls if len(c) > 1 and c[1].endswith("kpnp_lab_wire.py")]
        self.assertEqual(len(wire), 1)
        self.assertEqual(wire[0][wire[0].index("--source") + 1], "lib")
        capture = wire[0][2]
        self.assertTrue(capture.endswith("capture.txt"))
        self.assertTrue(os.path.isfile(capture[: -len(".txt")] + ".wire.json"))

    def test_a_suite_that_pins_nothing_records_no_processor(self):
        build = self.build("p1")
        res = kl.run_session(
            [build],
            [kl.make_case("normal", 8, timed=False)],
            self.opts(repeats=0),
            self.path("out"),
            FakeHost(),
            log=lambda _: None,
        )[build.name]
        self.assertNotIn("pinned_cpu", res["run"])
        self.assertNotIn("sibling_cpu", res["run"])

    def test_the_sibling_can_be_given(self):
        build = self.build("p1")
        host = FakeHost()
        kl.run_session(
            [build],
            [kl.make_case("normal", 8)],
            self.opts(repeats=1, sibling=10),
            self.path("out"),
            host,
            log=lambda _: None,
        )
        loads = [c for c in host.calls if os.path.basename(c[0]).startswith("lab_load")]
        self.assertTrue(loads and all(c[2] == "10" for c in loads))

    def test_a_counted_member_missing_from_a_timed_repeat_fails_the_case(self):
        untimed = make_case(refused={"count": 0, "connectionless": 2, "listed": []})
        timed = timed_copy(untimed)
        del timed["refused"]
        runs = kl.CaseRuns("x")
        runs.untimed, runs.untimed_run = untimed, run_members()
        runs.timed, runs.timed_runs = [timed], [run_members(True)]
        with self.assertRaises(kl.LabError) as ctx:
            kl.merge_case(runs, kl.make_case("normal", 8), 1)
        self.assertIn("refused", str(ctx.exception))
        self.assertIn("missing", str(ctx.exception))

    def test_clock_resolution_is_checked_on_windows_only(self):
        a, b = dict(run_members(), clock_resolution_ns=100), dict(run_members(), clock_resolution_ns=37)
        with self.assertRaises(kl.LabError):
            kl.check_runs_agree(a, [b], "x", windows=True)
        kl.check_runs_agree(a, [b], "x", windows=False)
        with self.assertRaises(kl.LabError):
            kl.check_runs_agree(a, [dict(b, pointer_bits=32)], "x", windows=False)

    def test_the_repeats_p99s_and_the_time_before_the_window_are_merged(self):
        untimed = make_case()
        timed = []
        for k in range(3):
            case = timed_copy(untimed, tick_snap=300 + k)
            case["cpu"]["server"]["s.snap"]["before_steady"] = {"calls": 7, "sum_ns": 1000 + k}
            case["cpu"]["server"]["s.snap"]["per_tick_ns"]["dropped"] = 4
            timed.append(case)
        runs = kl.CaseRuns("x")
        runs.untimed, runs.untimed_run = untimed, run_members()
        runs.timed, runs.timed_runs = timed, [run_members(True)] * 3
        runs.ticks = [kl.parse_ticks(ticks_text([100 + k, 200, 300])) for k in range(3)]
        runs.tick_names = ["a", "b", "c"]
        merged = kl.merge_case(runs, kl.make_case("normal", 8), 3)
        snap = merged["cpu"]["server"]["s.snap"]
        self.assertEqual(snap["before_steady"], {"calls": 7, "sum_ns": 1001})
        self.assertEqual(snap["repeat_p99s"], [300, 301, 302])
        self.assertEqual(snap["per_tick_ns"]["dropped"], 4)
        self.assertIn("repeat_p99s", merged["cpu"]["server"]["total"])
        timed[2]["cpu"]["server"]["s.snap"]["before_steady"]["calls"] = 8
        with self.assertRaises(kl.LabError):
            kl.merge_case(runs, kl.make_case("normal", 8), 3)

    def test_fill_and_smoke(self):
        scenes = self.scenes()
        target = self.path("filled.txt")
        args = kl.make_parser().parse_args(
            ["fill", "--scene", "normal", "--clients", "3", "--seconds", "7", "--out", target, "--scenes", scenes]
        )
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(args.func(args), 0)
        with open(target, encoding="utf-8") as f:
            text = f.read()
        self.assertIn("run until 7s", text)
        self.assertIn("connect c2", text)
        build = self.build("p1")
        args = kl.make_parser().parse_args(
            ["smoke", "--esim", build.esim, "--out", self.path("smoke"), "--scenes", scenes, "--clients", "8"]
        )
        host = FakeHost()
        with contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertEqual(kl.command_smoke(args, host), 0)
        self.assertIn("ok", out.getvalue())
        argv = host.calls[0]
        for flag, value in (("--time", "0"), ("--judge", "1"), ("--trace", "1"), ("--alloc", "plain")):
            self.assertEqual(argv[argv.index(flag) + 1], value)
        with open(argv[2], encoding="utf-8") as f:
            self.assertIn("run until 10s", f.read())

    def test_the_command_line(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out), self.assertRaises(SystemExit):
            kl.main(["--help"])
        self.assertIn("profile", out.getvalue())
        buf = io.StringIO()
        with contextlib.redirect_stderr(buf):
            self.assertEqual(kl.main(["validate", self.path("missing.json")]), kl.EXIT_FINDING)
        self.assertIn("missing.json", buf.getvalue())


class Compare(unittest.TestCase):
    def run_compare(self, a_cases, b_cases, floor=None, **kw):
        a, b = results_of(a_cases, **kw), results_of(b_cases, **kw)
        return kl.compare_results(a, b, floor)

    def changed(self, changes, name):
        return [c for c in changes if c.name.endswith(name) and c.changed]

    def test_a_case_that_was_not_quiet_gives_no_verdict_on_its_timed_figures(self):
        a, b = merged_case(median=1000), merged_case(median=1500)
        b["load"] = {"not_quiet": 1}
        hashes, changes, _ = self.run_compare([a], [b])
        self.assertEqual(self.changed(changes, "median"), [])
        text = kl.render_compare(hashes, changes, [], False)
        self.assertIn("not judged", kl.render_compare(hashes, changes, [], True) + text)
        self.assertIn("not quiet", text)
        b["load"] = {}
        self.assertTrue(self.changed(self.run_compare([a], [b])[1], "median"))

    def test_a_timed_figure_within_three_percent_is_not_a_change(self):
        _, changes, _ = self.run_compare([merged_case(median=1000)], [merged_case(median=1029)])
        self.assertEqual(self.changed(changes, "per_tick_ns.median"), [])
        self.assertTrue([c for c in changes if c.name.endswith("per_tick_ns.median") and c.delta])

    def test_beyond_three_percent_it_is(self):
        _, changes, _ = self.run_compare([merged_case(median=1000)], [merged_case(median=1040)])
        self.assertEqual(len(self.changed(changes, "per_tick_ns.median")), 1)

    def test_the_spread_of_either_side_widens_the_threshold(self):
        # repeats of 900, 1000 and 1100 (a spread of 20 %): a 10 % difference is inside the noise
        _, changes, _ = self.run_compare([merged_case(median=1000, spread=100)], [merged_case(median=1100)])
        self.assertEqual(self.changed(changes, "per_tick_ns.median"), [])
        _, changes, _ = self.run_compare([merged_case(median=1000)], [merged_case(median=1100, spread=100)])
        self.assertEqual(self.changed(changes, "per_tick_ns.median"), [])
        _, changes, _ = self.run_compare([merged_case(median=1000)], [merged_case(median=1300, spread=100)])
        self.assertEqual(len(self.changed(changes, "per_tick_ns.median")), 1)

    def test_an_a_a_floor_widens_it_too(self):
        key = ("normal", 8, "kpnp", "clean")
        name = "cpu.server.total.per_tick_ns.median"
        _, changes, _ = self.run_compare([merged_case(median=1000)], [merged_case(median=1080)], {(key, name): 0.10})
        self.assertEqual(self.changed(changes, "per_tick_ns.median"), [])
        _, changes, _ = self.run_compare([merged_case(median=1000)], [merged_case(median=1080)], {(key, name): 0.05})
        self.assertEqual(len(self.changed(changes, "per_tick_ns.median")), 1)

    def test_the_floor_comes_from_two_files(self):
        tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, tmp, True)
        paths = []
        for n, median in enumerate((1000, 1070)):
            paths.append(os.path.join(tmp, f"f{n}.json"))
            with open(paths[-1], "w", encoding="utf-8") as f:
                json.dump(results_of([merged_case(median=median)]), f)
        floor = kl.aa_floor(paths)
        self.assertAlmostEqual(floor[(("normal", 8, "kpnp", "clean"), "cpu.server.total.per_tick_ns.median")], 0.07)

    def test_a_counted_figure_changes_at_any_difference(self):
        _, changes, _ = self.run_compare([make_case(s2c=500)], [make_case(s2c=501)])
        names = {c.name for c in changes if c.changed}
        self.assertIn("bytes.s2c.steady.per_second.median", names)
        self.assertIn("bytes.s2c.steady.total", names)
        self.assertNotIn("memory.server.peak", names)

    def test_a_changed_hash_is_reported(self):
        hashes, _, _ = self.run_compare([make_case(hash_="aa" * 32)], [make_case(hash_="bb" * 32)])
        self.assertEqual(len(hashes), 1)
        text = kl.render_compare(hashes, [], [], False)
        self.assertTrue(text.startswith("HASH CHANGED"))

    def test_memory_is_compared_only_at_equal_pointer_bits(self):
        a, b = results_of([make_case(peak=4096)], bits=32), results_of([make_case(peak=8192)], bits=64)
        _, changes, notes = kl.compare_results(a, b)
        self.assertFalse([c for c in changes if c.name.startswith("memory")])
        self.assertTrue([n for n in notes if "pointer_bits" in n])
        _, changes, _ = kl.compare_results(results_of([make_case(peak=4096)]), results_of([make_case(peak=8192)]))
        self.assertTrue([c for c in changes if c.name == "memory.server.peak" and c.changed])

    def test_two_machines_are_refused_unless_told(self):
        other = dict(MACHINE, cpu="another cpu")
        a, b = results_of([make_case()]), results_of([make_case()], machine=other)
        with self.assertRaises(kl.LabError) as ctx:
            kl.compare_results(a, b)
        self.assertIn("--cross-host", str(ctx.exception))
        kl.compare_results(a, b, cross_host=True)

    def test_a_counted_figure_in_one_file_only_is_a_change(self):
        a = make_case()
        b = copy.deepcopy(a)
        b["bytes"]["s2c"]["steady"]["by_type"] = {"SNAP": {"count": 3, "bytes": 300}}
        _, changes, _ = kl.compare_results(results_of([a]), results_of([b]))
        new = [c for c in changes if c.name == "bytes.s2c.steady.by_type.SNAP.count"]
        self.assertEqual((new[0].before, new[0].after, new[0].absent, new[0].changed), (0, 3, "before", True))
        self.assertIn("absent -> 3", new[0].line())
        _, changes, _ = kl.compare_results(results_of([b]), results_of([a]))
        gone = [c for c in changes if c.name == "bytes.s2c.steady.by_type.SNAP.bytes"]
        self.assertEqual((gone[0].absent, gone[0].changed), ("after", True))

    def test_without_a_floor_two_sessions_give_provisional_timed_verdicts(self):
        a = results_of([merged_case(median=1000)])
        b = results_of([merged_case(median=1200)])
        a["run"]["session_id"], b["run"]["session_id"] = "s1", "s2"
        _, changes, notes = kl.compare_results(a, b)
        timed = self.changed(changes, "per_tick_ns.median")
        self.assertTrue(timed and timed[0].provisional and not timed[0].fails)
        self.assertTrue([n for n in notes if "no A/A floor" in n])
        floor = {(c.key, c.name): 0.0 for c in changes}
        _, changes, notes = kl.compare_results(a, b, floor=floor)
        self.assertTrue(self.changed(changes, "per_tick_ns.median")[0].fails)
        _, changes, notes = kl.compare_results(a, b, floor={})  # a figure the floor has no entry for: no floor
        self.assertTrue(self.changed(changes, "per_tick_ns.median")[0].provisional)
        b["run"]["session_id"] = "s1"
        _, changes, notes = kl.compare_results(a, b)
        self.assertFalse([n for n in notes if "no A/A floor" in n])

    def test_a_p99_is_judged_by_the_spread_of_the_repeats_p99s(self):
        a, b = merged_case(median=1000), merged_case(median=1000)
        for case, p99s in ((a, [1000, 1300, 1600]), (b, [1000, 1000, 1000])):
            case["cpu"]["server"]["total"]["repeat_p99s"] = p99s
        b["cpu"]["server"]["total"]["per_tick_ns"] = summary(1400)
        _, changes, _ = self.run_compare([a], [b], floor={})
        self.assertEqual(self.changed(changes, "per_tick_ns.p99"), [])  # 40 % against a spread of 46 %
        self.assertEqual(len(self.changed(changes, "per_tick_ns.median")), 1)

    def test_an_a_a_pair_of_one_session_is_refused(self):
        tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, tmp, True)
        paths = []
        for n in range(2):
            paths.append(os.path.join(tmp, f"f{n}.json"))
            data = results_of([merged_case()])
            data["run"]["session_id"] = "same"
            with open(paths[-1], "w", encoding="utf-8") as f:
                json.dump(data, f)
        with self.assertRaises(kl.LabError):
            kl.aa_floor(paths)
        self.assertIsNone(kl.aa_floor(None))

    def test_cases_in_one_file_only_are_noted(self):
        _, _, notes = self.run_compare([make_case(clients=8), make_case(clients=64)], [make_case(clients=8)])
        self.assertTrue([n for n in notes if "x64" in n and "first" in n])

    def test_the_command_prints_and_can_fail_on_change(self):
        tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, tmp, True)
        paths = []
        for n, s2c in enumerate((500, 600)):
            paths.append(os.path.join(tmp, f"f{n}.json"))
            with open(paths[-1], "w", encoding="utf-8") as f:
                json.dump(results_of([make_case(s2c=s2c)]), f)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(kl.main(["compare", *paths]), 0)
            self.assertEqual(kl.main(["compare", *paths, "--fail-on-change"]), kl.EXIT_FINDING)
        self.assertIn("CHANGED", out.getvalue())

    def test_same_checks_the_counted_figures_across_files(self):
        tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, tmp, True)
        paths = []
        for n, (s2c, peak) in enumerate(((500, 4096), (500, 8192), (501, 4096))):
            paths.append(os.path.join(tmp, f"f{n}.json"))
            with open(paths[-1], "w", encoding="utf-8") as f:
                json.dump(results_of([make_case(s2c=s2c, peak=peak)]), f)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(kl.main(["same", paths[0], paths[1]]), 0)  # memory may differ by pointer width
            self.assertEqual(kl.main(["same", paths[0], paths[2]]), kl.EXIT_FINDING)
        self.assertIn("per_second.median", out.getvalue())


def engine_case(
    protocol, clients=8, s2c=400, tick_usec=50000, visible=(40, 42, 44), bits=None, scene="normal", **extra
):
    case = make_case(clients=clients, scene=scene, s2c=s2c, hash_=None)
    case["protocol"] = protocol
    case["link_name"] = "clean"
    case["tick_usec"] = tick_usec
    case["scene_stats"]["visible_per_snapshot"] = summary(*visible)
    case["cpu"] = {"server": {"total": timed_phase(2000 if protocol == "kpnp" else 1000)}, "client": {}}
    if bits:
        case["pointer_bits"] = bits
    case.update(extra)
    return case


class Join(unittest.TestCase):
    def test_the_ratio_is_engine_kpnp_over_engine_protocol_32(self):
        engine = results_of([engine_case("kpnp", s2c=400), engine_case("p32", s2c=500)], side="engine")
        joined = kl.join_results(engine)
        self.assertEqual(joined["refused"], [])
        rows = {name: (a, b, r) for name, a, b, r in joined["pairs"][0]["rows"]}
        self.assertEqual(rows["bytes s>c per second (median)"], (400, 500, 0.8))
        self.assertEqual(rows["server cpu per tick ns (median)"], (2000, 1000, 2.0))

    def test_it_reads_engine_files_only(self):
        with self.assertRaises(kl.LabError):
            kl.join_results(results_of([engine_case("kpnp"), engine_case("p32")]))

    def test_a_pair_whose_scene_statistics_differ_is_refused(self):
        engine = results_of([engine_case("kpnp"), engine_case("p32", visible=(60, 62, 64))], side="engine")
        joined = kl.join_results(engine)
        self.assertEqual(joined["pairs"], [])
        self.assertIn("scene statistics", joined["refused"][0])

    def test_a_small_difference_in_the_statistics_passes(self):
        engine = results_of([engine_case("kpnp"), engine_case("p32", visible=(41, 42, 45))], side="engine")
        self.assertEqual(len(kl.join_results(engine)["pairs"]), 1)

    def test_a_pair_with_another_tick_or_frame_rate_is_refused(self):
        engine = results_of([engine_case("kpnp"), engine_case("p32", tick_usec=100000)], side="engine")
        joined = kl.join_results(engine)
        self.assertIn("tick_usec", joined["refused"][0])
        engine = results_of([engine_case("kpnp"), engine_case("p32", fps=30)], side="engine")
        self.assertIn("fps", kl.join_results(engine)["refused"][0])

    def test_a_pair_with_another_length_or_empty_statistics_is_refused(self):
        engine = results_of([engine_case("kpnp"), engine_case("p32", seconds=30)], side="engine")
        self.assertIn("seconds", kl.join_results(engine)["refused"][0])
        empty = engine_case("p32")
        empty["scene_stats"]["events_per_snapshot"] = summary()
        both_empty = engine_case("kpnp")
        both_empty["scene_stats"]["events_per_snapshot"] = summary()
        joined = kl.join_results(results_of([both_empty, empty], side="engine"))
        self.assertIn("no values", joined["refused"][0])

    def test_missing_figures_are_listed_and_a_close_timed_ratio_is_within_noise(self):
        kpnp, p32 = engine_case("kpnp"), engine_case("p32")
        p32["cpu"]["server"]["total"] = timed_phase(1950)
        kpnp["cpu"]["server"]["total"] = timed_phase(2000)
        del kpnp["level"]
        pair = kl.join_results(results_of([kpnp, p32], side="engine"))["pairs"][0]
        self.assertIn("server cpu per tick ns (median)", pair["noise"])
        self.assertTrue([m for m in pair["missing"] if "level start time" in m and "kpnp" in m])
        text = kl.render_join(kl.join_results(results_of([kpnp, p32], side="engine")))
        self.assertIn("(within noise)", text)
        self.assertIn("missing:", text)

    def test_an_engine_file_is_validated_first(self):
        broken = engine_case("kpnp")
        broken["scene_stats"]["visible_per_snapshot"] = {"n": 3, "median": 4, "p99": 5}
        with self.assertRaises(kl.LabError) as ctx:
            kl.join_results(results_of([broken, engine_case("p32")], side="engine"))
        self.assertIn("schema", str(ctx.exception))

    def test_a_case_with_no_twin_is_refused(self):
        joined = kl.join_results(results_of([engine_case("kpnp")], side="engine"))
        self.assertIn("p32", joined["refused"][0])

    def test_memory_is_not_in_a_ratio_across_pointer_widths(self):
        engine = results_of([engine_case("kpnp", bits=32), engine_case("p32", bits=64)], side="engine", bits=32)
        joined = kl.join_results(engine)
        names = [r[0] for r in joined["pairs"][0]["rows"]]
        self.assertNotIn("server memory peak", names)
        self.assertTrue([r for r in joined["pairs"][0]["refused"] if "pointer_bits" in r])
        same = results_of([engine_case("kpnp"), engine_case("p32")], side="engine")
        self.assertIn("server memory peak", [r[0] for r in kl.join_results(same)["pairs"][0]["rows"]])

    def test_library_figures_stand_beside_the_ratio_never_in_it(self):
        engine = results_of([engine_case("kpnp", clients=16), engine_case("p32", clients=16)], side="engine")
        lab = results_of([merged_case(clients=8), merged_case(clients=64)])
        pair = kl.join_results(engine, lab)["pairs"][0]
        self.assertEqual(pair["lab"]["clients"], 8)  # the nearest
        self.assertIn("bytes s>c per second (median)", pair["lab"]["figures"])
        self.assertNotIn("lab", " ".join(r[0] for r in pair["rows"]))
        text = kl.render_join(kl.join_results(engine, lab))
        self.assertIn("beside, not in a ratio", text)

    def test_library_memory_is_left_out_at_another_pointer_width(self):
        engine = results_of([engine_case("kpnp"), engine_case("p32")], side="engine", bits=32)
        lab = results_of([merged_case(clients=8)], bits=64)
        lab_side = kl.join_results(engine, lab)["pairs"][0]["lab"]
        self.assertNotIn("server memory peak", lab_side["figures"])
        self.assertIn("pointer_bits", lab_side["note"])

    def test_library_figures_from_another_machine_are_not_shown(self):
        engine = results_of([engine_case("kpnp"), engine_case("p32")], side="engine")
        lab = results_of([merged_case(clients=8)], machine=dict(MACHINE, cpu="other"))
        self.assertIn("another machine", kl.join_results(engine, lab)["pairs"][0]["lab"]["note"])
        shown = kl.join_results(engine, lab, cross_host=True)["pairs"][0]["lab"]
        self.assertIn("figures", shown)

    def test_a_ratio_with_a_zero_denominator_is_n_a(self):
        engine = results_of([engine_case("kpnp", s2c=10), engine_case("p32", s2c=0)], side="engine")
        rows = {n: r for n, _, _, r in kl.join_results(engine)["pairs"][0]["rows"]}
        self.assertIsNone(rows["bytes s>c per second (median)"])


class Tables(unittest.TestCase):
    def test_a_row_for_each_case_and_each_figure(self):
        text = kl.make_tables(results_of([merged_case(clients=8), merged_case(clients=64, s2c=900)]))
        self.assertIn("## Server to client bytes (steady window)", text)
        self.assertRegex(text, r"\| normal \| 8 \| clean \| 500 \|")
        self.assertRegex(text, r"\| normal \| 64 \| clean \| 900 \|")
        self.assertIn("## Server processor time per tick", text)
        # 1000 ns a tick at 8 clients is 1.0 us, 0.1 us a client (integer ns before the division)
        self.assertRegex(text, r"\| normal \| 8 \| clean \| 1\.0 \| 1\.0 \| 0\.1 \|")
        self.assertIn("one process, one core", text)
        self.assertIn("## Memory", text)
        self.assertIn("## Trace hashes", text)

    def test_a_table_with_no_figures_is_left_out(self):
        case = make_case()
        del case["memory"], case["latency"]
        text = kl.make_tables(results_of([case]))
        self.assertNotIn("## Memory", text)
        self.assertNotIn("## Latency", text)
        self.assertNotIn("## Link behaviour", text)

    def test_rates_per_client_and_figures_per_level_start(self):
        case = merged_case()
        case["datagrams"]["c2s"] = {
            "steady": {
                "total": 900,
                "window_us": 30_000_000,
                "clients": 3,
                "by_cause": {"input_ack": 300, "input_cmd": 600},
            },
            "level": {"total": 40, "by_cause": {}},
        }
        case["bytes"]["s2c"]["level"] = {"total": 8000}
        case["level"]["time_us"] = summary(1000, 1100, 1200, 1300)
        text = kl.make_tables(results_of([case]))
        self.assertIn("input_ack/s per client", text)
        # 300 over 30 s of client time is 10 a second a client; 8000 bytes and 40 datagrams over four level starts
        self.assertRegex(text, r"\| normal \| 8 \| clean \| [^|]+ \| [^|]+ \| [^|]+ \| 10\.0 \| 20\.0 \|")
        self.assertRegex(text, r"\| normal \| 8 \| clean \| 2,000\.0 \| 1\.1 \| 2\.0 \| 10\.0 \|")

    def test_dropped_values_are_a_finding_in_the_table(self):
        case = merged_case()
        case["latency"]["delivery_delay_us"]["dropped"] = 12
        text = kl.make_tables(results_of([case]))
        self.assertIn("## Dropped values", text)
        self.assertIn("latency.delivery_delay_us", text)

    def test_a_real_file_of_the_c_side(self):
        """esim_case.json: what kpnp-esim lab wrote for a level change at 8 clients, in the members it writes."""
        data = json.loads(fixture("esim_case.json"))
        self.assertEqual(kl.validate_results(data), [])
        case = data["cases"][0]
        self.assertIn("refused", case)
        self.assertNotIn("refused", case["datagrams"])
        text = kl.make_tables(data)
        for heading in ("Server to client bytes", "Level start", "Memory", "Latency", "Link behaviour", "Dropped"):
            self.assertIn(heading, text)
        moved = copy.deepcopy(data)
        moved["cases"][0]["datagrams"]["refused"] = moved["cases"][0].pop("refused")
        self.assertTrue(kl.validate_results(moved))

    def test_the_link_behaviour_of_a_link_scene(self):
        case = make_case(
            scene="link-loss",
            link={
                "gap_max_ms": summary(300),
                "gaps_over_250ms": summary(2),
                "recover_ms": [120, 300],
                "nobase": 3,
                "closes": 0,
            },
        )
        case["link_name"] = "loss5"
        text = kl.make_tables(results_of([case]))
        self.assertRegex(text, r"\| link-loss \| 8 \| loss5 \| 300 \| 2 \| 3 \| 0 \| 120,300 \| - \| - \|")


class NewFigures(unittest.TestCase):
    def test_the_server_total_less_the_polls_is_a_phase_of_its_own(self):
        ticks = [kl.parse_ticks(fixture(n)) for n in ("ticks_a.txt", "ticks_b.txt", "ticks_c.txt")]
        server, _ = kl.cross_repeat(ticks, ["a", "b", "c"])
        whole = kl.total_phase("server", server, ticks)
        less = kl.total_phase("server", server, ticks, skip="s.poll")
        poll = server["s.poll"]
        self.assertEqual(kl.totals(server, "s.poll"), [t - p for t, p in zip(kl.totals(server), poll, strict=True)])
        self.assertLessEqual(less["per_tick_ns"]["median"], whole["per_tick_ns"]["median"])
        self.assertEqual(len(less["repeat_medians"]), 3)

    def case(self):
        case = merged_case()
        case["cpu"]["server"]["total_less_poll"] = timed_phase(700)
        case["cpu"]["client"] = {
            "c.read": {
                "per_frame_ns": summary(0, 0, 0, 4000),
                "calls": 1,
                "per_call_ns": summary(30),
            },
            "total": {"per_frame_ns": summary(100), "repeat_medians": [100], "spread": 0},
        }
        case["work"] = {
            "tick_store": {
                k: summary(3)
                for k in (
                    "rows_packed",
                    "rows_copied",
                    "rows_compared",
                    "rows_compare_skipped",
                    "bytes_compared",
                    "rows_read",
                    "evictions",
                )
            },
            "encoder": {k: summary(4) for k in ("rows_unpacked", "records_encoded", "records_remembered", "held")},
            "snapshots": {
                "made": 100,
                "completed": 80,
                "parts": summary(2),
                "held_per_snapshot": summary(5),
                "held_snapshots": 90,
                "held_at_part_cap": 60,
                "held_below_part_cap": 30,
                "held_snapshots_after_level_start": 40,
                "held_records_after_level_start": 400,
            },
            "level_change": {"starts": 30, "time_us": summary(960000), "to_based_us": summary(1020000)},
            "client": {"reads": 10, "rows_per_read": summary(300), "class_runs_per_read": summary(12)},
        }
        case["scene_stats"]["visible_per_snapshot"] = summary(*([300] * 80))
        case["judge"] = {"on": True, "breaches": 0, "stepbacks": 7, "deep_stepbacks": 2}
        return case

    def test_the_tables_name_the_new_figures(self):
        text = kl.make_tables(results_of([self.case()]))
        self.assertIn("median us less s.poll", text)
        self.assertIn("c.read per read median us", text)
        self.assertIn("c.read per frame mean us", text)
        self.assertIn("| 0.0 | 0.0 | 1.0 |", text)  # a frame in four reads (4000 ns): the mean of a frame is 1 us
        self.assertIn("held at the part cap", text)
        loss = text[text.index("Snapshot loss") :]
        self.assertIn("| 100 | 80 | 80.0 | 100.0 | 2.0 |", loss)  # made, completed, the rate, (1-p)^parts, parts
        self.assertIn("| 7 | 2 | 90 | 40 | 5 | 400 | 30 | 960.0 | 1,020.0 |", loss)  # step-backs, held, level change
        lossy = self.case()
        lossy["link_name"] = "loss10"
        self.assertIn("| 81.0 | 2.0 |", kl.make_tables(results_of([lossy])))  # 0.9 ^ 2

    def test_the_work_is_a_counted_figure_and_the_total_less_polls_a_timed_one(self):
        case = self.case()
        self.assertIn("work.snapshots.made", kl.counted_figures(case))
        self.assertIn("cpu.server.total_less_poll.per_tick_ns.median", kl.timed_figures(case))
        self.assertEqual(kl.validate_results(results_of([case]) | {"run": {"side": "lib"}}), [])

    def test_results_from_before_the_compare_counts_still_validate(self):
        case = self.case()
        for name in ("rows_compared", "rows_compare_skipped"):
            del case["work"]["tick_store"][name]
        self.assertEqual(kl.validate_results(results_of([case]) | {"run": {"side": "lib"}}), [])
        self.assertIn("rows compared/tick", kl.make_tables(results_of([case])))
        del case["work"]["tick_store"]["rows_copied"]
        self.assertTrue(kl.validate_results(results_of([case]) | {"run": {"side": "lib"}}))

    def test_a_floor_file_has_whole_numbers_and_round_trips(self):
        a, b = results_of([merged_case(median=1000)]), results_of([merged_case(median=1100)])
        floor = kl.floor_of_pair(a, b)
        data = kl.floor_file(floor)
        self.assertEqual(data["largest_ppm"], 100000)
        self.assertEqual(kl.floor_from_file(json.loads(json.dumps(data))), floor)
        self.assertTrue(all(isinstance(f["ppm"], int) for f in data["figures"]))  # integers only

    def test_the_bench_overhead_members_are_run_members(self):
        run = {"side": "lib", "clock_overhead_ns": 57, "phase_overhead_ns": 671}
        case = {"scene": "snap_clock", "clients": 64, "protocol": "kpnp"}
        self.assertEqual(kl.validate_results({"schema": kl.SCHEMA, "run": run, "cases": [case]}), [])


class Validate(unittest.TestCase):
    def test_a_good_file_passes_and_the_runner_members_are_asked_for_when_merged(self):
        data = results_of([make_case()])
        self.assertEqual(kl.validate_results(data), [])
        self.assertTrue(kl.validate_results(data, merged=True))

    def test_problems_are_named(self):
        data = results_of([make_case()])
        data["cases"][0]["bytes"]["up"] = {}
        data["cases"][0]["bytes"]["s2c"]["soon"] = {}
        data["cases"][0]["datagrams"]["s2c"]["steady"]["by_cause"]["input_ack"] = 1
        data["cases"][0]["cpu"] = {"server": {"s.nothing": timed_phase(1)}}
        data["cases"][0]["scene_stats"]["changes_per_frame"]["median"] = 99
        data["run"]["extra"] = 1
        text = "\n".join(kl.validate_results(data))
        for expected in (
            "direction up",
            "window soon",
            "cause input_ack",
            "phase s.nothing",
            "not in order",
            "run.extra",
        ):
            self.assertIn(expected, text)

    def test_the_members_the_contract_fixes(self):
        data = results_of([make_case(scene_source="guessed", refused={"count": 1})])
        data["cases"][0]["judge"]["on"] = 1
        data["cases"][0]["latency"]["delivery_delay_us"]["stride"] = -1
        text = "\n".join(kl.validate_results(data))
        for expected in ("scene_source", "judge.on", "refused", "whole number"):
            self.assertIn(expected, text)
        good = results_of(
            [make_case(scene_source="synthetic", refused={"count": 0, "connectionless": 1, "listed": []})]
        )
        good["cases"][0]["latency"]["delivery_delay_us"].update(dropped=3, stride=2)
        self.assertEqual(kl.validate_results(good), [])

    def test_the_micro_benches_phases_are_known_by_bench(self):
        def bench(scene, side, phases):
            stats = {"visible": 200, "parts": 4, "records": 400, "held": 0, "bytes": 4000}
            cpu = {side: {p: timed_phase(1000) for p in phases}, "interrupted_ticks": 0}
            return {"scene": scene, "protocol": "kpnp", "clients": 1, "scene_stats": stats, "cpu": cpu}

        good = results_of([bench("snap_clock", "server", ("tickstore", "encode"))])
        good["cases"].append(bench("client_clock", "client", ("decode", "read")))
        self.assertEqual(kl.validate_results(good), [])
        crossed = results_of([bench("normal", "server", ("tickstore",)), bench("snap_clock", "client", ("read",))])
        text = " ".join(kl.validate_results(crossed))
        self.assertIn("phase tickstore", text)
        self.assertIn("phase read", text)

    def test_the_schema_name_and_the_cases_are_checked(self):
        self.assertTrue(kl.validate_results({"schema": "other"}))
        self.assertTrue(kl.validate_results({"schema": kl.SCHEMA, "run": {"side": "lib"}, "cases": []}))


class Profiles(Temp):
    def test_perf_report_text_is_read(self):
        rows = kl.parse_perf_report(fixture("perf_report.txt"))
        self.assertEqual(rows[0], (40.0, "kpnp_snapenc_encode", "kpnp_snapenc.c"))
        self.assertEqual(rows[2][2], "[unknown]")
        self.assertEqual(len(rows), 5)

    def test_functions_and_components(self):
        components = {"kpnp_snapenc.c": "snapenc", "kpnp_tickstore.c": "tickstore", "kpnp_layout.c": "layout"}
        text = kl.summarise_profile(kl.parse_perf_report(fixture("perf_report.txt")), components, top=2)
        self.assertRegex(text, r"\| kpnp_snapenc_encode \| kpnp_snapenc\.c \| 40\.0 \| snapenc \|")
        self.assertNotIn("memcpy", text.split("## Self time")[0])  # top 2 only
        self.assertRegex(text, r"\| snapenc \| 40\.0 \|")
        self.assertRegex(text, r"\| unknown \| 20\.0 \|")
        self.assertRegex(text, r"\| other \| 10\.0 \|")  # a file the model does not list

    def test_components_come_from_the_model_and_its_fragments(self):
        root = os.path.dirname(TOOLS)
        mapping = kl.load_components(root)
        self.assertTrue(mapping)
        self.assertEqual(mapping.get("kpnp_version.c"), "version")

    def test_a_csv_export_is_read_by_its_column_names(self):
        text = 'Process,Function,Weight,Source File\nx,foo,3,a.c\nx,bar,"1,000",b.c\n'
        self.assertEqual(kl.parse_samples_csv(text), [(3.0, "foo", "a.c"), (1000.0, "bar", "b.c")])
        self.assertEqual(kl.parse_samples_csv("nothing useful\n"), [])

    def test_a_profile_and_a_timed_repeat_both_carry_the_flags_that_stop_the_statistics_reads(self):
        for argv in (kl.profile_argv("esim", "s.txt"), kl.esim_argv(self.build("p"), "s.txt", "j", kl.timed_flags(2))):
            self.assertEqual(argv[argv.index("--judge") + 1], "0")
            self.assertEqual(argv[argv.index("--trace") + 1], "0")  # the C side's condition: judge off and trace off
        untimed = kl.untimed_flags()
        self.assertEqual(untimed[untimed.index("--judge") + 1], "1")

    def test_a_missing_toolkit_says_what_to_install(self):
        host = FakeHost()
        original = kl.find_tool
        kl.find_tool = lambda name, folders=(): None
        self.addCleanup(setattr, kl, "find_tool", original)
        with self.assertRaises(kl.LabError) as ctx:
            kl.profile_with_wpr(host, self.build("p"), "scenario.txt", self.tmp, "x", {"case_timeout": 1})
        message = str(ctx.exception)
        self.assertIn("Windows Performance Toolkit", message)
        self.assertIn("administrator", message)
        self.assertIn("perf-wsl-clang", message)
        self.assertEqual(host.calls, [])  # nothing was started

    def test_a_recording_already_running_is_never_stopped(self):
        host = FakeHost()
        original = kl.find_tool
        kl.find_tool = lambda name, folders=(): "C:/wpt/" + name
        self.addCleanup(setattr, kl, "find_tool", original)

        def run(argv, timeout, env=None):
            host.calls.append(argv)
            return 0, "WPR is recording\n", ""

        host.run = run
        with self.assertRaises(kl.LabError) as ctx:
            kl.profile_with_wpr(host, self.build("p"), "scenario.txt", self.tmp, "x", {"case_timeout": 1})
        self.assertIn("idle", str(ctx.exception))
        self.assertEqual([c[1] for c in host.calls], ["-status"])  # no -cancel, no -start

    def test_functions_find_their_files_from_the_sources(self):
        files = kl.function_files(os.path.dirname(TOOLS))
        self.assertEqual(files.get("kpnp_version"), "kpnp_version.c")
        rows = [(3.0, "kpnp_version", ""), (1.0, "memcpy", "")]
        text = kl.summarise_profile(rows, {"kpnp_version.c": "version"}, functions=files)
        self.assertRegex(text, r"\| version \| 75\.0 \|")

    def test_wsl_paths(self):
        self.assertEqual(kl.to_wsl_path("C:\\work\\build\\x"), "/mnt/c/work/build/x")
        self.assertEqual(kl.to_wsl_path("C:/work/build/x"), "/mnt/c/work/build/x")
        self.assertEqual(kl.to_wsl_path("/already/here"), "/already/here")

    def wsl_host(self, report):
        host = FakeHost()

        def run(argv, timeout, env=None):
            host.calls.append(argv)
            if "command" in " ".join(argv):
                return 0, "/usr/lib/linux-tools/x/perf\n", ""
            if "report" in argv:
                return 0, report, ""
            return 0, "", ""

        host.run = run
        return host

    def test_the_wsl_recipe_records_in_the_distributions_tmp_and_copies_out(self):
        build = self.build("perf-wsl-clang-Linux")
        host = self.wsl_host(fixture("perf_report.txt"))
        saved = os.environ.get("KPNP_WSL_DISTRO")
        os.environ["KPNP_WSL_DISTRO"] = "Test-Distro"
        self.addCleanup(lambda: os.environ.pop("KPNP_WSL_DISTRO", None) if saved is None else None)
        try:
            data, rep, used = kl.profile_with_perf(
                host, build, os.path.join(self.tmp, "s.txt"), self.tmp, "n", {"case_timeout": 5}
            )
        finally:
            if saved is None:
                os.environ.pop("KPNP_WSL_DISTRO", None)
            else:
                os.environ["KPNP_WSL_DISTRO"] = saved
        self.assertEqual(used, "perf")
        if os.name == "nt":
            for call in host.calls:
                self.assertEqual(call[:4], ["wsl", "-d", "Test-Distro", "-e"])
        recorded = next(c for c in host.calls if "record" in c)
        self.assertIn("4999", recorded)
        target = recorded[recorded.index("-o") + 1]
        self.assertTrue(target.startswith("/tmp/kpnp-lab-"), target)  # never a Windows drive
        self.assertIn("--no-children", next(c for c in host.calls if "report" in c))
        copy = next(c for c in host.calls if "cp" in c)
        self.assertEqual(copy[copy.index("cp") + 1], target)
        self.assertTrue(any("rm" in c for c in host.calls))  # the scratch folder goes
        with open(rep, encoding="utf-8") as f:
            self.assertIn("kpnp_snapenc_encode", f.read())
        self.assertTrue(data.endswith("profile-n.perf"))
        self.assertEqual(os.path.dirname(data), self.tmp)

    @unittest.skipUnless(os.name == "nt", "WSL is reached through wsl.exe on Windows only")
    def test_without_a_named_distribution_a_wsl_profile_is_refused(self):
        saved = os.environ.pop("KPNP_WSL_DISTRO", None)
        try:
            with self.assertRaises(kl.LabError) as ctx:
                kl.profile_with_perf(
                    self.wsl_host(""), self.build("perf-wsl-clang-Linux"), "s.txt", self.tmp, "n", {"case_timeout": 5}
                )
        finally:
            if saved is not None:
                os.environ["KPNP_WSL_DISTRO"] = saved
        self.assertIn("KPNP_WSL_DISTRO", str(ctx.exception))


class Builds(Temp):
    def test_a_build_without_its_tools_is_said(self):
        folder = self.path("b")
        os.makedirs(os.path.join(folder, "bin"))
        with self.assertRaises(kl.LabError) as ctx:
            kl.Build(folder, preset="perf-msvc-x86").check()
        self.assertIn("kpnp_lab_tools", str(ctx.exception))

    def test_a_preset_name_finds_its_folder(self):
        root = self.path("repo")
        os.makedirs(os.path.join(root, "build", HOST_FOLDER, "bin"))
        found = kl.find_build(HOST_PRESET, root)
        self.assertEqual(found.preset, HOST_PRESET)
        with self.assertRaises(kl.LabError):
            kl.find_build("no-such-preset", root)

    def test_a_name_is_a_preset_before_it_is_a_folder_in_the_current_directory(self):
        root = self.path("repo")
        os.makedirs(os.path.join(root, "build", HOST_FOLDER, "bin"))
        elsewhere = self.path("cwd")
        os.makedirs(os.path.join(elsewhere, HOST_PRESET, "bin"))
        with open(os.path.join(elsewhere, HOST_PRESET, "CMakeCache.txt"), "w", encoding="utf-8") as f:
            f.write("")
        here = os.getcwd()
        os.chdir(elsewhere)
        try:
            found = kl.find_build(HOST_PRESET, root)
        finally:
            os.chdir(here)
        self.assertEqual(found.preset, HOST_PRESET)
        self.assertIn(os.path.join("repo", "build"), found.folder)

    def test_a_path_is_not_looked_up_as_a_preset(self):
        root = self.path("repo")
        os.makedirs(os.path.join(root, "build", self.path("x") + "-Windows"), exist_ok=True)
        with self.assertRaises(kl.LabError):
            kl.find_build(self.path("x"), root)

    def test_a_path_is_a_build_only_when_it_holds_a_cmake_cache(self):
        folder = self.path("a", "b")
        os.makedirs(os.path.join(folder, "bin"))
        with self.assertRaises(kl.LabError) as ctx:
            kl.find_build(folder, self.path("repo"))
        self.assertIn("CMakeCache.txt", str(ctx.exception))
        with open(os.path.join(folder, "CMakeCache.txt"), "w", encoding="utf-8") as f:
            f.write("")
        self.assertEqual(kl.find_build(folder, self.path("repo")).folder, folder)

    def test_the_machine_is_described(self):
        info = kl.machine_description()
        self.assertGreaterEqual(info["threads"], 1)
        self.assertTrue(info["os"])

    def test_the_sibling_is_the_other_thread_of_the_core(self):
        self.assertEqual((kl.sibling_of(2), kl.sibling_of(3)), (3, 2))


def due_list_ticks(due_list):
    """A side file with the phase s.due_list: each tick's s.poll is 2 and its s.due_list the value given."""
    lines = [TICK_HEAD]
    for n, value in enumerate(due_list):
        lines.append(f"T {n} 1000 900 0 10 1 100 0 0 2 2 1 {value}")
        lines.append(f"F 0 {n} 5 20 3 1 1")
    return "\n".join(lines) + "\n"


def twin_case():
    """A case with the events and units figures and the s.due_list phase with no calls."""
    case = merged_case(clients=16, scene="twin")
    case["scene_stats"]["events_per_snapshot"] = summary(4, 4, 5, 3)
    case["scene_stats"]["units_per_snapshot"] = summary(3, 4, 3, 3)
    case["bytes"]["s2c"]["steady"]["messages_per_snapshot"] = {"EVENT": summary(3, 3), "LEGACY": summary(2, 3)}
    case["work"] = {
        "tick_store": {k: summary(3) for k in kl.WORK_MEMBERS["tick_store"]},
        "encoder": {k: summary(4) for k in kl.WORK_MEMBERS["encoder"]},
        "snapshots": {"made": 10, "completed": 10, "parts": summary(1), "held_per_snapshot": summary(0)},
        "level_change": {"starts": 0, "time_us": summary(0), "to_based_us": summary(0)},
        "client": {"reads": 10, "rows_per_read": summary(60), "class_runs_per_read": summary(3)},
    }
    case["work"]["snapshots"]["held_snapshots"] = 0
    case["work"]["encoder"]["records_staged"] = summary(0, 0)
    case["work"]["encoder"]["records_direct"] = summary(40, 41)
    case["cpu"]["server"]["s.due_list"] = {"per_tick_ns": summary(0, 0, 0), "calls": 0}
    return case


class Twin(Temp):
    def test_the_twin_suite_and_its_limits(self):
        self.assertIn("twin", kl.SUITES)
        self.assertEqual(kl.LIMITS["twin"], "rate 40000 mtu 1200 max_parts 32")
        twin = kl.suite_cases("twin")
        self.assertEqual(
            [(c["scene"], c["clients"], c["link"]) for c in twin],
            [(s, n, "clean") for s in ("twin", "twin-fresh", "twin-tight") for n in (16, 32)],
        )
        self.assertEqual(
            {(c["template"], c["limits"], c["timed"]) for c in twin},
            {(s, "twin", True) for s in ("twin", "twin-fresh", "twin-tight")},
        )
        self.assertEqual(
            [c["name"] for c in twin],
            [f"{s}-{n}-clean" for s in ("twin", "twin-fresh", "twin-tight") for n in (16, 32)],
        )
        self.assertEqual(kl.make_case("crowd", 8, limits="twin")["scene"], "crowd-twin")  # named after another scene

    def test_numbers_made_from_the_client_count(self):
        template = "# {clients*3+201} stays in a comment\npresent {clients*3+201} r {clients*75/4+1060} u {clients/4}\n"
        self.assertEqual(
            kl.fill_template(template, 16, "clean"), "# {clients*3+201} stays in a comment\npresent 249 r 1360 u 4\n"
        )
        self.assertIn("present 297 r 1660 u 8", kl.fill_template(template, 32, "clean"))
        self.assertEqual(kl.fill_template("n {clients*2} m {clients+1}\n", 5, "clean"), "n 10 m 6\n")
        for bad in ("{clients/0}\n", "{clients*x}\n", "{clients-1}\n", "{clients*1234567}\n"):
            with self.assertRaises(kl.LabError, msg=bad):
                kl.fill_template(bad, 4, "clean")

    def test_the_twin_template_fills_at_16_and_32(self):
        with open(os.path.join(kl.SCENES_DIR, "twin.txt"), encoding="utf-8") as f:
            text = f.read()
        self.assertEqual(kl.template_source(text, "twin"), "provisional")
        for clients, present, radius, sounds, units in ((16, 249, 1300, 4, 4), (32, 297, 1540, 6, 8)):
            filled = kl.fill_template(text, clients, "clean", "twin")
            self.assertNotIn("{", re.sub(r"(?m)^#.*$", "", filled))
            world = re.search(r"(?m)^world: play .*$", filled).group(0)
            self.assertIn(f" present {present} ", world)
            self.assertIn(f" radius {radius} ", world)
            self.assertTrue(world.endswith(f" sounds {sounds} units {units} unreliable 1"), world)
            self.assertIn(f"clients c {clients}: host 1 retry 3s fps 60 {kl.LIMITS['twin']}\n", filled)
            self.assertEqual(len(re.findall(r"(?m)^at \d+ms connect c\d+$", filled)), clients)

    def test_the_fresh_and_tight_scenes_are_twin_with_one_key_each(self):
        def filled(scene):
            with open(os.path.join(kl.SCENES_DIR, f"{scene}.txt"), encoding="utf-8") as f:
                text = f.read()
            self.assertEqual(kl.template_source(text, scene), "provisional")
            body = re.sub(r"(?m)^#.*\n", "", kl.fill_template(text, 16, "clean", "twin"))
            return body.replace(f"lab-{scene}", "lab-twin")

        twin = filled("twin")
        self.assertEqual(filled("twin-fresh"), twin.replace("unreliable 1\n", "unreliable 1 fresh 1\n"))
        self.assertEqual(filled("twin-tight"), twin.replace("unreliable 1\n", "unreliable 1 count tight\n"))
        self.assertNotEqual(filled("twin-fresh"), twin)

    def test_the_loss_table_gives_the_records_with_head_bit_1_a_snapshot(self):
        case = twin_case()
        self.assertEqual(kl.new_per_snapshot(case), None)  # no judge figures: none
        case["judge"] = {"on": True, "breaches": 0, "judged": 400, "new_entries": 1000}
        self.assertEqual(kl.new_per_snapshot(case), 2.5)
        case["judge"]["judged"] = 0
        self.assertEqual(kl.new_per_snapshot(case), None)

    def test_fill_writes_the_twin_scene_at_its_limits(self):
        target = self.path("twin-16.txt")
        args = kl.make_parser().parse_args(
            ["fill", "--scene", "twin", "--clients", "16", "--limits", "twin", "--out", target]
        )
        with contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertEqual(args.func(args), 0)
        self.assertIn("twin limits", out.getvalue())
        with open(target, encoding="utf-8") as f:
            text = f.read()
        self.assertIn("rate 40000 mtu 1200 max_parts 32", text)
        self.assertIn("present 249 ", text)

    def test_the_events_and_units_figures_validate_and_are_counted(self):
        data = results_of([twin_case()])
        self.assertEqual(kl.validate_results(data), [])
        figures = kl.counted_figures(data["cases"][0])
        self.assertIn("work.encoder.records_direct.sum", figures)
        self.assertIn("work.encoder.records_staged.sum", figures)
        self.assertIn("bytes.s2c.steady.messages_per_snapshot.LEGACY.sum", figures)
        bad = results_of([twin_case()])
        case = bad["cases"][0]
        del case["bytes"]["s2c"]["steady"]["messages_per_snapshot"]["LEGACY"]
        case["encoder_direct"] = {"records": summary(1)}
        case["work"]["encoder"]["records_staged"] = "x"
        case["scene_stats"]["units_per_snapshot"] = 3
        text = "\n".join(kl.validate_results(bad))
        for expected in (
            "messages_per_snapshot",
            "encoder_direct.records_direct",
            "records_staged",
            "units_per_snapshot",
        ):
            self.assertIn(expected, text)
        older = results_of([make_case()])  # a file from before these figures: none of them, and it validates
        self.assertEqual(kl.validate_results(older), [])

    def test_the_due_list_phase_with_no_calls_is_taken_and_tabled(self):
        self.assertIn("s.due_list", kl.SERVER_PHASES)
        data = results_of([twin_case()])
        self.assertEqual(kl.validate_results(data), [])
        text = kl.make_tables(data)
        self.assertIn("s.due_list median us", text)
        self.assertIn("s.due_list calls", text)
        server = text[text.index("## Server processor time") :]
        self.assertRegex(server, r"\| twin \| 16 \| clean \| [^|]+ \| [^|]+ \| [^|]+ \| [^|]+ \| [^|]+ \| 0\.0 \| 0 \|")
        mix = text[text.index("## Events and units") :]
        # the means: sounds 16/4, units 13/4, EVENT 6/2, LEGACY 5/2, the direct records 0
        self.assertIn("| twin | 16 | clean | 4.00 | 3.25 | 3.00 | 2.50 | 40.50 |", mix)
        self.assertNotIn("## Events and units", kl.make_tables(results_of([merged_case()])))

    def test_the_total_less_poll_leaves_out_the_due_list(self):
        ticks = [kl.parse_ticks(due_list_ticks([7, 0, 9])) for _ in range(3)]
        server, _ = kl.cross_repeat(ticks, ["a", "b", "c"])
        whole = kl.totals(server)
        less = kl.total_phase("server", server, ticks, skip=kl.TURN_PHASES)
        self.assertEqual(kl.totals(server, kl.TURN_PHASES), [w - 2 - d for w, d in zip(whole, [7, 0, 9], strict=True)])
        self.assertEqual(less["per_tick_ns"]["median"], 114)  # 123, 116 and 125 less s.poll's 2 and s.due_list's
        self.assertEqual(less["repeat_medians"], [114, 114, 114])
        no_calls = [kl.parse_ticks(due_list_ticks([0, 0, 0]))]
        series, _ = kl.cross_repeat(no_calls, ["a"])
        self.assertEqual(series["s.due_list"], [0, 0, 0])


if __name__ == "__main__":
    unittest.main()
