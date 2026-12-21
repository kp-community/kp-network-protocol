# SPDX-License-Identifier: GPL-2.0-or-later
"""vectors.driver: kpnp_vectors.py, the driver of the test vectors, against a fake testee written in Python.

The fake (fixtures/fake_testee.py) answers from a script, so each case says what the testee says and what the driver
must make of it: the path check (a mistyped path is a failure before the testee is asked), every status of the pipe
protocol, a testee that does not flush (caught by the timeout, and the run goes on), CRLF line ends, the replay of a
setup and the assembly of a base (read from the log of the requests), which paths an encode sends, --require, the junit
file, and the other commands. Scratch folders are made under KPNP_TEST_TMP (the system temp folder when it is not set).
"""

import contextlib
import io
import json
import os
import shutil
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
sys.path.insert(0, TOOLS)
import kpnp_vecfmt as vf  # noqa: E402
import kpnp_vectors as kv  # noqa: E402

FAKE = os.path.join(HERE, "fixtures", "fake_testee.py")

VARINT_300 = """vector: varint-300
section: 6.1
kind: value
type: varint
bytes: AC 02
encode: exact
outcome: accept
origin: hand
value:
  value = 300
"""
VARINT_BAD = """vector: varint-padded
section: 6.1
kind: value
type: varint
bytes: 80 00
outcome: close 1
origin: hand
why: two bytes for the value 0
"""
OK_300 = {"status": "ok", "lines": ["value = 300"]}


def run(argv):
    """The exit status, standard output and standard error of one command of the driver."""
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        try:
            status = kv.main(argv)
        except SystemExit as stop:
            status = stop.code
    return status, out.getvalue(), err.getvalue()


class Case(unittest.TestCase):
    def setUp(self):
        base = os.environ.get("KPNP_TEST_TMP") or tempfile.gettempdir()
        os.makedirs(base, exist_ok=True)
        self.tmp = tempfile.mkdtemp(prefix="kpnp-vectors-", dir=base)
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.log = os.path.join(self.tmp, "log.txt")
        self.script_path = os.path.join(self.tmp, "script.json")
        self.env = {"FAKE_LOG": self.log, "FAKE_SCRIPT": self.script_path}
        self.write_script({})

    def write_script(self, script):
        with open(self.script_path, "w", encoding="utf-8") as handle:
            json.dump(script, handle)

    def tree(self, **areas):
        """A vector directory with one source file for each keyword (the area), and its path."""
        root = os.path.join(self.tmp, "vectors")
        os.makedirs(os.path.join(root, "core"), exist_ok=True)
        for area, text in areas.items():
            with open(os.path.join(root, "core", f"{area.replace('_', '-')}.txt"), "w", newline="\n") as handle:
                handle.write(text)
        return root

    def check(self, root, *extra, mode="script", timeout="5", env=None):
        env = dict(self.env, FAKE_MODE=mode, **(env or {}))
        with mock.patch.dict(os.environ, env):
            return run(["check", "--testee", sys.executable, FAKE, "--timeout", timeout, *extra, "--", root])

    def requests(self):
        """The requests the fake logged, as lists of lines (the op line first)."""
        if not os.path.exists(self.log):
            return []
        with open(self.log, encoding="utf-8") as handle:
            return [block.strip().split("\n") for block in handle.read().split("end\n") if block.strip()]


