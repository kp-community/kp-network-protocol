# SPDX-License-Identifier: GPL-2.0-or-later
"""tools.check: what the check command decides: which steps run and how they are launched, the tiers and when quick
becomes full, the timing records, the lanes that run at once, the locks, and the process trees that die with a check.

The host kind, the environment and the repository root are patched where a test needs them; nothing here runs a
build or reaches the network (the remote steps' ssh commands are checked as command lines, and their remote side,
where a POSIX shell is at hand, against a stand-in for the job runner). Scratch folders are made under KPNP_TEST_TMP
(the system temp folder when the variable is not set).
"""

import _thread
import contextlib
import io
import json
import os
import re
import shlex
import shutil
import signal
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
sys.path.insert(0, TOOLS)
import check  # noqa: E402  (the module under test)
import check_lock  # noqa: E402
import check_proc  # noqa: E402
import check_remote  # noqa: E402

PRESETS = os.path.join(HERE, "fixtures", "presets", "CMakePresets.json")
Preset, Run, Step = check.Preset, check.Run, check.Step
ENV = {"KPNP_MSVC_ENV": "E:\\vc\\env.cmd", "KPNP_CLANG": "E:\\llvm\\bin\\clang.exe"}
HOST = "user@linux-box"  # a remote host for the command lines; nothing is ever sent to it
CTEST_OUTPUT = """Test project /b
      Start  1: unit.bytes
 1/4 Test  #1: unit.bytes .........................   Passed    0.02 sec
 2/4 Test  #2: unit.sha256_long ...................   Passed   10.31 sec
 3/4 Test  #3: header.api ......................***Failed    1.50 sec
 4/4 Test  #4: nocompile.a.control ................   Passed    4.25 sec

50% tests passed, 1 tests failed out of 4

The following tests FAILED:
\t  3 - header.api (Failed)
Errors while running CTest
"""


def scratch(case):
    base = os.environ.get("KPNP_TEST_TMP") or tempfile.gettempdir()
    os.makedirs(base, exist_ok=True)
    path = tempfile.mkdtemp(prefix="check-", dir=base)
    case.addCleanup(shutil.rmtree, path, True)
    return path


def touch(path, text=""):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)


class Case(unittest.TestCase):
    """A case with a scratch repository root, and commands that may start again when it ends."""

    def setUp(self):
        check_proc.reset()
        self.addCleanup(check_proc.reset)
        self.root = scratch(self)
        shutil.copy(os.path.join(TOOLS, "..", "CMakePresets.json"), self.root)  # main reads the presets of the root
        patcher = mock.patch.object(check, "ROOT", self.root)
        patcher.start()
        self.addCleanup(patcher.stop)
        state = mock.patch.dict(os.environ, {"KPNP_STATE_DIR": os.path.join(self.root, "state")})
        state.start()
        self.addCleanup(state.stop)


class Discovery(unittest.TestCase):
    def test_presets_from_the_file(self):
        self.assertEqual(
            check.load_presets(PRESETS),
            [
                Preset("win32", "Windows", "x86", "cl"),
                Preset("win64-dll", "Windows", "x64", "cl"),
                Preset("cc", None, None, None),
                Preset("gnu", None, None, "gcc"),
                Preset("sanitise", "Linux", None, "clang"),
            ],
        )

    def test_runs_on_each_host(self):
        presets = check.load_presets(PRESETS)
        windows = [(r.step, r.launch) for r in check.plan_runs(presets, "Windows")]
        linux = [(r.step, r.launch) for r in check.plan_runs(presets, "Linux")]
        self.assertEqual(
            windows,
            [
                ("win32", "msvc"),
                ("win64-dll", "msvc"),
                ("cc", "msvc"),
                ("remote-cc", "remote"),
                ("gnu", "native"),
                ("remote-gnu", "remote"),
                ("sanitise", "remote"),
            ],
        )
        self.assertEqual([s for s in linux if s[0] in ("cc", "sanitise")], [("cc", "native"), ("sanitise", "native")])

    def test_the_tool_tests_run_once_per_operating_system(self):
        self.assertEqual([r.step for r in check.plan_tools("Windows")], ["tools", "remote-tools"])
        self.assertEqual([r.step for r in check.plan_tools("Linux")], ["tools"])

    def test_the_real_presets(self):
        path = os.path.join(TOOLS, "..", "CMakePresets.json")
        names = [p.name for p in check.load_presets(path)]
        self.assertIn("clang-fuzz", names)
        self.assertIn("gcc-shared", names)  # the Linux shared library, whose exports a test checks with nm
        with open(path, encoding="utf-8") as f:
            tests = {p["name"]: p for p in json.load(f)["testPresets"]}
        self.assertEqual(tests["test-base"]["execution"]["jobs"], check.CTEST_JOBS)  # a person's workflow runs 8 too
        self.assertTrue(all(p.get("inherits") == "test-base" for n, p in tests.items() if n != "test-base"))


class Requirements(Case):
    msvc = Run("win64", Preset("win64", "Windows", "x64", "cl"), "msvc")
    clang = Run("cc", Preset("cc", None, None, None), "msvc")
    remote = Run("sanitise", Preset("sanitise", "Linux", None, "clang"), "remote")
    native = Run("gnu", Preset("gnu", None, None, "gcc"), "native")

    def test_a_linux_host_cannot_run_what_needs_windows(self):
        self.assertEqual(check.cannot_run(self.msvc, "Linux"), "needs a Windows host")
        self.assertIn("remote runs are for a Windows host", check.cannot_run(self.remote, "Linux"))
        self.assertEqual(check.cannot_run(self.native, "Linux"), "")
        for run in (self.msvc, self.remote, self.native):
            self.assertEqual(check.cannot_run(run, "Windows"), "")

    def test_what_a_step_needs(self):
        script = os.path.join(self.root, "env.cmd")
        touch(script)
        self.assertEqual(check.missing_for(self.msvc, {}), "KPNP_MSVC_ENV is not set")
        self.assertIn("names no file", check.missing_for(self.msvc, {"KPNP_MSVC_ENV": os.path.join(self.root, "x")}))
        self.assertEqual(check.missing_for(self.msvc, {"KPNP_MSVC_ENV": script}), "")
        env = {"KPNP_MSVC_ENV": script, "KPNP_CLANG": os.path.join(self.root, "clang.exe")}
        self.assertIn("KPNP_CLANG names no file", check.missing_for(self.clang, env))
        self.assertEqual(check.missing_for(self.msvc, env), "")  # cl presets do not use it
        self.assertEqual(check.missing_for(self.remote, {}), "KPNP_REMOTE is not set")
        key = os.path.join(self.root, "id_test")
        touch(key)
        with mock.patch.object(check_remote.shutil, "which", return_value=None):
            remote_env = {"KPNP_REMOTE": HOST, "KPNP_REMOTE_KEY": key}
            self.assertEqual(check.missing_for(self.remote, remote_env), "ssh is not on PATH")
        with mock.patch.object(check.shutil, "which", return_value=None):
            self.assertEqual(check.missing_for(self.native, {}), "cmake is not on PATH")
        self.assertEqual(check.missing_for(Run("tools", None, "tools"), {}), "")

    def test_a_missing_variable_is_a_failure_and_an_impossible_step_is_skipped(self):
        self.assertEqual(check.run_preset(self.msvc, "Linux", {})[0].status, "skipped")
        failed = check.run_preset(self.msvc, "Windows", {})[0]
        self.assertEqual((failed.status, failed.detail), ("FAILED", "KPNP_MSVC_ENV is not set"))

    @mock.patch.object(check, "HOST", "Windows")
    def test_with_no_remote_host_a_remote_step_is_skipped_but_a_full_check_fails(self):
        by_hand, full = check.Options(tier="quick"), check.Options()
        full.remote_required = True
        tools = Run("remote-tools", None, "remote-tools")
        with mock.patch.object(check_proc, "run", side_effect=AssertionError("nothing may run")):
            for run_step in (
                lambda opts: check.run_tools(tools, {}, opts),
                lambda opts: check.run_remote_lane(self.remote, {}, opts)[0][0],
            ):
                skipped, failed = run_step(by_hand), run_step(full)
                self.assertEqual((skipped.status, skipped.detail), ("skipped", "no remote host set (KPNP_REMOTE)"))
                self.assertEqual(failed.status, "FAILED")
                self.assertIn("KPNP_REMOTE is not set: a full check runs the Linux steps", failed.detail)
            with mock.patch.object(check, "HOST", "Linux"):  # a Linux host runs the preset natively instead
                on_linux = check.run_remote_lane(self.remote, {"KPNP_REMOTE": HOST}, full)[0][0]
            self.assertEqual(on_linux.status, "skipped")
            # a host that is set but not usable fails whatever the tier
            broken = check.run_remote_lane(self.remote, {"KPNP_REMOTE": HOST}, by_hand)[0][0]
            self.assertEqual((broken.status, broken.detail), ("FAILED", "KPNP_REMOTE_KEY is not set"))


class Commands(unittest.TestCase):
    def test_the_msvc_environment(self):
        win32 = Run("win32", Preset("win32", "Windows", "x86", "cl"), "msvc")
        win64 = Run("win64", Preset("win64", "Windows", "x64", "cl"), "msvc")
        cc = Run("cc", Preset("cc", None, None, None), "msvc")
        argv = ["cmake", "--workflow", "--preset", "p"]
        self.assertEqual(
            check.launch_command(win32, argv, ENV), ('"E:\\vc\\env.cmd" && cmake --workflow --preset p', True)
        )
        self.assertEqual(
            check.launch_command(win64, argv, ENV)[0], '"E:\\vc\\env.cmd" x64 && cmake --workflow --preset p'
        )
        with mock.patch.object(check, "host_arch", return_value="x64"):
            command, _ = check.launch_command(cc, argv, ENV)
        self.assertEqual(
            command, '"E:\\vc\\env.cmd" x64 && set "PATH=E:\\llvm\\bin;%PATH%" && cmake --workflow --preset p'
        )

    def test_a_native_step_runs_as_it_is(self):
        run = Run("gnu", Preset("gnu", None, None, "gcc"), "native")
        self.assertEqual(check.launch_command(run, ["ctest"], ENV), (["ctest"], False))

    def test_a_label_filter_reaches_cmd_whole(self):
        run = Run("cc", Preset("cc", None, None, None), "msvc")
        command, _ = check.launch_command(run, check.phase_args("cc", "test", 8, skip_slow=True), ENV)
        self.assertTrue(command.endswith('-LE "^(tools|slow)$"'), command)

    def test_phase_command_lines(self):
        self.assertEqual(
            check.phase_args("p", "test", 3), ["ctest", "--preset", "p", "--parallel", "3", "-LE", "^tools$"]
        )
        self.assertEqual(check.phase_args("p", "test", 3, skip_slow=True)[-1], "^(tools|slow)$")
        self.assertEqual(check.phase_args("p", "prebuild")[3:], ["p", "--target", "kpnp_prebuild", "--", "-k", "0"])
        self.assertNotIn("--parallel", check.phase_args("p", "build"))

    def test_a_remote_step_names_its_tree_not_its_preset(self):
        """With a preset ctest runs the preset's own tree and ignores --test-dir."""
        commands = check.remote_commands("gcc", 8, False)
        tree = check_remote.TREE
        self.assertEqual(commands["configure"], ["cmake", "--preset", "gcc", "-B", tree])
        self.assertEqual(commands["build"], ["cmake", "--build", tree])
        self.assertEqual(commands["prebuild"], ["cmake", "--build", tree, "--target", "kpnp_prebuild", "--", "-k", "0"])
        self.assertEqual(
            commands["test"],
            [
                "ctest",
                "--test-dir",
                tree,
                "--output-on-failure",
                "--no-tests=error",
                "--parallel",
                "8",
                "-LE",
                "^tools$",
            ],
        )
        self.assertNotIn("--preset", " ".join(commands["test"]))

    def test_cmd_quoting(self):
        self.assertEqual(check.cmd_quote("--preset"), "--preset")
        self.assertEqual(check.cmd_quote("^tools$"), '"^tools$"')
        self.assertEqual(check.cmd_quote("a b"), '"a b"')


