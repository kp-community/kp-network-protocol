# SPDX-License-Identifier: GPL-2.0-or-later
"""tools.kpnp_diff: kpnp_diff.py, the differential fuzzer, against fake testees.

The comparer, the shrinkers and the mutation are tested on their own; the whole run is tested with two small testees
written in Python (a varint codec, one of them with a fault that is switched on by the environment), a vector
directory made for the test and a fake generator module, so that a run finds the fault, shrinks the input to its
smallest form, writes the skeleton and names the disagreement, and a run of two good testees finds nothing. Scratch
folders are made under KPNP_TEST_TMP (the system temp folder when it is not set).
"""

import contextlib
import gc
import io
import os
import random
import shutil
import sys
import tempfile
import types
import unittest
import weakref
from collections import Counter
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
sys.path.insert(0, TOOLS)
import kpnp_diff as kd  # noqa: E402
import kpnp_vecfmt as vf  # noqa: E402
import kpnp_vectors as kv  # noqa: E402

FAKE = r"""
import os
import sys

sys.path.insert(0, sys.argv[1])
import kpnp_vecfmt as vf

BUG = os.environ.get("DIFF_BUG", "")


def reply(status, lines=()):
    sys.stdout.write(status + "\n" + "".join(x + "\n" for x in lines) + "end\n")
    sys.stdout.flush()


def varint(data):
    value = shift = 0
    for i, b in enumerate(data):
        value |= (b & 0x7F) << shift
        shift += 7
        if not b & 0x80:
            if b == 0 and i > 0 and BUG != "overlong":
                return "reject close 1", None
            return None, value
    return "reject wait", None


def encode(value):
    out = bytearray()
    while True:
        low, value = value & 0x7F, value >> 7
        out.append(low | (0x80 if value else 0))
        if not value:
            break
    if BUG == "enc300" and out == bytearray(b"\xac\x02"):
        out = bytearray(b"\xac\x82\x00")
    return bytes(out)


while True:
    head = sys.stdin.readline()
    if not head:
        break
    params = {}
    while True:
        line = sys.stdin.readline().rstrip("\n")
        if line == "end":
            break
        path, _, text = line.partition(" = ")
        params[path] = vf.parse_literal(text)
    words = head.split()
    op = words[1]
    if op == "hello":
        reply("ok", ['testee = "fake-' + (BUG or "good") + '"', 'draft = "-09"'])
    elif op in ("reset", "limits", "level", "start"):
        reply("ok")
    elif op == "decode" and words[2:4] == ["value", "varint"]:
        if BUG in ("errdecode", "die") and len(params["bytes"].val) > 1:
            if BUG == "die":
                sys.exit(0)
            reply("error adapter")
            continue
        status, value = varint(params["bytes"].val)
        if status:
            reply(status)
        else:
            value += 1 if BUG == "dec300" and value == 300 else 0
            reply("ok", ["value = " + vf.format_literal(vf.Lit("u", value))])
    elif op == "encode" and words[2:4] == ["value", "varint"] and "value" not in params:
        reply("error no value")
    elif op == "encode" and words[2:4] == ["value", "varint"]:
        reply("ok", ["bytes = " + vf.format_literal(vf.Lit("hex", encode(params["value"].val)))])
    else:
        reply("unsupported")
"""

README = "<!-- SPDX-License-Identifier: GPL-2.0-or-later -->\n# KPNP test vectors\n\nTest vectors (Draft -09).\n"
VECTORS = """vector: varint-300
section: 6.1
kind: value
type: varint
bytes: AC 02
encode: exact
outcome: accept
origin: hand
value:
  value = 300

vector: varint-one
section: 6.1
kind: value
type: varint
bytes: 01
encode: exact
outcome: accept
origin: hand
value:
  value = 1

vector: message-unsupported
section: 6.2
kind: message
type: HELLO
from: client
bytes: 01 00
outcome: close 1
why: a body that is cut short.
origin: hand
"""


def u(n):
    return vf.Lit("u", n)


def ok(**params):
    return kv.Answer("ok", {k: u(v) for k, v in params.items()})


