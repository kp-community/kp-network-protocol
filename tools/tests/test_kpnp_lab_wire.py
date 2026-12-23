# SPDX-License-Identifier: GPL-2.0-or-later
"""kpnp_lab_wire.py: the performance lab's wire accountant.

Captures built by hand from the bytes of vectors/core (the declarations and snapshots of Appendix A.2, whose layouts
break each message into its fields): the breakdown of every message, field and header is the one the layouts give, a
gap in stream 0, a truncated line, a datagram cut short, a capture in the engine's form with a message of an
extension, the what-ifs against the bytes they must save, and the counters of the simulator's C side against the
accountant's on one capture of the simulator.
"""

import contextlib
import glob
import io
import json
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)
import kpnp_lab_wire as lw  # noqa: E402  (the module under test)
import kpnp_vecfmt as vf  # noqa: E402

k = lw.k
FIXTURES = os.path.join(HERE, "fixtures", "lab_wire")
CID = bytes.fromhex("a7c2015e")

_VECTORS = {}


def vec(name):
    """The bytes of the vector `name` of vectors/core."""
    if not _VECTORS:
        for path in glob.glob(os.path.join(ROOT, "vectors", "core", "*.txt")):
            with open(path, "rb") as f:
                for item in vf.parse_file(f.read(), path):
                    _VECTORS[item.name] = item
    return bytes.fromhex(_VECTORS[name].fields["bytes"].replace(" ", ""))


def header(seq, ack=None):
    out = bytes([0x40 | (ack is not None)]) + CID + seq.to_bytes(2, "little")
    if ack is not None:
        out += ack[0].to_bytes(2, "little") + ack[1].to_bytes(4, "little") + bytes([ack[2]])
    return out


def stream(number, offset, data):
    return k.frame("STREAM", k.enc_varint(number) + k.enc_varint(offset) + data)


def msg(name, body):
    return k.frame(name, body)


class Cap:
    """A capture being written: one datagram a call, time rising by 100 microseconds."""

    def __init__(self):
        self.lines = []
        self.t = 0
        self.seq = {"c>s": 0, "s>c": 0}

    def raw(self, direction, data, peer=0):
        self.t += 100
        self.lines.append(f"{self.t} {direction} {peer} {len(data)} {data.hex()}")

    def send(self, direction, *messages, ack=(0, 0, 0), peer=0):
        seq = self.seq[direction]
        self.seq[direction] += 1
        self.raw(direction, header(seq, ack) + b"".join(messages), peer)

    def declare(self, *messages, offset=0):
        """The server's stream 0 bytes at `offset`: one datagram."""
        self.send("s>c", stream(0, offset, b"".join(messages)))

    def text(self):
        return "\n".join(self.lines) + "\n"


def run(text, what="", delay_us=0, source="lib"):
    """The accountant's result for a capture text."""
    acc = lw.Account(lw.build_whatifs(what, delay_us), source)
    for line, time, direction, peer, data in lw.read_lines(io.StringIO(text), acc.findings, acc.tally):
        acc.datagram(line, time, direction, peer, data)
    return acc.result()


def declarations():
    """The messages of a level of the context a2 (a server's stream 0 after its HELLO)."""
    return [
        msg("LEVEL", vec("level-skidrow")),
        msg("TABLEDEF", vec("tabledef-models")),
        msg("TABLEDEF", vec("tabledef-sounds")),
        msg("TABLESET", vec("tableset-models-ak")),
        msg("CLASSDEF", vec("classdef-kp-entity")),
        msg("CLASSDEF", vec("classdef-kp-player")),
        msg("CLASSDEF", vec("classdef-kp-sound")),
        msg("CLASSDEF", vec("classdef-kp-usercmd")),
        msg("CLASSDEF", vec("classdef-mymod-hello")),
        msg("BASELINE", vec("baseline-entity-5")),
    ]


def a2_cap():
    with open(os.path.join(FIXTURES, "a2.txt"), encoding="ascii") as f:
        return f.read()


class SummaryTest(unittest.TestCase):
    def test_nearest_rank_as_the_c_side(self):
        self.assertEqual(lw.summary([]), dict.fromkeys(("sum", "min", "median", "p90", "p99", "max"), 0) | {"n": 0})
        self.assertEqual(lw.summary([7])["p99"], 7)
        s = lw.summary(range(1, 101))
        self.assertEqual((s["median"], s["p90"], s["p99"], s["max"], s["sum"]), (50, 90, 99, 100, 5050))
        s = lw.summary([5, 1, 3])
        self.assertEqual((s["min"], s["median"], s["p90"], s["max"]), (1, 3, 5, 5))