class Timing(Case):
    run_native = Run("gcc", Preset("gcc", None, None, "gcc"), "native")

    def fake(self, results):
        """check_proc.run answering with the next of RESULTS (returncode, seconds, text), noting the commands."""
        calls = []

        def run(command, **kwargs):
            calls.append((command, kwargs))
            code, seconds, text = results[len(calls) - 1]
            return check_proc.Result(code, seconds, text)

        patcher = mock.patch.object(check_proc, "run", side_effect=run)
        patcher.start()
        self.addCleanup(patcher.stop)
        return calls

    def preset(self, run=None, **kwargs):
        with mock.patch.object(check, "missing_for", return_value=""):
            return check.run_preset(run or self.run_native, "Linux", **kwargs)

    def test_slowest_and_failed_tests_are_read_from_ctest_output(self):
        self.assertEqual(
            check.slowest_tests(CTEST_OUTPUT, 3),
            [["unit.sha256_long", 10.31], ["nocompile.a.control", 4.25], ["header.api", 1.5]],
        )
        self.assertEqual(check.failed_tests(CTEST_OUTPUT), ["header.api (Failed)"])
        self.assertEqual((check.slowest_tests("none"), check.failed_tests("100% tests passed")), ([], []))

    def test_junit_files_are_deleted_before_a_test_run(self):
        tree = os.path.join(self.root, "tree")
        touch(os.path.join(tree, "junit", "unit.bytes.xml"))
        touch(os.path.join(tree, "junit", "keep.txt"))
        check.clear_junit(tree)
        self.assertEqual(os.listdir(os.path.join(tree, "junit")), ["keep.txt"])
        check.clear_junit(os.path.join(self.root, "no-tree"))  # nothing to delete is no error

    def test_log_paths(self):
        self.assertEqual(check.lane_log("remote-gcc"), os.path.join(self.root, "build", "check-logs", "remote-gcc.log"))
        self.assertEqual(
            check.lane_log("fuzz fuzz_a"), os.path.join(self.root, "build", "check-logs", "fuzz-fuzz_a.log")
        )
        touch(check.lane_log("gcc"), "old")
        self.assertEqual(check.reset_log("gcc"), check.lane_log("gcc"))
        self.assertFalse(os.path.exists(check.lane_log("gcc")))

    def test_the_state_folder(self):
        self.assertEqual(check.state_dir(), os.path.join(self.root, "state"))
        with mock.patch.dict(os.environ, {"KPNP_STATE_DIR": "", "LOCALAPPDATA": "E:\\Local", "XDG_STATE_HOME": "/x"}):
            self.assertEqual(check.state_dir(), os.path.join("E:\\Local" if os.name == "nt" else "/x", "kpnp"))

    def test_phases_run_separately_and_the_prebuild_belongs_to_the_build(self):
        touch(os.path.join(self.root, "build", "gcc-Linux", "junit", "unit.bytes.xml"))
        calls = self.fake([(0, 1.0, ""), (0, 2.0, ""), (1, 0.5, "one header failed"), (0, 4.0, CTEST_OUTPUT)])
        step, not_run = self.preset()
        self.assertEqual(
            [c[0][:3] for c in calls],
            [
                ["cmake", "--preset", "gcc"],
                ["cmake", "--build", "--preset"],
                ["cmake", "--build", "--preset"],
                ["ctest", "--preset", "gcc"],
            ],
        )
        self.assertIn("kpnp_prebuild", calls[2][0])
        # the prebuild's failure is no failure of the build
        self.assertEqual(
            (step.status, step.phases, step.seconds), ("ok", {"configure": 1.0, "build": 2.5, "test": 4.0}, 7.5)
        )
        self.assertEqual((step.slowest[0], step.cold, not_run), (["unit.sha256_long", 10.31], True, []))
        self.assertFalse(os.path.exists(os.path.join(self.root, "build", "gcc-Linux", "junit", "unit.bytes.xml")))
        self.assertTrue(calls[0][1]["log"].endswith("gcc.log"))

    def test_a_failed_phase_stops_the_step_and_says_how_to_repeat_it(self):
        calls = self.fake([(0, 1.0, ""), (1, 2.0, "error: no such header\nninja: build stopped")])
        step, _ = self.preset()
        self.assertEqual((len(calls), step.status, list(step.phases)), (2, "FAILED", ["configure", "build"]))
        for text in ("build exit 1", "reproduce: cmake --build --preset gcc", "no such header"):
            self.assertIn(text, step.detail)

    def test_failed_tests_are_in_the_detail(self):
        self.fake([(0, 1.0, ""), (0, 2.0, ""), (0, 0.1, ""), (8, 3.0, CTEST_OUTPUT)])
        self.assertIn("failed tests: header.api (Failed)", self.preset()[0].detail)

    def test_an_existing_tree_is_warm(self):
        touch(os.path.join(self.root, "build", "gcc-Linux", "CMakeCache.txt"))
        self.fake([(0, 0.5, "")] * 4)
        self.assertFalse(self.preset()[0].cold)

    def test_the_quick_tier_lists_the_tests_it_leaves_out(self):
        slow = " Test #18: unit.sha256_long\n Test #19: other\n\nTotal Tests: 2\n"
        seen = []

        def run(command, **kwargs):
            seen.append(command)
            return check_proc.Result(0, 1.0, slow if "-N" in command else "")

        with mock.patch.object(check_proc, "run", side_effect=run):
            _, not_run = self.preset(skip_slow=True)
        self.assertEqual(not_run, ["unit.sha256_long", "other"])
        self.assertIn(["ctest", "--preset", "gcc", "-N", "-L", "^slow$"], seen)
        self.assertEqual(seen[-1][-1], "^(tools|slow)$")
        self.fake([(0, 0.5, "")] * 4)
        self.assertEqual(self.preset()[1], [])  # a full run asks for nothing

    def test_subjects_are_told_which_tests_were_left_out(self):
        with mock.patch.object(check, "execute", return_value=Step("s", "ok")) as execute:
            check.run_subjects("build/gcc-Linux", "subjects gcc", ["unit.sha256_long", "x"])
            self.assertEqual(execute.call_args[0][0][-2:], ["--not-run", "unit.sha256_long,x"])
            check.run_subjects("build/gcc-Linux", "subjects gcc")
            self.assertNotIn("--not-run", execute.call_args[0][0])

    def record(self, steps, tier="full", warmth="warm", ok=True):
        return {
            "host": "Windows", "tier": tier, "warmth": warmth, "ok": ok, "wall": 5,
            "steps": [{"name": n, "status": "ok", "seconds": s} for n, s in steps.items()],
        }  # fmt: skip

    def test_a_step_is_compared_with_the_median_of_the_last_ten(self):
        records = [self.record({"gcc": 10.0 + i, "clang": 20.0}) for i in range(12)]
        records.append(self.record({"gcc": 30.0, "clang": 21.0}))
        rows = {n: (s, m, slow) for n, s, m, slow in check.compare_times(records, records[-1])}
        self.assertEqual(rows["gcc"], (30.0, 16.5, True))  # the median of the ten before: 12..21
        self.assertEqual(rows["clang"], (21.0, 20.0, False))

    def test_slower_needs_both_the_ratio_and_the_seconds(self):
        records = [self.record({"a": 1.0, "b": 100.0}) for _ in range(3)]
        records.append(self.record({"a": 4.0, "b": 120.0}))  # 4x but 3 s; +20 s but 1.2x
        self.assertEqual(
            {n: slow for n, _, _, slow in check.compare_times(records, records[-1])}, {"a": False, "b": False}
        )

    def test_only_like_runs_are_compared(self):
        records = [
            self.record({"a": 5.0}, tier="quick"),
            self.record({"a": 5.0}, warmth="cold"),
            self.record({"a": 5.0}, ok=False),
            self.record({"a": 9.0}),
        ]
        self.assertIsNone(check.compare_times(records, records[-1])[0][2])

    def test_the_record_and_the_history(self):
        state = {"head": "h", "tree": "t", "clean": True}
        steps = [Step("gcc", "ok", "", 7.0, {"test": 4.0}, [["unit.bytes", 1.0]], True)]
        with mock.patch.object(check, "checkout_state", return_value=state):
            record = check.build_record(steps, 1000.0, 7.5, "full", state)
        self.assertEqual(
            (record["tier"], record["warmth"], record["ok"], record["clean"]), ("full", "cold", True, True)
        )
        check.write_record(record)
        check.write_record(record)
        self.assertEqual(len(check.read_history()), 2)
        with open(os.path.join(self.root, check.TIMES_JSON), encoding="utf-8") as f:
            self.assertEqual(json.load(f)["steps"][0]["slowest"], [["unit.bytes", 1.0]])

    def test_times_prints_the_comparison(self):
        records = [self.record({"a": 1.0}) for _ in range(3)]
        records[-1].update(started="2026-12-20T10:00:00", root="E:\\kpnp")
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(check.print_times(records), 0)
            self.assertEqual(check.print_times([]), 0)
        self.assertIn("a ", out.getvalue())
        self.assertIn("no history yet", out.getvalue())

    def test_the_slowest_lanes_start_first_by_the_history(self):
        def run(lane_time):
            return {"host": check.HOST, "ok": True, "steps": [{"name": "b", "status": "ok", "seconds": lane_time}]}

        expected = check.expected_seconds([run(100.0), run(120.0)], ["a", "b", "clang-fuzz"])
        self.assertEqual(expected, {"a": 0, "b": 110.0, "clang-fuzz": check.DEFAULT_SECONDS["clang-fuzz"]})
        fuzz = {"host": check.HOST, "ok": True, "steps": [
            {"name": "clang-fuzz", "status": "ok", "seconds": 50.0},
            {"name": "subjects clang-fuzz", "status": "ok", "seconds": 1.0},
            {"name": "fuzz fuzz_a", "status": "ok", "seconds": 30.0},
        ]}  # fmt: skip
        self.assertEqual(check.expected_seconds([fuzz], ["clang-fuzz"]), {"clang-fuzz": 81.0})


