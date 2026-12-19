# SPDX-License-Identifier: GPL-2.0-or-later
"""tools.check: the check command's preset discovery, launch commands, requirements, gates and exit status.

The host kind, the environment and the repository root are patched; nothing here runs a build. Scratch folders are
made under KPNP_TEST_TMP (the system temp folder when the variable is not set).
"""

import contextlib
import io
import os
import shutil
import sys
import tempfile
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
sys.path.insert(0, TOOLS)
import check  # noqa: E402  (the module under test)

PRESETS = os.path.join(HERE, "fixtures", "presets", "CMakePresets.json")
Preset, Run, Step = check.Preset, check.Run, check.Step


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

    def test_runs_on_windows(self):
        runs = check.plan_runs(check.load_presets(PRESETS), "Windows")
        self.assertEqual(
            [(r.step, r.launch) for r in runs],
            [
                ("win32", "msvc"),
                ("win64-dll", "msvc"),
                ("cc", "msvc"),
                ("wsl-cc", "wsl"),
                ("gnu", "native"),
                ("wsl-gnu", "wsl"),
                ("sanitise", "wsl"),
            ],
        )

    def test_runs_on_linux(self):
        runs = check.plan_runs(check.load_presets(PRESETS), "Linux")
        self.assertEqual(
            [(r.step, r.launch) for r in runs],
            [
                ("win32", "msvc"),
                ("win64-dll", "msvc"),
                ("cc", "native"),
                ("wsl-cc", "wsl"),
                ("gnu", "native"),
                ("wsl-gnu", "wsl"),
                ("sanitise", "native"),
            ],
        )

    def test_real_presets_load(self):
        names = [p.name for p in check.load_presets(os.path.join(check.ROOT, "CMakePresets.json"))]
        self.assertIn("clang", names)
        self.assertIn("clang-fuzz", names)
        self.assertIn("gcc-shared", names)  # the Linux shared library, whose exports a test checks with nm


class Requirements(unittest.TestCase):
    msvc = Run("win64", Preset("win64", "Windows", "x64", "cl"), "msvc")
    clang = Run("cc", Preset("cc", None, None, None), "msvc")
    wsl = Run("sanitise", Preset("sanitise", "Linux", None, "clang"), "wsl")
    native = Run("gnu", Preset("gnu", None, None, "gcc"), "native")

    def setUp(self):
        self.tmp = scratch(self)
        self.script = os.path.join(self.tmp, "env.cmd")
        touch(self.script)

    def test_host_kind(self):
        self.assertEqual(check.cannot_run(self.msvc, "Linux"), "needs a Windows host")
        self.assertEqual(check.cannot_run(self.wsl, "Linux"), "WSL runs need a Windows host")
        self.assertEqual(check.cannot_run(self.native, "Linux"), "")
        for run in (self.msvc, self.wsl, self.native):
            self.assertEqual(check.cannot_run(run, "Windows"), "")

    def test_msvc_environment(self):
        self.assertEqual(check.missing_for(self.msvc, {}), "KPNP_MSVC_ENV is not set")
        missing = os.path.join(self.tmp, "none.cmd")
        self.assertIn("names no file", check.missing_for(self.msvc, {"KPNP_MSVC_ENV": missing}))
        self.assertEqual(check.missing_for(self.msvc, {"KPNP_MSVC_ENV": self.script}), "")

    def test_clang_named_but_missing(self):
        env = {"KPNP_MSVC_ENV": self.script, "KPNP_CLANG": os.path.join(self.tmp, "clang.exe")}
        self.assertIn("KPNP_CLANG names no file", check.missing_for(self.clang, env))
        self.assertEqual(check.missing_for(self.msvc, env), "")  # cl presets do not use it

    def test_wsl(self):
        self.assertEqual(check.missing_for(self.wsl, {}), "KPNP_WSL_DISTRO is not set")
        with mock.patch.object(check.shutil, "which", return_value=None):
            self.assertEqual(check.missing_for(self.wsl, {"KPNP_WSL_DISTRO": "Distro"}), "wsl is not on PATH")
        with mock.patch.object(check.shutil, "which", return_value="wsl"):
            self.assertEqual(check.missing_for(self.wsl, {"KPNP_WSL_DISTRO": "Distro"}), "")

    def test_native_needs_cmake_only(self):
        with mock.patch.object(check.shutil, "which", return_value=None):
            self.assertEqual(check.missing_for(self.native, {}), "cmake is not on PATH")
        with mock.patch.object(check.shutil, "which", side_effect=lambda n: n if n == "cmake" else None):
            self.assertEqual(check.missing_for(self.native, {}), "")

    def test_run_preset_results(self):
        self.assertEqual(check.run_preset(self.msvc, "Linux", {}).status, "skipped")
        failed = check.run_preset(self.msvc, "Windows", {})
        self.assertEqual((failed.status, failed.detail), ("FAILED", "KPNP_MSVC_ENV is not set"))
        failed = check.run_preset(self.wsl, "Windows", {})
        self.assertEqual((failed.status, failed.detail), ("FAILED", "KPNP_WSL_DISTRO is not set"))


