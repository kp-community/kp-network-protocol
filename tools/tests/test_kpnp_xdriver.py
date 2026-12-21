# SPDX-License-Identifier: GPL-2.0-or-later
"""vectors.xdriver: `kpnp_vectors.py xcheck`, the driver of the exchange vectors, against a fake testee.

The fake (fixtures/xfake_testee.py) answers from a script, so each case says what the testee says and what the driver
must make of it: the open request, every step and every wake polled (read from the log of the requests), a datagram
polled outside every window recorded and matched by none, an unasserted datagram that breaks an always-on rule, a wake
that never moves, the joining of what each recv delivered, the words of a give-up, `policy: alike`, unsupported as
pending, --require, the draft, a command given as one string and the junit file. Scratch folders are made under
KPNP_TEST_TMP (the system temp folder when it is not set).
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

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
sys.path.insert(0, TOOLS)
import kpnp_vectors as kv  # noqa: E402

FAKE = os.path.join(HERE, "fixtures", "xfake_testee.py")
CONN = 0x5E01C2A7
ACK_ONLY = "41A7C2015E" + "0000" + "0000" + "00000000" + "00" + "0000"  # sequence 0, ack 0, no bits, no delay, one PAD
HELLO_DG = 'x"40A7C2015E0000" stream 0 0 x"0903010101"'


def vector(name="v", setup="side = server, conn = 0x5E01C2A7, peer = none", end=10000, why="a reason", **fields):
    steps = fields.pop("steps", ["at 0 expect ended open"])
    lines = [f"vector: {name}", "kind: exchange", "rfc: 5.3", "req: REQ-ACK-005", "origin: hand", f"why: {why}"]
    lines += [f"{k}: {v}" for k, v in fields.items()]
    lines += [f"setup: {setup}"] + [f"step: {s}" for s in steps] + [f"end: {end}"]
    return "\n".join(lines) + "\n"


def run(argv):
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
        self.tmp = tempfile.mkdtemp(prefix="kpnp-xdriver-", dir=base)
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.log = os.path.join(self.tmp, "log.txt")
        self.script_path = os.path.join(self.tmp, "script.json")
        self.env = {"FAKE_LOG": self.log, "FAKE_SCRIPT": self.script_path}
        self.script({})

    def script(self, script):
        with open(self.script_path, "w", encoding="utf-8") as handle:
            json.dump(script, handle)

    def tree(self, **areas):
        """A vectors folder with delivery/<area>.txt for each keyword; returns the delivery folder."""
        folder = os.path.join(self.tmp, "vectors", "delivery")
        os.makedirs(folder, exist_ok=True)
        for area, text in areas.items():
            with open(os.path.join(folder, f"{area}.txt"), "w", encoding="ascii", newline="\n") as handle:
                handle.write(text)
        return folder

    def xcheck(self, folder, *extra, command=None):
        saved = {k: os.environ.get(k) for k in self.env}
        os.environ.update(self.env)
        try:
            testee = command or [sys.executable, FAKE]
            return run(["xcheck", "--testee", *testee, "--timeout", "5", "--start-timeout", "20", *extra, "--", folder])
        finally:
            for key, value in saved.items():
                if value is None:
                    os.environ.pop(key, None)
                else:
                    os.environ[key] = value

    def requests(self):
        """[(op, {path: text})] from the log, in order."""
        out, block = [], []
        with open(self.log, encoding="utf-8") as handle:
            for line in handle.read().splitlines():
                if line == "end":
                    out.append((block[0].split(" ")[1], dict(item.split(" = ", 1) for item in block[1:])))
                    block = []
                elif line:
                    block.append(line)
        return out

    def poll_times(self):
        return [int(p["now"]) for op, p in self.requests() if op == "poll"]


class Basics(Case):
    def test_pass_and_the_summary(self):
        folder = self.tree(area=vector(steps=["at 0 expect ended open"]))
        status, out, err = self.xcheck(folder)
        self.assertEqual((status, err), (0, ""))
        self.assertIn("1 passed, 0 pending, 0 failed", out)

    def test_open_request_carries_the_setup(self):
        setup = "side = client, conn = 0x5E01C2A7, own/window = 4096, own/ack_delay = 10, peer/mtu = 800"
        self.xcheck(self.tree(area=vector(setup=setup, steps=["at 0 expect ended open"])))
        params = next(p for op, p in self.requests() if op == "open")
        self.assertEqual(
            params,
            {
                "now": "0",
                "side": "client",
                "conn": "0x5E01C2A7",
                "own/window": "4096",
                "own/ack_delay": "10",
                "peer/mtu": "800",
            },
        )

    def test_peer_none_sends_no_peer_path(self):
        self.xcheck(self.tree(area=vector(steps=["at 0 expect ended open"])))
        _, params = next(r for r in self.requests() if r[0] == "open")
        self.assertFalse([p for p in params if p.startswith("peer")])

    def test_every_action_step_is_one_request(self):
        steps = [
            f"at 0 recv {HELLO_DG} -> accept",
            'at 10 send stream 0 9 x"010101"',
            'at 20 send direct 2 x"AA" until 500',
            'at 30 send direct 2 x""',
            "at 40 hello mtu = 800, ack_delay = 10",
            "at 50 rate 2500",
            'at 60 close 3 "bye"',
        ]
        self.xcheck(self.tree(area=vector(steps=steps)))
        seen = {op: params for op, params in self.requests() if op not in ("hello", "open", "poll", "ended")}
        self.assertEqual(seen["recv"]["bytes"], 'x"40 A7 C2 01 5E 00 00 01 07 00 00 09 03 01 01 01"')
        self.assertEqual((seen["hello_peer"]["peer/mtu"], seen["hello_peer"]["peer/ack_delay"]), ("800", "10"))
        self.assertEqual(seen["rate"]["rate"], "2500")
        self.assertEqual((seen["close"]["reason"], seen["close"]["text"]), ("3", '"bye"'))
        sends = [p for op, p in self.requests() if op == "send"]
        self.assertEqual([p.get("stream") for p in sends], ["0", None, None])
        self.assertEqual([p.get("expires") for p in sends], [None, "500", "none"])
        self.assertEqual(sends[1]["direct"], "1")

    def test_a_recv_outcome_that_differs_fails_with_its_line(self):
        self.script({"recv": {"40A7C2015E0000": {"status": "discard", "lines": []}}})
        status, _, err = self.xcheck(self.tree(area=vector(steps=['at 0 recv x"40A7C2015E0000" -> accept'])))
        self.assertEqual(status, 1)
        self.assertIn("FAIL area/v: line 8: recv: expected accept, got discard", err)

    def test_close_1_answer(self):
        self.script({"recv": {"40A7C2015E0000": {"status": "close 1", "lines": []}}})
        status, _, _ = self.xcheck(self.tree(area=vector(steps=['at 0 recv x"40A7C2015E0000" -> close 1'])))
        self.assertEqual(status, 0)


class Schedule(Case):
    def test_every_step_time_and_every_wake_is_polled(self):
        self.script({"wakes": [2000, 3000, 20000]})
        folder = self.tree(
            area=vector(end=9000, steps=["at 5000 expect ended open", "at 6000..7000 expect no datagram"])
        )
        self.assertEqual(self.xcheck(folder)[0], 0)
        self.assertEqual(self.poll_times(), [0, 2000, 3000, 5000, 6000, 7000, 9000])  # no wake later than end

    def test_ended_is_asked_after_each_poll_time(self):
        self.script({"wakes": [1000]})
        self.xcheck(self.tree(area=vector(end=2000, steps=["at 0 expect ended open"])))
        ops = [op for op, _ in self.requests() if op in ("poll", "ended")]
        self.assertEqual(ops, ["poll", "ended"] * 3)

    def test_steps_at_one_time_run_in_file_order_before_the_poll(self):
        steps = ['at 10 send stream 0 9 x"01"', 'at 10 send stream 0 9 x"02"', "at 10 rate 2500"]
        self.xcheck(self.tree(area=vector(end=20, steps=steps)))
        ops = [(op, p.get("now")) for op, p in self.requests() if op in ("send", "rate", "poll")]
        self.assertEqual(ops[:2], [("poll", "0"), ("send", "10")])
        self.assertEqual([op for op, _ in ops[2:6]], ["send", "rate", "poll", "poll"])

    def test_a_wake_that_never_moves_fails_after_64_polls(self):
        self.script({"stuck": True})
        status, _, err = self.xcheck(self.tree(area=vector(steps=["at 0 expect ended open"])))
        self.assertEqual(status, 1)
        self.assertIn("64 polls at 0", err)
        self.assertEqual(self.poll_times(), [0] * 64)

    def test_many_datagrams_at_one_time_are_not_a_stuck_wake(self):
        pad = "40A7C2015E{:02X}000000"  # sequence n, one empty PAD: not a datagram without a message
        self.script({"datagrams": [[0, pad.format(n)] for n in range(100)]})
        steps = [f"at 0 recv {HELLO_DG} -> accept", "at 0..0 expect datagram: no stream"]
        status, _, err = self.xcheck(self.tree(area=vector(steps=steps)))
        self.assertEqual((status, err), (0, ""))
        self.assertEqual(self.poll_times()[:101], [0] * 101)

    def test_the_run_goes_on_after_a_stuck_vector(self):
        self.script({"stuck": True})
        folder = self.tree(area=vector("one") + "\n" + vector("two"))
        status, out, _ = self.xcheck(folder)
        self.assertEqual(status, 1)
        self.assertIn("0 passed, 0 pending, 2 failed", out)


class Windows(Case):
    def test_a_datagram_inside_the_window_passes(self):
        self.script({"datagrams": [[500, ACK_ONLY]]})
        steps = ["at 0..1000 expect datagram: ack = 0, flags has 0"]
        self.assertEqual(self.xcheck(self.tree(area=vector(steps=steps)))[0], 0)

    def test_a_datagram_polled_outside_every_window_matches_none(self):
        self.script({"datagrams": [[5000, ACK_ONLY]]})
        steps = ["at 0..100 expect datagram: ack = 0", "at 6000..9000 expect datagram: ack = 0"]
        status, _, err = self.xcheck(self.tree(area=vector(steps=steps)))
        self.assertEqual(status, 1)
        self.assertIn("no datagram from 0 to 100", err)
        self.assertIn("no datagram from 6000 to 9000", err)

    def test_a_datagram_at_the_edge_of_a_window_counts(self):
        self.script({"datagrams": [[5000, ACK_ONLY]]})
        for steps in (["at 0..5000 expect datagram: ack = 0"], ["at 5000..9000 expect datagram: ack = 0"]):
            self.assertEqual(self.xcheck(self.tree(area=vector(steps=steps)))[0], 0, steps)

    def test_expect_no_datagram_fails_on_a_match(self):
        self.script({"datagrams": [[500, ACK_ONLY]]})
        self.assertEqual(self.xcheck(self.tree(area=vector(steps=["at 0..1000 expect no datagram: ack = 0"])))[0], 1)
        self.assertEqual(self.xcheck(self.tree(area=vector(steps=["at 600..1000 expect no datagram"])))[0], 0)

    def test_an_unasserted_datagram_that_breaks_an_always_on_rule_fails_the_vector(self):
        self.script({"datagrams": [[0, "40A7C2015E0000" + "0000" + "00" * 600]]})  # 609 bytes before the peer's HELLO
        status, _, err = self.xcheck(self.tree(area=vector(steps=["at 0 expect ended open"])))
        self.assertEqual(status, 1)
        self.assertIn("over the peer's mtu 576", err)

    def test_the_peers_hello_values_change_the_always_on_limits(self):
        self.script({"datagrams": [[10, "40A7C2015E0000" + "0000" + "00" * 600]]})
        steps = ["at 0 hello mtu = 800"]
        self.assertEqual(self.xcheck(self.tree(area=vector(steps=steps)))[0], 0)

    def test_a_datagram_that_does_not_parse_fails(self):
        self.script({"datagrams": [[0, "40A7"]]})
        status, _, err = self.xcheck(self.tree(area=vector(steps=["at 0 expect ended open"])))
        self.assertEqual(status, 1)
        self.assertIn("does not parse", err)

    def test_hex_answers_without_spaces_are_read(self):
        self.script({"datagrams": [[0, ACK_ONLY]], "spaced": False})
        self.assertEqual(self.xcheck(self.tree(area=vector(steps=["at 0..1 expect datagram: ack = 0"])))[0], 0)


class Answers(Case):
    def test_delivered_bytes_are_joined_per_datagram(self):
        d = {"status": "ok", "lines": ['delivered/0 = x"09 03"', 'delivered/1 = x"AA"']}
        e = {"status": "ok", "lines": ['delivered/0 = x"010101"']}
        self.script({"recv": {"40A7C2015E0000": d, "40A7C2015E0100": e}})
        steps = [
            'at 0 recv x"40A7C2015E0000" -> accept',
            'at 0 expect delivered 0 x"0903"',
            'at 1 recv x"40A7C2015E0100" -> accept',
            'at 1 expect delivered 0 x"0903010101"',
            'at 1 expect delivered 1 x"AA"',
        ]
        self.assertEqual(self.xcheck(self.tree(area=vector(steps=steps)))[0], 0)
        wrong = ['at 0 recv x"40A7C2015E0000" -> accept', 'at 0 expect delivered 0 x"09"']
        self.assertEqual(self.xcheck(self.tree(area=vector(steps=wrong)))[0], 1)

    def test_a_message_without_its_body_fails(self):
        lines = ["msg/0/type = 27", 'msg/0/place = "D"']
        self.script({"recv": {"40A7C2015E0000": {"status": "ok", "lines": lines}}})
        status, _, err = self.xcheck(self.tree(area=vector(steps=['at 0 recv x"40A7C2015E0000" -> accept'])))
        self.assertEqual(status, 1)
        self.assertIn("without its type, place and body", err)

    def test_messages_are_compared_by_place(self):
        lines = [
            "msg/0/type = 27",
            'msg/0/place = "D"',
            'msg/0/body = x"01"',
            "msg/1/type = 9",
            'msg/1/place = "S0"',
            'msg/1/body = x"010101"',
        ]
        self.script({"recv": {"40A7C2015E0000": {"status": "ok", "lines": lines}}})
        base = ['at 0 recv x"40A7C2015E0000" -> accept']
        good = [*base, 'at 0 expect message 9 S0 x"010101"', 'at 0 expect message 27 D x"01"']
        self.assertEqual(self.xcheck(self.tree(area=vector(steps=good)))[0], 0)
        bad = [*base, 'at 0 expect message 27 S0 x"01"']
        self.assertEqual(self.xcheck(self.tree(area=vector(steps=bad)))[0], 1)

    def test_a_give_up_by_any_of_three_words_is_a_timeout(self):
        for word in ("timeout", "lost", "silence", "abandoned"):
            self.script({"ends": [[5, word, None]]})
            steps = ["at 4 expect ended open", "at 5 expect ended timeout none"]
            self.assertEqual(self.xcheck(self.tree(area=vector(steps=steps)))[0], 0, word)

    def test_ended_causes(self):
        self.script({"ends": [[5, "peer", 3]]})
        self.assertEqual(self.xcheck(self.tree(area=vector(steps=["at 5 expect ended peer 3"])))[0], 0)
        self.assertEqual(self.xcheck(self.tree(area=vector(steps=["at 5 expect ended peer 4"])))[0], 1)
        self.assertEqual(self.xcheck(self.tree(area=vector(steps=["at 5 expect ended open"])))[0], 1)

    def test_an_error_answer_fails_with_its_line(self):
        errors = os.path.join(self.tmp, "errors.py")
        with open(errors, "w", encoding="utf-8") as handle:
            handle.write(ERRORS)
        status, _, err = self.xcheck(
            self.tree(area=vector(steps=["at 0 expect ended open"])), command=[sys.executable, errors]
        )
        self.assertEqual(status, 1)
        self.assertIn("FAIL area/v: open: error no such connection", err)

    def test_a_testee_that_names_another_draft_ends_the_run(self):
        self.script({"draft": "-12"})
        folder = self.tree(area=vector(steps=["at 0 expect ended open"]))
        with open(os.path.join(self.tmp, "vectors", "README.md"), "w", encoding="utf-8") as handle:
            handle.write("# V\n\nDraft -13.\n")
        status, _, err = self.xcheck(folder)
        self.assertEqual(status, 1)
        self.assertIn("not for draft -13", err)
        self.assertEqual(self.xcheck(folder, "--draft", "-12")[0], 0)
        self.assertEqual(self.xcheck(folder, "--draft", "any")[0], 0)

    def test_the_command_may_be_one_string(self):
        folder = self.tree(area=vector(steps=["at 0 expect ended open"]))
        self.assertEqual(self.xcheck(folder, command=[f'"{sys.executable}" "{FAKE}"'])[0], 0)


ERRORS = (
    "import sys\n"
    "for line in sys.stdin:\n"
    "    if line.startswith('op '):\n"
    "        op = line.split()[1]\n"
    "    if line.strip() == 'end':\n"
    "        status = 'ok' if op == 'hello' else 'error no such connection'\n"
    "        body = 'testee = \"e\"\\ndraft = \"-13\"\\n' if op == 'hello' else ''\n"
    "        sys.stdout.write(status + '\\n' + body + 'end\\n'); sys.stdout.flush()\n"
)


REFUSER = (
    "import sys\n"
    "for line in sys.stdin:\n"
    "    if line.startswith('op '):\n"
    "        op = line.split()[1]\n"
    "    if line.strip() == 'end':\n"
    "        status = 'error refused' if op == 'send' else 'open' if op == 'ended' else 'ok'\n"
    '        hello = \'testee = "r"\\ndraft = "-13"\\n\'\n'
    "        body = {'hello': hello, 'poll': 'bytes = none\\nwake = 99999999\\n'}.get(op, '')\n"
    "        sys.stdout.write(status + '\\n' + body + 'end\\n'); sys.stdout.flush()\n"
)


class Statuses(Case):
    def test_unsupported_is_pending_and_not_a_pass(self):
        self.script({"unsupported": ["open"]})
        status, out, _ = self.xcheck(self.tree(area=vector(steps=["at 0 expect ended open"])))
        self.assertEqual(status, 0)
        self.assertIn("0 passed, 1 pending, 0 failed", out)

    def test_require_turns_pending_into_a_failure(self):
        self.script({"unsupported": ["open"]})
        folder = self.tree(
            area=vector(steps=["at 0 expect ended open"]), other=vector("w", steps=["at 0 expect ended open"])
        )
        status, _, err = self.xcheck(folder, "--require", "area")
        self.assertEqual(status, 1)
        self.assertIn("FAIL area/v: open is unsupported", err)
        self.assertNotIn("other/w", err)
        self.assertEqual(self.xcheck(folder, "--require", "delivery")[0], 1)
        self.assertEqual(self.xcheck(folder, "--require", "all")[0], 1)

    def test_require_names_no_area(self):
        folder = self.tree(area=vector(steps=["at 0 expect ended open"]))
        status, _, err = self.xcheck(folder, "--require", "nothing")
        self.assertEqual(status, 2)
        self.assertIn("names no area", err)

    def test_an_empty_require_is_no_requirement(self):
        self.script({"unsupported": ["open"]})
        self.assertEqual(self.xcheck(self.tree(area=vector(steps=["at 0 expect ended open"])), "--require", "")[0], 0)

    def test_policy_alike_is_reported_and_never_a_failure(self):
        self.script({"datagrams": [[5000, ACK_ONLY]]})
        steps = ["at 0..100 expect datagram: ack = 0"]
        folder = self.tree(
            area=vector("late", policy="alike", steps=steps), solid=vector("on-time", steps=["at 0 expect ended open"])
        )
        status, out, err = self.xcheck(folder, "--require", "delivery")
        self.assertEqual((status, err), (0, ""))
        self.assertIn("alike area/late: fail", out)
        self.assertIn("1 passed, 0 pending, 1 failed", out)

    def test_policy_should_is_reported_and_never_a_failure(self):
        self.script({"datagrams": [[5000, ACK_ONLY]]})
        folder = self.tree(area=vector("late", policy="should", steps=["at 0..100 expect datagram: ack = 0"]))
        status, out, err = self.xcheck(folder, "--require", "delivery")
        self.assertEqual((status, err), (0, ""))
        self.assertIn("area/late: fail", out)

    def test_a_repeated_recv_is_one_request_for_each_copy_with_a_rising_sequence(self):
        self.script({})
        steps = ['at 10 repeat 3 every 5 recv x"40 A7 C2 01 5E FF FF" -> any']
        self.xcheck(self.tree(area=vector(steps=steps)))
        recvs = [p["bytes"] for op, p in self.requests() if op == "recv"]
        self.assertEqual(recvs, ['x"40 A7 C2 01 5E FF FF"', 'x"40 A7 C2 01 5E 00 00"', 'x"40 A7 C2 01 5E 01 00"'])
        nows = [p["now"] for op, p in self.requests() if op == "recv"]
        self.assertEqual(nows, ["10", "15", "20"])

    def test_a_refused_message_over_the_peers_max_message_is_not_a_failure(self):
        refuser = os.path.join(self.tmp, "refuser.py")
        with open(refuser, "w", encoding="utf-8") as handle:
            handle.write(REFUSER)
        command = [sys.executable, refuser]
        long = 'at 0 send stream 0 48 x"00*5000"'
        short = 'at 0 send stream 0 48 x"00*100"'
        raised = "at 0 hello max_message = 8000"
        for steps, status in (([long], 0), ([short], 1), ([raised, long], 1)):
            folder = self.tree(area=vector(steps=steps))
            self.assertEqual(self.xcheck(folder, command=command)[0], status, steps)

    def test_the_outcome_any_takes_accept_and_discard(self):
        self.script({"recv": {"40A7C2015E0000": {"status": "discard", "lines": []}}})
        status, _, err = self.xcheck(self.tree(area=vector(steps=['at 0 recv x"40A7C2015E0000" -> any'])))
        self.assertEqual((status, err), (0, ""))

    def test_policy_alike_pending_is_not_required(self):
        self.script({"unsupported": ["open"]})
        folder = self.tree(area=vector(policy="alike", steps=["at 0 expect ended open"]))
        self.assertEqual(self.xcheck(folder, "--require", "delivery")[0], 0)

    def test_expected_failures(self):
        self.script({"datagrams": [[5000, ACK_ONLY]]})
        folder = self.tree(area=vector(steps=["at 0..100 expect datagram: ack = 0"]))
        known = os.path.join(self.tmp, "known.txt")
        with open(known, "w", encoding="utf-8") as handle:
            handle.write("area/v\tthe model answers late\n")
        status, out, _ = self.xcheck(folder, "--expect-fail", known)
        self.assertEqual(status, 0)
        self.assertIn("expected failure area/v", out)

    def test_junit(self):
        self.script({"datagrams": [[5000, ACK_ONLY]]})
        folder = self.tree(
            area=vector("late", policy="alike", steps=["at 0..100 expect datagram: ack = 0"])
            + "\n"
            + vector("bad", steps=["at 0..100 expect datagram: ack = 0"])
            + "\n"
            + vector("good", steps=["at 0 expect ended open"])
        )
        junit = os.path.join(self.tmp, "out", "x.xml")
        self.assertEqual(self.xcheck(folder, "--junit", junit)[0], 1)
        suite = ET.parse(junit).getroot()
        self.assertEqual((suite.get("tests"), suite.get("failures"), suite.get("skipped")), ("3", "1", "1"))

    def test_a_format_fault_is_reported_before_the_testee_is_asked(self):
        folder = self.tree(area="vector: broken\nkind: exchange\n")
        status, _, err = self.xcheck(folder)
        self.assertEqual(status, 1)
        self.assertIn("delivery/area.txt:1: vector broken: the field rfc is missing", err)
        self.assertFalse(os.path.exists(self.log))

    def test_a_path_that_is_no_vectors_folder(self):
        status, _, err = run(["xcheck", "--testee", "x", "--", self.tmp])
        self.assertEqual(status, 2)
        self.assertIn("neither a vectors folder", err)

    def test_one_file_chooses_its_area(self):
        folder = self.tree(
            area=vector(steps=["at 0 expect ended open"]), other=vector("w", steps=["at 0 expect ended open"])
        )
        status, out, _ = self.xcheck(os.path.join(folder, "other.txt"))
        self.assertEqual(status, 0)
        self.assertIn("1 passed", out)


if __name__ == "__main__":
    unittest.main()