class Scratch(unittest.TestCase):
    def setUp(self):
        base = os.environ.get("KPNP_TEST_TMP") or None
        self.dir = tempfile.mkdtemp(prefix="kpnp-diff-", dir=base)
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.vectors = os.path.join(self.dir, "vectors")
        os.makedirs(os.path.join(self.vectors, "core"))
        with open(os.path.join(self.vectors, "README.md"), "w", newline="\n") as handle:
            handle.write(README)
        with open(os.path.join(self.vectors, "core", "prim.txt"), "w", newline="\n") as handle:
            handle.write(VECTORS)
        self.script = os.path.join(self.dir, "fake_varint_testee.py")
        with open(self.script, "w", newline="\n") as handle:
            handle.write(FAKE)
        self.out = os.path.join(self.dir, "out")

    def command(self, bug=""):
        """A --a/--b command line; the fault is chosen by a variable of the environment of the child, so a testee with
        a fault is a copy of the script with its fault written in."""
        if not bug:
            return f'"{sys.executable}" "{self.script}" "{TOOLS}"'
        copy = os.path.join(self.dir, f"fake_{bug}.py")
        with open(copy, "w", newline="\n") as handle:
            handle.write(f'import os\nos.environ["DIFF_BUG"] = "{bug}"\n' + FAKE)
        return f'"{sys.executable}" "{copy}" "{TOOLS}"'

    def run_diff(self, a, b, *extra, cases=200):
        argv = ["--a", a, "--b", b, "--seed", "7", "--cases", str(cases), "--vectors", self.vectors, "--out", self.out]
        stdout, stderr = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
            try:
                status = kd.main([*argv, *extra])
            except SystemExit as err:
                status = err.code
        return status, stdout.getvalue(), stderr.getvalue()


class ComparerTest(unittest.TestCase):
    def test_equal_answers_agree(self):
        self.assertIsNone(kd.differences(ok(value=1), ok(value=1)))
        self.assertIsNone(kd.differences(kv.Answer("reject close 1", {}), kv.Answer("reject close 1", {})))
        self.assertIsNone(kd.differences(kv.Answer("error a", {}), kv.Answer("error b", {})))

    def test_unsupported_is_pending_not_a_difference(self):
        self.assertIsNone(kd.differences(kv.Answer("unsupported", {}), ok(value=1)))
        self.assertIsNone(kd.differences(ok(value=1), kv.Answer("unsupported", {})))

    def test_status_and_outcome_differences(self):
        diff = kd.differences(kv.Answer("reject close 1", {}), ok(value=1))
        self.assertEqual(diff["statuses"], ("reject close 1", "ok"))
        diff = kd.differences(kv.Answer("reject wait", {}), kv.Answer("reject close 1", {}))
        self.assertEqual(diff["statuses"], ("reject wait", "reject close 1"))

    def test_value_and_path_differences(self):
        diff = kd.differences(ok(value=1, extra=2), ok(value=2))
        self.assertEqual(diff["paths"], ["extra", "value"])
        self.assertIn("value: 1 / 2", diff["text"])
        self.assertIn("extra: 2 / -", diff["text"])

    def test_a_fault_is_a_difference_even_between_two_faults(self):
        diff = kd.differences(kd.fault_answer("no answer"), kd.fault_answer("ended"))
        self.assertEqual(diff["statuses"], ("fault", "fault"))

    def test_a_hello_value_difference_is_a_finding(self):
        diff = kd.differences(ok(**{"params/0/value": 2500}), ok(**{"params/0/value": 1000}))
        self.assertEqual(diff["paths"], ["params/0/value"])
        self.assertEqual(kd.signature("body", "HELLO", diff), "body/HELLO|ok|ok|params/#/value")
        self.assertFalse(hasattr(kd, "is_shape"))  # one exclusion mechanism: the --known file

    def test_every_path_that_differs_is_in_the_signature(self):
        names = {f"entities/{i}/f{i}": 1 for i in range(9)}
        diff = kd.differences(ok(**names), ok(**{k: 2 for k in names}))
        self.assertEqual(len(kd.signature("body", "SNAP", diff).split("|")[3].split(",")), 9)

    def test_signature_normalises_list_indices(self):
        one = kd.differences(ok(**{"entities/3/head": 1}), ok(**{"entities/3/head": 2}))
        two = kd.differences(ok(**{"entities/9/head": 1}), ok(**{"entities/9/head": 2}))
        self.assertEqual(kd.signature("body", "SNAP", one), kd.signature("body", "SNAP", two))
        self.assertEqual(kd.signature("body", "SNAP", one), "body/SNAP|ok|ok|entities/#/head")