class PathCheck(Case):
    def test_mistyped_value_path_is_a_failure(self):
        root = self.tree(prim=VARINT_300.replace("  value = 300", "  valeu = 300"))
        status, _, err = self.check(root)
        self.assertEqual(status, 1)
        self.assertIn("valeu", err)
        self.assertIn("prim/varint-300", err)
        self.assertEqual(self.requests(), [["op hello"]], "the testee is asked nothing about a vector it cannot read")

    def test_mistyped_start_path_is_a_failure(self):
        text = """vector: rec
section: 8.2
kind: record
type: entity
from: server
bytes: 01
outcome: accept
origin: hand
start:
  prevv = 3
value:
  head = {1}
"""
        status, _, err = self.check(self.tree(record=text))
        self.assertEqual(status, 1)
        self.assertIn("prevv", err)

    def test_every_kind_has_a_table(self):
        areas, found = vf.load(os.path.join(os.path.dirname(TOOLS), "vectors"), None)
        self.assertEqual(found, [])
        for items in areas.values():
            for item in items:
                if item.kind == "vector":
                    roles = kv.roles_of(item)
                    self.assertIsInstance(roles, dict, f"{item.name}: {roles}")
                    if "start" in item.blocks:
                        self.assertIsInstance(kv.roles_of(item, "start"), dict)

    def test_an_empty_manifest_has_a_derived_count(self):
        text = "vector: m@section: 12.1@kind: body@type: MANIFEST@from: server@bytes: 00@outcome: accept@origin: hand@"
        text += "value:@  count = 0@"
        item = vf.parse_file(text.replace("@", "\n").encode(), "x")[0]
        self.assertEqual(kv.roles_of(item), {"count": kv.OUT})

    def test_stuffed_has_sounds_and_no_text(self):
        text = (
            "vector: s\nsection: 9.4\nkind: stuffed\nbytes: 70\noutcome: accept\norigin: hand\nvalue:\n"
            '  commands/0/action = play\n  commands/0/command = "play"\n  commands/0/arg = none\n'
            '  commands/0/sounds/0 = "a.wav"\n'
        )
        item = vf.parse_file(text.encode(), "x")[0]
        self.assertEqual(set(kv.roles_of(item).values()), {kv.OUT})
        item = vf.parse_file(text.replace("commands/0/arg = none", 'text = "x"').encode(), "x")[0]
        self.assertIsInstance(kv.roles_of(item), str, "a stuffed vector has no text path")

    def test_roles(self):
        item = vf.parse_file(
            b"""vector: r
section: 8.2
kind: body
type: SNAP
from: server
bytes: 01
outcome: accept
origin: hand
value:
  level = 1
  entities/0/head = {1}
  entities/0/ref = 2
  entities/0/class = 3
  entities/0/entity = 5
  entities/0/start = base
  entities/0/row/origin.x = +4
  entities/0/sent/origin.x = +4
  entities/1/head = {1}
  entities/1/class = 3
""",
            "x",
        )[0]
        roles = kv.roles_of(item)
        self.assertEqual(roles["level"], kv.IN)
        self.assertEqual(roles["entities/0/class"], kv.IN, "the record has a ref")
        self.assertEqual(roles["entities/1/class"], kv.OUT, "no ref: the class is derived")
        self.assertEqual(roles["entities/0/entity"], kv.OUT)
        self.assertEqual(roles["entities/0/row/origin.x"], kv.IN)
        self.assertEqual(roles["entities/0/sent/origin.x"], kv.OUT)