class ToolSteps(Case):
    OUTPUT = "test_one (test_a.A.test_one) ... ok\ntest_two (test_b.B.test_two) ... ok\n\nRan 2 tests in 0.1s\n\nOK\n"

    def setUp(self):
        super().setUp()
        for name in ("test_a.py", "test_b.py", "helper.py"):
            touch(os.path.join(self.root, "tools", "tests", name))

    def test_every_module_must_have_passed_a_test(self):
        self.assertEqual(check.tools_ran(self.OUTPUT), "")
        self.assertEqual(check.tools_ran("Ran 0 tests in 0.0s\n\nOK\n"), "no test ran")
        self.assertEqual(check.tools_ran("nothing"), "no test ran")
        self.assertEqual(
            check.tools_ran(self.OUTPUT.replace("OK\n", "FAILED (failures=1)\n")), "the tests did not pass"
        )
        self.assertEqual(
            check.tools_ran("test_one (test_a.A.test_one) ... ok\n\nRan 1 test in 0.1s\n\nOK\n"),
            "no test of test_b passed",
        )
        skipped = self.OUTPUT.replace(
            "test_two (test_b.B.test_two) ... ok", "test_two (test_b.B.test_two) ... skipped 'x'"
        )
        self.assertEqual(check.tools_ran(skipped), "no test of test_b passed")  # a module whose tests all skip ran none

    def host_run(self, result):
        calls = []

        def run(command, **kwargs):
            calls.append((command, kwargs))
            return check_proc.Result(*result)

        with mock.patch.object(check_proc, "run", side_effect=run):
            return check.run_tools(Run("tools", None, "tools"), {}), calls

    def test_the_host_tests_run_in_a_fresh_temp_folder_without_a_build_tree(self):
        with mock.patch.dict(os.environ, {"KPNP_BUILD_DIR": "x"}):
            step, calls = self.host_run((0, 2.0, self.OUTPUT))
        self.assertEqual((step.status, step.phases), ("ok", {"test": 2.0 * (1 + len(check.DATA_TESTS))}))
        command, kwargs = calls[0]
        self.assertEqual(command[:3], [sys.executable, "-m", "unittest"])
        self.assertNotIn("KPNP_BUILD_DIR", kwargs["env"])
        self.assertFalse(os.path.exists(kwargs["env"]["KPNP_TEST_TMP"]))  # removed afterwards

    def test_the_host_run_includes_the_data_tests_and_fails_when_one_fails(self):
        step, calls = self.host_run((0, 1.0, self.OUTPUT))
        self.assertEqual(step.status, "ok")
        ran = [c[0] for c in calls[1:]]
        self.assertEqual(ran, [argv for _, argv in check.data_test_commands(sys.executable)])
        scripts = {a for argv in ran for a in argv}
        for script in ("tests/xcodec/test_x09.py", "tools/kpnp_vectors.py", "tools/kpnp_vecfmt.py"):
            self.assertIn(script, scripts)
        outcomes = iter([(0, 1.0, self.OUTPUT), (0, 1.0, "ok\n"), (3, 1.0, "boom\n")])
        with mock.patch.object(check_proc, "run", side_effect=lambda *a, **k: check_proc.Result(*next(outcomes))):
            failed = check.run_tools(Run("tools", None, "tools"), {})
        self.assertEqual(failed.status, "FAILED")
        self.assertIn("data test vectors.x09 failed", failed.detail)

    def test_the_data_tests_are_the_tools_tests_that_wrap_no_module_of_tools_tests(self):
        """Every ctest test labelled tools that is not a module of tools/tests is in DATA_TESTS with the script and
        arguments of its registration, and the other way round."""
        folder = os.path.join(TOOLS, "..", "tests", "cmake")
        found = {}
        for name in sorted(os.listdir(folder)):
            if not name.endswith(".cmake"):
                continue
            with open(os.path.join(folder, name), encoding="utf-8") as f:
                text = f.read()
            for call in re.findall(r"kpnp_add_py_test\((.*?)\)(?=\s*(?:\n|$))", text, re.S):
                if not re.search(r"LABELS\s+tools\b", call):
                    continue
                test = re.search(r"NAME\s+(\S+)", call).group(1)
                script = re.search(r'SCRIPT\s+"\$\{PROJECT_SOURCE_DIR\}/([^"]+)"', call).group(1)
                if not re.fullmatch(r"tools/tests/test_\w+\.py", script):
                    found[test] = script
        self.assertEqual(sorted(found), sorted(check.DATA_TESTS))
        for test, script in found.items():
            self.assertEqual(check.DATA_TESTS[test][0], script, test)

    def test_failures_come_with_the_command_to_repeat(self):
        step, _ = self.host_run((1, 1.0, "FAIL: test_x\n\nFAILED (failures=1)\n"))
        self.assertEqual(step.status, "FAILED")
        self.assertIn("reproduce: ", step.detail)
        self.assertIn("no test of test_a, test_b passed", self.host_run((0, 1.0, "Ran 1 test in 0s\n\nOK\n"))[0].detail)

    def remote_lines(self, data_tests=()):
        env = {"KPNP_REMOTE": HOST, "KPNP_REMOTE_KEY": "k"}
        return check_remote.tools_lines(
            env, self.root, "remote-tools", check.tools_unittest_argv("python3"), data_tests
        )

    def test_the_remote_script_runs_python3_in_a_temp_folder_as_one_phase(self):
        lines = self.remote_lines()
        text = "\n".join(lines)
        self.assertIn("mktemp -d /tmp/kpnp-tools.", text)
        self.assertIn('rm -rf "$KPNP_TEST_TMP"', text)
        self.assertIn("  python3 -m unittest discover -v -s tools/tests -p 'test_*.py' || rc=1", lines)
        self.assertEqual(lines[-1], "phase test tools_all")
        self.assertNotIn("KPNP_GIT_DIR", text)

    def test_the_remote_script_runs_every_data_test_and_fails_when_one_fails(self):
        text = "\n".join(self.remote_lines(check.data_test_commands("python3")))
        for name in check.DATA_TESTS:
            self.assertIn(f"== data test {name}", text)
        self.assertEqual(text.count("|| rc=1"), 1 + len(check.DATA_TESTS))
        self.assertIn("  return $rc", text)

    def remote_run(self, output, seconds=9.0):
        """run_tools of remote-tools with the send stubbed to answer OUTPUT: (step, what run_step was given)."""
        given = {}

        def run_step(env, root, step, lines, log, files, tracked=None, limit=0):
            given.update(step=step, lines=lines, tracked=tracked)
            return check_proc.Result(0, seconds, output)

        env = {"KPNP_REMOTE": HOST, "KPNP_REMOTE_KEY": "k"}
        with contextlib.ExitStack() as stack:
            stack.enter_context(mock.patch.object(check_remote, "missing", return_value=""))
            stack.enter_context(mock.patch.object(check_remote, "checkout_files", return_value=([], {"t.py"})))
            stack.enter_context(mock.patch.object(check_remote, "run_step", side_effect=run_step))
            stack.enter_context(mock.patch.object(check_remote, "fetch", return_value=True))
            return check.run_tools(Run("remote-tools", None, "remote-tools"), env), given

    def test_the_remote_tool_tests_pass_and_fail_by_their_phase(self):
        out = f"@@SENT 10.0\n@@START 12.0\n@@BEGIN test\n{self.OUTPUT}@@PHASE test 0 5.00\n@@END 17.5\n"
        step, given = self.remote_run(out)
        self.assertEqual((step.status, given["step"], given["tracked"]), ("ok", "remote-tools", {"t.py"}))
        self.assertEqual(step.phases, {"wait": 2.0, "send": 1.5, "test": 5.0})
        self.assertEqual(step.seconds, 7.0)  # the whole command less the wait for the host
        failing = out.replace("@@PHASE test 0", "@@PHASE test 1").replace("OK\n", "FAILED (failures=1)\n")
        failed, _ = self.remote_run(failing)
        self.assertEqual(failed.status, "FAILED")
        self.assertIn("reproduce: python tools/check.py --presets remote-tools", failed.detail)
        partial = out.replace("test_two (test_b.B.test_two) ... ok\n", "")
        self.assertIn("no test of test_b passed", self.remote_run(partial)[0].detail)
        self.assertEqual(self.remote_run("@@SENT 1.0\nkilled\n")[0].status, "FAILED")  # the phase never ended