ENV = {"KPNP_MSVC_ENV": "E:\\vc\\env.cmd", "KPNP_WSL_DISTRO": "Distro", "KPNP_CLANG": "E:\\llvm\\bin\\clang.exe"}


class Commands(unittest.TestCase):
    def setUp(self):
        self.env = dict(ENV)

    def test_msvc_x86_takes_no_argument(self):
        run = Run("win32", Preset("win32", "Windows", "x86", "cl"), "msvc")
        self.assertEqual(
            check.preset_command(run, self.env), ('"E:\\vc\\env.cmd" && cmake --workflow --preset win32', True)
        )

    def test_msvc_x64(self):
        run = Run("win64", Preset("win64", "Windows", "x64", "cl"), "msvc")
        self.assertEqual(
            check.preset_command(run, self.env), ('"E:\\vc\\env.cmd" x64 && cmake --workflow --preset win64', True)
        )

    def test_msvc_environment_for_clang(self):
        run = Run("cc", Preset("cc", None, None, None), "msvc")
        with mock.patch.object(check, "host_arch", return_value="x64"):
            command, shell = check.preset_command(run, self.env)
        self.assertTrue(shell)
        self.assertEqual(
            command, '"E:\\vc\\env.cmd" x64 && set "PATH=E:\\llvm\\bin;%PATH%" && cmake --workflow --preset cc'
        )

    def test_wsl(self):
        run = Run("sanitise", Preset("sanitise", "Linux", None, "clang"), "wsl")
        with mock.patch.object(check, "ROOT", "E:\\work\\kpnp"):
            command, shell = check.preset_command(run, self.env)
        self.assertFalse(shell)
        self.assertEqual(
            command,
            ["wsl", "-d", "Distro", "--cd", "/mnt/e/work/kpnp", "--", "cmake", "--workflow", "--preset", "sanitise"],
        )

    def test_native(self):
        run = Run("gnu", Preset("gnu", None, None, "gcc"), "native")
        self.assertEqual(check.preset_command(run, self.env), (["cmake", "--workflow", "--preset", "gnu"], False))

    def test_wsl_root(self):
        self.assertEqual(check.wsl_root("E:\\work\\kpnp"), "/mnt/e/work/kpnp")
        self.assertEqual(check.wsl_root("e:\\Work Tree\\a"), "/mnt/e/Work Tree/a")
        self.assertEqual(check.wsl_root("/home/kpnp"), "/home/kpnp")