class Statuses(Case):
    def test_pass(self):
        self.write_script(
            {
                "op decode value varint|AC02": OK_300,
                "op encode value varint|": {"status": "ok", "lines": ['bytes = x"AC 02"']},
            }
        )
        status, out, _ = self.check(self.tree(prim=VARINT_300))
        self.assertEqual((status, "1 passed, 0 pending, 0 failed" in out), (0, True), out)

    def test_value_differences_fail(self):
        for lines, word in (
            (["value = 301"], "expected 300, got 301"),
            (["value = 300", "extra = 1"], "unexpected extra"),
            ([], "missing value"),
            (["value = +300"], "expected 300, got +300"),
        ):
            with self.subTest(lines=lines):
                self.write_script({"op decode value varint|AC02": {"status": "ok", "lines": lines}})
                status, _, err = self.check(self.tree(prim=VARINT_300))
                self.assertEqual(status, 1)
                self.assertIn(word, err)

    def test_encode_mismatch_fails(self):
        self.write_script(
            {
                "op decode value varint|AC02": OK_300,
                "op encode value varint|": {"status": "ok", "lines": ['bytes = x"AC 03"']},
            }
        )
        status, _, err = self.check(self.tree(prim=VARINT_300))
        self.assertEqual(status, 1)
        self.assertIn("encode:", err)

    def test_encode_sends_the_input_paths_only(self):
        text = """vector: dg
section: 5.1
kind: datagram
from: server
conn: 5e01c2a7
bytes: 40 A7 C2 01 5E 00 00 30 02 AA BB
encode: exact
outcome: accept
origin: hand
value:
  header/flags = 64
  header/conn = 1577173671
  header/seq = 0
  messages/0/type = 48
  messages/0/body = x"AA BB"
  messages/0/rule = skip
"""
        bytes_hex = "40A7C2015E00003002AABB"
        self.write_script(
            {
                f"op decode datagram from=server|{bytes_hex}": {
                    "status": "ok",
                    "lines": [
                        "header/flags = 64",
                        "header/conn = 1577173671",
                        "header/seq = 0",
                        "messages/0/type = 48",
                        'messages/0/body = x"AA BB"',
                        "messages/0/rule = skip",
                    ],
                },
                "op encode datagram from=server|": {
                    "status": "ok",
                    "lines": ['bytes = x"40 A7 C2 01 5E 00 00 30 02 AA BB"'],
                },
            }
        )
        status, out, err = self.check(self.tree(header=text))
        self.assertEqual(status, 0, out + err)
        decode, encode = [r for r in self.requests() if r[0].startswith(("op decode", "op encode"))]
        self.assertIn("conn = 1577173671", decode, "the connection of the vector goes with a decode")
        self.assertNotIn("messages/0/rule = skip", encode)
        self.assertIn('messages/0/body = x"AA BB"', encode)
        self.assertNotIn("conn = 1577173671", encode)

    def test_encode_carries_the_start_of_a_record(self):
        text = """vector: rec
section: 8.2
kind: record
type: entity
from: server
bytes: 01
encode: exact
outcome: accept
origin: hand
start:
  prev = 3
  start/health = +50
value:
  head = {1}
  ref = 2
  class = 3
  row/health = +60
"""
        self.check(self.tree(record=text))
        decode, encode = [r for r in self.requests() if r[0].startswith(("op decode", "op encode"))]
        for request in (decode, encode):
            self.assertIn("prev = 3", request)
            self.assertIn("start/health = +50", request)
        self.assertIn("class = 3", encode, "the class is an input: the record has a ref")

    def test_reject_outcomes(self):
        for answer, passes in (
            ({"status": "reject close 1"}, True),
            ({"status": "reject discard"}, False),
            ({"status": "ok", "lines": ["value = 0"]}, False),
            ({"status": "error it broke"}, False),
        ):
            with self.subTest(answer=answer):
                self.write_script({"op decode value varint|8000": answer})
                status, _, err = self.check(self.tree(prim=VARINT_BAD))
                self.assertEqual(status, 0 if passes else 1, err)

    def test_accepted_vector_answered_reject_fails(self):
        self.write_script({"op decode value varint|AC02": {"status": "reject close 1"}})
        status, _, err = self.check(self.tree(prim=VARINT_300))
        self.assertEqual(status, 1)
        self.assertIn("expected accept, got reject close 1", err)

    def test_unsupported_is_pending_and_required_is_failure(self):
        root = self.tree(prim=VARINT_300, header=VARINT_BAD.replace("varint-padded", "padded-2"))
        status, out, _ = self.check(root)
        self.assertEqual(status, 0)
        self.assertIn("0 passed, 2 pending, 0 failed", out)
        status, _, err = self.check(root, "--require", "prim")
        self.assertEqual(status, 1)
        self.assertIn("FAIL prim/varint-300", err)
        self.assertNotIn("header/padded-2", err)
        status, _, err = self.check(root, "--require", "all")
        self.assertEqual(status, 1)
        self.assertIn("header/padded-2", err)
        self.assertEqual(self.check(root, "--require", "nosuch")[0], 2)

    def test_unsupported_encode_alone_is_pending(self):
        self.write_script({"op decode value varint|AC02": OK_300})
        status, out, _ = self.check(self.tree(prim=VARINT_300))
        self.assertEqual(status, 0)
        self.assertIn("0 passed, 1 pending", out)

    def test_crlf(self):
        self.write_script(
            {
                "op decode value varint|AC02": OK_300,
                "op encode value varint|": {"status": "ok", "lines": ['bytes = x"AC 02"']},
            }
        )
        status, out, err = self.check(self.tree(prim=VARINT_300), mode="crlf")
        self.assertEqual(status, 0, out + err)

    def test_a_testee_that_does_not_flush_is_caught_and_the_run_goes_on(self):
        self.write_script(
            {"op decode value varint|AC02": OK_300, "op decode value varint|8000": {"status": "reject close 1"}}
        )
        root = self.tree(prim=VARINT_300 + "\n" + VARINT_BAD)
        # The timeout also covers the start of the testee: the run restarts it after each hang, and a loaded host takes
        # more than a second to start a Python process, so a 1 s timeout failed the 'hello' that follows a hang.
        status, out, err = self.check(root, mode="noflush", timeout="3")
        self.assertEqual(status, 1)
        self.assertIn("flush", err)
        self.assertIn("prim/varint-padded", err, "the vector after the hang is run too")
        self.assertIn("0 passed, 0 pending, 2 failed", out)

    def test_a_slow_start_is_allowed_more_time_than_a_later_answer(self):
        self.write_script({"op decode value varint|AC02": OK_300})
        # hello takes 2 s, longer than the 1 s limit of every other answer, within the start-up limit
        status, out, err = self.check(
            self.tree(prim=VARINT_300), "--start-timeout", "20", timeout="1", env={"FAKE_HELLO_DELAY": "2"}
        )
        self.assertEqual(status, 0, out + err)

    def test_a_testee_that_never_answers_hello_fails_and_the_message_names_the_start_limit(self):
        status, _, err = self.check(self.tree(prim=VARINT_300), "--start-timeout", "1", timeout="30", mode="nohello")
        self.assertEqual(status, 1)
        self.assertIn("no answer to 'op hello' in 1 s", err)
        self.assertIn("start-up limit", err)

    def test_a_hung_later_answer_names_the_per_answer_limit(self):
        status, _, err = self.check(self.tree(prim=VARINT_300), mode="noflush", timeout="3")
        self.assertEqual(status, 1)
        self.assertIn("per-answer limit", err)

    def test_a_testee_for_another_draft_fails_the_run(self):
        root = self.tree(prim=VARINT_300)
        with open(os.path.join(root, "README.md"), "w", newline="\n") as handle:
            handle.write("Test vectors for KP-RFC 0003 (Draft -10): encoded bytes\n")
        path = os.path.join(self.tmp, "j.xml")
        status, _, err = self.check(root, "--junit", path)
        self.assertEqual(status, 1)
        self.assertIn("not for draft -10", err)
        self.assertIsNotNone(ET.parse(path).getroot().find("testcase/failure"), "the junit file says why")

    def test_a_testee_that_cannot_start(self):
        with mock.patch.dict(os.environ, self.env):
            status, _, err = run(
                ["check", "--testee", os.path.join(self.tmp, "nothing-here"), "--", self.tree(prim=VARINT_300)]
            )
        self.assertEqual(status, 1)
        self.assertIn("cannot start", err)

    def test_format_fault_fails_before_the_testee(self):
        status, _, err = self.check(self.tree(prim=VARINT_300.replace("origin: hand", "origin: nobody")))
        self.assertEqual(status, 1)
        self.assertIn("origin", err)
        self.assertEqual(self.requests(), [])