class LineTest(unittest.TestCase):
    def parse(self, line):
        findings = lw.Findings()
        return lw.parse_line(line + "\n", 7, findings), findings

    def test_a_good_line_and_the_empty_datagram(self):
        got, f = self.parse("12 c>s 3 2 4a4b")
        self.assertEqual((got, f.total), ((12, "c2s", 3, b"JK"), 0))
        got, f = self.parse("12 s>c 0 0 ")
        self.assertEqual((got, f.total), ((12, "s2c", 0, b""), 0))
        got, f = self.parse("12 s>c 0 0")
        self.assertEqual(got, (12, "s2c", 0, b""))

    def test_comments_and_blank_lines_are_nothing(self):
        for text in ("", "# a comment", "#"):
            got, f = self.parse(text)
            self.assertEqual((got, f.total), (None, 0))

    def test_a_refused_line_is_a_finding(self):
        bad = {
            "12 c>s 3 2": "not <time>",
            "12 c>s 3 2 4a4b extra": "not <time>",
            "x c>s 3 2 4a4b": "not a number",
            "12 c>s 3 -2 4a4b": "not a number",
            "12 c<s 3 2 4a4b": "direction",
            "12 c>s 3 65536 00": "more than",
            "12 c>s 3 2 4a4": "pairs",
            "12 c>s 3 2 4a4g": "pairs",
            "12 c>s 3 3 4a4b": "cut short",
            "12 c>s 3 1 4a4b": "cut short",
            "1" * 21 + " c>s 3 2 4a4b": "digits",
            "12 c>s " + "9" * 4400 + " 2 4a4b": "digits",
        }
        for line, why in bad.items():
            got, f = self.parse(line)
            self.assertIsNone(got, line)
            self.assertEqual(f.total, 1, line)
            self.assertEqual(f.listed[0]["line"], 7)
            self.assertIn(why, f.listed[0]["what"], line)

    def test_a_line_longer_than_any_datagram_is_skipped_to_its_end(self):
        text = "1 c>s 0 2 4a4b\n" + "2 c>s 0 2 " + "00" * lw.MAX_LINE + "\n3 c>s 0 2 4a4b\n"
        f = lw.Findings()
        got = list(lw.read_lines(io.StringIO(text), f))
        self.assertEqual([g[0] for g in got], [1, 3])
        self.assertEqual((f.total, f.listed[0]["line"]), (1, 2))

    def test_the_end_line_says_whether_the_capture_is_whole(self):
        body = "# kpnp-lab-capture/1\n1 c>s 0 2 4a4b\n2 c>s 0 2 4a4b\n"

        def said(capture):
            return [f for f in capture["findings"] if "end line" in f["what"]]

        whole = run(body + "# end 2\n")["capture"]  # two datagrams the codec discards: lines all the same
        self.assertEqual((whole["complete"], said(whole)), (1, []))
        cut = run(body + "# end 3\n")["capture"]
        self.assertEqual((cut["complete"], len(said(cut))), (0, 1))
        none = run(body)["capture"]  # no end line: not known whole, and not a finding
        self.assertEqual((none["complete"], said(none)), (0, []))

    def test_at_most_a_hundred_findings_are_listed(self):
        f = lw.Findings()
        for i in range(150):
            f.add(i, "x")
        self.assertEqual((f.total, len(f.listed)), (150, lw.MAX_LISTED))


class StreamTest(unittest.TestCase):
    def test_segments_out_of_order_and_twice_make_the_stream_once(self):
        s = lw.Stream()
        self.assertTrue(s.add(5, b"world"))
        self.assertEqual((s.delivered, s.gaps()), (0, 1))
        s.add(0, b"hello")
        s.add(0, b"hello")
        s.add(3, b"lowor")
        self.assertEqual((s.delivered, bytes(s.run), s.gaps()), (10, b"helloworld", 0))

    def test_bytes_at_or_beyond_the_window_are_not_held(self):
        s = lw.Stream()
        s.window = 4096
        self.assertFalse(s.add(1 << 40, b"x"))
        self.assertFalse(s.add(4090, b"0123456789"))
        self.assertEqual(sorted(s.pending), [4090])
        self.assertEqual(len(s.pending[4090]), 6)
        s.add(4096, b"")
        self.assertEqual(s.dropped, 2)

    def test_a_message_longer_than_max_message_breaks_the_stream(self):
        s = lw.Stream()
        s.max_message = 4096
        s.add(0, k.enc_varint(1) + k.enc_varint(5000) + b"ab")
        with self.assertRaises(k.ProtocolError):
            s.messages()
        self.assertTrue(s.broken)
        self.assertEqual(s.messages(), [])