class RemoteSteps(Case):
    """A remote step is one ssh command: the checkout goes as a tar on its input, and one script runs on the host
    under its job runner, on a tree kept there for the checkout and the step."""

    run_gcc = Run("remote-gcc", Preset("gcc", None, None, "gcc"), "remote")
    OUT = (
        "@@SENT 100.0\n@@START 130.0\n@@COLD 1\n@@BEGIN configure\nconfigured\n@@PHASE configure 0 1.50\n"
        "@@BEGIN build\nbuilt\n@@PHASE build 0 2.25\n@@BEGIN test\n 1/2 Test  #1: a ....   Passed    0.50 sec\n"
        " 2/2 Test  #2: b ....   Passed    3.50 sec\n@@PHASE test 0 4.00\n@@BEGIN subjects\nok\n"
        "@@PHASE subjects 0 0.75\n@@FUZZ fuzz_reader\n@@FUZZ fuzz_header\n@@END 140.0\n"
    )

    def setUp(self):
        super().setUp()
        windows = mock.patch.object(check, "HOST", "Windows")  # remote steps are a Windows host's
        windows.start()
        self.addCleanup(windows.stop)
        self.key = os.path.join(scratch(self), "id_test")  # outside the root: it must not be sent
        touch(self.key)
        self.env = {"KPNP_REMOTE": HOST, "KPNP_REMOTE_KEY": self.key}

    def lines(self, skip_slow=False, fuzz=()):
        commands = check.remote_commands("gcc", 8, skip_slow)
        slow = check.ONLY_SLOW if skip_slow else None
        return check_remote.lane_lines(self.env, self.root, "remote-gcc", commands, slow, fuzz)

    def test_the_settings(self):
        self.assertTrue(check_remote.unset({}))
        self.assertFalse(check_remote.unset(self.env))
        self.assertEqual(check_remote.missing({}), "KPNP_REMOTE is not set")
        self.assertIn("not user@host", check_remote.missing({"KPNP_REMOTE": "-oProxyCommand=x"}))
        self.assertEqual(check_remote.missing({"KPNP_REMOTE": HOST}), "KPNP_REMOTE_KEY is not set")
        gone = {**self.env, "KPNP_REMOTE_KEY": os.path.join(self.root, "none")}
        self.assertIn("KPNP_REMOTE_KEY names no file", check_remote.missing(gone))
        with mock.patch.object(check_remote.shutil, "which", return_value="ssh"):
            self.assertEqual(check_remote.missing(self.env), "")
            self.assertEqual(check_remote.missing({**self.env, "KPNP_REMOTE_DIR": "work/kpnp-checks"}), "")
            for bad in ("../elsewhere", "a b", "/abs", "x/../y", "$(id)"):
                self.assertIn("KPNP_REMOTE_DIR", check_remote.missing({**self.env, "KPNP_REMOTE_DIR": bad}), bad)
        with mock.patch.object(check_remote.shutil, "which", return_value=None):
            self.assertEqual(check_remote.missing(self.env), "ssh is not on PATH")

    def test_the_ssh_command(self):
        argv = check_remote.ssh_argv(self.env, "true")
        self.assertEqual(argv[:3], ["ssh", "-i", self.key])
        self.assertIn("BatchMode=yes", argv)  # never a prompt: a key that needs one fails the step
        self.assertEqual(argv[-2:], [HOST, "true"])

    def test_the_key_is_stable_for_one_checkout_on_one_machine(self):
        key = check_remote.key(self.root)
        self.assertRegex(key, r"^[0-9a-f]{12}$")
        self.assertEqual(check_remote.key(self.root.replace("\\", "/")), key)
        self.assertEqual(check_remote.key(os.path.join(self.root, "sub", "..")), key)
        self.assertNotEqual(check_remote.key(os.path.join(self.root, "other")), key)
        if os.name == "nt":
            self.assertEqual(check_remote.key(self.root.upper()), key)  # drive letter and folder case do not matter
        with mock.patch.object(check_remote.platform, "node", return_value="another-machine"):
            self.assertNotEqual(check_remote.key(self.root), key)
        self.assertEqual(
            check_remote.step_expr(self.env, self.root, "remote-gcc"), f"$HOME/.cache/kpnp-checks/{key}/remote-gcc"
        )
        env = {**self.env, "KPNP_REMOTE_DIR": "work/checks"}
        self.assertEqual(
            check_remote.shown_tree(env, self.root, "gcc-shared"), f"{HOST}:~/work/checks/{key}/gcc-shared/tree"
        )

    def git(self, *args):
        subprocess.run(["git", "-C", self.root, "-c", "core.autocrlf=false", *args], capture_output=True, check=True)

    def checkout(self):
        """The root as a git checkout: tracked files (one executable, one deleted here), an untracked file and ignored
        ones. Skips without git."""
        if not shutil.which("git"):
            self.skipTest("no git on this host")
        self.git("init", "-q")
        for name, text in ((".gitignore", "build/\n*.log\n"), ("src/a.c", "int a;\n"), ("tools/run.sh", "true\n")):
            touch(os.path.join(self.root, *name.split("/")), text)
        touch(os.path.join(self.root, "gone.c"))
        self.git("add", "-A")
        self.git("update-index", "--chmod=+x", "tools/run.sh")
        os.remove(os.path.join(self.root, "gone.c"))  # still tracked, deleted here: not sent
        touch(os.path.join(self.root, "new.c"))  # untracked, not ignored: sent
        touch(os.path.join(self.root, "build", "x.o"))  # ignored: not sent
        touch(os.path.join(self.root, "notes.log"))

    def test_the_files_sent_are_the_checkout_as_git_sees_it(self):
        self.checkout()
        files, tracked = check_remote.checkout_files(self.root)
        self.assertEqual(
            files,
            [
                (".gitignore", False),
                ("CMakePresets.json", False),
                ("new.c", False),
                ("src/a.c", False),
                ("tools/run.sh", True),
            ],
        )
        self.assertEqual(tracked, {".gitignore", "CMakePresets.json", "src/a.c", "tools/run.sh"})
        with self.assertRaises(check_remote.RemoteError):
            check_remote.checkout_files(scratch(self))  # not a git checkout

    def test_the_tar_carries_the_files_their_list_and_the_script(self):
        self.checkout()
        files, tracked = check_remote.checkout_files(self.root)
        path = os.path.join(self.root, "build", "step.tar.gz")
        self.assertEqual(check_remote.bundle(self.root, path, ["echo hi"], files, tracked), len(files))
        with tarfile.open(path) as tar:
            names = tar.getnames()
            self.assertEqual(sorted(n for n in names if n.startswith("src/")), ["src/" + p for p, _ in files])
            self.assertEqual(tar.extractfile("meta/files").read().decode().split("\0"), [p for p, _ in files])
            self.assertEqual(set(tar.extractfile("meta/tracked").read().decode().split("\0")), tracked)
            self.assertEqual(tar.extractfile("meta/run.sh").read(), b"echo hi\n")
            self.assertEqual(tar.getmember("src/tools/run.sh").mode, 0o755)
            self.assertEqual(tar.getmember("src/src/a.c").mode, 0o644)
            stat = os.stat(os.path.join(self.root, "src", "a.c"))
            self.assertEqual(
                int(tar.getmember("src/src/a.c").mtime), int(stat.st_mtime)
            )  # an unchanged file is not rebuilt
        check_remote.bundle(self.root, path, ["true"], files)
        with tarfile.open(path) as tar:
            self.assertNotIn("meta/tracked", tar.getnames())  # only the tool tests' step builds a git index

    def test_the_remote_command_unpacks_removes_what_is_gone_and_holds(self):
        text = check_remote.bootstrap(self.env, self.root, "remote-gcc")
        self.assertNotIn("\n", text)
        self.assertIn(f'd="{check_remote.step_expr(self.env, self.root, "remote-gcc")}"', text)
        self.assertIn('cat > "$d/in.tar.gz"', text)  # kept, so that its member list is read before unpacking
        self.assertIn('tar -xzf "$d/in.tar.gz" -C "$d"', text)
        self.assertIn("comm -z -23 ../meta/present -", text)  # files that are gone here are removed there
        self.assertIn(check_remote.NO_KP_RUN, text)
        self.assertIn("KPNP_SSH_PID=$PPID", text)
        self.assertLess(text.index("@@SENT"), text.index("exec kp-run"))
        hold = "exec kp-run hold --weight light --name kpnp-remote-gcc --memory 3G --"
        limit = f"timeout -k {check_remote.KILL_GRACE} {check_remote.LIMIT_MIN}"
        self.assertTrue(text.endswith(f'{hold} {limit} bash "$d/meta/run.sh" < /dev/null'), text)
        self.assertIn("--unlink-first --recursive-unlink", text)  # a file and a folder may swap places

    def test_the_script_has_a_time_limit_sized_from_the_estimate_and_ssh_notices_a_dead_link(self):
        """A remote script that hangs must not hold a slot without end, whatever the state of the connection."""
        self.assertEqual(check_remote.time_limit(0), check_remote.LIMIT_MIN)
        self.assertEqual(check_remote.time_limit(90), check_remote.LIMIT_MIN)  # the floor: a cold build is long
        self.assertEqual(check_remote.time_limit(600), 6000)
        self.assertIn(" timeout -k 30 6000 bash ", check_remote.bootstrap(self.env, self.root, "s", 6000))
        opts = check.Options(expected={"remote-gcc": 400})
        self.assertEqual(check.remote_limit(self.run_gcc, opts), 4000)
        self.assertEqual(check.remote_limit(self.run_gcc, opts, 100), 5000)  # the fuzz time is added
        self.assertEqual(check.remote_limit(self.run_gcc, check.Options()), check_remote.LIMIT_MIN)  # the default
        argv = check_remote.ssh_argv(self.env, "true")
        self.assertIn("ServerAliveInterval=15", argv)
        self.assertIn("ServerAliveCountMax=3", argv)

    def test_every_script_ends_with_the_peak_memory_of_its_scope(self):
        for lines in (self.lines(), check_remote.tools_lines(self.env, self.root, "t", ["true"])):
            text = "\n".join(lines)
            self.assertIn("/memory.peak", text)
            self.assertIn("end() { peak;", text)
        self.assertEqual(check_remote.memory_peak("x\n@@MEMPEAK 1234\n@@END 5.0\n"), 1234)
        self.assertIsNone(check_remote.memory_peak("no marker\n"))

    @unittest.skipUnless(
        os.name == "posix" and all(shutil.which(t) for t in ("sh", "bash", "git", "tar", "comm", "find")),
        "the remote side needs a POSIX shell with GNU tools",
    )
    def test_the_remote_side_on_a_real_shell(self):
        """The remote command and a script, run here against a stand-in for kp-run that runs the command it holds:
        the files arrive, a file that is gone here goes there, the tool tests' git index lists the tracked files."""
        self.checkout()
        home = scratch(self)
        tools = os.path.join(home, "bin")
        touch(os.path.join(tools, "kp-run"), '#!/bin/sh\nwhile [ "$1" != "--" ]; do shift; done; shift; exec "$@"\n')
        os.chmod(os.path.join(tools, "kp-run"), 0o755)
        env = {**os.environ, "HOME": home, "PATH": tools + os.pathsep + os.environ.get("PATH", "")}
        lines = [*check_remote.header(self.env, self.root, "s"), "ls tools", "git ls-files"]
        folder = os.path.join(home, ".cache", "kpnp-checks", check_remote.key(self.root), "s")

        def send():
            files, tracked = check_remote.checkout_files(self.root)
            path = os.path.join(scratch(self), "s.tar.gz")
            check_remote.bundle(self.root, path, lines, files, tracked)
            with open(path, "rb") as f:
                return subprocess.run(
                    ["sh", "-c", check_remote.bootstrap(self.env, self.root, "s")],
                    stdin=f,
                    env=env,
                    capture_output=True,
                    text=True,
                    timeout=60,
                    check=False,
                )

        done = send()
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        self.assertEqual(sorted(check_remote.stamps(done.stdout)), ["END", "SENT", "START"])
        self.assertIn("run.sh", done.stdout)
        self.assertTrue(os.path.isfile(os.path.join(folder, "src", "new.c")))
        self.assertFalse(os.path.exists(os.path.join(folder, "src", "build")))
        with open(os.path.join(folder, "..", "ROOT"), encoding="utf-8") as f:
            self.assertEqual(f.read(), f"{check_remote.node()}\t{self.root}\n")
        os.remove(os.path.join(self.root, "new.c"))
        os.remove(os.path.join(self.root, "tools", "run.sh"))
        self.git("rm", "-q", "--cached", "tools/run.sh")
        done = send()
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        self.assertFalse(os.path.exists(os.path.join(folder, "src", "new.c")))
        self.assertFalse(os.path.exists(os.path.join(folder, "src", "tools")))  # the folder it left empty too
        listed = done.stdout.split("@@START", 1)[1]
        self.assertIn("src/a.c", listed)
        self.assertNotIn("tools/run.sh", listed)
        # a file replaced by a folder of the same name, and a folder by a file: neither breaks the send
        os.remove(os.path.join(self.root, "src", "a.c"))
        touch(os.path.join(self.root, "src", "a.c", "inner.c"), "int i;\n")  # was a file, is a folder
        shutil.rmtree(os.path.join(self.root, "tools"))  # the folder run.sh left, empty but still here
        touch(os.path.join(self.root, "tools"), "now a file\n")  # was a folder, is a file
        done = send()
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        self.assertTrue(os.path.isfile(os.path.join(folder, "src", "src", "a.c", "inner.c")))
        self.assertTrue(os.path.isfile(os.path.join(folder, "src", "tools")))
        shutil.rmtree(os.path.join(self.root, "src", "a.c"))  # and back again
        touch(os.path.join(self.root, "src", "a.c"), "int a;\n")
        os.remove(os.path.join(self.root, "tools"))
        touch(os.path.join(self.root, "tools", "sub", "t.sh"))
        done = send()
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        self.assertTrue(os.path.isfile(os.path.join(folder, "src", "src", "a.c")))
        self.assertTrue(os.path.isfile(os.path.join(folder, "src", "tools", "sub", "t.sh")))

    @unittest.skipUnless(os.name == "posix" and shutil.which("bash"), "needs bash")
    def test_the_fuzz_block_runs_at_most_the_cap_at_once(self):
        """Twelve stand-in binaries that each record how many are running: never more than the cap."""
        home = scratch(self)
        tree = os.path.join(home, "tree")
        names = [f"fuzz_{i}" for i in range(12)]
        for n in names:
            touch(os.path.join(tree, "bin", n))
        count = os.path.join(home, "count")
        body = [  # each binary adds a file named by its own process ($$ would name the script's shell, the same for
            # all), waits (at most 5 s) for a second one, records how many there are and removes its file: a block that
            # runs them together shows an overlap however slow the machine
            f'mkdir -p "{count}"; : > "{count}/$BASHPID"; i=0;'
            f' while [ "$(ls "{count}" | wc -l)" -lt 2 ] && [ $i -lt 50 ]; do sleep 0.1; i=$((i + 1)); done;'
            f' ls "{count}" | wc -l >> "{home}/seen"; sleep 0.1; rm "{count}/$BASHPID"'
        ]
        lines = [
            "elapsed() { echo 0; }",
            'phase() { name=$1; shift; "$@"; }',
            f'tree="{tree}"',
            *check_remote.fuzz_block([(n, body) for n in names]),
        ]
        done = subprocess.run(["bash", "-c", "\n".join(lines)], capture_output=True, text=True, timeout=60, check=False)
        self.assertEqual(done.returncode, 0, done.stderr)
        with open(os.path.join(home, "seen"), encoding="utf-8") as f:
            seen = [int(x) for x in f.read().split()]
        self.assertEqual(len(seen), 12)
        self.assertLessEqual(max(seen), check_remote.FUZZ_AT_ONCE)
        self.assertGreater(max(seen), 1)  # and they do overlap
        self.assertEqual(done.stdout.count("@@FUZZEND"), 12)

    @unittest.skipUnless(os.name == "posix" and shutil.which("bash"), "needs bash")
    def test_the_scripts_are_valid_bash(self):
        fuzz = [("fuzz_reader", check.fuzz_lines("fuzz_reader", 5, "$tree", self.root, '"$tree/fuzz-artifacts/"'))]
        tools = check_remote.tools_lines(self.env, self.root, "t", ["python3", "-V"], [("d", ["true"])])
        for lines in (self.lines(), self.lines(skip_slow=True, fuzz=fuzz), tools):
            done = subprocess.run(["bash", "-n"], input="\n".join(lines), capture_output=True, text=True, check=False)
            self.assertEqual(done.returncode, 0, done.stderr)
        one_line = (  # the commands sent as one line, run by the remote user's shell
            check_remote.bootstrap(self.env, self.root, "s"),
            check_remote.fetch_command(self.env, self.root, "s"),
            "; ".join(check_remote.kill_lines(self.env, self.root)),
        )
        for text in one_line:
            done = subprocess.run(["sh", "-n", "-c", text], capture_output=True, text=True, check=False)
            self.assertEqual(done.returncode, 0, f"{text}\n{done.stderr}")

    def test_the_script_runs_the_phases_on_the_steps_tree(self):
        lines = self.lines()
        text = "\n".join(lines)
        self.assertIn('d="' + check_remote.step_expr(self.env, self.root, "remote-gcc") + '"', lines)
        self.assertIn('tree="$d/tree"', lines)
        self.assertIn('cd "$d/src" || exit 1', lines)
        self.assertIn("CMAKE_BUILD_PARALLEL_LEVEL=8", text)
        self.assertIn('phase configure cmake --preset gcc -B "$tree" || exit $?', lines)
        self.assertIn("phase build build_all || exit $?", lines)
        self.assertIn(
            'build_all() { cmake --build "$tree" && '
            '{ cmake --build "$tree" --target kpnp_prebuild -- -k 0 || true; }; }',
            lines,
        )
        test = "phase test ctest --test-dir \"$tree\" --output-on-failure --no-tests=error --parallel 8 -LE '^tools$'"
        self.assertIn(test + " || exit $?", lines)
        self.assertIn('phase subjects python3 tools/check_subjects.py --build "$tree"$not_run; subjects=$?', lines)
        self.assertLess(text.index('rm -f "$tree"/junit/*.xml'), text.index("phase test"))
        self.assertLess(text.index("@@START"), text.index('cd "$d/src"'))
        self.assertIn("KPNP_SSH_PID", text)  # a script that only starts after its session ended exits at once
        self.assertNotIn("-N -L", text)
        self.assertNotIn("fuzz_all", text)
        self.assertEqual(lines[-1], "exit $subjects")

    def test_the_quick_tier_names_the_slow_tests_to_the_subjects_check(self):
        text = "\n".join(self.lines(skip_slow=True))
        self.assertIn("-LE '^(tools|slow)$'", text)
        self.assertIn("ctest --test-dir \"$tree\" -N -L '^slow$'", text)
        self.assertLess(text.index("-N -L"), text.index("phase test"))

    def test_the_slow_list_takes_each_name_as_its_first_word(self):
        """ctest -N lists a disabled test as "Test #12: name (Disabled)": the lane keeps the name alone, so the
        subjects check is not given "(Disabled)" as a word of its own."""
        text = "\n".join(self.lines(skip_slow=True))
        self.assertIn(shlex.quote(check_remote.SLOW_NAME_SED), text)
        sed = shutil.which("sed")
        if sed is None:
            self.skipTest("no sed on this host")
        listing = (
            "Test project /t\n  Test  #3: peer.loop\n  Test #12: peer.pair.demo (Disabled)\n"
            "  Test #13: peer.pair.restart\n\nTotal Tests: 3\n"
        )
        out = subprocess.run(
            [sed, "-n", check_remote.SLOW_NAME_SED], input=listing, capture_output=True, text=True, check=True
        ).stdout
        self.assertEqual(out.splitlines(), ["peer.loop", "peer.pair.demo", "peer.pair.restart"])

    def test_the_fuzz_binaries_run_at_the_end_of_the_clang_fuzz_script(self):
        fuzz = [(n, ["true"]) for n in ("fuzz_a", "fuzz_b")]
        text = "\n".join(self.lines(fuzz=fuzz))
        self.assertLess(text.index("phase subjects"), text.index("phase fuzz fuzz_all"))
        self.assertIn('if [ -f "$tree/bin/fuzz_a" ]; then (', text)
        self.assertIn(') > "$fz/fuzz_b.log" 2>&1 & fi', text)
        self.assertIn("for n in fuzz_a fuzz_b; do", text)
        self.assertIn(f"-ge {check_remote.FUZZ_AT_ONCE} ]; do wait -n; done", text)  # at most N at a time
        self.assertEqual(check_remote.FUZZ_AT_ONCE, 8)
        run = check.Run("clang-fuzz", Preset("clang-fuzz", "Linux", None, "clang"), "remote")
        touch(os.path.join(self.root, "fuzz", "cmake", "a.cmake"), "kpnp_add_fuzz(NAME a SOURCES a.c)\n")
        self.assertEqual(check.remote_fuzz(run, check.Options(tier="quick")), [])
        self.assertEqual(check.remote_fuzz(self.run_gcc, check.Options()), [])
        [(name, body)] = check.remote_fuzz(run, check.Options(fuzz_seconds=7))
        self.assertEqual(name, "fuzz_a")
        self.assertIn('-max_total_time=7 -max_len=4096 -artifact_prefix="$tree/fuzz-artifacts/"', body[-1])

    def test_markers_are_read_back(self):
        phases, cold, fuzz = check_remote.lane_markers(self.OUT)
        self.assertEqual((phases["build"], cold, fuzz), ((0, 2.25), True, ["fuzz_reader", "fuzz_header"]))
        self.assertEqual(check_remote.lane_markers("nothing")[1:], (None, []))
        self.assertEqual(check_remote.phase_output(self.OUT, "build"), "built\n")
        self.assertEqual(check_remote.transfer_times(self.OUT, 42.0), {"wait": 30.0, "send": 2.0})
        self.assertEqual(check_remote.transfer_times("@@SENT 1.0\n", 5.0), {})
        out = (
            "@@FUZZBEGIN fuzz_a\nINFO: Done\n@@FUZZEND fuzz_a 0 30.10\n"
            "@@FUZZBEGIN fuzz_b\ncrash\n@@FUZZEND fuzz_b 77 3.00\n"
        )
        self.assertEqual(
            check_remote.fuzz_outcomes(out), {"fuzz_a": (0, 30.1, "INFO: Done\n"), "fuzz_b": (77, 3.0, "crash\n")}
        )

    def test_a_passing_step_gives_the_preset_and_subjects_steps_with_the_send_and_the_wait(self):
        steps = check.remote_lane_steps(self.run_gcc, check_proc.Result(0, 42.0, self.OUT), "repeat")
        self.assertEqual([(s.name, s.status) for s in steps], [("remote-gcc", "ok"), ("subjects remote-gcc", "ok")])
        phases = {"send": 2.0, "wait": 30.0, "configure": 1.5, "build": 2.25, "test": 4.0}
        self.assertEqual(steps[0].phases, phases)
        self.assertEqual((steps[0].seconds, steps[0].cold, steps[0].slowest[0]), (42.0 - 30.0 - 0.75, True, ["b", 3.5]))
        self.assertIn("wait 30.0 s", steps[0].detail)
        self.assertEqual((steps[1].seconds, steps[1].phases), (0.75, {"subjects": 0.75}))

    def test_a_failing_phase_stops_the_step_with_its_own_output(self):
        out = (
            "@@SENT 1\n@@START 1\n@@COLD 0\n@@BEGIN configure\nok\n@@PHASE configure 0 1.0\n@@BEGIN build\nerror: x.c\n"
        )
        steps = check.remote_lane_steps(self.run_gcc, check_proc.Result(2, 5.0, out + "@@PHASE build 2 3.0\n"), "again")
        self.assertEqual([(s.name, s.status) for s in steps], [("remote-gcc", "FAILED")])
        for text in ("build exit 2", "error: x.c", "reproduce: again"):
            self.assertIn(text, steps[0].detail)
        self.assertEqual((steps[0].phases["build"], steps[0].cold), (3.0, False))

    def test_a_failing_subjects_check_fails_its_own_step_only(self):
        out = self.OUT.replace("@@BEGIN subjects\nok\n@@PHASE subjects 0", "@@BEGIN subjects\nbad\n@@PHASE subjects 1")
        steps = check.remote_lane_steps(self.run_gcc, check_proc.Result(1, 12.0, out), "cmd")
        self.assertEqual([(s.name, s.status) for s in steps], [("remote-gcc", "ok"), ("subjects remote-gcc", "FAILED")])
        self.assertIn("bad", steps[1].detail)

    def remote_lane(self, result, opts=None):
        """run_remote_lane with check_proc.run answering RESULT: (steps, output, the calls, the fetch mock)."""
        calls = []

        def run(command, **kwargs):
            calls.append((command, kwargs))
            return check_proc.Result(*result)

        touch(os.path.join(self.root, "a.c"))
        with contextlib.ExitStack() as stack:
            stack.enter_context(mock.patch.object(check_proc, "run", side_effect=run))
            stack.enter_context(mock.patch.object(check_remote.shutil, "which", return_value="ssh"))
            stack.enter_context(
                mock.patch.object(check_remote, "checkout_files", return_value=([("a.c", False)], set()))
            )
            fetch = stack.enter_context(mock.patch.object(check_remote, "fetch", return_value=True))
            steps, text = check.run_remote_lane(self.run_gcc, self.env, opts or check.Options())
        return steps, text, calls, fetch

    def test_one_ssh_command_sends_the_checkout_and_runs_the_step(self):
        steps, text, calls, fetch = self.remote_lane((0, 42.0, self.OUT))
        self.assertEqual(len(calls), 1)
        command, kwargs = calls[0]
        self.assertEqual(command[:3], ["ssh", "-i", self.key])
        self.assertEqual(command[-2:], [HOST, check_remote.bootstrap(self.env, self.root, "remote-gcc")])
        self.assertEqual(kwargs["stdin"], os.path.join(self.root, "build", "check-logs", "remote-gcc.tar.gz"))
        with tarfile.open(kwargs["stdin"]) as tar:
            self.assertIn("src/a.c", tar.getnames())
            script = tar.extractfile("meta/run.sh").read().decode()
        with open(os.path.join(self.root, "build", "check-logs", "remote-gcc.sh"), encoding="utf-8") as f:
            self.assertEqual(f.read(), script)  # the script sent is kept beside the log
        self.assertEqual([(s.name, s.status) for s in steps], [("remote-gcc", "ok"), ("subjects remote-gcc", "ok")])
        self.assertEqual(text, self.OUT)
        self.assertEqual(
            fetch.call_args[0][2:], ("remote-gcc", os.path.join(self.root, "build", "check-logs", "remote-gcc"))
        )

    def test_an_unreachable_host_or_a_missing_job_runner_fails_the_step_with_a_clear_line(self):
        refused = (255, 20.0, "ssh: connect to host linux-box port 22: Connection timed out\n")
        steps, text, _, fetch = self.remote_lane(refused)
        self.assertEqual((steps[0].status, text, fetch.call_count), ("FAILED", None, 0))
        self.assertTrue(
            steps[0].detail.startswith(f"cannot reach {HOST} over ssh: ssh: connect to host"), steps[0].detail
        )
        steps, _, _, _ = self.remote_lane((127, 1.0, f"{check_remote.NO_KP_RUN}\n"))
        self.assertTrue(steps[0].detail.startswith(f"kp-run is not installed on {HOST}"), steps[0].detail)
        steps, _, _, _ = self.remote_lane((None, 0.0, "cannot start ssh"))
        self.assertEqual((steps[0].status, steps[0].detail), ("FAILED", "cannot start ssh"))

    def test_a_host_found_unreachable_at_the_start_fails_every_remote_step_at_once(self):
        opts = check.Options()
        opts.remote_problem = f"cannot reach {HOST} over ssh: no route"
        steps, _, calls, _ = self.remote_lane((0, 1.0, ""), opts)
        self.assertEqual((steps[0].status, steps[0].detail, calls), ("FAILED", opts.remote_problem, []))

    def test_the_start_of_a_check_stops_leftovers_prunes_and_arms_the_stop(self):
        with mock.patch.object(check_remote.shutil, "which", return_value="ssh"):
            for answer, problem, pruned in (
                (check_proc.Result(0, 0.0, ""), "", 1),
                (check_proc.Result(255, 0.0, "ssh: Could not resolve hostname linux-box\n"), "cannot reach", 0),
                (check_proc.Result(None, 0.0, "timed out"), "cannot reach", 0),
            ):
                check_proc.reset()
                with (
                    mock.patch.object(check_remote, "kill_lanes", return_value=answer) as kill,
                    mock.patch.object(check_remote, "prune", return_value=[]) as prune,
                ):
                    got = check.prepare_remote(self.env)
                    self.assertIn(problem, got)
                    self.assertEqual((kill.call_count, prune.call_count), (1, pruned))
                    check_proc.kill_all()  # the stop registered when the host answered
                    self.assertEqual(kill.call_count, 1 + pruned)
        with mock.patch.object(check_remote, "kill_lanes", side_effect=AssertionError("no host")):
            self.assertEqual(check.prepare_remote({}), "")  # each step says what is missing

    def test_the_stop_names_this_checkouts_folder_and_never_its_own_shell(self):
        lines = check_remote.kill_lines(self.env, self.root)
        text = "; ".join(lines)
        key = check_remote.key(self.root)
        pattern = f".cache/kpnp-checks/[{key[0]}]{key[1:]}/"
        self.assertIn(shlex.quote(pattern), text)
        self.assertIn('systemctl --user stop "$unit"', text)  # the job runner's scope: all a step started
        self.assertIn('pkill -KILL -u "$(id -u)" -f', text)  # this user's processes only
        self.assertLess(text.index("pkill -TERM"), text.index("pkill -KILL"))  # kp-run hold clears its status file
        self.assertIsNone(re.search(pattern, text))
        self.assertIsNotNone(re.search(pattern, f"bash /home/u/.cache/kpnp-checks/{key}/remote-gcc/meta/run.sh"))

    LISTING = (
        "aaaaaaaaaaaa\tthis-pc\tE:\\work\\kept\nbbbbbbbbbbbb\tthis-pc\tE:\\work\\gone\n"
        "cccccccccccc\tthis-pc\tZ:\\offline\ndddddddddddd\tother-pc\tE:\\work\\gone\n"
        "eeeeeeeeeeee\tTHIS-PC\t/home/u/gone\nnot-a-key\tthis-pc\tE:\\work\\gone\n"
    )

    def test_the_trees_of_this_machines_checkouts_that_are_gone_are_stale(self):
        folders = {"E:\\", "E:\\work\\kept"}
        # z: is not there and the other machine's checkouts are not this one's to judge: all kept
        stale = check_remote.stale_keys(self.LISTING, "this-pc", isdir=lambda p: p in folders)
        self.assertEqual(stale, ["bbbbbbbbbbbb", "eeeeeeeeeeee"])
        self.assertEqual(check_remote.stale_keys(self.LISTING, "this-pc", isdir=lambda p: True), [])

    def test_pruning_removes_only_the_stale_keys(self):
        calls = []

        def call(env, lines, timeout=90):
            calls.append(lines)
            return check_proc.Result(0, 0.1, self.LISTING)

        folders = {"E:\\", "E:\\work\\kept", "/home/u/gone"}
        with (
            mock.patch.object(check_remote, "call", side_effect=call),
            mock.patch.object(check_remote, "node", return_value="this-pc"),
        ):
            self.assertEqual(check_remote.prune(self.env, isdir=lambda p: p in folders), ["bbbbbbbbbbbb"])
            self.assertEqual(calls[1], ['rm -rf "$HOME/.cache/kpnp-checks/bbbbbbbbbbbb"'])
            calls.clear()
            check_remote.prune(self.env, isdir=lambda p: True)
        self.assertEqual(len(calls), 1)  # nothing stale: nothing removed

    def test_clean_removes_this_checkouts_folder(self):
        calls = []

        def call(env, lines, timeout=90):
            calls.append(lines)
            return check_proc.Result(0, 0.1, "")

        with (
            mock.patch.object(check_remote, "call", side_effect=call),
            mock.patch.object(check_remote.shutil, "which", return_value="ssh"),
        ):
            status, lines = check_remote.clean(self.env, self.root)
        self.assertEqual((status, calls), (0, [[f'rm -rf "{check_remote.checkout_expr(self.env, self.root)}"']]))
        self.assertIn("removed the remote trees of this checkout", lines[0])
        self.assertEqual(check_remote.clean({}, self.root), (1, ["check: KPNP_REMOTE is not set"]))

    def test_where_names_every_tree(self):
        runs = [*check.plan_tools("Windows"), *check.plan_runs([Preset("gnu", None, None, "gcc")], "Windows")]
        out = io.StringIO()
        with contextlib.redirect_stdout(out), mock.patch.object(check, "HOST", "Windows"):
            check.print_where(runs, self.env)
        lines = out.getvalue().splitlines()
        self.assertEqual(len(lines), 2)
        self.assertIn(os.path.join("build", "gnu-Windows"), lines[0])
        self.assertIn(f"{HOST}:~/.cache/kpnp-checks/{check_remote.key(self.root)}/remote-gnu/tree", lines[1])

    def test_a_remote_lanes_fuzz_steps_come_from_its_output(self):
        touch(os.path.join(self.root, "fuzz", "cmake", "ab.cmake"), "kpnp_add_fuzz(NAME a)\nkpnp_add_fuzz(NAME b)\n")
        passed = [Step("clang-fuzz", "ok")]
        outcomes = {"fuzz_a": (0, 30.0, "INFO: Done\n"), "fuzz_b": (1, 2.0, "==1==ERROR: AddressSanitizer\n")}
        with mock.patch.object(check, "execute", side_effect=AssertionError("nothing runs here")):
            steps = check.run_fuzz(passed, 30, ["fuzz_a", "fuzz_b"], "t", outcomes)
            self.assertEqual((steps[0].name, steps[0].status, steps[0].seconds), ("fuzz fuzz_a", "ok", 30.0))
            self.assertEqual(steps[1].status, "FAILED")
            self.assertIn("AddressSanitizer", steps[1].detail)
            with open(check.lane_log("fuzz fuzz_b"), encoding="utf-8") as f:
                self.assertIn("AddressSanitizer", f.read())
            lost = check.run_fuzz(passed, 30, ["fuzz_a", "fuzz_b"], "t", {"fuzz_a": outcomes["fuzz_a"]})
        self.assertEqual((lost[1].status, lost[1].detail), ("FAILED", "the clang-fuzz lane's script did not run it"))