class Contexts(Case):
    SETUP = """setup: s
section: 7.5
limits: max_entities=64
level: 3
apply: t1 t2

vector: t1
section: 7.5
kind: body
type: TABLEDEF
from: server
bytes: 01
outcome: accept
origin: hand
value:
  table = 1

vector: t2
section: 7.5
kind: body
type: TABLEDEF
from: server
bytes: 02
outcome: accept
origin: hand
value:
  table = 2

"""

    @staticmethod
    def user(name, uses=True):
        lines = [f"vector: {name}", "section: 6.1", "kind: value", "type: varint"]
        lines += ["uses: s"] if uses else []
        lines += ["bytes: 01", "outcome: accept", "origin: hand", "value:", "  value = 1", ""]
        return "\n".join(lines) + "\n"

    def test_setup_is_replayed_once_and_left_when_a_vector_has_none(self):
        text = self.SETUP + self.user("u1") + self.user("u2") + self.user("u3", uses=False) + self.user("u4")
        self.write_script({"op decode value varint|01": OK_300})
        self.check(self.tree(decl_class=text))
        ops = [r[0] for r in self.requests()]
        kinds = [o.split(" ")[1] for o in ops]
        # the two TABLEDEF vectors of the setup come first and are decoded as they stand
        self.assertEqual(
            kinds,
            [
                *["hello", "reset", "decode", "decode"],
                *["reset", "limits", "level", "declare", "declare", "decode", "decode"],
                *["reset", "decode"],
                *["reset", "limits", "level", "declare", "declare", "decode"],
            ],
        )
        by_op = [r for r in self.requests() if r[0].split(" ")[1] in ("limits", "level", "declare")][:4]
        self.assertEqual(by_op[0], ["op limits", "max_entities = 64"])
        self.assertEqual(by_op[1], ["op level", "serial = 3"])
        self.assertEqual(by_op[2], ["op declare TABLEDEF", 'bytes = x"01"'])
        self.assertEqual(by_op[3], ["op declare TABLEDEF", 'bytes = x"02"'])

    def test_a_declaration_the_testee_cannot_apply_makes_the_vector_pending(self):
        self.write_script({"op decode value varint|01": OK_300})
        status, out, _ = self.check(self.tree(decl_class=self.SETUP + self.user("u1")), mode="unsupported")
        self.assertEqual(status, 0)
        self.assertIn("0 passed, 3 pending", out)

    def test_a_base_is_assembled_from_the_vectors(self):
        text = """setup: s
section: 8.2
apply: bl

vector: bl
section: 7.6
kind: body
type: BASELINE
from: server
bytes: 05 03
outcome: accept
origin: hand
value:
  head = {1}
  entity = 5
  class = 3
  row/frame = +7

vector: first
section: 8.1
kind: body
type: SNAP
from: server
uses: s
bytes: 0A
outcome: accept
origin: hand
value:
  level = 1
  entities/0/head = {1}
  entities/0/entity = 5
  entities/0/class = 3
  entities/0/start = baseline
  entities/0/row/health = +50
  entities/1/head = {1}
  entities/1/entity = 6
  entities/1/class = 4
  entities/1/start = zero
  entities/1/row/health = +60
  player/head = {1}
  player/class = 2
  player/start = zero
  player/row/pm = 9

vector: second
section: 8.1
kind: body
type: SNAP
from: server
uses: s
base: first
bytes: 0B
outcome: accept
origin: hand
value:
  level = 1
  entities/0/head = {0}
  entities/0/entity = 6
  entities/1/head = {1}
  entities/1/entity = 5
  entities/1/class = 3
  entities/1/start = base
  entities/1/row/health = +40

vector: third
section: 8.1
kind: body
type: SNAP
from: server
uses: s
base: second
bytes: 0C
outcome: accept
origin: hand
value:
  level = 1
  entities/0/head = {0}
  entities/0/entity = 5
"""
        status, out, err = self.check(self.tree(payload=text))
        self.assertEqual(status, 0, out + err)
        starts = [r for r in self.requests() if r[0] == "op start"]
        self.assertEqual(starts[0], ["op start"], "no base: the start rows are cleared")
        self.assertEqual(
            starts[1],
            [
                "op start",
                "player/class = 2",
                "player/pm = 9",
                "entity/5/class = 3",
                "entity/5/frame = +7",
                "entity/5/health = +50",
                "entity/6/class = 4",
                "entity/6/health = +60",
            ],
        )

    def test_a_base_entity_without_a_class_is_refused_unless_it_is_a_removal(self):
        text = """vector: first
section: 8.1
kind: body
type: SNAP
from: server
bytes: 0A
outcome: accept
origin: hand
value:
  level = 1
  entities/0/head = {2}
  entities/0/entity = 5
  entities/0/row/health = +50

vector: second
section: 8.1
kind: body
type: SNAP
from: server
base: first
bytes: 0B
outcome: accept
origin: hand
value:
  level = 1
"""
        status, out, err = self.check(self.tree(payload=text))
        self.assertNotEqual(status, 0)
        self.assertIn("(unless a removal)", out + err)