class BreakdownTest(unittest.TestCase):
    """The a2 capture: its layouts (vectors/core/payload.txt, control.txt, decl-*.txt) say what every byte is."""

    @classmethod
    def setUpClass(cls):
        cls.r = run(a2_cap(), "all")

    def test_nothing_is_wrong_with_it(self):
        c = self.r["capture"]
        self.assertEqual((c["findings_total"], c["malformed"], c["connectionless"]), (0, 0, 0))
        self.assertEqual((c["datagrams"], c["peers"], c["connections"]), (11, 1, 1))
        self.assertEqual(c["snapshots"], {"complete": 3, "incomplete": 0, "undecodable": 0})
        self.assertEqual(c["unknown_types"], {})
        self.assertEqual(c["streams"], {"0.s2c.0": {"gaps": 0, "bytes": 543}, "0.c2s.0": {"gaps": 0, "bytes": 47}})

    def test_datagrams_by_cause_and_type(self):
        s2c, c2s = self.r["datagrams"]["s2c"], self.r["datagrams"]["c2s"]
        self.assertEqual((s2c["count"], s2c["header"]), (8, 8 * 14))
        self.assertEqual(
            s2c["by_cause"], {"close": 0, "snap": 3, "snap_part": 1, "stream": 4, "unit": 0, "ack": 0, "other": 0}
        )
        self.assertEqual(s2c["by_type"]["SNAP"]["count"], 4)
        self.assertEqual(s2c["by_type"]["STREAM"]["count"], 4)
        self.assertEqual(
            c2s["by_cause"],
            {"close": 0, "input_cmd": 1, "input_ack": 1, "stream": 1, "ack": 0, "cevent": 0, "other": 0},
        )
        # a datagram's bytes are its header and its messages
        for d in (s2c, c2s):
            self.assertEqual(d["bytes"], d["header"] + sum(t["bytes"] for t in d["by_type"].values()))

    def test_snap_head_fields(self):
        h = self.r["snap"]["head"]
        # four SNAP messages, three first parts and one later part: level, number, base, tick and pf are one byte
        # each; input and vis are in first parts only
        for name in ("level", "number", "base", "tick", "pf"):
            self.assertEqual(h["part0"][name], {"count": 3, "bytes": 3}, name)
            self.assertEqual(h["later"][name], {"count": 1, "bytes": 1}, name)
        self.assertEqual(h["part0"]["input"], {"count": 3, "bytes": 3})
        self.assertEqual(h["part0"]["vis"], {"count": 3, "bytes": 3 + 1 + 1})  # 02 03 00, 00 and 00
        self.assertNotIn("input", h["later"])

    def test_player_record_parts_and_fields(self):
        p = self.r["snap"]["player"]
        self.assertEqual(p["head"]["head"], {"count": 3, "bytes": 3})  # 7E, 10 and 00
        self.assertEqual(p["ref"]["ref"], {"count": 1, "bytes": 1})  # 04, in snapshot 1 only
        f = p["fields"]
        self.assertEqual(f["pm.origin.x"], {"count": 2, "bytes": 2 + 1})  # C0 0C, 10
        self.assertEqual(f["pm.origin.y"], {"count": 1, "bytes": 1})  # 50
        self.assertEqual(f["pm.origin.z"], {"count": 1, "bytes": 2})  # C0 01
        self.assertEqual(f["viewangles.y"], {"count": 1, "bytes": 3})  # 80 80 02
        self.assertEqual(f["fov"], {"count": 1, "bytes": 1})  # 5A

    def test_entity_record_parts(self):
        e = self.r["snap"]["entity"]
        self.assertEqual(e["step"]["step"], {"count": 6, "bytes": 6})
        self.assertEqual(e["head"]["head"], {"count": 6, "bytes": 9})  # 86 01, CE 02, 01, C6 01, 20, 46
        self.assertEqual(e["ref"]["ref"], {"count": 4, "bytes": 4})
        self.assertEqual(e["removals"]["removals"], {"count": 1, "bytes": 2})  # 05 01
        self.assertEqual(e["starts"]["baseline"], {"count": 1, "bytes": 3})  # step and head of entity 5
        self.assertEqual(e["starts"]["zero"], {"count": 3, "bytes": 3 + 3 + 2})  # entities 9, 12 and 20
        self.assertEqual(e["starts"]["base"], {"count": 1, "bytes": 2})  # entity 9 in part 0 of snapshot 3

    def test_entity_fields_and_where_their_records_started(self):
        f = self.r["snap"]["fields"]
        self.assertEqual(
            f["origin.x"],
            {"records": 4, "bytes": 1 + 2 + 1 + 1, "from_zero": 3, "from_baseline": 1, "from_base": 0},
        )
        self.assertEqual(f["angles.y"], {"records": 1, "bytes": 2, "from_zero": 0, "from_baseline": 0, "from_base": 1})
        self.assertEqual((f["scale"]["bytes"], f["origin.y"]["bytes"], f["modelindex"]["records"]), (4, 2, 3))
        self.assertEqual((f["frame"]["records"], f["frame"]["bytes"]), (2, 2))

    def test_parts_and_base_age(self):
        self.assertEqual(self.r["snap"]["parts_per_snapshot"]["max"], 2)
        self.assertEqual(self.r["snap"]["parts_per_snapshot"]["n"], 3)
        self.assertEqual(self.r["snap"]["base_age"]["max"], 1)  # the base field itself
        self.assertEqual(self.r["snap"]["base_age"]["min"], 0)

    def test_level_start(self):
        lv = self.r["level"]
        self.assertEqual(lv["levels"], 1)
        names = {n: m["count"] for n, m in lv["messages"].items()}
        self.assertEqual(names, {"HELLO": 1, "LEVEL": 1, "TABLEDEF": 2, "TABLESET": 1, "CLASSDEF": 5, "BASELINE": 1})
        self.assertEqual(
            lv["messages"]["TABLEDEF"]["bytes"],
            sum(len(msg("TABLEDEF", vec(n))) for n in ("tabledef-models", "tabledef-sounds")),
        )
        self.assertEqual(
            lv["tableset"], {"kp.models": {"count": 1, "bytes": len(msg("TABLESET", vec("tableset-models-ak")))}}
        )
        self.assertEqual(lv["baselines"], {"count": 1, "bytes": len(msg("BASELINE", vec("baseline-entity-5")))})
        # four STREAM messages (one repeated), each type 1, a length, stream 0 and an offset
        self.assertEqual(lv["stream_framing"], {"count": 4, "bytes": 5 + 6 + 6 + 6})
        self.assertEqual(
            lv["client_messages"], {"HELLO": {"count": 1, "bytes": len(msg("HELLO", vec("client-hello")))}}
        )

    def test_input_head_commands_and_fields(self):
        i = self.r["input"]
        for name in ("level", "snap", "newest", "count"):
            self.assertEqual(i["head"][name], {"count": 2, "bytes": 2})
        self.assertEqual((i["commands_per_input"]["n"], i["commands_per_input"]["sum"]), (2, 3))
        # commands 2C 32 01 C8 01, 10 80 01 and 18 00 80 01
        self.assertEqual(i["bytes_per_command"], lw.summary([5, 3, 4]))
        self.assertEqual(i["repeated_commands"], 0)
        self.assertEqual(i["fields"]["forwardmove"], {"count": 1, "bytes": 2})
        self.assertEqual(i["fields"]["angles.y"], {"count": 2, "bytes": 4})

    def test_the_first_input_repeats_nothing(self):
        c = Cap()
        c.declare(*declarations())
        acc = lw.Account()
        for line, time, direction, peer, data in lw.read_lines(io.StringIO(c.text()), acc.findings):
            acc.datagram(line, time, direction, peer, data)
        ctx = acc.order[0].ctx
        dec = k.decode_body("INPUT", vec("input-three-commands"), ctx, "client")
        c.send("c>s", msg("INPUT", k.encode_body("INPUT", dict(dec, newest=3), ctx)))  # commands 1, 2 and 3
        r = run(c.text())
        self.assertEqual((r["capture"]["findings_total"], r["input"]["repeated_commands"]), (0, 0))