class MutationTest(unittest.TestCase):
    def test_deterministic_for_a_seed(self):
        data = bytes(range(1, 40))
        runs = [[kd.mutate(random.Random(5), data, [b"\x01\x02"]) for _ in range(1)] for _ in range(2)]
        self.assertEqual(runs[0], runs[1])
        seen = {kd.mutate(random.Random(n), data, [b"\xff\xff"])[0] for n in range(200)}
        self.assertGreater(len(seen), 100)

    def test_every_mutator_runs_on_any_input(self):
        rng = random.Random(1)
        for mutator, _ in kd.MUTATORS:
            for data in (b"", b"\x00", b"\x80\x01", bytes(range(30))):
                out, note = mutator(rng, data, [b"\x05\x06"])
                self.assertIsInstance(out, bytes)
                self.assertTrue(note)

    def test_varint_lengthened_keeps_the_value(self):
        out, _ = kd.m_varint_longer(random.Random(1), b"\x05", [])
        self.assertEqual(out[0], 0x85)
        self.assertEqual(out[-1], 0)
        self.assertTrue(all(b == 0x80 for b in out[1:-1]))

    def test_truncation_never_grows(self):
        for n in range(50):
            out, _ = kd.m_truncate(random.Random(n), b"abcdefgh", [])
            self.assertLessEqual(len(out), 8)

    def test_mutant_item_carries_bytes_and_start(self):
        src = vf.parse_file(
            b"vector: v\nsection: 8.2\nkind: record\ntype: entity\nuses: a2\nbytes: 01 02\noutcome: accept\n"
            b"origin: hand\nvalue:\n  head = {0}\nstart:\n  prev = 3\n"
        )[0]
        item = kd.mutant_item(src, b"\xff")
        self.assertEqual(kv.bytes_of(item), b"\xff")
        self.assertEqual(item.fields["uses"], "a2")
        self.assertIn("start", item.blocks)
        self.assertEqual(kv.bytes_of(kd.mutant_item(src, b"")), b"")


class ShrinkTest(unittest.TestCase):
    def test_bytes_shrink_to_the_needed_ones(self):
        data = bytes(range(1, 60)) + b"\x80\x00" + bytes(range(1, 30))
        small = kd.shrink_bytes(data, lambda d: b"\x80\x00" in d)
        self.assertEqual(small, b"\x80\x00")

    def test_bytes_keep_what_the_predicate_needs(self):
        small = kd.shrink_bytes(b"\x01\x02\x03\x04\x05", lambda d: len(d) >= 3 and d[0] == 1)
        self.assertEqual(len(small), 3)
        self.assertEqual(small[0], 1)

    def test_bytes_shrink_stops_at_the_budget(self):
        calls = []

        def still(data):
            calls.append(data)
            return True

        kd.shrink_bytes(bytes(500), still, budget=20)
        self.assertLessEqual(len(calls), 25)

    def test_tree_drops_members_and_fields(self):
        tree = {"records": [{"a": u(1), "b": u(2)}, {"a": u(3), "b": u(4)}, {"a": u(5), "b": u(6)}], "level": u(1)}

        def still(t):
            return any(r.get("a") == u(3) for r in t.get("records", []))

        small = kd.shrink_tree(tree, still)
        self.assertEqual(small, {"records": [{"a": u(3)}]})
        self.assertEqual(len(tree["records"]), 3)  # the argument is not changed

    def test_a_large_tree_shrinks_in_time_and_shares_what_it_keeps(self):
        """A tree of 20000 leaves (a class of 255 fields makes one a tenth the size): the shrink copies the path to
        a dropped member, not the tree, so it ends in seconds; the bound is far above what it takes."""
        import time

        tree = {"records": [{f"f{j}": u(j) for j in range(100)} for _ in range(200)], "level": u(1)}
        started = time.monotonic()
        small = kd.shrink_tree(tree, lambda t: any("f5" in r for r in t.get("records", [])), budget=600)
        self.assertLess(time.monotonic() - started, 60)
        self.assertTrue(any("f5" in r for r in small["records"]))  # still what it was asked to keep
        self.assertLess(len(small["records"]), 200)  # and smaller: the budget of 600 tries is spent on dropping
        variant = next(v for v in kd.tree_variants(tree) if "records" in v)
        self.assertIs(variant["records"][0], tree["records"][0])  # what is not on the path is shared
        self.assertEqual(len(tree["records"]), 200)

    def test_tree_variants_close_up_lists(self):
        variants = list(kd.tree_variants({"x": [u(1), u(2)]}))
        self.assertIn({"x": [u(2)]}, variants)
        self.assertIn({"x": [u(1)]}, variants)
        self.assertIn({}, variants)


