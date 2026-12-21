# SPDX-License-Identifier: GPL-2.0-or-later
"""tools.subjects: check_subjects.py on good and bad fixture fragments, on a build tree and on the real fragments.

Each bad fixture is a fragment with one fault; it is copied alone into a scratch folder, so that the checks across
fragments (a subject listed twice) do not mix the cases. Scratch folders are made under KPNP_TEST_TMP (the system
temp folder when the variable is not set). When KPNP_BUILD_DIR names a build tree (ctest sets it), the real fragments
are also checked against that tree with --build.
"""

import contextlib
import io
import json
import os
import shutil
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)
import check_model  # noqa: E402
import check_subjects  # noqa: E402  (the module under test)

FIXTURES = os.path.join(HERE, "fixtures", "subjects")

# bad fixture -> a part of the message it must produce
BAD = {
    "not_json": "not valid JSON",
    "wrong_schema": "schema must be the number 1",
    "schema_true": "schema must be the number 1",
    "empty_subjects": "subjects is empty",
    "duplicate_preset": "presets names a preset twice",
    "future_date": "is in the future",
    "independent_other_test": "is for test vectors.c with a case",
    "independent_no_case": "is for test vectors.c with a case",
    "checked_by_other": "reference.checked_by must be one of owner, NIST, IETF, independent",
    "list_valued": "level must be one of",
    "missing_field": "missing reference",
    "unknown_field": "unknown note",
    "bad_level": "level must be one of",
    "l3_without_reference": "needs a reference",
    "bad_reference_date": "reference.date",
    "unknown_requirement": "not a requirement id",
    "axis_prefix": 'never carries an "axis:" prefix',
    "unknown_axis": "unknown axis colour",
    "unknown_item": "not an item of the msg axis",
    "unknown_api": "not an item of the api axis",
    "empty_covers": "covers must be a non-empty list",
    "duplicate": "the same test, case and level",
    "bad_preset": "not a preset of CMakePresets.json",
}


def scratch(case):
    base = os.environ.get("KPNP_TEST_TMP") or tempfile.gettempdir()
    os.makedirs(base, exist_ok=True)
    path = tempfile.mkdtemp(prefix="subjects-", dir=base)
    case.addCleanup(shutil.rmtree, path, True)
    return path


def run(*args):
    """check_subjects.main with its output captured: (exit status, standard output)."""
    out = io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(io.StringIO()):
        status = check_subjects.main(list(args))
    return status, out.getvalue()


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)


class Fixtures(unittest.TestCase):
    def test_good_fragments_pass(self):
        status, out = run(os.path.join(FIXTURES, "good"), "--root", ROOT)
        self.assertEqual(status, 0, out)

    def test_each_bad_fragment_fails_for_its_reason(self):
        for name, reason in BAD.items():
            with self.subTest(name):
                folder = scratch(self)
                shutil.copy(os.path.join(FIXTURES, "bad", name + ".json"), folder)
                status, out = run(folder, "--root", ROOT)
                self.assertEqual(status, 1, out)
                self.assertIn(reason, out)

    def test_every_bad_fixture_is_tried(self):
        names = {n[:-5] for n in os.listdir(os.path.join(FIXTURES, "bad"))}
        self.assertEqual(names, set(BAD))

    def test_real_fragments_pass(self):
        status, out = run(os.path.join(ROOT, "tests", "subjects"), "--root", ROOT)
        self.assertEqual(status, 0, out)

    def test_real_fragments_pass_in_this_build(self):
        build = os.environ.get("KPNP_BUILD_DIR")
        if not build:
            self.skipTest("KPNP_BUILD_DIR is not set (ctest sets it to the build tree)")
        status, out = run(os.path.join(ROOT, "tests", "subjects"), "--root", ROOT, "--build", build)
        self.assertEqual(status, 0, out)

    def test_missing_folder_is_status_2(self):
        status, _ = run(os.path.join(scratch(self), "nothing"), "--root", ROOT)
        self.assertEqual(status, 2)