class WhatIfTest(unittest.TestCase):
    def saved(self, result, name):
        return result["whatifs"][name]["saved"]

    def test_header_what_ifs_on_the_a2_capture(self):
        r = run(a2_cap(), "all")
        self.assertEqual(self.saved(r, "hdr-s2c-noid"), 8 * 4)
        # no datagram is missing in any acknowledgement: 7 bytes become 2 + 1 + 1
        self.assertEqual(self.saved(r, "hdr-compact"), 11 * 3 - 3)  # the first datagram holds no acknowledgement
        # the last message's length: two bytes on each STREAM message (bodies over 127), one on the others
        self.assertEqual(r["whatifs"]["last-nolen"]["saved_s2c"], 4 * 2 + 4 * 1)
        self.assertEqual(r["whatifs"]["last-nolen"]["saved_c2s"], 3)
        # the acknowledgement (0, 0) in five s2c datagrams: sent three times, left out twice; then (1, 1) three times
        self.assertEqual(self.saved(r, "hdr-ack-omit"), 2 * 7)
        for what in r["whatifs"].values():
            self.assertEqual(what["bytes_before"], 1056)
            self.assertEqual(what["bytes_after"], 1056 - what["saved"])
            self.assertEqual(what["datagrams_before"], what["datagrams_after"])

    def test_part_nohead_leaves_out_the_base_and_tick_of_later_parts(self):
        r = run(a2_cap(), "part-nohead")
        self.assertEqual(self.saved(r, "part-nohead"), 1 + 1)  # one later part: base and tick of one byte each
        self.assertEqual(r["whatifs"]["part-nohead"]["saved_c2s"], 0)

    def test_basis_bound_and_trial(self):
        r = run(a2_cap(), "all")
        w = r["whatifs"]
        for name in ("hdr-compact", "hdr-s2c-noid", "hdr-ack-omit", "last-nolen", "part-nohead", "level-keep"):
            self.assertEqual(w[name]["basis"], "structure", name)
            self.assertNotIn("trial", w[name], name)
        for name in ("snap-rel", "input-rel", "repeats-acked"):
            self.assertEqual((w[name]["basis"], w[name]["trial"]), ("traffic", 1), name)
        self.assertEqual(
            {n: w[n]["bound"] for n in ("input-rel", "classdef-profile", "tableset-batch", "repeats-acked")},
            {"input-rel": "upper", "classdef-profile": "upper", "tableset-batch": "lower", "repeats-acked": "upper"},
        )
        self.assertEqual((w["hdr-compact"]["bound"], w["snap-rel"]["bound"]), ("as_computed", "as_computed"))
        self.assertEqual(r["capture"]["source"], "lib")
        engine = run(a2_cap(), "snap-rel,repeats-acked", delay_us=5000, source="engine")
        self.assertEqual(engine["capture"]["source"], "engine")
        self.assertNotIn("trial", engine["whatifs"]["snap-rel"])
        self.assertEqual(engine["whatifs"]["repeats-acked"]["bound"], "as_computed")

    def test_ack_omit_takes_its_count(self):
        r = run(a2_cap(), "hdr-ack-omit=1,hdr-ack-omit=5")
        self.assertEqual(r["whatifs"]["hdr-ack-omit=1"]["saved"], 7 * (4 + 2))
        self.assertEqual(r["whatifs"]["hdr-ack-omit=5"]["saved"], 0)

    def test_compact_acknowledgement_with_a_missing_datagram(self):
        c = Cap()
        c.send("s>c", msg("PAD", b""), ack=(40, 0xFFFFFF7F, 0))  # datagram 32 is missing: bit 7, a two-byte bit string
        c.send("s>c", msg("PAD", b""), ack=(40, 0xFFFFFFFF, 0))
        self.assertEqual(self.saved(run(c.text(), "hdr-compact"), "hdr-compact"), (7 - 5) + (7 - 4))

    def test_classdef_profile(self):
        r = run(a2_cap(), "classdef-profile")
        want = 0
        for name in ("classdef-kp-entity", "classdef-kp-player", "classdef-kp-sound", "classdef-kp-usercmd"):
            body = vec(name)
            dec = k.decode_body(
                "CLASSDEF",
                body,
                {
                    "tables": {
                        1: {"name": b"kp.models", "entries": 8, "length": 63},
                        2: {"name": b"kp.sounds", "entries": 8, "length": 63},
                    }
                },
            )
            new = len(k.enc_varint(dec["class"])) + len(k.enc_name(dec["name"]))
            want += len(msg("CLASSDEF", body)) - len(msg("CLASSDEF", b"\x00" * new))
        self.assertEqual(self.saved(r, "classdef-profile"), want)

    def test_tableset_and_baseline_batches(self):
        c = Cap()
        values = [b"a", b"bb", b"ccc"]
        sets = [msg("TABLESET", k.enc_varint(1) + k.enc_varint(i + 1) + v) for i, v in enumerate(values)]
        other = bytearray(vec("baseline-entity-5"))
        other[0] = 6  # a second baseline: entity 6, the same class and values
        base = [msg("BASELINE", vec("baseline-entity-5")), msg("BASELINE", bytes(other))]
        decl = declarations()
        c.declare(*decl[:5], *sets, *decl[5:9], *base)
        r = run(c.text(), "tableset-batch,baseline-batch")
        self.assertEqual(r["capture"]["findings_total"], 0)
        body = 1 + sum(1 + 1 + len(v) for v in values)  # the table once; an index, a length and the value
        self.assertEqual(self.saved(r, "tableset-batch"), sum(map(len, sets)) - (1 + 1 + body))
        bodies = len(vec("baseline-entity-5")) * 2
        self.assertEqual(
            self.saved(r, "baseline-batch"), sum(map(len, base)) - (1 + len(k.enc_varint(bodies)) + bodies)
        )

    def test_a_batch_of_table_0_counts_the_byte_of_its_number(self):
        what = lw.WhatIfs(["tableset-batch"])
        conn = lw.Conn(0, b"x")
        for index in (1, 2):
            body = k.enc_varint(0) + k.enc_varint(index) + b"v"
            dec = {"table": 0, "index": index, "value": b"v"}
            what.stream_message(conn, "s2c", "TABLESET", body, 2 + len(body), dec)
        what.finish([conn])
        body = 1 + 2 * (1 + 1 + 1)  # the table number once, then an index, a length and the value twice
        self.assertEqual(what.saved["tableset-batch"]["s2c"], 2 * (2 + 3) - (1 + 1 + body))

    def test_level_keep_leaves_out_what_the_level_before_declared(self):
        c = Cap()
        again = bytearray(vec("level-skidrow"))
        again[0] = 2  # serial 2
        decl = declarations()
        c.declare(*decl)
        c.declare(msg("LEVEL", bytes(again)), *decl[1:9], decl[9], offset=len(b"".join(decl)))
        r = run(c.text(), "level-keep")
        self.assertEqual(r["capture"]["findings_total"], 0)
        self.assertEqual(r["level"]["levels"], 2)
        self.assertEqual(self.saved(r, "level-keep"), sum(map(len, decl[1:9])))  # not the baseline: it is not kept

    def test_snap_rel_and_input_rel(self):
        c = Cap()
        c.declare(*declarations())
        first = bytearray(vec("snap-1"))
        second = bytearray(vec("snap-2"))
        first[3:4] = k.enc_varint(1000)  # tick 1000, then 1005
        second[3:4] = k.enc_varint(1005)
        c.send("s>c", msg("SNAP", bytes(first)))
        c.send("s>c", msg("SNAP", bytes(second)))
        ack_only = [
            k.encode_body("INPUT", {"level": 1, "snap": s, "newest": n, "commands": []})
            for s, n in ((300, 1000), (301, 1000))
        ]
        for body in ack_only:
            c.send("c>s", msg("INPUT", body))
        r = run(c.text(), "snap-rel,input-rel")
        self.assertEqual(r["capture"]["findings_total"], 0, r["capture"]["findings"])
        self.assertEqual(self.saved(r, "snap-rel"), 2 - 1)  # snapshot 2: tick 2 bytes, the difference 5 (zigzag 10) one
        self.assertEqual(self.saved(r, "input-rel"), (2 + 2) - (1 + 1))

    def test_repeats_acked(self):
        c = Cap()
        c.declare(*declarations())
        three = msg("INPUT", vec("input-three-commands"))  # commands 10, 11 and 12
        c.send("c>s", three)  # datagram 0 of the client
        c.send("s>c", msg("PAD", b""), ack=(0, 0, 0))  # the server holds datagram 0
        c.send("c>s", three)
        r = run(c.text(), "repeats-acked")
        self.assertEqual(r["capture"]["findings_total"], 0)
        # all three commands are held: the INPUT is its first four bytes, level, snap, newest and a count of 0
        self.assertEqual(
            self.saved(r, "repeats-acked"), len(vec("input-three-commands")) - len(vec("input-acknowledge-only"))
        )
        late = run(c.text(), "repeats-acked", delay_us=10_000_000)  # the acknowledgement has not arrived yet
        self.assertEqual(self.saved(late, "repeats-acked"), 0)

    def test_order(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "order.txt")
            with open(path, "w", encoding="ascii") as f:
                f.write("# the fields to take first\nframe\nmodelindex\n")
            r = run(a2_cap(), "order=" + path)
        # the head bits of the entity records (the layouts of snapshots 1 to 3) as the class declares its fields, and
        # when the order is frame, modelindex, origin.x, origin.y, origin.z, angles.y, scale, parts
        records = [
            ({1, 2, 7}, {1, 4, 2}),
            ({1, 2, 3, 6, 8}, {1, 4, 5, 3, 8}),
            ({1, 2, 6, 7}, {1, 4, 3, 2}),
            ({5}, {7}),
            ({1, 2, 6}, {1, 4, 3}),
        ]
        want = sum(len(k.enc_bits(old)) - len(k.enc_bits(new)) for old, new in records)
        self.assertEqual(want, 1 + 0 + 1 - 1 + 0)
        # the baseline of entity 5, head {2,3,4,6}, becomes {4,5,6,3}: still one byte; the player's fields are not named
        self.assertEqual(r["whatifs"]["order"]["saved"], want)

    def test_enc(self):
        r = run(a2_cap(), "enc=origin.x:0/1/0,enc=origin.x:1/0/0,enc=origin.x:0/2/0")
        # origin.x of the four records is +804 (from a baseline of 800), +1600, +24 and +8 from zero, in 1, 2, 1 and 1
        # bytes, and the baseline's is +800 from zero in 2
        self.assertEqual(self.saved(r, "enc=origin.x:0/1/0"), (1 + 2 + 1 + 1 + 2) - (2 + 2 + 1 + 1 + 2))
        self.assertEqual(self.saved(r, "enc=origin.x:1/0/0"), (1 + 2 + 1 + 1 + 2) - 5 * 4)
        self.assertEqual(self.saved(r, "enc=origin.x:0/2/0"), 0)

    def test_arguments_are_checked(self):
        for bad in ("nonsense", "enc=origin.x", "enc=a:2/0/0", "enc=a:0/3/4", "enc=a:0/9/0", "hdr-s2c-noid=3", "order"):
            with self.assertRaises((ValueError, OSError), msg=bad):
                lw.build_whatifs(bad, 0)
        self.assertEqual(sorted(lw.build_whatifs("all", 0).on), sorted(lw.WHATIF_ALL))