class Locks(Case):
    """The machine's lock and the tree's lock are held by the operating system, so they cannot go stale."""

    def setUp(self):
        super().setUp()
        self.path = os.path.join(self.root, "lock", "check.lock")
        self.alive = lambda pid, start=None: True

    def test_a_held_lock_refuses_another_handle_and_names_the_holder(self):
        first, second = check_lock.OsLock(self.path), check_lock.OsLock(self.path)
        info = check_lock.holder_info("E:\\a", lambda: 1000)
        self.assertTrue(first.try_acquire(info))
        self.assertFalse(second.try_acquire(info))
        holder = check_lock.read_holder(self.path)
        self.assertEqual((holder["pid"], holder["root"], holder["time"]), (os.getpid(), "E:\\a", 1000))
        first.release()
        self.assertIsNone(check_lock.read_holder(self.path))  # released: nobody is named
        self.assertTrue(second.try_acquire(info))
        second.release()

    def test_a_stale_holder_does_not_block(self):
        """A holder written by a process that is gone holds nothing: the operating system let go of the lock."""
        os.makedirs(os.path.dirname(self.path))
        with open(self.path, "w", encoding="utf-8") as f:
            json.dump({"pid": 2**30, "root": "E:\\gone", "time": 5}, f)
        gone = lambda pid, start=None: False  # noqa: E731
        self.assertIn("stale", check_lock.describe(check_lock.read_holder(self.path), gone, lambda: 65))
        lock = check_lock.OsLock(self.path)
        self.assertTrue(lock.try_acquire({"pid": os.getpid(), "root": "E:\\b", "time": 9}))
        self.assertEqual(check_lock.read_holder(self.path)["root"], "E:\\b")  # replaced, not appended
        lock.release()

    def test_a_lock_dies_with_its_process(self):
        script = (
            "import sys, time; sys.path.insert(0, sys.argv[1]); import check_lock\n"
            "lock = check_lock.OsLock(sys.argv[2])\n"
            "assert lock.try_acquire({'pid': 1})\n"
            "print('held', flush=True); time.sleep(60)\n"
        )
        proc = subprocess.Popen(
            [sys.executable, "-c", script, TOOLS, self.path],
            stdout=subprocess.PIPE,
            text=True,
            stdin=subprocess.DEVNULL,
        )
        self.addCleanup(proc.stdout.close)
        self.addCleanup(proc.kill)
        self.assertEqual(proc.stdout.readline().strip(), "held")
        mine = check_lock.OsLock(self.path)
        self.assertFalse(mine.try_acquire({"pid": 2}))
        proc.kill()
        proc.wait()
        self.assertTrue(mine.try_acquire({"pid": 2}))  # no stale lock after the holder was killed
        mine.release()

    def test_waiting_gives_up_after_the_timeout_and_names_the_holder(self):
        holder = check_lock.OsLock(self.path)
        holder.try_acquire({"pid": 4242, "root": "E:\\other", "time": 1})
        self.addCleanup(holder.release)
        clock = iter(x * 5.0 for x in range(100))
        notes = []
        with self.assertRaises(check_lock.LockTimeout) as caught:
            check_lock.acquire(
                self.path,
                {"pid": 1},
                12,
                notes.append,
                clock=lambda: next(clock),
                sleep=lambda s: None,
                alive=self.alive,
            )
        self.assertIn("pid 4242", str(caught.exception))
        self.assertIn("E:\\other", str(caught.exception))
        self.assertIn("waiting for the check of pid 4242", notes[0])
        self.assertEqual(os.listdir(self.path + ".queue"), [])  # the ticket is gone

    def test_a_free_lock_is_taken_at_once(self):
        lock, waited = check_lock.acquire(self.path, {"pid": os.getpid()}, 5, lambda m: None)
        self.assertLess(waited, 1)
        lock.release()

    def test_checks_run_in_the_order_they_asked(self):
        folder = self.path + ".queue"
        older = check_lock.make_ticket(folder, clock=lambda: 100)
        mine = check_lock.make_ticket(folder, clock=lambda: 200)
        self.assertEqual(len(check_lock.tickets_ahead(folder, mine, self.alive)), 1)
        self.assertEqual(check_lock.tickets_ahead(folder, older, self.alive), [])
        # the older ticket's process is gone: it is ignored, and its file removed
        self.assertEqual(check_lock.tickets_ahead(folder, mine, lambda pid, start=None: False), [])
        self.assertFalse(os.path.exists(older))

    def test_a_reused_process_id_does_not_hold_the_queue(self):
        folder = self.path + ".queue"
        older = check_lock.make_ticket(folder, clock=lambda: 100)
        mine = check_lock.make_ticket(folder, clock=lambda: 200)
        with open(older, "w", encoding="utf-8") as f:
            json.dump(
                {"pid": os.getpid(), "start": check_proc.pid_start(os.getpid()) + 12345}, f
            )  # another process, same id
        self.assertEqual(check_lock.tickets_ahead(folder, mine), [])
        self.assertTrue(check_proc.pid_alive(os.getpid()))
        self.assertFalse(check_proc.pid_alive(os.getpid(), check_proc.pid_start(os.getpid()) + 1))

    def test_the_tree_lock_is_refused_while_held_and_never_waited_for(self):
        root = os.path.join(self.root, "tree")
        held, _, status, _ = check.lock_checks(root, False, 0)
        self.assertEqual((status, len(held)), (None, 1))
        _, _, status, message = check.lock_checks(root, True, 5)
        self.assertEqual(status, check_lock.TREE_BUSY_EXIT)
        self.assertIn("already being checked", message)
        held[0].release()
        again = check.lock_checks(root, False, 0)
        self.assertIsNone(again[2])
        again[0][0].release()

    def test_no_wait_still_takes_the_tree_lock_but_not_the_machines(self):
        root = os.path.join(self.root, "tree")
        machine = os.path.join(self.root, "state", "check.lock")
        locks, waited, status, _ = check.lock_checks(root, False, 0)
        self.assertEqual((len(locks), waited, status, os.path.exists(machine)), (1, 0.0, None, False))
        locks[0].release()
        locks, _, status, _ = check.lock_checks(root, True, 5)
        self.assertEqual((len(locks), status, os.path.exists(machine)), (2, None, True))
        for lock in locks:
            lock.release()

    def test_a_timeout_has_its_own_status_and_lets_go_of_the_tree(self):
        root = os.path.join(self.root, "tree")
        held = check_lock.OsLock(os.path.join(self.root, "state", "check.lock"))
        self.assertTrue(held.try_acquire({"pid": os.getpid(), "root": "E:\\x", "time": 1}))
        self.addCleanup(held.release)
        locks, _, status, message = check.lock_checks(root, True, 0, announce=lambda m: None)
        self.assertEqual((locks, status), ([], check_lock.LOCK_TIMEOUT_EXIT))
        self.assertIn("gave up", message)
        self.assertNotEqual(check_lock.LOCK_TIMEOUT_EXIT, check_lock.TREE_BUSY_EXIT)
        again = check.lock_checks(root, False, 0)  # the tree lock was released on the way out
        self.assertIsNone(again[2])
        again[0][0].release()