class FakePair(Scratch):
    def test_pair_reports_a_dead_testee_as_a_fault_and_goes_on(self):
        script = os.path.join(self.dir, "dies.py")
        with open(script, "w", newline="\n") as handle:
            handle.write(
                "import sys\nfor line in sys.stdin:\n"
                "    if line.startswith('op hello'):\n        sys.stdin.readline()\n"
                '        print(\'ok\\ntestee = "d"\\ndraft = "-09"\\nend\', flush=True)\n'
                "    elif line.startswith('op decode'):\n        sys.exit(0)\n"
                "    else:\n        sys.stdin.readline()\n        print('ok\\nend', flush=True)\n"
            )
        loaded, errors = kv.load_roots([self.vectors], None)
        self.assertEqual(errors, [])
        world = loaded[0][0]
        good = kv.Testee(self.command().replace('"', "").split(" ")[:0] or [sys.executable, self.script, TOOLS], 5)
        bad = kv.Testee([sys.executable, script], 5)
        pair = kd.Pair(world, good, bad, "-09")
        pair.start()
        try:
            item = world.by_name["varint-300"]
            answers = pair.decode_both(item)
            self.assertEqual(answers[0].status, "ok")
            self.assertEqual(answers[1].word, "fault")
            self.assertEqual(kd.differences(*answers)["statuses"], ("ok", "fault"))
            self.assertEqual(pair.decode_both(item)[1].word, "fault")  # restarted, and faults again
        finally:
            pair.stop()