class RefusalTest(unittest.TestCase):
    """What a capture can hold that is not right: each is a finding or a count, none stops the reading."""

    def test_a_gap_in_stream_0_is_counted_and_nothing_after_it_is_decoded(self):
        lines = a2_cap().splitlines()
        lost = [ln for ln in lines if ln.startswith("1200 ")]  # the middle segment (its repeat stays out too)
        self.assertEqual(len(lost), 1)
        text = "\n".join(ln for ln in lines if not ln.startswith(("1200 ", "1300 "))) + "\n"
        r = run(text)
        c = r["capture"]
        self.assertEqual(c["streams"]["0.s2c.0"]["gaps"], 1)
        self.assertEqual(c["streams"]["0.s2c.0"]["bytes"], 181)  # only the first segment is delivered
        self.assertEqual(c["snapshots"]["complete"], 0)
        self.assertGreater(c["findings_total"], 0)
        self.assertEqual(r["datagrams"]["s2c"]["count"], 6)  # every datagram is still counted

    def test_a_truncated_line_is_a_finding_at_its_line(self):
        lines = a2_cap().splitlines()
        i = next(n for n, ln in enumerate(lines) if ln.startswith("3000 "))
        lines[i] = lines[i][:-12]  # the hex stops short of the length the line gives
        r = run("\n".join(lines) + "\n")
        c = r["capture"]
        self.assertEqual((c["datagrams"], c["findings_total"]), (10, 1))
        self.assertEqual(c["findings"][0]["line"], i + 1)
        self.assertIn("cut short", c["findings"][0]["what"])
        self.assertEqual(c["snapshots"]["complete"], 1)  # snapshot 2 never arrived; snapshot 3 cannot find its base
        self.assertEqual(r["capture"]["ignored"]["SNAP"]["count"], 2)

    def test_a_datagram_cut_short_is_malformed_and_other(self):
        lines = a2_cap().splitlines()
        i = next(n for n, ln in enumerate(lines) if ln.startswith("3000 "))
        t, d, peer, _, hexa = lines[i].split(" ")
        data = bytes.fromhex(hexa)[:-3]  # the line is whole; the datagram is not: a body passes its end
        lines[i] = f"{t} {d} {peer} {len(data)} {data.hex()}"
        r = run("\n".join(lines) + "\n")
        c = r["capture"]
        self.assertEqual((c["malformed"], c["datagrams"]), (1, 11))
        self.assertEqual(r["datagrams"]["s2c"]["by_cause"]["other"], 1)
        self.assertEqual(r["datagrams"]["s2c"]["by_type"]["other"], {"count": 1, "bytes": len(data)})
        self.assertIn("discards", c["findings"][0]["what"])

    def test_a_message_that_does_not_decode_is_a_finding_and_the_rest_is_read(self):
        c = Cap()
        c.declare(*declarations())
        c.send("s>c", msg("SNAP", vec("snap-player-without-ref-no-base")))  # a protocol error
        c.send("s>c", msg("SNAP", vec("snap-1")))
        r = run(c.text())
        self.assertEqual(r["capture"]["findings_total"], 1)
        self.assertEqual(r["capture"]["snapshots"], {"complete": 1, "incomplete": 0, "undecodable": 1})

    def test_a_snapshot_whose_base_is_not_held_is_ignored_unread(self):
        c = Cap()
        c.declare(*declarations())
        c.send("s>c", msg("SNAP", vec("snap-2")))  # against snapshot 1, which was never sent
        r = run(c.text())
        self.assertEqual(r["capture"]["ignored"], {"SNAP": {"count": 1, "bytes": len(vec("snap-2"))}})
        self.assertEqual(r["capture"]["findings_total"], 0)

    def test_stream_bytes_beyond_the_window_are_not_held(self):
        c = Cap()
        hello = bytes.fromhex("01 01 01 04 02 80 20".replace(" ", ""))  # offered 1, window 4096
        c.send("c>s", stream(0, 0, msg("HELLO", hello)))
        c.send("s>c", stream(0, 5000, b"late"))
        r = run(c.text())
        self.assertEqual(r["capture"]["findings_total"], 1)
        self.assertIn("window", r["capture"]["findings"][0]["what"])
        self.assertEqual(r["capture"]["streams"].get("0.s2c.0", {"bytes": 0})["bytes"], 0)

    def test_a_hostile_stream_is_bounded(self):
        c = Cap()
        for offset in range(0, 70000, 7):
            c.send("s>c", stream(0, 1 + offset, b"x"))
        r = run(c.text())  # the default window is 65536: most of these are beyond it
        self.assertGreater(r["capture"]["findings_total"], 0)
        self.assertEqual(r["capture"]["streams"]["0.s2c.0"]["bytes"], 0)  # the first byte never comes

    def test_peers_and_connections_are_kept_apart(self):
        c = Cap()
        c.declare(*declarations())
        c.raw("s>c", header(0, (0, 0, 0)) + stream(0, 0, b"".join(declarations())), peer=1)
        other = bytearray(header(0, (0, 0, 0)) + stream(0, 0, b"".join(declarations())))
        other[1:5] = bytes.fromhex("01000000")  # another connection of peer 1
        c.raw("s>c", bytes(other), peer=1)
        r = run(c.text())
        self.assertEqual(
            (r["capture"]["peers"], r["capture"]["connections"], r["capture"]["findings_total"]), (2, 3, 0)
        )
        self.assertEqual(r["level"]["levels"], 3)