class Tiers(Case):
    """static, quick and full: when quick becomes full, what each runs, and the stamp of a full pass."""

    def test_what_makes_quick_full(self):
        for path in (
            "CMakeLists.txt",
            "tests/CMakeLists.txt",
            "fuzz/CMakeLists.txt",
            "fuzz/cmake/reader.cmake",
            "fuzz/corpus/reader/seeds.txt",
            "CMakePresets.json",
            "cmake/kpnp_testing.cmake",
            "tests/cmake/tools.cmake",
            "tools/check.py",
            "tools/tests/test_check.py",
            "src/platform/clock_win32.c",
            "src/net/socket_posix.c",
            "src/win32/x.c",
        ):
            with self.subTest(path):
                self.assertEqual(check.escalation_reason([path]), f"{path} changed")

    def test_what_leaves_quick_alone(self):
        paths = ["src/codec/frame.c", "include/kpnp/frame.h", "tests/unit/test_frame.c", "tests/subjects/frame.json"]
        self.assertEqual(check.escalation_reason(paths), "")
        self.assertEqual(check.escalation_reason([]), "")
        self.assertEqual(check.escalation_reason([*paths, "tools/check.py"]), "tools/check.py changed")

    def test_when_git_cannot_say_quick_is_full(self):
        self.assertIn("git could not say", check.escalation_reason(None))
        with mock.patch.object(check, "git_run", return_value=None):
            self.assertIsNone(check.changed_files())

    def test_changed_files_are_the_working_tree_and_the_branch(self):
        status = " M src/a.c\0?? new.py\0R  tools/old.py\0src/moved.py\0C  src/copy.c\0tools/source.c\0"
        answers = {
            ("status", "--porcelain", "-z", "--untracked-files=all"): status,
            ("rev-parse", "--verify", "--quiet", "main"): "abc",
            ("diff", "--name-only", "--no-renames", "-z", "main...HEAD"): "src/b.c\0CMakeLists.txt\0",
        }

        def git_run(*args, raw=False):
            return answers.get(args)

        with mock.patch.object(check, "git_run", side_effect=git_run):
            paths = check.changed_files()
            self.assertEqual(
                paths,
                sorted(
                    [
                        "src/a.c",
                        "new.py",
                        "tools/old.py",
                        "src/moved.py",
                        "src/copy.c",
                        "tools/source.c",
                        "src/b.c",
                        "CMakeLists.txt",
                    ]
                ),
            )
            # a file renamed out of tools/ is still a change to tools/
            self.assertEqual(check.escalation_reason(["src/moved.py", "tools/old.py"]), "tools/old.py changed")
            answers[("rev-parse", "--verify", "--quiet", "main")] = None  # no main to compare with
            self.assertNotIn("src/b.c", check.changed_files())
            answers[("rev-parse", "--verify", "--quiet", "main")] = "abc"
            del answers[("diff", "--name-only", "--no-renames", "-z", "main...HEAD")]  # the diff failed
            self.assertIsNone(check.changed_files())

    def test_quick_leaves_out_tools_slow_tests_and_libfuzzer(self):
        quick, full = check.Options(tier="quick"), check.Options(tier="full")
        self.assertEqual((quick.skip_slow, quick.fuzz, full.skip_slow, full.fuzz), (True, False, False, True))

    def test_a_lane_runs_metrics_after_clang_and_libfuzzer_after_clang_fuzz_unless_quick(self):
        clang = Run("clang", Preset("clang", None, None, None), "native")
        fuzz = Run("clang-fuzz", Preset("clang-fuzz", None, None, "clang"), "native")
        with contextlib.ExitStack() as stack:
            stack.enter_context(
                mock.patch.object(check, "run_preset", side_effect=lambda r, **kw: (Step(r.step, "ok"), []))
            )
            stack.enter_context(mock.patch.object(check, "run_subjects", side_effect=lambda b, n, nr: Step(n, "ok")))
            stack.enter_context(mock.patch.object(check, "run_metrics", return_value=Step("metrics", "ok")))
            libfuzzer = stack.enter_context(mock.patch.object(check, "run_fuzz", return_value=[Step("fuzz", "ok")]))
            self.assertEqual(
                [s.name for s in check.run_lane(clang, check.Options())], ["clang", "subjects clang", "metrics"]
            )
            self.assertEqual(
                [s.name for s in check.run_lane(fuzz, check.Options(tier="quick"))],
                ["clang-fuzz", "subjects clang-fuzz"],
            )
            self.assertEqual(libfuzzer.call_count, 0)
            self.assertEqual(
                [s.name for s in check.run_lane(fuzz, check.Options())], ["clang-fuzz", "subjects clang-fuzz", "fuzz"]
            )

    def test_fuzzing_waits_for_its_preset_and_runs_the_binaries_at_once(self):
        self.assertEqual(check.run_fuzz([], 5)[0].status, "FAILED")
        self.assertEqual(check.run_fuzz([Step("clang-fuzz", "skipped", "x")], 5)[0].status, "skipped")
        passed = [Step("clang-fuzz", "ok")]
        self.assertEqual(check.run_fuzz(passed, 5)[0].status, "ok")  # nothing registered yet
        touch(os.path.join(self.root, "fuzz", "cmake", "reader.cmake"))
        self.assertEqual(check.run_fuzz(passed, 5)[0].status, "FAILED")  # registered, not built
        touch(
            os.path.join(self.root, "fuzz", "cmake", "ab.cmake"),
            "kpnp_add_fuzz(NAME a SOURCES a.c)\nkpnp_add_fuzz(\n\tNAME b SOURCES b.c)\n",
        )
        barrier = threading.Barrier(2, timeout=10)

        def execute(command, name, **kwargs):
            barrier.wait()  # both are running together, or the barrier times out
            return Step(name, "ok")

        with mock.patch.object(check, "execute", side_effect=execute):
            steps = check.run_fuzz(passed, 5, ["fuzz_a", "fuzz_b"], "t")
        self.assertEqual([s.name for s in steps], ["fuzz fuzz_a", "fuzz fuzz_b"])

    def test_fuzzing_runs_only_the_targets_the_tree_registers(self):
        passed = [Step("clang-fuzz", "ok")]
        touch(
            os.path.join(self.root, "fuzz", "cmake", "a.cmake"),
            "# kpnp_add_fuzz(NAME c)\nkpnp_add_fuzz(NAME a SOURCES fuzz_a.c)\n",
        )
        self.assertEqual(check.fuzz_targets(), {"fuzz_a"})
        ran = []

        def execute(command, name, **kwargs):
            ran.append(name)
            return Step(name, "ok")

        folder = os.path.join(self.root, *check.FUZZ_BIN.split("/"))
        for name in ("fuzz_a", "fuzz_later", "fuzz_a.o"):
            touch(os.path.join(folder, name))
        with mock.patch.object(check, "execute", side_effect=execute):
            from_tree = check.run_fuzz(passed, 5)
            from_list = check.run_fuzz(passed, 5, ["fuzz_later", "fuzz_a"], "t")
        self.assertEqual([s.name for s in from_tree], ["fuzz fuzz_a"])
        self.assertEqual([s.name for s in from_list], ["fuzz fuzz_a"])
        self.assertEqual(ran, ["fuzz fuzz_a", "fuzz fuzz_a"])

    def test_the_fuzz_target_parser(self):
        cmake = os.path.join(self.root, "fuzz", "cmake")
        touch(
            os.path.join(cmake, "forms.cmake"),
            "#[[ kpnp_add_fuzz(NAME dead) ]]\n#[=[\nkpnp_add_fuzz(NAME dead2)\n]=]\n"
            'kpnp_add_fuzz(NAME "quoted" SOURCES q.c)\n'
            "kpnp_add_fuzz(SOURCES s.c CORPUS c.txt NAME 'single' LABELS x)\n"
            "kpnp_add_fuzz(NAME plain-1 SOURCES p.c)\n",
        )
        self.assertEqual(check.fuzz_targets(), {"fuzz_quoted", "fuzz_single", "fuzz_plain-1"})
        touch(os.path.join(cmake, "nameless.cmake"), "kpnp_add_fuzz(SOURCES n.c)\n")
        with self.assertRaises(ValueError):
            check.fuzz_targets()
        step = check.run_fuzz([Step("clang-fuzz", "ok")], 5)[0]
        self.assertEqual(step.status, "FAILED")
        os.remove(os.path.join(cmake, "nameless.cmake"))
        step = check.run_fuzz([Step("clang-fuzz", "ok")], 5, ["fuzz_quoted"], "t")[0]
        self.assertEqual(step.status, "FAILED")  # registered targets with no binary
        self.assertIn("fuzz_single", step.detail)

    def test_the_fuzz_script(self):
        tree = "$HOME/.cache/kpnp-build/0123456789ab/clang-fuzz-Linux"
        lines = check.fuzz_lines("fuzz_reader", 5, tree, self.root)
        self.assertEqual(lines[:2], ["set -e", f'tree="{tree}"'])
        self.assertEqual(
            lines[-1], '"$tree/bin/fuzz_reader" -max_total_time=5 -max_len=4096 "$tree/fuzz-corpus/reader"'
        )
        touch(os.path.join(self.root, "fuzz", "dict", "reader.txt"))
        self.assertIn("-dict=fuzz/dict/reader.txt", check.fuzz_lines("fuzz_reader", 5, tree, self.root)[-1])
        folder = os.path.join(self.root, "bin")
        for name in ("fuzz_reader", "fuzz_reader.o", "fuzz_header", "reader"):
            touch(os.path.join(folder, name))
        os.makedirs(os.path.join(folder, "fuzz_folder"))
        self.assertEqual(check.fuzz_binaries(folder), ["fuzz_header", "fuzz_reader"])

    def test_the_metrics_gate(self):
        script = os.path.join(self.root, "metrics.py")
        touch(script)
        env = {"KPNP_METRICS_SCRIPT": script}
        for steps, status, text in (
            ([], "FAILED", "the clang preset did not run"),
            ([Step("clang", "FAILED", "exit 1")], "FAILED", "the clang preset did not pass"),
            ([Step("clang", "skipped", "needs a Windows host")], "skipped", "the clang preset was skipped"),
        ):
            step = check.run_metrics(steps, "Linux", env)
            self.assertEqual(step.status, status)
            self.assertIn(text, step.detail)
        passed = [Step("clang", "ok")]
        self.assertEqual(check.run_metrics(passed, "Linux", {}).detail, "KPNP_METRICS_SCRIPT is not set")
        self.assertIn("no compile_commands.json", check.run_metrics(passed, "Linux", env).detail)
        touch(os.path.join(self.root, "build", "clang-Windows", "compile_commands.json"), "[]")
        with mock.patch.object(check, "execute", return_value=Step("metrics", "ok")) as execute:
            check.run_metrics(passed, "Windows", env)
        argv = execute.call_args[0][0]
        self.assertEqual(
            argv[1:], [script, *check.METRICS_ARGS, "--exclude", r"_posix\.c$", "--build-dir", "build/clang-Windows"]
        )

    def state(self, **overrides):
        return {"head": "h", "tree": "T" * 40, "clean": True, **overrides}

    def test_a_stamp_needs_a_passing_full_check_of_a_clean_tree(self):
        def record(**overrides):
            return {"tier": "full", "ok": True, "clean": True, "tree": "T" * 40, "started": "t", **overrides}

        for bad in (record(tier="quick"), record(ok=False), record(clean=False), record(tree="U" * 40)):
            self.assertIsNone(check.stamp_record([bad], "T" * 40))
        good = record(started="late")
        self.assertEqual(check.stamp_record([record(started="early"), good, record(tier="quick")], "T" * 40), good)

    def test_a_run_is_stamped_only_if_the_checkout_did_not_change_during_it(self):
        steps = [Step("gcc", "ok", "", 1.0)]
        before = self.state()
        with mock.patch.object(check, "checkout_state", return_value=before):
            self.assertTrue(check.build_record(steps, 0.0, 1.0, "full", before)["clean"])
        with mock.patch.object(check, "checkout_state", return_value=self.state(tree="U" * 40, head="g")):
            changed = check.build_record(steps, 0.0, 1.0, "full", before)
        self.assertEqual((changed["clean"], changed["tree"]), (False, "T" * 40))  # the state it started from, unstamped
        with mock.patch.object(check, "checkout_state", return_value=before):
            self.assertFalse(check.build_record(steps, 0.0, 1.0, "full", self.state(clean=False))["clean"])

    def test_the_stamp_command_reports_by_exit_status(self):
        out = io.StringIO()
        record = {
            "tier": "full",
            "ok": True,
            "clean": True,
            "tree": "T" * 40,
            "started": "t",
            "wall": 5,
            "host": "Windows",
        }
        with contextlib.redirect_stdout(out):
            with mock.patch.object(check, "git_run", return_value="T" * 40):
                with mock.patch.object(check, "read_history", return_value=[record]):
                    self.assertEqual(check.print_stamp("HEAD"), 0)
                with mock.patch.object(check, "read_history", return_value=[]):
                    self.assertEqual(check.print_stamp("HEAD"), 1)
            with mock.patch.object(check, "git_run", return_value=None):
                self.assertEqual(check.print_stamp("nope"), 2)
        self.assertIn("full check passed for tree TTTTTTTTTTTT", out.getvalue())
        self.assertIn("no passing full check recorded", out.getvalue())

    def run_main(self, args, changed=None):
        """main with the work stubbed: (exit status, output, what run_all was given, the record written or None)."""
        out, seen, records = io.StringIO(), {}, []

        def run_all(runs, opts, report=None):
            seen.update(runs=[r.step for r in runs], tier=opts.tier, remote_required=opts.remote_required)
            return []

        with contextlib.ExitStack() as stack:
            for name, value in (
                ("run_model", Step("model", "ok")),
                ("run_subjects", Step("subjects", "ok")),
                ("run_ruff", []),
            ):
                stack.enter_context(mock.patch.object(check, name, return_value=value))
            stack.enter_context(mock.patch.object(check, "run_all", side_effect=run_all))
            stack.enter_context(mock.patch.object(check, "changed_files", return_value=changed))
            stack.enter_context(mock.patch.object(check, "write_record", side_effect=records.append))
            stack.enter_context(mock.patch.object(check, "checkout_state", return_value=self.state()))
            stack.enter_context(mock.patch.object(check, "lock_checks", return_value=([], 0.0, None, "")))
            stack.enter_context(mock.patch.object(check, "prepare_remote", return_value=""))
            stack.enter_context(contextlib.redirect_stdout(out))
            code = check.main(args)
        return code, out.getvalue(), seen, records[0] if records else None

    def test_quick_stays_quick_when_nothing_special_changed(self):
        code, out, seen, record = self.run_main(["--tier", "quick"], ["src/codec/frame.c"])
        self.assertEqual((code, seen["tier"], record["tier"]), (0, "quick", "quick"))
        self.assertNotIn("tools", seen["runs"])
        self.assertNotIn("remote-tools", seen["runs"])
        self.assertIn("tier quick: not a merge check", out)

    def test_quick_becomes_full_when_a_build_file_changed_or_git_failed(self):
        _, out, seen, record = self.run_main(["--tier", "quick"], ["src/a.c", "cmake/kpnp_compiler.cmake"])
        self.assertEqual((seen["tier"], record["tier"]), ("full", "full"))
        self.assertIn("became full: cmake/kpnp_compiler.cmake changed", out)
        self.assertIn("tools", seen["runs"])
        _, out, seen, _ = self.run_main(["--tier", "quick"], None)
        self.assertEqual(seen["tier"], "full")
        self.assertIn("git could not say", out)

    def test_no_escalate_keeps_quick(self):
        _, out, seen, _ = self.run_main(["--tier", "quick", "--no-escalate"], ["tools/check.py"])
        self.assertEqual(seen["tier"], "quick")
        self.assertNotIn("became full", out)

    def test_every_tier_but_full_says_it_is_not_a_merge_check(self):
        for args, label in (
            (["--tier", "static"], "static"),
            (["--presets", "gcc"], "subset"),
            (["--tier", "quick", "--no-escalate"], "quick"),
        ):
            with self.subTest(label):
                _, out, _, _ = self.run_main(args)
                self.assertIn(f"tier {label}: not a merge check", out)
        self.assertNotIn("not a merge check", self.run_main([])[1])

    def test_only_a_full_check_requires_the_remote_host(self):
        self.assertTrue(self.run_main([])[2]["remote_required"])
        for args in (["--tier", "quick", "--no-escalate"], ["--presets", "gcc"]):
            self.assertFalse(self.run_main(args)[2]["remote_required"], args)

    def test_static_runs_no_lanes_and_writes_no_record(self):
        _, _, seen, record = self.run_main(["--tier", "static"])
        self.assertEqual((seen, record), ({}, None))

    def test_a_subset_is_recorded_as_one(self):
        self.assertEqual(self.run_main(["--presets", "gcc"])[3]["tier"], "subset")