class RunTest(Scratch):
    def test_two_good_testees_find_nothing(self):
        status, out, _ = self.run_diff(self.command(), self.command())
        self.assertEqual(status, 0, out)
        self.assertIn("disagreements: 0 signatures, 0 not listed", out)
        self.assertIn("pending (unsupported): fake-good message HELLO", out)
        self.assertFalse(os.path.exists(self.out))

    def test_a_lenient_decoder_is_found_shrunk_and_written(self):
        status, out, _ = self.run_diff(self.command(), self.command("overlong"), cases=300)
        self.assertEqual(status, 1, out)
        self.assertIn("NEW value/varint|reject close 1|ok|-|8000", out)
        names = sorted(os.listdir(self.out))
        self.assertEqual(len(names), 1)
        with open(os.path.join(self.out, names[0]), "rb") as handle:
            text = handle.read()
        items = vf.parse_file(text)  # the skeleton is a file of the vector format
        vector = items[-1]
        self.assertEqual(vector.fields["kind"], "value")
        self.assertEqual(vector.fields["type"], "varint")
        self.assertEqual(vector.fields["outcome"], "close 1")
        self.assertEqual(len(kv.bytes_of(vector)), 2)  # the smallest overlong varint: 80 00
        self.assertIn(b"# fake-overlong (b): ok", text)
        self.assertIn(b"classify:", text)

    def test_known_signatures_are_not_new(self):
        known = os.path.join(self.dir, "known.txt")
        with open(known, "w", newline="\n") as handle:
            handle.write("# triaged\nvalue/varint|reject close 1|ok|-|8000\tthe fake is lenient\n")
        status, out, _ = self.run_diff(self.command(), self.command("overlong"), "--known", known, cases=300)
        self.assertEqual(status, 0, out)
        self.assertIn("known value/varint|reject close 1|ok|-|8000", out)
        self.assertIn("1 signatures, 0 not listed", out)

    def test_known_lines_that_nothing_matched_are_reported_and_can_fail_the_run(self):
        known = os.path.join(self.dir, "known.txt")
        with open(known, "w", newline="\n") as handle:
            handle.write(
                "value/varint|reject close 1|ok|-|8000\tmatched\n"
                "value/zigzag|ok|ok|value\tnever happens\n"
                "body/NOPE|ok|ok|-|*\ta class that matches nothing\n"
            )
        a, b = self.command(), self.command("overlong")
        status, out, _ = self.run_diff(a, b, "--known", known, cases=300)
        self.assertEqual(status, 0, out)  # reported, and no failure unless asked
        self.assertIn("unused value/zigzag|ok|ok|value\tnever happens", out)
        self.assertIn("unused body/NOPE|ok|ok|-|*\ta class that matches nothing", out)
        self.assertNotIn("unused value/varint", out)
        self.assertIn("2 of 3", out)
        status, out, _ = self.run_diff(a, b, "--known", known, "--fail-unused", cases=300)
        self.assertEqual(status, 1, out)
        status, out, _ = self.run_diff(a, a, "--fail-unused", cases=100)
        self.assertEqual(status, 0, out)  # no --known file: nothing is unused

    def test_a_class_line_is_used_by_the_signatures_it_covers(self):
        self.assertEqual(kd.unused_known({"a|b|*": "x", "c": "y", "d|e": "z"}, ["a|b|1", "d|e"]), ["c"])

    def test_one_testee_refusing_the_request_is_a_finding(self):
        status, out, _ = self.run_diff(self.command(), self.command("errdecode"), cases=300)
        self.assertEqual(status, 1, out)
        self.assertRegex(out, r"NEW value/varint\|(ok|reject close 1)\|error\|-\|")
        self.assertNotIn("refused (both", out)

    def test_both_testees_refusing_the_request_is_counted_and_is_no_finding(self):
        status, out, _ = self.run_diff(self.command("errdecode"), self.command("errdecode"), cases=300)
        self.assertEqual(status, 0, out)
        self.assertIn("refused (both testees answered error): value/varint:", out)

    def test_a_refusal_against_a_dead_testee_is_a_finding(self):
        status, out, _ = self.run_diff(self.command("errdecode"), self.command("die"), cases=300)
        self.assertEqual(status, 1, out)
        self.assertRegex(out, r"NEW value/varint\|error\|fault\|-\|")

    def test_a_class_line_names_every_input_of_one_failure(self):
        known = {"value/varint|reject close 1|ok|-|8*": "class"}
        self.assertTrue(kd.is_known("value/varint|reject close 1|ok|-|8000", known))
        self.assertTrue(kd.is_known("value/varint|reject close 1|ok|-|80FF", known))
        self.assertFalse(kd.is_known("value/varint|reject close 1|ok|-|0000", known))
        self.assertFalse(kd.is_known("value/zigzag|reject close 1|ok|-|8000", known))
        self.assertFalse(kd.is_known("value/varint|reject close 1|ok|value", known))

    def test_the_run_is_deterministic_in_the_seed(self):
        one = self.run_diff(self.command(), self.command("overlong"), cases=150)[1]
        two = self.run_diff(self.command(), self.command("overlong"), cases=150)[1]
        strip = lambda text: [x for x in text.split("\n") if not x.startswith("kpnp_diff:")]  # noqa: E731
        self.assertEqual(strip(one), strip(two))

    def test_kinds_select_the_vectors(self):
        status, out, err = self.run_diff(self.command(), self.command("overlong"), "--kinds", "message")
        self.assertEqual(status, 0, out + err)
        self.assertIn("pending (unsupported): fake-good message HELLO", out)
        self.assertNotIn("value/varint", out)
        status, _, err = self.run_diff(self.command(), self.command(), "--kinds", "demo")
        self.assertEqual(status, 2)
        self.assertIn("selects no vector", err)

    def test_wrong_known_file_is_a_usage_error(self):
        bad = os.path.join(self.dir, "bad.txt")
        with open(bad, "w", newline="\n") as handle:
            handle.write("a signature with no reason\n")
        status, _, err = self.run_diff(self.command(), self.command(), "--known", bad)
        self.assertEqual(status, 2)
        self.assertIn("a tab and the reason", err)

    def test_max_written_limits_the_files_not_the_count(self):
        status, out, _ = self.run_diff(self.command(), self.command("overlong"), "--max-written", "0", cases=300)
        self.assertEqual(status, 1)
        self.assertIn("(not written: --max-written)", out)
        self.assertFalse(os.path.exists(self.out))