class Gates(unittest.TestCase):
    def setUp(self):
        self.root = scratch(self)
        patcher = mock.patch.object(check, "ROOT", self.root)
        patcher.start()
        self.addCleanup(patcher.stop)
        self.script = os.path.join(self.root, "metrics.py")
        touch(self.script)

    def test_fuzz_binaries_follow_the_naming_rule(self):
        folder = os.path.join(self.root, "bin")
        for name in ("fuzz_reader", "fuzz_reader.o", "fuzz_header", "reader", "t_unit"):
            touch(os.path.join(folder, name))
        os.makedirs(os.path.join(folder, "fuzz_folder"))
        self.assertEqual(check.fuzz_binaries(folder), ["fuzz_header", "fuzz_reader"])
        self.assertEqual(check.fuzz_binaries(os.path.join(self.root, "none")), [])

    def test_metrics_gate(self):
        env = {"KPNP_METRICS_SCRIPT": self.script}
        cases = [
            ([], "FAILED", "the clang preset did not run"),
            ([Step("clang", "FAILED", "exit 1")], "FAILED", "the clang preset did not pass"),
            ([Step("clang", "skipped", "needs a Windows host")], "skipped", "the clang preset was skipped"),
        ]
        for steps, status, text in cases:
            with self.subTest(text):
                step = check.run_metrics(steps, "Linux", env)
                self.assertEqual(step.status, status)
                self.assertIn(text, step.detail)

    def test_metrics_requirements(self):
        passed = [Step("clang", "ok")]
        self.assertEqual(check.run_metrics(passed, "Linux", {}).detail, "KPNP_METRICS_SCRIPT is not set")
        none = os.path.join(self.root, "none.py")
        self.assertIn("names no file", check.run_metrics(passed, "Linux", {"KPNP_METRICS_SCRIPT": none}).detail)
        step = check.run_metrics(passed, "Linux", {"KPNP_METRICS_SCRIPT": self.script})
        self.assertEqual((step.status, step.detail), ("FAILED", "no compile_commands.json in build/clang-Linux"))

    def test_metrics_reads_the_clang_build(self):
        touch(os.path.join(self.root, "build", "clang-Windows", "compile_commands.json"), "[]")
        with mock.patch.object(check, "execute", return_value=Step("metrics", "ok")) as execute:
            step = check.run_metrics([Step("clang", "ok")], "Windows", {"KPNP_METRICS_SCRIPT": self.script})
        self.assertEqual(step.status, "ok")
        argv = execute.call_args[0][0]
        other = ["--exclude", r"_posix\.c$"]
        self.assertEqual(argv[1:], [self.script, *check.METRICS_ARGS, *other, "--build-dir", "build/clang-Windows"])
        self.assertIn("^tools/tests/fixtures/", argv)

    def test_fuzz_gate(self):
        self.assertEqual(check.run_fuzz([], 5, "Linux", {})[0].status, "FAILED")
        self.assertEqual(check.run_fuzz([Step("clang-fuzz", "FAILED")], 5, "Linux", {})[0].status, "FAILED")
        self.assertEqual(check.run_fuzz([Step("clang-fuzz", "skipped", "x")], 5, "Linux", {})[0].status, "skipped")

    def test_fuzz_after_a_passing_build(self):
        passed = [Step("clang-fuzz", "ok")]
        self.assertEqual(check.run_fuzz(passed, 5, "Linux", {})[0].status, "ok")  # nothing registered yet
        touch(os.path.join(self.root, "fuzz", "cmake", "reader.cmake"))
        self.assertEqual(check.run_fuzz(passed, 5, "Linux", {})[0].status, "FAILED")  # registered, not built
        touch(os.path.join(self.root, *check.FUZZ_BIN.split("/"), "fuzz_reader"))
        with mock.patch.object(check, "execute", return_value=Step("fuzz fuzz_reader", "ok")) as execute:
            steps = check.run_fuzz(passed, 5, "Windows", {"KPNP_WSL_DISTRO": "Distro"})
        self.assertEqual([s.name for s in steps], ["fuzz fuzz_reader"])
        write, run = (c[0][0] for c in execute.call_args_list)
        self.assertEqual(write[:3], ["wsl", "-d", "Distro"])
        self.assertEqual(
            write[-4:],
            [
                "./build/clang-fuzz-Linux/bin/t_fuzz_reader_smoke",
                "--write-corpus",
                "build/clang-fuzz-Linux/fuzz-corpus/reader",
                "fuzz/corpus/reader/seeds.txt",
            ],
        )
        self.assertEqual(
            run[-4:],
            [
                "./build/clang-fuzz-Linux/bin/fuzz_reader",
                "-max_total_time=5",
                "-max_len=4096",
                "build/clang-fuzz-Linux/fuzz-corpus/reader",
            ],
        )
        self.assertTrue(os.path.isdir(os.path.join(self.root, "build", "clang-fuzz-Linux", "fuzz-corpus", "reader")))

    def test_fuzz_corpus_writer_failing_stops_the_run(self):
        touch(os.path.join(self.root, *check.FUZZ_BIN.split("/"), "fuzz_reader"))
        with mock.patch.object(check, "execute", return_value=Step("fuzz fuzz_reader", "FAILED", "exit 1")) as execute:
            steps = check.run_fuzz([Step("clang-fuzz", "ok")], 5, "Linux", {})
        self.assertEqual([(s.name, s.status) for s in steps], [("fuzz fuzz_reader", "FAILED")])
        self.assertEqual(execute.call_count, 1)

    def test_fuzz_dictionary_when_the_target_has_one(self):
        self.assertNotIn("-dict=fuzz/dict/reader.txt", check.fuzz_commands("fuzz_reader", 5, self.root)[1])
        touch(os.path.join(self.root, "fuzz", "dict", "reader.txt"))
        run = check.fuzz_commands("fuzz_reader", 5, self.root)[1]
        self.assertIn("-dict=fuzz/dict/reader.txt", run)
        self.assertEqual(run[-1], "build/clang-fuzz-Linux/fuzz-corpus/reader")

    def test_metrics_and_fuzz_follow_their_presets(self):
        runs = check.plan_runs(check.load_presets(os.path.join(TOOLS, "..", "CMakePresets.json")), "Linux")
        chosen = [r for r in runs if r.step in ("clang", "clang-fuzz")]
        with mock.patch.object(check, "run_preset", side_effect=lambda r: Step(r.step, "FAILED", "x")):
            names = [s.name for s in check.run_all(chosen, 5)]
        self.assertEqual(names, ["clang", "clang-fuzz", "metrics", "fuzz"])
        with contextlib.ExitStack() as stack:
            stack.enter_context(mock.patch.object(check, "HOST", "Linux"))
            stack.enter_context(mock.patch.object(check, "run_preset", side_effect=lambda r: Step(r.step, "ok")))
            subjects = stack.enter_context(
                mock.patch.object(check, "run_subjects", side_effect=lambda build, name: Step(name, "ok"))
            )
            names = [s.name for s in check.run_all([r for r in runs if r.step == "gcc"], 5)]
        self.assertEqual(names, ["gcc", "subjects gcc"])
        self.assertEqual(subjects.call_args[0][0], os.path.join("build", "gcc-Linux"))

    def test_subjects_follow_each_passing_preset(self):
        runs = check.plan_runs(check.load_presets(os.path.join(TOOLS, "..", "CMakePresets.json")), "Windows")
        chosen = [r for r in runs if r.step in ("gcc", "wsl-gcc", "msvc-x64")]
        results = {"gcc": "ok", "wsl-gcc": "ok", "msvc-x64": "FAILED"}
        with contextlib.ExitStack() as stack:
            stack.enter_context(mock.patch.object(check, "HOST", "Windows"))
            stack.enter_context(
                mock.patch.object(check, "run_preset", side_effect=lambda r: Step(r.step, results[r.step]))
            )
            subjects = stack.enter_context(
                mock.patch.object(check, "run_subjects", side_effect=lambda build, name: Step(name, "ok"))
            )
            names = [s.name for s in check.run_all(chosen, 5)]
        self.assertEqual(names, ["msvc-x64", "gcc", "subjects gcc", "wsl-gcc", "subjects wsl-gcc"])
        trees = [c[0][0] for c in subjects.call_args_list]
        self.assertEqual(trees, [os.path.join("build", "gcc-Windows"), os.path.join("build", "gcc-Linux")])