class Lanes(Case):
    runs = tuple(Run(n, Preset(n, None, None, "gcc"), "native") for n in ("a", "b", "clang-fuzz", "clang-asan"))

    def test_lanes_run_at_once_and_results_keep_the_plan_order(self):
        together = threading.Barrier(4, timeout=10)  # all four are running together, or the barrier times out

        def lane(r, opts):
            together.wait()
            return [Step(r.step, "ok"), Step("subjects " + r.step, "ok")]

        with mock.patch.object(check, "run_lane", side_effect=lane):
            steps = check.run_all(self.runs, check.Options())
        self.assertEqual([s.name for s in steps][::2], ["a", "b", "clang-fuzz", "clang-asan"])

    def test_jobs_bound_the_lanes_running_at_once(self):
        running, peak, guard = [0], [0], threading.Lock()

        def lane(r, opts):
            with guard:
                running[0] += 1
                peak[0] = max(peak[0], running[0])
            time.sleep(0.05)
            with guard:
                running[0] -= 1
            return [Step(r.step, "ok")]

        with mock.patch.object(check, "run_lane", side_effect=lane):
            for jobs in (2, 1):
                peak[0] = 0
                check.run_all(self.runs, check.Options(jobs=jobs))
                self.assertEqual(peak[0], jobs)

    def test_the_longest_lanes_start_first(self):
        started = []

        def lane(r, opts):
            started.append(r.step)
            return [Step(r.step, "ok")]

        with mock.patch.object(check, "run_lane", side_effect=lane):
            check.run_all(self.runs, check.Options(jobs=1))
            self.assertEqual(started, ["clang-fuzz", "clang-asan", "a", "b"])  # the defaults
            started.clear()
            check.run_all(self.runs, check.Options(jobs=1, expected={"a": 500, "b": 400}))
        self.assertEqual(started, ["a", "b", "clang-fuzz", "clang-asan"])

    def test_a_bug_in_one_lane_fails_that_lane_only_and_each_lane_is_reported(self):
        def lane(r, opts):
            if r.step == "b":
                raise ValueError("oops")
            return [Step(r.step, "ok")]

        reported = []
        with mock.patch.object(check, "run_lane", side_effect=lane):
            steps = check.run_all(self.runs, check.Options(), lambda name, steps, secs: reported.append(name))
        self.assertEqual([s.status for s in steps], ["ok", "FAILED", "ok", "ok"])
        self.assertIn("ValueError: oops", steps[1].detail)
        self.assertEqual(sorted(reported), ["a", "b", "clang-asan", "clang-fuzz"])

    def test_ctest_jobs_depend_on_how_many_steps_share_the_machine(self):
        many = [Run(str(n), Preset("p", None, None, None), "native") for n in range(10)]
        self.assertEqual(check.default_ctest_jobs(many), 4)
        self.assertEqual(check.default_ctest_jobs(many[:2]), 8)
        self.assertEqual(check.default_ctest_jobs([*many[:2], Run("tools", None, "tools")]), 8)  # not a preset step

    def test_once_stopped_a_lane_cannot_start_its_next_command(self):
        """The interrupt: a lane between two commands must not begin the next one after the locks are let go."""
        calls = []

        def lane(r, opts):
            check_proc.kill_all()  # the check is interrupted while this lane runs
            calls.append("stopped")
            check_proc.raise_if_cancelled()
            calls.append("next command")
            return [Step(r.step, "ok")]

        with mock.patch.object(check, "run_lane", side_effect=lane):
            steps = check.run_all(self.runs[:1], check.Options())
        self.assertEqual((calls, steps[0].status), (["stopped"], "FAILED"))
        self.assertIn("stopped", steps[0].detail)
        with self.assertRaises(check_proc.Cancelled):
            check_proc.run([sys.executable, "-c", "pass"], log=os.path.join(self.root, "x.log"))

    def test_an_interrupt_waits_for_the_lanes_before_it_goes_on(self):
        """main releases the locks after run_all raised: every lane thread must have ended by then."""
        ended = []
        started = threading.Barrier(3, timeout=30)  # both lanes and the interrupting thread: nothing is cut before it

        def lane(r, opts):
            started.wait()
            while not check_proc.cancelled():
                time.sleep(0.01)
            time.sleep(0.3)  # a lane takes a moment to notice: run_all must wait for it, not for this delay
            ended.append(r.step)
            return [Step(r.step, "ok")]

        def interrupt():
            started.wait()  # both lanes run: a lane still queued is cancelled by run_all, and never ends
            _thread.interrupt_main()

        thread = threading.Thread(target=interrupt)
        thread.start()
        self.addCleanup(thread.join)
        with mock.patch.object(check, "run_lane", side_effect=lane), self.assertRaises(KeyboardInterrupt):
            check.run_all(self.runs[:2], check.Options())
        self.assertEqual(sorted(ended), ["a", "b"])  # when run_all raised, both lanes had ended

    def test_a_second_interrupt_still_waits_for_the_lanes(self):
        """A Ctrl-C while run_all already waits for the stopped lanes must not cut that wait short."""
        ended = []
        started = threading.Barrier(3, timeout=30)
        both_sent = threading.Event()

        def lane(r, opts):
            started.wait()
            while not check_proc.cancelled():
                time.sleep(0.01)
            both_sent.wait(30)  # the second interrupt comes while this lane still runs
            time.sleep(0.3)
            ended.append(r.step)
            return [Step(r.step, "ok")]

        def interrupt():
            started.wait()
            _thread.interrupt_main()
            while not check_proc.cancelled():
                time.sleep(0.01)
            _thread.interrupt_main()
            both_sent.set()

        handler = signal.getsignal(signal.SIGINT)
        thread = threading.Thread(target=interrupt)
        thread.start()
        self.addCleanup(thread.join)
        with mock.patch.object(check, "run_lane", side_effect=lane), self.assertRaises(KeyboardInterrupt):
            check.run_all(self.runs[:2], check.Options())
        self.assertEqual(sorted(ended), ["a", "b"])
        self.assertIs(signal.getsignal(signal.SIGINT), handler)  # the handler of before is back

    def test_an_interrupt_while_the_lanes_are_handed_out_waits_for_them(self):
        """A Ctrl-C inside ThreadPoolExecutor.submit (where a worker may have started before the pool notes it)."""
        ended = []

        def lane(r, opts):
            while not check_proc.cancelled():
                time.sleep(0.01)
            time.sleep(0.3)
            ended.append(r.step)
            return [Step(r.step, "ok")]

        class Pool(check.ThreadPoolExecutor):
            def submit(self, *args, **kwargs):
                future = super().submit(*args, **kwargs)
                if args[1].step == "b":  # the last lane handed out (both are in the pool)
                    _thread.interrupt_main()
                    time.sleep(0.1)  # the main thread sees the interrupt here, inside submit
                return future

        lanes = mock.patch.object(check, "run_lane", side_effect=lane)
        with lanes, mock.patch.object(check, "ThreadPoolExecutor", Pool), self.assertRaises(KeyboardInterrupt):
            check.run_all(self.runs[:2], check.Options())
        self.assertEqual(sorted(ended), ["a", "b"])