class Axes(unittest.TestCase):
    def test_items_come_from_the_data(self):
        axes = check_subjects.axis_items(ROOT)
        with open(os.path.join(ROOT, "tests", "data", "rfc-tables.json"), encoding="utf-8") as f:
            tables = json.load(f)
        self.assertEqual(set(axes["msg"]), {m["name"] for m in tables["messages"]})
        self.assertEqual(set(axes["close"]), {str(c["value"]) for c in tables["close_reasons"]})
        self.assertIn("0/3", axes["enc"])
        self.assertIn("kpnp_seq", axes["type"])
        self.assertIn("kpnp_version", axes["api"])
        self.assertNotIn("KPNP_API", " ".join(axes["api"]))
        kinds = {k["name"].replace(" ", "_") for k in tables["class_kinds"]}
        self.assertEqual(set(axes["record"]), kinds | {"baseline"})
        self.assertIn("input", axes["record"])
        self.assertNotIn("command", axes["record"])
        self.assertIn("text", axes["primitive"])
        self.assertEqual(list(axes["rule"]), [f"R{n}" for n in range(10)])
        self.assertIn("check_subjects", axes["tool"])

    def test_types_come_from_the_headers_only(self):
        axes = check_subjects.axis_items(ROOT)
        functions, types = check_model.public_declarations(ROOT)
        self.assertEqual(set(axes["type"]), types)
        self.assertEqual(set(axes["api"]), functions)

    def test_a_broken_model_is_status_2(self):
        root = scratch(self)
        shutil.copytree(os.path.join(ROOT, "tests", "data"), os.path.join(root, "tests", "data"))
        shutil.copytree(os.path.join(ROOT, "include"), os.path.join(root, "include"))
        write(os.path.join(root, "tools", "model.json"), '{"schema": 1}')
        status, _ = run(os.path.join(FIXTURES, "good"), "--root", root)
        self.assertEqual(status, 2)

    def test_a_function_in_a_new_header_becomes_an_item(self):
        root = scratch(self)
        for rel in ("tests/data", "tools"):
            shutil.copytree(os.path.join(ROOT, rel), os.path.join(root, rel), ignore=shutil.ignore_patterns("tests"))
        write(
            os.path.join(root, "include", "kpnp", "new.h"),
            "/* kpnp_in_comment( */\nKPNP_API kpnp_result\nkpnp_new_call(int a);\n"
            "typedef struct kpnp_new { int x; } kpnp_new;\n",
        )
        axes = check_subjects.axis_items(root)
        self.assertIn("kpnp_new_call", axes["api"])
        self.assertNotIn("kpnp_in_comment", axes["api"])
        self.assertIn("kpnp_new", axes["type"])

    def test_a_retired_requirement_is_refused(self):
        root = scratch(self)
        shutil.copytree(os.path.join(ROOT, "tests", "data"), os.path.join(root, "tests", "data"))
        shutil.copytree(
            os.path.join(ROOT, "tools"), os.path.join(root, "tools"), ignore=shutil.ignore_patterns("tests")
        )
        path = os.path.join(root, "tests", "data", "rfc-requirements.json")
        with open(path, encoding="utf-8") as f:
            data = json.load(f)
        data["requirements"][0]["status"] = "retired"
        retired = data["requirements"][0]["id"]
        write(path, json.dumps(data))
        folder = scratch(self)
        fragment = {
            "schema": 1,
            "subjects": [
                {
                    "test": "unit.x",
                    "case": None,
                    "level": "L2",
                    "covers": [retired],
                    "presets": "all",
                    "reference": None,
                }
            ],
        }
        write(os.path.join(folder, "f.json"), json.dumps(fragment))
        status, out = run(folder, "--root", root)
        self.assertEqual(status, 1, out)
        self.assertIn("retired", out)


JUNIT = (
    '<?xml version="1.0" encoding="UTF-8"?>\n<testsuite name="t" tests="2">\n'
    '<testcase name="case_a"></testcase>\n<testcase name="case_b"><failure/></testcase>\n</testsuite>\n'
)


def subject(test, case=None, presets="all"):
    return {"test": test, "case": case, "level": "L2", "covers": ["msg:PAD"], "presets": presets, "reference": None}