class ExitStatus(unittest.TestCase):
    def main(self, steps):
        out = io.StringIO()
        with contextlib.ExitStack() as stack:
            stack.enter_context(mock.patch.object(check, "run_model", return_value=Step("model", "ok", "R5: 0, R7: 0")))
            stack.enter_context(mock.patch.object(check, "run_ruff", return_value=[]))
            stack.enter_context(mock.patch.object(check, "run_subjects", return_value=Step("subjects", "ok")))
            stack.enter_context(mock.patch.object(check, "run_all", return_value=steps))
            stack.enter_context(contextlib.redirect_stdout(out))
            code = check.main([])
        return code, out.getvalue()

    def test_skipped_steps_pass(self):
        code, out = self.main([Step("msvc-x64", "skipped", "needs a Windows host"), Step("gcc", "ok")])
        self.assertEqual(code, 0, out)
        self.assertIn("needs a Windows host", out)

    def test_a_failed_step_fails_the_run(self):
        code, out = self.main([Step("gcc", "ok"), Step("wsl-gcc", "FAILED", "KPNP_WSL_DISTRO is not set")])
        self.assertEqual(code, 1, out)
        self.assertIn("KPNP_WSL_DISTRO is not set", out)

    def test_model_counts_are_printed(self):
        code, out = self.main([])
        self.assertEqual(code, 0, out)
        self.assertIn("R5: 0, R7: 0", out)

    def test_subjects_step_always_runs(self):
        code, out = self.main([])
        self.assertEqual(code, 0, out)
        self.assertRegex(out, r"(?m)^subjects ")

    def test_subjects_command(self):
        with mock.patch.object(check, "execute", return_value=Step("subjects", "ok")) as execute:
            check.run_subjects()
            self.assertEqual(execute.call_args[0][0], [sys.executable, check.SUBJECTS])
            check.run_subjects(os.path.join("build", "gcc-Linux"), "subjects wsl-gcc")
            argv, name = execute.call_args[0]
        self.assertEqual(argv[-2:], ["--build", os.path.join(check.ROOT, "build", "gcc-Linux")])
        self.assertEqual(name, "subjects wsl-gcc")

    def test_ruff_missing_fails(self):
        with mock.patch.object(check.shutil, "which", return_value=None):
            steps = check.run_ruff()
        self.assertEqual([(s.status, s.detail) for s in steps], [("FAILED", "ruff is not on PATH")] * 2)


if __name__ == "__main__":
    unittest.main()