class FakeTree(dict):
    """What kpnp_gen's Tree is: a dict of paths with attributes beside it."""

    mode, side, place, conn, start, base, setup, outcome = "both", None, None, None, None, None, None, None

    def __init__(self, kind, vtype, **paths):
        super().__init__(paths)
        self.kind, self.type = kind, vtype


class FakeSetup:
    def __init__(self, level=2):
        self.level = level
        self.limits = {}
        self.declarations = []
        self.replays = 0

    def replay(self):
        self.replays += 1
        return [("reset", []), ("level", [("serial", u(self.level))])]


class StubPair:
    """Two sessions that answer nothing: for the parts of a run that need no testee."""

    def __init__(self, decode=None):
        self.sessions = [types.SimpleNamespace(name="a", context=None), types.SimpleNamespace(name="b", context=None)]
        self.names = ["a", "b"]
        self.pending = Counter()
        self.generation = 0
        self.decode = decode
        self.asked = []

    def ask(self, session, op, params):
        self.asked.append((session.name, op))
        return None

    def decode_both(self, item):
        return self.decode(item)

    def note_pending(self, item, answers):
        pass


def stub_run(pair, out, **args):
    options = types.SimpleNamespace(out=out, seed=1, max_written=10, kinds=[], cases=1)
    options.__dict__.update(args)
    return kd.Run(pair, options, {})


class StubRunTest(Scratch):
    def source(self, data=b"\x01\x02\x03\x04\x05"):
        text = f"vector: v\nsection: 6.1\nkind: value\ntype: varint\nbytes: {kd.hexrun_text(data)}\n"
        return vf.parse_file((text + "outcome: accept\norigin: hand\nvalue:\n  value = 1\n").encode())[0]

    def test_a_shrink_keeps_the_whole_signature(self):
        def decode(item):
            n = len(kv.bytes_of(item))
            path = "x" if n >= 2 else "y"  # a smaller input would differ elsewhere
            if n == 0:
                return [ok(x=1), ok(x=1)]
            return [ok(**{path: 1}), ok(**{path: 2})]

        run = stub_run(StubPair(decode), self.out)
        run.decode_case(1, "area", self.source(), b"\x01\x02\x03\x04\x05", "test")
        (finding,) = run.findings.values()
        self.assertEqual(finding.sig, "value/varint|ok|ok|x")
        self.assertEqual(len(kv.bytes_of(finding.item)), 2)
        self.assertEqual(finding.diff["paths"], ["x"])

    def test_a_status_difference_is_listed_with_its_shrunk_bytes(self):
        def decode(item):
            n = len(kv.bytes_of(item))
            return [kv.Answer("reject close 1", {}), ok(value=1)] if n >= 2 else [ok(value=1), ok(value=1)]

        run = stub_run(StubPair(decode), self.out)
        run.decode_case(1, "area", self.source(), b"\x07\x08\x09", "test")
        (sig,) = run.findings
        self.assertEqual(sig, "value/varint|reject close 1|ok|-|0000")

    def test_a_shrink_that_cannot_be_repeated_keeps_the_first_case(self):
        calls = []

        def decode(item):
            calls.append(1)
            if len(calls) == 1:
                return [kv.Answer("reject close 1", {}), ok(value=1)]
            return [ok(value=1), ok(value=1)]  # never again

        run = stub_run(StubPair(decode), self.out)
        run.decode_case(1, "area", self.source(), b"\x07\x08", "test")
        (finding,) = run.findings.values()
        self.assertEqual(kv.bytes_of(finding.item), b"\x07\x08")
        self.assertEqual(finding.answers[0].word, "reject")

    def test_a_setup_is_held_and_compared_by_identity(self):
        first, second = FakeSetup(), FakeSetup()  # equal to look at, two objects
        run = stub_run(StubPair(), self.out)
        tree = FakeTree("value", "varint", value=u(1))
        tree.setup = first
        run.prepare(tree)
        run.prepare(tree)
        self.assertEqual(first.replays, 2)  # once for each testee, and not again
        other = FakeTree("value", "varint", value=u(1))
        other.setup = second
        run.prepare(other)
        self.assertEqual(second.replays, 2)  # the same to look at is not the same setup
        self.assertIs(run.prepared[0], second)

    def test_the_cache_keeps_its_setup_alive_so_that_an_id_is_never_reused(self):
        run = stub_run(StubPair(), self.out)
        tree = FakeTree("value", "varint", value=u(1))
        tree.setup = FakeSetup()
        run.prepare(tree)
        held = weakref.ref(tree.setup)
        del tree
        gc.collect()
        self.assertIsNotNone(held())  # a new setup cannot take the place in memory of one the cache compares to
        run.prepare(FakeTree("value", "varint", value=u(1)))  # a tree with no setup replaces it
        gc.collect()
        self.assertIsNone(held())

    def test_a_shrunk_generated_finding_is_marked(self):
        a, b = ok(value=1), ok(value=2)
        item = kd.case_item(FakeTree("value", "varint", value=u(1)))
        for shrunk in (True, False):
            extra = {"tree": FakeTree("value", "varint", value=u(1)), "shrunk": shrunk}
            found = kd.Finding(1, "generated", "how", item, kd.differences(a, b), (a, b), "sig", extra)
            self.assertEqual(b"shrunk by dropping members" in kd.skeleton(found, 1, ["a", "b"]).encode(), shrunk)