class CaptureFormTest(unittest.TestCase):
    def test_an_engine_capture_with_an_unknown_extension_message(self):
        with open(os.path.join(FIXTURES, "engine.txt"), encoding="ascii") as f:
            text = f.read()
        for variant in (text, text.replace("\n", "\r\n")):
            r = run(variant)
            c = r["capture"]
            self.assertEqual(c["findings_total"], 0, c["findings"])
            self.assertEqual(c["unknown_types"], {"T66": {"count": 1, "bytes": 5}})  # type, length and three bytes
            self.assertEqual((c["connectionless"], c["peers"], c["malformed"]), (2, 1, 0))
            self.assertEqual(c["snapshots"]["complete"], 3)
            self.assertEqual(r["datagrams"]["s2c"]["by_type"]["other"], {"count": 2, "bytes": 39 + 5})
            self.assertEqual(
                r["datagrams"]["s2c"]["by_cause"]["other"], 1
            )  # the accepting answer; the snapshot stays "snap"

    def test_times_that_go_back_are_a_finding(self):
        c = Cap()
        c.raw("s>c", header(0))
        c.lines.append("5 s>c 0 7 " + header(1).hex())
        self.assertEqual(run(c.text())["capture"]["findings_total"], 1)

    def test_the_simulators_counters_are_the_accountants(self):
        """esim_small.txt: a run of kpnp-esim lab with every client captured; the counts the C side gave."""
        with open(os.path.join(FIXTURES, "esim_small.counts.json"), encoding="ascii") as f:
            counts = json.load(f)
        with open(os.path.join(FIXTURES, "esim_small.txt"), encoding="ascii") as f:
            r = run(f.read())
        self.assertEqual(r["capture"]["findings_total"], 0)
        self.assertEqual(r["capture"]["snapshots"]["undecodable"], 0)
        for d in ("c2s", "s2c"):
            mine = r["datagrams"][d]
            self.assertEqual(mine["bytes"], counts[d]["bytes"], d)
            self.assertEqual(mine["header"], counts[d]["header"], d)
            self.assertEqual(mine["count"], counts[d]["datagrams"], d)
            self.assertEqual(mine["by_cause"], counts[d]["by_cause"], d)
            self.assertEqual(mine["by_type"], counts[d]["by_type"], d)