class Builds(unittest.TestCase):
    def make_build(self, name="gcc-Windows"):
        build = os.path.join(scratch(self), name)
        write(os.path.join(build, "CTestTestfile.cmake"), 'subdirs("tests")\n')
        write(
            os.path.join(build, "tests", "CTestTestfile.cmake"),
            'add_test("unit.example" "t_unit_example")\nset_tests_properties("unit.example" PROPERTIES X "y")\n'
            "add_test([=[tools.example]=] python x.py)\n",
        )
        write(os.path.join(build, "junit", "unit.example.xml"), JUNIT)
        return build

    def check(self, subjects, *builds, not_run=""):
        folder = scratch(self)
        write(os.path.join(folder, "f.json"), json.dumps({"schema": 1, "subjects": subjects}))
        args = [folder, "--root", ROOT]
        for build in builds:
            args += ["--build", build]
        if not_run:
            args += ["--not-run", not_run]
        return run(*args)

    def test_tests_are_read_from_the_test_files(self):
        self.assertEqual(check_subjects.build_tests(self.make_build()), {"unit.example", "tools.example"})

    def test_not_a_build_tree(self):
        self.assertIsNone(check_subjects.build_tests(scratch(self)))

    def test_preset_of_a_build_tree(self):
        self.assertEqual(check_subjects.build_preset("build/msvc-x64-dll-Windows"), "msvc-x64-dll")
        self.assertEqual(check_subjects.build_preset("build/clang-asan-Linux/"), "clang-asan")

    def test_a_test_the_build_lacks_is_refused(self):
        status, out = self.check([subject("unit.example"), subject("unit.gone")], self.make_build())
        self.assertEqual(status, 1, out)
        self.assertIn("unit.gone is not registered", out)
        self.assertNotIn("unit.example is not", out)

    def test_cases_must_be_in_the_junit_file(self):
        good = [subject("unit.example", "case_a"), subject("unit.example", "case_b")]
        status, out = self.check(good, self.make_build())
        self.assertEqual(status, 0, out)  # case_b failed, but it exists: the check is about names
        status, out = self.check([subject("unit.example", "case_c")], self.make_build())
        self.assertEqual(status, 1, out)
        self.assertIn("case case_c is not in", out)

    def test_a_missing_junit_file_is_refused(self):
        status, out = self.check([subject("tools.example", "case_a")], self.make_build())
        self.assertEqual(status, 1, out)
        self.assertIn("junit/tools.example.xml is missing", out)

    def test_a_test_the_run_left_out_needs_no_junit_file_but_must_be_registered(self):
        build = self.make_build()
        status, out = self.check([subject("tools.example", "case_a")], build, not_run="tools.example")
        self.assertEqual(status, 0, out)
        status, out = self.check([subject("tools.example", "case_a")], build, not_run="unit.other,tools.example")
        self.assertEqual(status, 0, out)
        status, out = self.check([subject("unit.gone", "case_a")], build, not_run="unit.gone")
        self.assertEqual(status, 1, out)
        self.assertIn("unit.gone is not registered", out)
        status, out = self.check([subject("unit.example", "case_c")], build, not_run="tools.example")
        self.assertEqual(status, 1, out)  # a test that did run is still read

    def test_only_the_builds_of_the_subjects_presets(self):
        clang = self.make_build("clang-Windows")
        asan = self.make_build("clang-asan-Linux")
        status, out = self.check([subject("unit.gone", presets=["gcc"])], clang, asan)
        self.assertEqual(status, 0, out)
        status, out = self.check([subject("unit.gone", presets=["clang"])], clang, asan)
        self.assertEqual(status, 1, out)
        self.assertIn(f"build tree {clang}", out)
        self.assertNotIn(f"build tree {asan}", out)


class Fragments(unittest.TestCase):
    def test_the_count_comes_from_validate(self):
        findings, count = check_subjects.validate(os.path.join(FIXTURES, "good"), ROOT)
        self.assertEqual(findings, [])
        self.assertEqual(count, 5)


if __name__ == "__main__":
    unittest.main()
