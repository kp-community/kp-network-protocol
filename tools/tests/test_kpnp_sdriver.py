# SPDX-License-Identifier: GPL-2.0-or-later
"""vectors.sdriver: the session vectors (vectors/README.md, "Session vectors") as the tools read and run them.

The parser (kpnp_vecfmt.py): every step of the session grammar and the faults of a step line, the setup, the rules
across steps, the JSON mirror and the session folder of a vectors folder. The checker (kpnp_xvec.py): the HELLO values
read from the peer's stream, the stream read back from the testee's datagrams, and each rule of SessionCheck. The
driver (kpnp_vectors.py xcheck) against a fake testee (fixtures/sfake_testee.py), which answers from a script: the open
request, every action step as one request, the events matched by kind and values, the messages sent, an always-on
fault, a refused enter, unsupported as pending and --require session. Scratch folders are made under KPNP_TEST_TMP
(the system temp folder when it is not set).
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
sys.path.insert(0, TOOLS)
import kpnp_vecfmt as vf  # noqa: E402
import kpnp_vectors as kv  # noqa: E402
import kpnp_xvec as xvec  # noqa: E402

FAKE = os.path.join(HERE, "fixtures", "sfake_testee.py")
GOOD = os.path.join(HERE, "fixtures", "vectors", "good")
REQUIREMENTS = os.path.join(HERE, "fixtures", "vectors", "requirements.json")
SETUP = "side = server, conn = 0x5E01C2A7"
HEAD = ["kind: session", "rfc: 4.5", "origin: hand", "why: a reason"]
HELLO_RECV = 'x"40A7C2015E0000" stream 0 0 x"0903010101"'
HELLO_RECV_HEX = "40A7C2015E000001070000" + "0903010101"
# what a testee sends: header, then a STREAM message of stream 0 at offset 0 with HELLO (offered 1)
HELLO_SENT = "40A7C2015E0000" + "01070000" + "0903010101"


def svector(name="s", steps=("at 0 expect ended open",), setup=SETUP, end="1000", head=None, **fields):
    lines = [f"vector: {name}", *(HEAD if head is None else head)]
    lines += [f"{k}: {v}" for k, v in fields.items() if v is not None]
    if setup is not None:
        lines.append(f"setup: {setup}")
    lines += [f"step: {s}" for s in steps]
    if end is not None:
        lines.append(f"end: {end}")
    return "\n".join(lines) + "\n"


def sparse(text):
    return vf.parse_session_file(text.encode("ascii"), "s.txt")


def serror(text):
    try:
        sparse(text)
    except vf.FormatError as err:
        return err.message
    return None


def one_step(text):
    return sparse(svector(steps=[text]))[0].steps[0]


def findings(text, requirements=None):
    return [message for _, _, message in vf.check_session_items(sparse(text), requirements)]


def stream_dg(seq, offset, data, side_byte=0x40):
    """A datagram of a testee: the header with seq and one STREAM message of stream 0."""
    body = vf.varint_bytes(0) + vf.varint_bytes(offset) + data
    return bytes([side_byte, 0xA7, 0xC2, 0x01, 0x5E, seq & 0xFF, seq >> 8]) + vf.message_bytes(1, body)


class Steps(unittest.TestCase):
    def test_level_enter_close(self):
        self.assertEqual(one_step("at 5 level")["op"], "level")
        step = one_step("at 5 enter 3")
        self.assertEqual((step["op"], step["serial"]), ("enter", 3))
        step = one_step('at 5 close 6 "map change"')
        self.assertEqual((step["op"], step["reason"], step["text"]), ("close", 6, b"map change"))

    def test_recv_as_in_an_exchange_vector(self):
        step = one_step(f"at 0 recv {HELLO_RECV} -> close 1")
        self.assertEqual((step["op"], step["outcome"]), ("recv", "close 1"))
        self.assertEqual(step["bytes"].hex().upper(), HELLO_RECV_HEX)

    def test_event_with_values(self):
        step = one_step('at 9 expect event level: serial = 2, game = "main"')
        want = ("expect_event", "level", {"serial": 2, "game": b"main"})
        self.assertEqual((step["op"], step["kind"], step["values"]), want)
        step = one_step("at 1..9 expect no event ready")
        self.assertEqual((step["op"], step["kind"], step["values"], step["to"]), ("expect_no_event", "ready", {}, 9))

    def test_sent_and_not_sent(self):
        step = one_step('at 9 expect sent 23 x"01"')
        self.assertEqual((step["op"], step["type"], step["prefix"]), ("expect_sent", 23, b"\x01"))
        step = one_step("at 0..9 expect not sent 25")
        self.assertEqual((step["op"], step["type"], step["prefix"]), ("expect_not_sent", 25, None))

    def test_the_exchange_expects_that_remain(self):
        self.assertEqual(one_step("at 0..9 expect datagram: close 1")["preds"], [("close", 1)])
        self.assertEqual(one_step("at 9 expect ended error 1")["cause"], "error")
        self.assertEqual(one_step("at 0..9 expect no datagram")["op"], "expect_no_datagram")

    def test_faults_of_a_step_line(self):
        cases = {
            'at 0 expect delivered 0 x"00"': "belongs to the exchange vectors",
            'at 0 expect message 9 S0 x"00"': "belongs to the exchange vectors",
            "at 0 expect event nothing": "expected hello or",
            'at 0 expect event ready: game = "x"': "an event ready has the values serial",
            "at 0 expect event ready: serial = 1, serial = 2": "serial twice",
            "at 0 expect event level: game = 3": "expected a quoted text",
            "at 0..5 level": "level happens at one time",
            "at 0 repeat 2 every 5 level": "only a recv step repeats",
            'at 0 send stream 0 9 x"00"': "expected recv or level",
            "at 0 enter": "the line ends too soon",
        }
        for text, wanted in cases.items():
            with self.subTest(text=text):
                self.assertIn(wanted, serror(svector(steps=[text])) or "")


class Setup(unittest.TestCase):
    def test_side_conn_own(self):
        setup = sparse(svector(setup="side = client, conn = 0x5E01C2A7, own/window = 4096"))[0].setup
        self.assertEqual(setup, {"side": "client", "conn": 0x5E01C2A7, "own": {"window": 4096}})

    def test_a_clients_max_entities(self):
        setup = sparse(svector(setup="side = client, conn = 0x5E01C2A7, own/max_entities = 64"))[0].setup
        self.assertEqual(setup["own"], {"max_entities": 64})
        text = svector(setup="side = server, conn = 0x5E01C2A7, own/max_entities = 64")
        self.assertIn("own/max_entities is a client's", findings(text)[0])

    def test_faults(self):
        cases = {
            "side = client": "the setup has no conn",
            "conn = 0x5E01C2A7": "the setup has no side",
            "side = client, conn = 0x5E01C2A7, peer = none": "a session setup holds side, conn and own/<name>",
            "side = client, conn = 0x5E01C2A7, peer/mtu = 800": "a session setup holds",
            "side = client, side = server, conn = 0x5E01C2A7": "side twice",
            "side = client, conn = 5": "conn is given once",
            "side = client, conn = 0x5E01C2A7, own/mtu = 100": "own/mtu is from 576 to 1392",
            "side = client, conn = 0x5E01C2A7, own/max_entities = 0": "own/max_entities is from 1 to 4294967295",
            "side = client, conn = 0x5E01C2A7, own/max_classes = 9": "a session setup holds",
        }
        for text, wanted in cases.items():
            with self.subTest(text=text):
                self.assertIn(wanted, serror(svector(setup=text)) or "")


class Rules(unittest.TestCase):
    def test_a_good_vector(self):
        self.assertEqual(findings(svector()), [])

    def test_kind_is_session(self):
        text = svector(head=["kind: exchange", *HEAD[1:]])
        self.assertEqual(findings(text), ["kind is session in a file of vectors/session"])

    def test_level_is_the_servers_and_enter_the_clients(self):
        text = svector(setup="side = client, conn = 0x5E01C2A7", steps=["at 0 level"])
        self.assertIn("a level step is the server's", findings(text)[0])
        text = svector(steps=["at 0 enter 1"])
        self.assertIn("an enter step is the client's", findings(text)[0])

    def test_time_order_end_and_names(self):
        text = svector(steps=["at 5 level", "at 4 level"])
        self.assertIn("steps are in time order", findings(text)[0])
        text = svector(steps=["at 5000 level"])
        self.assertIn("a step after the end of the run", findings(text)[0])
        self.assertIn("the name s is also used", findings(svector() + "\n" + svector())[0])

    def test_requirement_ids(self):
        requirements = vf.active_requirements(REQUIREMENTS)
        rid = sorted(requirements)[0]
        self.assertEqual(findings(svector(req=rid), requirements), [])
        self.assertIn("is not an active requirement", findings(svector(req="REQ-NONE-999"), requirements)[0])


class Json(unittest.TestCase):
    def test_steps_and_setup(self):
        steps = [
            f"at 0 recv {HELLO_RECV} -> accept",
            "at 1 level",
            'at 2 expect event level: serial = 1, game = "main"',
            "at 2..3 expect no event enter",
            'at 3 expect sent 23 x"01"',
            "at 3 expect not sent 25",
            "at 4 expect ended open",
        ]
        item = sparse(svector(steps=steps, setup=SETUP + ", own/mtu = 1200"))[0]
        out = vf.session_vector_json(item)
        self.assertEqual(out["kind"], "session")
        self.assertEqual(out["setup"], {"side": "server", "conn": 0x5E01C2A7, "own": {"mtu": 1200}})
        recv = {"at": 0, "op": "recv", "bytes": {"hex": HELLO_RECV_HEX}, "outcome": "accept"}
        self.assertEqual(out["steps"][0], recv)
        self.assertEqual(out["steps"][1], {"at": 1, "op": "level"})
        self.assertEqual(
            out["steps"][2],
            {"at": 2, "op": "expect_event", "kind": "level", "values": {"serial": 1, "game": {"str": "6D61696E"}}},
        )
        self.assertEqual(out["steps"][3], {"at": 2, "to": 3, "op": "expect_no_event", "kind": "enter", "values": {}})
        self.assertEqual(out["steps"][4], {"at": 3, "op": "expect_sent", "type": 23, "prefix": {"hex": "01"}})
        self.assertEqual(out["steps"][5], {"at": 3, "op": "expect_not_sent", "type": 25})
        self.assertEqual(out["steps"][6], {"at": 4, "op": "expect_ended", "cause": "open"})


class Directory(unittest.TestCase):
    def setUp(self):
        base = os.environ.get("KPNP_TEST_TMP") or tempfile.gettempdir()
        os.makedirs(base, exist_ok=True)
        self.tmp = tempfile.mkdtemp(prefix="kpnp-sfmt-", dir=base)
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)
        self.root = os.path.join(self.tmp, "vectors")
        shutil.copytree(GOOD, self.root)
        os.makedirs(os.path.join(self.root, "session"))
        with open(os.path.join(self.root, "session", "area.txt"), "w", encoding="ascii", newline="\n") as handle:
            handle.write(svector("alpha"))

    def run_main(self, *args):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            status = vf.main(["--requirements", REQUIREMENTS, *args])
        return status, out.getvalue(), err.getvalue()

    def test_write_then_check(self):
        status, out, _ = self.run_main("--write", self.root)
        self.assertEqual(status, 0)
        self.assertIn("1 session vectors in 1 files, written", out)
        mirror = os.path.join(self.root, "json", "session", "area.json")
        with open(mirror, encoding="ascii") as handle:
            self.assertEqual(json.load(handle)["file"], "session/area.txt")
        self.assertEqual(self.run_main("--check", self.root)[0], 0)
        os.remove(mirror)
        self.assertIn("json/session/area.json: the mirror is missing", self.run_main("--check", self.root)[2])

    def test_a_fault_and_a_name_clash(self):
        with open(os.path.join(self.root, "session", "bad.txt"), "w", encoding="ascii", newline="\n") as handle:
            handle.write(svector("beta", steps=["at 0 expect nothing"]))
        self.assertIn("session/bad.txt:", self.run_main("--check", self.root)[2])
        os.remove(os.path.join(self.root, "session", "bad.txt"))
        with open(os.path.join(self.root, "core", "sample.txt"), encoding="ascii") as handle:
            name = next(line.split(" ", 1)[1].strip() for line in handle if line.startswith("vector: "))
        with open(os.path.join(self.root, "session", "area.txt"), "w", encoding="ascii", newline="\n") as handle:
            handle.write(svector(name))
        self.assertIn(f"the name {name} is also used at core/sample.txt", self.run_main("--check", self.root)[2])


class Reader(unittest.TestCase):
    def test_hello_limits(self):
        body = bytes.fromhex("010101" + "0202B009" + "0403808004")  # offered 1, mtu 1200, window 65536
        self.assertEqual(xvec.read_hello_limits(body), {"mtu": 1200, "window": 65536})
        self.assertIsNone(xvec.read_hello_limits(bytes.fromhex("0203B00900")))  # a varint value with a byte after it
        self.assertIsNone(xvec.read_hello_limits(bytes.fromhex("0205B009")))  # a value past the end

    def test_stream_out_of_order_and_repeated(self):
        s = xvec.StreamBytes()
        self.assertEqual(s.take(3, bytes.fromhex("0101"), 10), [])
        self.assertEqual(s.take(0, bytes.fromhex("090301"), 20), [(9, b"")])
        self.assertEqual(s.messages, [(20, 9, b"\x01\x01\x01")])
        self.assertEqual(s.take(0, bytes.fromhex("00"), 30), [])  # a byte held already is not replaced

    def test_a_message_whole_in_two_parts(self):
        s = xvec.StreamBytes()
        s.take(0, bytes.fromhex("17"), 1)
        self.assertEqual(s.take(1, bytes.fromhex("0102"), 2), [(23, b"\x02")])


class Check(unittest.TestCase):
    def test_hello_first_then_others(self):
        c = xvec.SessionCheck("server")
        c.sent(0, stream_dg(0, 0, bytes.fromhex("0903010101")))
        c.sent(1, stream_dg(1, 5, bytes.fromhex("170101")))
        self.assertEqual(c.found, [])

    def test_first_message_not_hello(self):
        c = xvec.SessionCheck("server")
        c.sent(0, stream_dg(0, 0, bytes.fromhex("170101")))
        self.assertIn("the first message on stream 0 is type 23, not HELLO", c.found[0])

    def test_first_message_by_position(self):
        c = xvec.SessionCheck("server")
        c.sent(0, stream_dg(0, 0, bytes.fromhex("170101" + "0903010101")))
        self.assertEqual(len(c.found), 2)
        self.assertIn("the first message on stream 0 is type 23, not HELLO", c.found[0])
        self.assertIn("a second HELLO", c.found[1])
        c = xvec.SessionCheck("server")
        c.sent(0, stream_dg(0, 0, bytes.fromhex("0B0101" + "170101")))
        self.assertEqual(len(c.found), 1)
        self.assertIn("the first message on stream 0 is type 11, not HELLO", c.found[0])

    def test_a_stream_that_cannot_be_read_back(self):
        c = xvec.SessionCheck("server")
        c.sent(0, stream_dg(0, 0, bytes.fromhex("0903010101") + bytes([0xFF] * 20)))
        self.assertEqual(len(c.found), 1)
        self.assertIn("stream 0 cannot be read back", c.found[0])
        c.sent(1, stream_dg(1, 25, bytes.fromhex("00")))
        self.assertEqual(len(c.found), 1)  # said once
        c = xvec.SessionCheck("server")
        c.sent(0, stream_dg(0, xvec.STREAM_HELD_MAX, bytes.fromhex("00")))
        self.assertIn("stream 0 cannot be read back", c.found[-1])

    def test_second_hello(self):
        c = xvec.SessionCheck("server")
        c.sent(0, stream_dg(0, 0, bytes.fromhex("0903010101" + "0903010101")))
        self.assertIn("a second HELLO", c.found[0])

    def test_wrong_side_and_place(self):
        c = xvec.SessionCheck("client")
        c.sent(0, stream_dg(0, 0, bytes.fromhex("0903010101" + "170101")))
        self.assertIn("which only the server sends", c.found[0])
        c = xvec.SessionCheck("server")
        c.sent(0, stream_dg(0, 0, bytes.fromhex("0903010101")) + vf.message_bytes(9, b"\x01\x01\x01"))
        self.assertIn("sent in D", c.found[0])

    def test_client_first_datagram(self):
        c = xvec.SessionCheck("client")
        c.sent(0, bytes.fromhex("40A7C2015E0000") + vf.message_bytes(0, b""))
        self.assertIn("does not carry stream 0 from offset 0", c.found[0])
        c = xvec.SessionCheck("client")
        c.sent(0, bytes.fromhex("40A7C2015E0000") + vf.message_bytes(7, b"\x00"))
        self.assertEqual(c.found, [])

    def test_peer_hello_sets_the_mtu(self):
        big = stream_dg(0, 0, bytes.fromhex("0903010101")) + vf.message_bytes(0, bytes(700))
        c = xvec.SessionCheck("server")
        c.sent(0, big)
        self.assertIn("over the peer's mtu 576", c.found[0])
        c = xvec.SessionCheck("server")
        c.received(0, "accept", bytes.fromhex(HELLO_RECV_HEX))
        c.sent(0, big)
        self.assertEqual(c.found, [])
        c = xvec.SessionCheck("server")
        c.received(0, "close 1", bytes.fromhex(HELLO_RECV_HEX))
        c.sent(0, big)
        self.assertIn("over the peer's mtu 576", c.found[0])


def run(argv):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        try:
            status = kv.main(argv)
        except SystemExit as stop:
            status = stop.code
    return status, out.getvalue(), err.getvalue()


class Driver(unittest.TestCase):
    def setUp(self):
        base = os.environ.get("KPNP_TEST_TMP") or tempfile.gettempdir()
        os.makedirs(base, exist_ok=True)
        self.tmp = tempfile.mkdtemp(prefix="kpnp-sdriver-", dir=base)
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.log = os.path.join(self.tmp, "log.txt")
        self.script_path = os.path.join(self.tmp, "script.json")
        self.env = {"FAKE_LOG": self.log, "FAKE_SCRIPT": self.script_path}
        self.script({})

    def script(self, script):
        with open(self.script_path, "w", encoding="utf-8") as handle:
            json.dump(script, handle)

    def tree(self, **areas):
        folder = os.path.join(self.tmp, "vectors", "session")
        os.makedirs(folder, exist_ok=True)
        for area, text in areas.items():
            with open(os.path.join(folder, f"{area}.txt"), "w", encoding="ascii", newline="\n") as handle:
                handle.write(text)
        return folder

    def xcheck(self, folder, *extra):
        saved = {k: os.environ.get(k) for k in self.env}
        os.environ.update(self.env)
        try:
            args = ["xcheck", "--testee", sys.executable, FAKE, "--timeout", "5", "--start-timeout", "20", "--draft"]
            return run([*args, "any", *extra, "--", folder])
        finally:
            for key, value in saved.items():
                if value is None:
                    os.environ.pop(key, None)
                else:
                    os.environ[key] = value

    def requests(self):
        out, block = [], []
        with open(self.log, encoding="utf-8") as handle:
            for line in handle.read().splitlines():
                if line == "end":
                    out.append((block[0].split(" ")[1], dict(item.split(" = ", 1) for item in block[1:])))
                    block = []
                elif line:
                    block.append(line)
        return out

    def test_pass_and_the_open_request(self):
        setup = "side = client, conn = 0x5E01C2A7, own/window = 4096"
        status, out, err = self.xcheck(self.tree(area=svector(setup=setup)))
        self.assertEqual((status, err), (0, ""))
        self.assertIn("1 passed, 0 pending, 0 failed", out)
        params = next(p for op, p in self.requests() if op == "open")
        self.assertEqual(params, {"now": "0", "side": "client", "conn": "0x5E01C2A7", "own/window": "4096"})

    def test_every_action_step_is_one_request(self):
        steps = [f"at 0 recv {HELLO_RECV} -> accept", "at 10 level", 'at 20 close 0 "bye"']
        self.xcheck(self.tree(area=svector(steps=steps)))
        ops = [(op, p) for op, p in self.requests() if op in ("recv", "level", "close")]
        self.assertEqual([op for op, _ in ops], ["recv", "level", "close"])
        self.assertEqual(ops[0][1]["bytes"].replace(" ", ""), f'x"{HELLO_RECV_HEX}"')
        self.assertEqual((ops[1][1]["now"], ops[2][1]["reason"], ops[2][1]["text"]), ("10", "0", '"bye"'))
        polled = {int(p["now"]) for op, p in self.requests() if op == "events"}
        self.assertTrue({0, 10, 20, 1000} <= polled)

    def test_events_by_kind_and_values(self):
        self.script({"events": [[5, {"kind": "level", "serial": 1, "game": "main"}], [7, {"kind": "hello"}]]})
        good = svector(steps=['at 5 expect event level: serial = 1, game = "main"', "at 7 expect event hello"])
        self.assertEqual(self.xcheck(self.tree(area=good))[0], 0)
        bad = svector(steps=["at 5 expect event level: serial = 2"])
        status, _, err = self.xcheck(self.tree(area=bad))
        self.assertEqual(status, 1)
        self.assertIn("no event level with serial = 2 by 5 (events: level)", err)

    def test_no_event_in_a_window(self):
        self.script({"events": [[5, {"kind": "ready", "serial": 1}]]})
        status, _, err = self.xcheck(self.tree(area=svector(steps=["at 0..4 expect no event ready", "at 6 level"])))
        self.assertEqual((status, err), (0, ""))
        status, _, err = self.xcheck(self.tree(area=svector(steps=["at 0..6 expect no event ready"])))
        self.assertIn("an event ready from 0 to 6, which must not be there", err)

    def test_sent_messages_read_from_the_datagrams(self):
        self.script({"datagrams": [[0, HELLO_SENT], [5, stream_dg(1, 5, bytes.fromhex("170101")).hex().upper()]]})
        steps = [f"at 0 recv {HELLO_RECV} -> accept", "at 0 expect sent 9", 'at 5 expect sent 23 x"01"']
        status, _, err = self.xcheck(self.tree(area=svector(steps=steps)))
        self.assertEqual((status, err), (0, ""))
        steps = [f"at 0 recv {HELLO_RECV} -> accept", "at 4 expect sent 23", 'at 9 expect not sent 23 x"01"']
        status, _, err = self.xcheck(self.tree(area=svector(steps=steps)))
        self.assertIn("no message type 23 sent on stream 0 by 4", err)
        self.assertIn("a message type 23 beginning 01 sent on stream 0 by 9, which must not be", err)

    def test_an_always_on_fault_fails_the_vector(self):
        self.script({"datagrams": [[0, stream_dg(0, 0, bytes.fromhex("170101")).hex().upper()]]})
        status, _, err = self.xcheck(self.tree(area=svector()))
        self.assertEqual(status, 1)
        self.assertIn("the first message on stream 0 is type 23, not HELLO", err)

    def test_recv_outcome_and_end(self):
        self.script({"recv": {HELLO_RECV_HEX: "close 1"}, "ends": [[0, "error", 1]]})
        good = svector(steps=[f"at 0 recv {HELLO_RECV} -> close 1", "at 5 expect ended error 1"])
        self.assertEqual(self.xcheck(self.tree(area=good))[0], 0)
        err = self.xcheck(self.tree(area=svector(steps=[f"at 0 recv {HELLO_RECV} -> accept"])))[2]
        self.assertIn("recv: expected accept, got close 1", err)

    def test_a_refused_enter_is_no_failure_a_refused_level_is(self):
        self.script({"errors": ["enter", "level"]})
        client = "side = client, conn = 0x5E01C2A7"
        self.assertEqual(self.xcheck(self.tree(area=svector(setup=client, steps=["at 5 enter 1"])))[0], 0)
        status, _, err = self.xcheck(self.tree(area=svector(steps=["at 5 level"])))
        self.assertEqual(status, 1)
        self.assertIn("level: error refused", err)

    def test_pending_and_require_session(self):
        self.script({"unsupported": ["level"]})
        folder = self.tree(area=svector(steps=["at 5 level"]))
        status, out, _ = self.xcheck(folder)
        self.assertEqual(status, 0)
        self.assertIn("0 passed, 1 pending, 0 failed", out)
        self.assertEqual(self.xcheck(folder, "--require", "session")[0], 1)
        self.assertEqual(self.xcheck(folder, "--require", "area")[0], 1)
        self.assertEqual(self.xcheck(folder, "--require", "nothing")[0], 2)

    def test_one_file_of_the_folder(self):
        folder = self.tree(one=svector("one"), two=svector("two"))
        status, out, _ = self.xcheck(os.path.join(folder, "two.txt"))
        self.assertEqual(status, 0)
        self.assertIn("1 passed", out)


if __name__ == "__main__":
    unittest.main()