class CommandTest(unittest.TestCase):
    def call(self, *args):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = lw.main(list(args))
        return code, out.getvalue(), err.getvalue()

    def test_json_to_standard_output_and_to_a_file(self):
        path = os.path.join(FIXTURES, "a2.txt")
        code, out, _ = self.call(path)
        self.assertEqual(code, 0)
        result = json.loads(out)
        self.assertEqual(result["schema"], "kpnp-lab-wire/1")
        self.assertEqual(sorted(result), ["capture", "datagrams", "input", "level", "schema", "snap", "whatifs"])
        self.assertEqual(sorted(result["whatifs"]), sorted(lw.WHATIF_ALL))
        self.assertEqual(result["capture"]["source"], "lib")
        _, out, _ = self.call(path, "--source", "engine", "--whatif", "snap-rel")
        self.assertEqual(json.loads(out)["capture"]["source"], "engine")
        with tempfile.TemporaryDirectory() as tmp:
            dest = os.path.join(tmp, "w.json")
            code, out, _ = self.call(path, "--json", dest, "--whatif", "hdr-s2c-noid")
            self.assertEqual((code, out), (0, ""))
            with open(dest, encoding="ascii") as f:
                self.assertEqual(sorted(json.load(f)["whatifs"]), ["hdr-s2c-noid"])

    def test_exit_status(self):
        path = os.path.join(FIXTURES, "a2.txt")
        self.assertEqual(self.call(path, "--strict")[0], 0)
        with tempfile.TemporaryDirectory() as tmp:
            bad = os.path.join(tmp, "bad.cap")
            with open(bad, "w", encoding="ascii") as f:
                f.write("1 c>s 0 4 00\n")
            self.assertEqual(self.call(bad)[0], 0)
            self.assertEqual(self.call(bad, "--strict")[0], 1)
            code, _, err = self.call(os.path.join(tmp, "missing.cap"))
            self.assertEqual(code, 2)
            self.assertIn("missing.cap", err)
        self.assertEqual(self.call(path, "--whatif", "bogus")[0], 2)


if __name__ == "__main__":
    unittest.main()