class Commands(Case):
    def test_junit_has_a_case_for_each_vector(self):
        self.write_script({"op decode value varint|AC02": {"status": "ok", "lines": ["value = 1"]}})
        root = self.tree(prim=VARINT_300 + "\n" + VARINT_BAD)
        path = os.path.join(self.tmp, "out", "j.xml")
        self.check(root, "--junit", path)
        suite = ET.parse(path).getroot()
        self.assertEqual((suite.get("tests"), suite.get("failures"), suite.get("skipped")), ("2", "1", "1"))
        cases = {c.get("name"): c for c in suite.iter("testcase")}
        self.assertEqual(cases["varint-300"].get("classname"), "prim")
        self.assertIsNotNone(cases["varint-300"].find("failure"))
        self.assertIsNotNone(cases["varint-padded"].find("skipped"))

    def expect_file(self, text):
        path = os.path.join(self.tmp, "expect.txt")
        with open(path, "w", encoding="utf-8", newline="\n") as handle:
            handle.write(text)
        return path

    def test_expect_fail_lists_the_vectors_that_may_fail(self):
        self.write_script({"op decode value varint|AC02": {"status": "ok", "lines": ["value = 301"]}})
        root = self.tree(prim=VARINT_300)
        status, _, err = self.check(root)
        self.assertEqual(status, 1, "a failing vector fails the run")
        listed = self.expect_file("# a comment\nprim/varint-300\tthe RFC does not decide\n")
        status, out, err = self.check(root, "--expect-fail", listed)
        self.assertEqual(status, 0, out + err)
        self.assertIn("expected failure prim/varint-300: the RFC does not decide", out)
        junit = os.path.join(self.tmp, "out", "e.xml")
        self.check(root, "--expect-fail", listed, "--junit", junit)
        failures = ET.parse(junit).getroot().get("failures")
        self.assertEqual(failures, "1", "the junit file still shows it as a failure")

    def test_expect_fail_refuses_a_stale_line_and_a_new_failure(self):
        self.write_script({"op decode value varint|AC02": OK_300})
        root = self.tree(prim=VARINT_300)
        stale = self.expect_file("prim/varint-300\tit failed once\n")
        status, _, err = self.check(root, "--expect-fail", stale)
        self.assertEqual(status, 1)
        self.assertIn("does not fail: delete its line", err)
        self.write_script({"op decode value varint|AC02": {"status": "ok", "lines": ["value = 301"]}})
        other = self.expect_file("prim/other\tnot this one\n")
        status, _, err = self.check(root, "--expect-fail", other)
        self.assertEqual(status, 1)
        self.assertIn("FAIL prim/varint-300", err)

    def test_expect_fail_covers_a_pending_vector_in_a_required_area(self):
        self.write_script({})
        root = self.tree(prim=VARINT_300)
        status, _, _ = self.check(root, "--require", "prim")
        self.assertEqual(status, 1)
        listed = self.expect_file("prim/varint-300\tthe testee has no answer\n")
        status, out, err = self.check(root, "--require", "prim", "--expect-fail", listed)
        self.assertEqual(status, 0, out + err)

    def test_expect_fail_file_needs_a_reason(self):
        root = self.tree(prim=VARINT_300)
        status, _, err = self.check(root, "--expect-fail", self.expect_file("prim/varint-300\n"))
        self.assertEqual(status, 2)
        self.assertIn("a tab and the reason", err)

    def test_list(self):
        text = VARINT_300 + "\n" + VARINT_BAD.replace("origin: hand", "origin: hand\npolicy: B.34")
        root = self.tree(prim=text)
        status, out, _ = run(["list", "--policy", "B.34", root])
        self.assertEqual(status, 0)
        self.assertEqual(out.split(), ["prim", "varint-padded", "value", "varint", "close", "1", "B.34"])
        self.assertEqual(len(run(["list", root])[1].splitlines()), 2)
        self.assertEqual(run(["list", "--area", "nosuch", root])[1], "")

    def test_a_file_selects_its_vectors(self):
        root = self.tree(prim=VARINT_300, header=VARINT_BAD)
        status, out, _ = run(["list", os.path.join(root, "core", "header.txt")])
        self.assertEqual(status, 0)
        self.assertEqual([line.split()[:2] for line in out.splitlines()], [["header", "varint-padded"]])

    def test_a_wrong_path_is_a_usage_error(self):
        self.assertEqual(run(["list", os.path.join(self.tmp, "nowhere")])[0], 2)

    def test_fill_reports_agreement(self):
        self.write_script({"op encode value varint|": {"status": "ok", "lines": ['bytes = x"AC 02"']}})
        root = self.tree(prim=VARINT_300)
        with mock.patch.dict(os.environ, self.env):
            status, out, _ = run(
                ["fill", "--testee", sys.executable, FAKE, "--testee", sys.executable, FAKE, "--", root]
            )
        self.assertEqual(status, 0)
        self.assertIn('varint-300: agreed, equal to the vector\'s bytes: x"AC 02"', out)

    def test_fill_fails_when_the_testees_disagree(self):
        other = os.path.join(self.tmp, "other.json")
        with open(other, "w", encoding="utf-8") as handle:
            json.dump({"op encode value varint|": {"status": "ok", "lines": ['bytes = x"AC 03"']}}, handle)
        self.write_script({"op encode value varint|": {"status": "ok", "lines": ['bytes = x"AC 02"']}})
        root = self.tree(prim=VARINT_300)
        with mock.patch.dict(os.environ, self.env):
            command = ["fill", "--testee", sys.executable, FAKE, "--testee", sys.executable, FAKE, other, "--", root]
            status, out, _ = run(command)
        self.assertEqual(status, 1)
        self.assertIn("varint-300: not agreed", out)


if __name__ == "__main__":
    unittest.main()