class ProcessTree(Case):
    """What check.py starts dies with it: the commands of a lane do not outlive a killed check."""

    PARENT = (
        "import sys, time\n"
        "sys.path.insert(0, sys.argv[1])\n"
        "import check_proc\n"
        "assert check_proc.enter_job() == ''\n"
        "out = open(sys.argv[2], 'ab')\n"
        "child = check_proc.start([sys.executable, '-c', 'import time; time.sleep(120)'], out=out)\n"
        "print(child.pid, flush=True)\n"
        "time.sleep(120)\n"
    )

    def wait_until(self, condition, seconds=15.0):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            if condition():
                return True
            time.sleep(0.1)
        return False

    @unittest.skipUnless(os.name == "nt", "the job object is a Windows mechanism")
    def test_a_command_dies_when_check_py_is_killed(self):
        log = os.path.join(self.root, "child.log")
        parent = subprocess.Popen(
            [sys.executable, "-c", self.PARENT, TOOLS, log], stdout=subprocess.PIPE, text=True, stdin=subprocess.DEVNULL
        )
        self.addCleanup(parent.stdout.close)
        self.addCleanup(parent.kill)
        child = int(parent.stdout.readline())
        self.assertTrue(check_proc.pid_alive(child))
        parent.kill()
        parent.wait()
        self.assertTrue(self.wait_until(lambda: not check_proc.pid_alive(child)), "the command is still running")

    def test_kill_all_stops_the_running_commands_and_every_start_after_it(self):
        with open(os.path.join(self.root, "out.log"), "wb") as out:
            proc = check_proc.start([sys.executable, "-c", "import time; time.sleep(120)"], out=out)
            self.assertIsNone(proc.poll())
            cleaned = []
            check_proc.on_kill(lambda: cleaned.append(True))
            check_proc.kill_all()
            self.assertTrue(self.wait_until(lambda: proc.poll() is not None), "kill_all left the command running")
            self.assertEqual(cleaned, [True])
            with self.assertRaises(check_proc.Cancelled):
                check_proc.start([sys.executable, "-c", "pass"], out=out)
        check_proc.reset()
        self.assertEqual(
            check_proc.run([sys.executable, "-c", "pass"], log=os.path.join(self.root, "y.log")).returncode, 0
        )

    def test_output_and_exit_status_are_kept_in_the_log(self):
        log = os.path.join(self.root, "lane.log")
        result = check_proc.run([sys.executable, "-c", "print('hello'); raise SystemExit(3)"], log=log)
        self.assertEqual((result.returncode, "hello" in result.text), (3, True))
        again = check_proc.run([sys.executable, "-c", "print('second')"], log=log)
        self.assertNotIn("hello", again.text)  # the result is this command's output only
        with open(log, encoding="utf-8") as f:
            text = f.read()
        self.assertEqual(
            (text.count("$ "), "hello" in text, "second" in text, "[exit 3" in text), (2, True, True, True)
        )

    def test_a_command_that_cannot_start_is_reported(self):
        result = check_proc.run(["no-such-program-kpnp"], log=os.path.join(self.root, "x.log"))
        self.assertIsNone(result.returncode)
        self.assertTrue(result.text)


class ExitStatus(Case):
    def main(self, steps, args=()):
        out = io.StringIO()
        with contextlib.ExitStack() as stack:
            stack.enter_context(mock.patch.object(check, "run_model", return_value=Step("model", "ok", "R5: 0, R7: 0")))
            stack.enter_context(mock.patch.object(check, "run_ruff", return_value=[]))
            stack.enter_context(mock.patch.object(check, "run_subjects", return_value=Step("subjects", "ok")))
            stack.enter_context(mock.patch.object(check, "run_all", return_value=steps))
            stack.enter_context(mock.patch.object(check, "write_record"))
            stack.enter_context(mock.patch.object(check, "lock_checks", return_value=([], 0.0, None, "")))
            stack.enter_context(mock.patch.object(check, "prepare_remote", return_value=""))
            stack.enter_context(contextlib.redirect_stdout(out))
            code = check.main(list(args))
        return code, out.getvalue()

    def test_skipped_steps_pass_and_a_failed_step_fails_the_run(self):
        code, out = self.main([Step("msvc-x64", "skipped", "needs a Windows host"), Step("gcc", "ok")])
        self.assertEqual(code, 0, out)
        self.assertIn("needs a Windows host", out)
        code, out = self.main([Step("gcc", "ok"), Step("remote-gcc", "FAILED", "KPNP_REMOTE_KEY is not set")])
        self.assertEqual(code, 1, out)
        self.assertIn("KPNP_REMOTE_KEY is not set", out)

    def test_the_model_counts_and_the_subjects_step_are_always_printed(self):
        code, out = self.main([])
        self.assertEqual(code, 0, out)
        self.assertIn("R5: 0, R7: 0", out)
        self.assertRegex(out, r"(?m)^subjects ")

    def test_the_commands_do_not_run_the_check(self):
        for args, function in (
            (["where"], "print_where"),
            (["times"], "print_times"),
            (["stamp", "v1"], "print_stamp"),
            (["clean-remote", "--all"], "clean_remote"),
        ):
            with self.subTest(args), mock.patch.object(check, function, return_value=0) as called:
                self.assertEqual(check.main(args), 0)
            self.assertEqual(called.call_count, 1)
        with mock.patch.object(check, "clean_remote", return_value=0) as clean:
            check.main(["clean-remote", "--all"])
        self.assertTrue(clean.call_args[1]["everything"])
        with mock.patch.object(check, "print_stamp", return_value=0) as stamp:
            check.main(["stamp"])
        self.assertEqual(stamp.call_args[0][0], "HEAD")

    def test_the_old_mode_flags_are_gone(self):
        for flag in ("--quick", "--times", "--stamp", "--where", "--clean-wsl", "--wsl-tree-on-mnt"):
            with self.subTest(flag), contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                check.main([flag])
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            check.main(["clean-wsl"])  # the remote host replaced WSL

    def test_the_locks_have_their_own_exit_statuses(self):
        for status in (check_lock.LOCK_TIMEOUT_EXIT, check_lock.TREE_BUSY_EXIT):
            with mock.patch.object(check, "lock_checks", return_value=([], 0.0, status, "check: busy")):
                err = io.StringIO()
                with contextlib.redirect_stderr(err):
                    self.assertEqual(check.main(["--presets", "gcc"]), status)
            self.assertIn("busy", err.getvalue())
        self.assertEqual(len({1, check_lock.LOCK_TIMEOUT_EXIT, check_lock.TREE_BUSY_EXIT}), 3)

    def test_a_static_run_takes_no_lock(self):
        with mock.patch.object(check, "lock_checks", side_effect=AssertionError("locked")):
            self.assertEqual(self.main([], ["--tier", "static"])[0], 0)

    def test_the_subjects_command(self):
        with mock.patch.object(check, "execute", return_value=Step("subjects", "ok")) as execute:
            check.run_subjects()
            self.assertEqual(execute.call_args[0][0], [sys.executable, check.SUBJECTS])
            check.run_subjects(os.path.join("build", "gcc-Linux"), "subjects remote-gcc")
            argv, name = execute.call_args[0]
        self.assertEqual(argv[-2:], ["--build", os.path.join(check.ROOT, "build", "gcc-Linux")])
        self.assertEqual(name, "subjects remote-gcc")

    def test_a_missing_ruff_fails(self):
        with mock.patch.object(check.shutil, "which", return_value=None):
            steps = check.run_ruff()
        self.assertEqual([(s.status, s.detail) for s in steps], [("FAILED", "ruff is not on PATH")] * 2)


if __name__ == "__main__":
    unittest.main()