class GenerateTest(Scratch):
    def fake_gen(self, values, with_setup=False):
        gen = types.ModuleType("kpnp_gen")
        gen.kinds = lambda: [("value", "varint"), ("message", None)]
        calls = []

        def generate(kind, vtype, rng, setup=None):
            calls.append((kind, vtype, setup))
            if kind == "message":
                tree = FakeTree("message", None, type=u(0), body=vf.Lit("hex", b""))
                return tree
            tree = FakeTree("value", "varint", value=u(rng.choice(values)))
            tree.setup = setup
            return tree

        gen.generate = generate
        gen.calls = calls
        if with_setup:
            gen.NEEDS_SETUP = {("value", "varint")}
            gen.make_setup = lambda rng: FakeSetup()
        return gen

    def finding_text(self):
        names = os.listdir(self.out)
        self.assertEqual(len(names), 1)
        with open(os.path.join(self.out, names[0]), "rb") as handle:
            return handle.read()

    def run_gen(self, gen, bug_b, cases=60, *extra):
        with mock.patch.object(kd, "load_gen", return_value=gen):
            return self.run_diff(
                self.command(), self.command(bug_b), "--gen", "--kinds", "value/varint,message", *extra, cases=cases
            )

    def test_generated_values_are_encoded_by_both_and_compared(self):
        gen = self.fake_gen([1, 127, 128, 300, 70000])
        status, out, _ = self.run_gen(gen, "enc300")
        self.assertEqual(status, 1, out)
        self.assertIn("NEW value/varint|ok|ok|bytes", out)
        self.assertEqual({(c[0], c[1]) for c in gen.calls}, {("value", "varint"), ("message", None)})
        text = self.finding_text()
        vector = vf.parse_file(text)[-1]
        self.assertEqual(dict(kv.flatten(vector.blocks["value"])), {"value": u(300)})  # shrunk to the one value
        self.assertEqual(vector.fields["encode"], "exact")
        self.assertEqual(kv.bytes_of(vector), bytes([0xAC, 0x02]))
        self.assertIn(b"# fake-enc300 (b): ok", text)

    def test_what_each_testee_makes_of_the_others_bytes_is_reported(self):
        status, out, _ = self.run_gen(self.fake_gen([300]), "enc300", 10)
        self.assertEqual(status, 1, out)
        self.assertIn("the bytes of b decode as reject / reject", out)

    def test_a_decoder_that_reads_the_encoded_bytes_differently_is_found(self):
        status, out, _ = self.run_gen(self.fake_gen([300]), "dec300", 10)
        self.assertEqual(status, 1, out)
        self.assertIn("NEW value/varint|ok|ok|value", out)
        self.assertEqual(kv.bytes_of(vf.parse_file(self.finding_text())[-1]), bytes([0xAC, 0x02]))

    def test_two_decoders_that_are_wrong_alike_still_fail(self):
        gen = self.fake_gen([300])
        with mock.patch.object(kd, "load_gen", return_value=gen):
            status, out, _ = self.run_diff(
                self.command("dec300"), self.command("dec300"), "--gen", "--kinds", "value/varint", cases=10
            )
        self.assertEqual(status, 1, out)
        self.assertIn("NEW value/varint|wrong|wrong|value", out)
        self.assertIn("against the value: a decodes value as 301", out)

    def test_a_decoding_is_checked_against_the_outcome_a_tree_names(self):
        gen = self.fake_gen([1])
        original = gen.generate

        def generate(kind, vtype, rng, setup=None):
            tree = original(kind, vtype, rng, setup)
            tree.outcome = "skip"  # the value says: a receiver skips it
            return tree

        gen.generate = generate
        status, out, _ = self.run_gen(gen, "", 6)
        self.assertEqual(status, 1, out)
        self.assertIn("|wrong|wrong|", out)
        self.assertIn("answered ok", out)

    def test_good_encoders_agree_and_decode_each_other(self):
        status, out, _ = self.run_gen(self.fake_gen([0, 5, 200, 99999]), "", 80)
        self.assertEqual(status, 0, out)
        self.assertIn("pending (unsupported): fake-good message: ", out)

    def test_a_generated_setup_is_replayed_and_written_into_the_finding(self):
        gen = self.fake_gen([300], with_setup=True)
        status, out, _ = self.run_gen(gen, "enc300", 40)
        self.assertEqual(status, 1, out)
        setups = len({id(c[2]) for c in gen.calls if c[0] == "value"})
        self.assertTrue(2 <= setups <= 6, setups)  # a setup serves a few cases
        items = vf.parse_file(self.finding_text())
        setup = next(i for i in items if i.kind == "setup")
        self.assertEqual(setup.fields["level"], "2")
        self.assertEqual(items[-1].fields["uses"], setup.name)

    def test_strict_empties_the_generators_avoid_set(self):
        gen = self.fake_gen([1])
        gen.AVOID = {"param-order": "text"}
        self.run_gen(gen, "", 3, "--strict")
        self.assertEqual(gen.AVOID, {})

    def test_a_missing_generator_is_said(self):
        with mock.patch.object(kd, "load_gen", return_value=None):
            status, out, err = self.run_diff(self.command(), self.command(), "--gen", cases=20)
        self.assertEqual(status, 0, out)
        self.assertIn("kpnp_gen.py is not there", err)

    def test_a_tree_makes_the_requests_its_attributes_say(self):
        tree = FakeTree("body", "READY", serial=u(3))
        tree.mode, tree.side, tree.place = "decode", "server", "S0"
        item = kd.case_item(tree)
        self.assertEqual(kv.op_line("decode", item), "decode body READY from=server in=S0")
        self.assertEqual(kv.op_line("encode", item), "encode body READY from=server")
        tree.place = "D"
        self.assertNotIn("in", kd.case_item(tree).fields)
        decl = kd.Declaration({"table": u(1)}, "TABLEDEF")
        self.assertEqual(kv.op_line("encode", kd.case_item(decl)), "encode body TABLEDEF from=server")

    def test_kinds_may_be_words(self):
        self.assertEqual(kd.spec_of("body/SNAP"), ("body", "SNAP"))
        self.assertEqual(kd.spec_of("demo"), ("demo", None))
        self.assertEqual(kd.spec_of(("stuffed", None)), ("stuffed", None))


if __name__ == "__main__":
    unittest.main()
