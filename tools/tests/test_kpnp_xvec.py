# SPDX-License-Identifier: GPL-2.0-or-later
"""vectors.xvec: kpnp_xvec.py, the reader and checker of the exchange vectors (vectors/README.md).

The reader against the datagrams of Appendix A.2 and every accepted datagram vector of vectors/core (bytes that two
independent codecs agree on), against the encoder of the independent model of the codec (tests/xcodec) on random
headers and messages, and on the faults of Sections 5.1, 6.1 and 6.2; every predicate, true and false; each always-on
rule; and the evaluation of every kind of `expect` step.
"""

import os
import random
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)
sys.path.insert(0, os.path.join(ROOT, "tests", "xcodec"))
import kpnp_vecfmt as vf  # noqa: E402
import kpnp_x09 as x09  # noqa: E402  (the second codec: its encoders write the bytes the reader reads)
import kpnp_xvec as xv  # noqa: E402  (the module under test)

A2_FIRST = bytes.fromhex("40A7C2015E0000013100000900")  # the head of the client's first datagram: STREAM at offset 0
A2_ACK = bytes.fromhex("41A7C2015E0700" + "0400" + "0D000000" + "03")  # sequence 7 acknowledging 4, bits 0000000D
CONN = 0x5E01C2A7


def datagram(header=b"\x40\xa7\xc2\x01\x5e\x00\x00", *messages):
    return header + b"".join(vf.message_bytes(t, b) for t, b in messages)


def stream_message(stream, offset, data):
    return (1, vf.varint_bytes(stream) + vf.varint_bytes(offset) + data)


def fault(data, sender=False):
    try:
        xv.read_datagram(data, sender)
    except xv.Malformed as err:
        return str(err)
    return None


class Varints(unittest.TestCase):
    def test_fewest_bytes(self):
        for value in (0, 1, 127, 128, 300, 16383, 16384, 2**32, 2**63, 2**64 - 1):
            data = vf.varint_bytes(value)
            self.assertEqual(xv.read_varint(data + b"\xff", 0), (value, len(data)))

    def test_faults(self):
        for data in (b"", b"\x80", b"\x80\x00", b"\xff" * 10, b"\x80" * 9 + b"\x02", b"\x80" * 10):
            with self.assertRaises(xv.Malformed, msg=data.hex()):
                xv.read_varint(data, 0)


class A2(unittest.TestCase):
    def test_ack_only_datagram(self):
        dg = xv.read_datagram(A2_ACK)
        self.assertEqual((dg.flags, dg.conn, dg.seq, dg.ack, dg.ack_bits, dg.ack_delay), (0x41, CONN, 7, 4, 0x0D, 3))
        self.assertEqual(dg.messages, ())
        self.assertEqual(sorted(xv.acked_sequences(dg)), [0, 1, 3, 4])

    def test_streams_and_closes(self):
        dg = xv.read_datagram(datagram(b"\x40\xa7\xc2\x01\x5e\x05\x00", stream_message(0, 0, b"\x09\x03\x01\x01\x01")))
        self.assertEqual(dg.streams, ((0, 0, b"\x09\x03\x01\x01\x01"),))
        dg = xv.read_datagram(datagram(b"\x40\xa7\xc2\x01\x5e\x00\x00", (7, b"\x03bye"), (7, b"\x80")))
        self.assertEqual(dg.closes, ((3, b"bye"), (1, b"")))  # a body with no well-formed reason is reason 1, no text

    def test_a2_first_datagram_head(self):
        dg = xv.read_datagram(A2_FIRST + bytes(0x31 - 4))
        self.assertEqual((dg.seq, dg.ack, len(dg.streams)), (0, None, 1))
        self.assertEqual(dg.streams[0][:2], (0, 0))


def datagram_vectors():
    """(name, Item) of every datagram vector of vectors/core."""
    core = os.path.join(ROOT, "vectors", "core")
    out = []
    for name in sorted(os.listdir(core)):
        with open(os.path.join(core, name), "rb") as handle:
            items = vf.parse_file(handle.read(), name)
        out += [i for i in items if i.kind == "vector" and i.fields.get("kind") == "datagram"]
    return out


class CoreVectors(unittest.TestCase):
    """The bytes of the datagram vectors: two codecs agree on those with encode: exact, a person checked the rest."""

    def test_accepted_datagrams_read_as_their_values(self):
        count = 0
        for item in datagram_vectors():
            if item.fields["outcome"] != "accept":
                continue
            dg = xv.read_datagram(vf.parse_hexrun(item.fields["bytes"], 0))
            want = {}
            for path, lit in flat(item.blocks["value"]):
                want[path] = lit
            self.assertEqual(dg.flags, want["header/flags"].val, item.name)
            self.assertEqual(dg.conn, want["header/conn"].val, item.name)
            self.assertEqual(dg.seq, want["header/seq"].val, item.name)
            if "header/ack" in want:
                self.assertEqual(
                    (dg.ack, dg.ack_bits, dg.ack_delay),
                    tuple(want[f"header/{k}"].val for k in ("ack", "ack_bits", "ack_delay")),
                    item.name,
                )
            else:
                self.assertIsNone(dg.ack, item.name)
            for i, message in enumerate(dg.messages):
                self.assertEqual(message.type, want[f"messages/{i}/type"].val, item.name)
                self.assertEqual(message.body, want[f"messages/{i}/body"].val, item.name)
            self.assertFalse(any(p.startswith(f"messages/{len(dg.messages)}/") for p in want), item.name)
            count += 1
        self.assertGreater(count, 5)

    def test_discarded_datagrams_are_malformed_or_not_ours(self):
        for item in datagram_vectors():
            if item.fields["outcome"] != "discard":
                continue
            data = vf.parse_hexrun(item.fields["bytes"], 0)
            conn = int(item.fields.get("conn", "5e01c2a7"), 16)
            try:
                dg = xv.read_datagram(data)
            except xv.Malformed:
                continue
            self.assertTrue(dg.flags & 0x20 or dg.conn != conn, item.name)  # sealed, or the wrong identifier


def flat(tree, prefix=""):
    if isinstance(tree, vf.Lit):
        yield prefix, tree
    elif isinstance(tree, list):
        for i, node in enumerate(tree):
            yield from flat(node, f"{prefix}/{i}" if prefix else str(i))
    else:
        for key, node in tree.items():
            yield from flat(node, f"{prefix}/{key}" if prefix else key)


class Encoders(unittest.TestCase):
    def test_reader_reads_what_the_other_codec_writes(self):
        rng = random.Random(7)
        for _ in range(300):
            header = {"connection_identifier": rng.getrandbits(32), "sequence": rng.getrandbits(16)}
            if rng.random() < 0.5:
                header.update(ack=rng.getrandbits(16), ack_bits=rng.getrandbits(32), ack_delay=rng.randrange(0, 256))
            messages = [
                (rng.choice([0, 2, 7, 48, 100, 300]), bytes(rng.getrandbits(8) for _ in range(rng.randrange(0, 300))))
                for _ in range(rng.randrange(0, 5))
            ]
            dg = xv.read_datagram(x09.encode_datagram(header, messages), sender=True)
            self.assertEqual(dg.conn, header["connection_identifier"])
            self.assertEqual(dg.seq, header["sequence"])
            self.assertEqual(dg.ack, header.get("ack"))
            self.assertEqual([tuple(m) for m in dg.messages], messages)


class Faults(unittest.TestCase):
    def test_header(self):
        self.assertIsNotNone(fault(b""))
        self.assertIsNotNone(fault(b"\x40\xa7\xc2\x01\x5e\x00"))  # shorter than the header
        self.assertIsNotNone(fault(b"\x41\xa7\xc2\x01\x5e\x00\x00\x00"))  # the acknowledgement fields cut short
        self.assertIsNotNone(fault(b"\x00\xa7\xc2\x01\x5e\x00\x00"))  # bit 6 clear
        self.assertIsNotNone(fault(b"\xc0\xa7\xc2\x01\x5e\x00\x00"))  # bit 7 set

    def test_reserved_bits_are_for_senders_only(self):
        for flags in (0x42, 0x44, 0x48, 0x50, 0x60):
            data = bytes([flags]) + b"\xa7\xc2\x01\x5e\x00\x00"
            self.assertIsNone(fault(data), flags)  # a receiver ignores bits 1 to 4 (and checks bit 5 elsewhere)
            self.assertIsNotNone(fault(data, sender=True), flags)

    def test_framing(self):
        head = b"\x40\xa7\xc2\x01\x5e\x00\x00"
        self.assertIsNotNone(fault(head + b"\x01"))  # a type and no length
        self.assertIsNotNone(fault(head + b"\x01\x05\x00"))  # a body that passes the end
        self.assertIsNotNone(fault(head + b"\x80\x00\x00"))  # a type not in its fewest bytes
        self.assertIsNone(fault(head + b"\x00\x00"))

    def test_stream_body_needs_a_stream_and_an_offset(self):
        self.assertIsNotNone(fault(datagram(b"\x40\xa7\xc2\x01\x5e\x00\x00", (1, b"\x00"))))
        self.assertIsNotNone(fault(datagram(b"\x40\xa7\xc2\x01\x5e\x00\x00", (1, b""))))


def dg_with(*messages, ack=None, seq=0):
    flags = 0x41 if ack else 0x40
    head = bytes([flags]) + CONN.to_bytes(4, "little") + seq.to_bytes(2, "little")
    if ack:
        head += ack[0].to_bytes(2, "little") + ack[1].to_bytes(4, "little") + bytes([ack[2]])
    return xv.read_datagram(datagram(head, *messages))


class Predicates(unittest.TestCase):
    def test_ack_fields(self):
        dg = dg_with(ack=(4, 0x0D, 3))
        for pred, want in (
            (("ack", "=", 4), True),
            (("ack", "=", 5), False),
            (("ack_bits", "=", 0x0D), True),
            (("ack_bits", "=", 0), False),
            (("ack_delay", "=", 3), True),
            (("ack_delay", "<=", 3), True),
            (("ack_delay", "<=", 2), False),
            (("flags_has", 0), True),
            (("flags_has", 6), True),
            (("flags_has", 7), False),
        ):
            self.assertEqual(xv.matches(dg, pred), want, pred)
        bare = dg_with()
        for name in ("ack", "ack_bits", "ack_delay"):
            self.assertFalse(xv.matches(bare, (name, "=", 0)), name)
        self.assertFalse(xv.matches(bare, ("flags_has", 0)))

    def test_size_and_emptiness(self):
        dg = dg_with(stream_message(0, 0, b"ab"))
        self.assertTrue(xv.matches(dg, ("size", "<=", dg.size)))
        self.assertFalse(xv.matches(dg, ("size", "<=", dg.size - 1)))
        self.assertTrue(xv.matches(dg_with(), ("no_message",)))
        self.assertFalse(xv.matches(dg, ("no_message",)))
        self.assertTrue(xv.matches(dg_with((7, b"\x00")), ("no_stream",)))
        self.assertFalse(xv.matches(dg, ("no_stream",)))

    def test_stream_covers(self):
        dg = dg_with(stream_message(0, 10, b"abcde"), stream_message(0, 15, b"fg"), stream_message(1, 0, b"x"))
        for pred, want in (
            (("stream_covers", 0, 10, 17), True),
            (("stream_covers", 0, 12, 14), True),
            (("stream_covers", 0, 9, 11), False),
            (("stream_covers", 0, 10, 18), False),
            (("stream_covers", 1, 0, 1), True),
            (("stream_covers", 1, 0, 2), False),
            (("stream_covers", 0, 3, 3), True),
        ):
            self.assertEqual(xv.matches(dg, pred), want, pred)

    def test_stream_below(self):
        dg = dg_with(stream_message(0, 10, b"abcde"), stream_message(1, 0, b""))
        self.assertTrue(xv.matches(dg, ("stream_below", 0, 15)))
        self.assertFalse(xv.matches(dg, ("stream_below", 0, 14)))
        self.assertFalse(xv.matches(dg, ("stream_below", 1, 100)))  # no byte of stream 1 at all
        self.assertFalse(xv.matches(dg, ("stream_below", 5, 100)))

    def test_close(self):
        dg = dg_with((7, b"\x03bye"))
        self.assertTrue(xv.matches(dg, ("close", 3)))
        self.assertFalse(xv.matches(dg, ("close", 0)))
        self.assertFalse(xv.matches(dg_with(), ("close", 0)))

    def test_seq(self):
        head = b"\x40" + CONN.to_bytes(4, "little") + (5).to_bytes(2, "little")
        dg = xv.read_datagram(head)
        self.assertTrue(xv.matches(dg, ("seq", "=", 5)))
        self.assertFalse(xv.matches(dg, ("seq", "=", 4)))
        self.assertTrue(xv.matches(dg, ("seq", "<=", 5)))
        self.assertFalse(xv.matches(dg, ("seq", "<=", 4)))

    def test_msg(self):
        dg = dg_with((27, b"\x01"), stream_message(0, 0, b"a"))
        self.assertTrue(xv.matches(dg, ("msg", 27)))
        self.assertTrue(xv.matches(dg, ("msg", 1)))
        self.assertFalse(xv.matches(dg, ("msg", 7)))
        self.assertFalse(xv.matches(dg_with(), ("msg", 0)))

    def test_snap_and_input(self):
        dg = dg_with((3, bytes.fromhex("01 02 01 69 01 01 04 10 00")), (5, bytes.fromhex("01 03 0C 00")))
        self.assertTrue(xv.matches(dg, ("snap", (("level", 1), ("number", 2), ("base", 1), ("tick", 105)))))
        self.assertTrue(xv.matches(dg, ("snap", (("part", 0), ("parts", 1)))))
        self.assertFalse(xv.matches(dg, ("snap", (("base", 0),))))
        self.assertTrue(xv.matches(dg, ("input", (("snap", 3), ("newest", 12), ("count", 0)))))
        self.assertFalse(xv.matches(dg, ("input", (("snap", 2),))))
        self.assertFalse(xv.matches(dg_with(stream_message(0, 0, b"a")), ("snap", ())))

    def test_all_and_unknown(self):
        dg = dg_with(ack=(1, 0, 0))
        self.assertTrue(xv.matches_all(dg, [("ack", "=", 1), ("no_message",)]))
        self.assertFalse(xv.matches_all(dg, [("ack", "=", 1), ("no_stream",), ("close", 1)]))
        self.assertTrue(xv.matches_all(dg, []))
        with self.assertRaises(ValueError):
            xv.matches(dg, ("nothing",))


def sent(check, when, *messages, seq=0, ack=None, pad=0):
    flags = 0x41 if ack else 0x40
    head = bytes([flags]) + CONN.to_bytes(4, "little") + seq.to_bytes(2, "little")
    if ack:
        head += ack[0].to_bytes(2, "little") + ack[1].to_bytes(4, "little") + bytes([ack[2]])
    return check.sent(when, datagram(head, *messages) + bytes(pad))


class AlwaysOnRules(unittest.TestCase):
    def test_mtu_before_and_after_the_peers_hello(self):
        check = xv.AlwaysOn()
        sent(check, 0, (0, bytes(560)))  # 7 + 563: within 576
        self.assertEqual(check.found, [])
        sent(check, 1, (0, bytes(580)), seq=1)
        self.assertEqual(len(check.found), 1)
        self.assertIn("mtu 576", check.found[0])
        check.set_peer({"mtu": 700})
        sent(check, 2, (0, bytes(580)), seq=2)
        self.assertEqual(len(check.found), 1)
        sent(check, 3, (0, bytes(700)), seq=3)
        self.assertIn("mtu 700", check.found[1])

    def test_peer_defaults(self):
        check = xv.AlwaysOn({"window": 4096})
        sent(check, 0, (0, bytes(1190)))  # the default mtu 1200
        self.assertEqual(check.found, [])
        sent(check, 1, (0, bytes(1200)), seq=1)
        self.assertEqual(len(check.found), 1)

    def test_window_before_the_hello_is_absolute(self):
        check = xv.AlwaysOn()
        sent(check, 0, stream_message(0, 4000, bytes(96)))  # bytes 4000 to 4095
        self.assertEqual(check.found, [])
        sent(check, 1, stream_message(0, 4000, bytes(97)), seq=1)
        self.assertEqual(len(check.found), 1)
        self.assertIn("4096", check.found[0])

    def test_window_after_the_hello_moves_with_acknowledgements(self):
        check = xv.AlwaysOn({"window": 4096})
        sent(check, 0, stream_message(0, 0, bytes(500)), seq=0)
        sent(check, 1, stream_message(0, 4000, bytes(96)), seq=1)  # bytes up to 4095: U + W = 4096
        self.assertEqual(check.found, [])
        sent(check, 2, stream_message(0, 4096, b"x"), seq=2)  # U is 0: byte 4096 is at the limit
        self.assertEqual(len(check.found), 1)
        # the peer acknowledges sequence 0: U becomes 500, and the limit 4596
        check.received(
            3, "accept", datagram(b"\x41" + CONN.to_bytes(4, "little") + b"\x00\x00" + b"\x00\x00\x00\x00\x00\x00\x00")
        )
        sent(check, 4, stream_message(0, 4096, b"x"), seq=3)
        self.assertEqual(len(check.found), 1)

    def test_a_discarded_datagram_acknowledges_nothing(self):
        check = xv.AlwaysOn({"window": 4096})
        sent(check, 0, stream_message(0, 0, bytes(500)), seq=0)
        check.received(1, "discard", datagram(b"\x41" + CONN.to_bytes(4, "little") + b"\x00\x00" + bytes(7)))
        sent(check, 2, stream_message(0, 4096, b"x"), seq=1)
        self.assertEqual(len(check.found), 1)

    def test_nothing_after_close_but_its_repeats(self):
        check = xv.AlwaysOn()
        close = (7, b"\x00bye")
        sent(check, 0, close, seq=0)
        sent(check, 1000, close, seq=1)
        sent(check, 5_000_000, close, seq=2)
        self.assertEqual(check.found, [])
        sent(check, 5_000_001, close, seq=3)  # more than five seconds after the first
        self.assertEqual(len(check.found), 1)
        sent(check, 6_000_000, (0, b""), seq=4)
        sent(check, 6_000_001, (7, b"\x01other"), seq=5)
        sent(check, 6_000_002, close, (0, b""), seq=6)
        self.assertEqual(len(check.found), 4)

    def test_nothing_after_the_peers_close(self):
        check = xv.AlwaysOn()
        check.received(0, "accept", datagram(b"\x40" + CONN.to_bytes(4, "little") + b"\x00\x00", (7, b"\x00")))
        sent(check, 1, (0, b""))
        self.assertEqual(len(check.found), 1)
        self.assertIn("after the peer's CLOSE", check.found[0])

    def test_a_close_with_a_protocol_error_does_not_silence_the_side(self):
        check = xv.AlwaysOn()
        check.received(
            0, "close 1", datagram(b"\x40" + CONN.to_bytes(4, "little") + b"\x00\x00", (3, b""), (7, b"\x00"))
        )
        sent(check, 1, (7, b"\x01"))
        self.assertEqual(check.found, [])

    def test_empty_datagrams_need_received_ones(self):
        check = xv.AlwaysOn()
        sent(check, 0)
        self.assertEqual(len(check.found), 1)
        check = xv.AlwaysOn()
        check.received(0, "accept", datagram())
        check.received(0, "discard", datagram())
        sent(check, 1, seq=0, ack=(0, 0, 0))
        self.assertEqual(check.found, [])
        sent(check, 2, seq=1, ack=(0, 0, 0))
        self.assertEqual(len(check.found), 1)
        self.assertIn("2 datagrams with no message and 1 received", check.found[0])

    def test_sequences_run_from_zero_by_one_and_wrap(self):
        check = xv.AlwaysOn()
        sent(check, 0, (0, b""), seq=0)
        sent(check, 1, (0, b""), seq=1)
        self.assertEqual(check.found, [])
        sent(check, 2, (0, b""), seq=3)
        self.assertIn("sequence 3", check.found[0])
        check = xv.AlwaysOn()
        sent(check, 0, (0, b""), seq=1)  # the first is not zero
        self.assertEqual(len(check.found), 1)
        check = xv.AlwaysOn()
        check.next_seq = 65535
        sent(check, 0, (0, b""), seq=65535)
        sent(check, 1, (0, b""), seq=0)
        self.assertEqual(check.found, [])

    def test_a_datagram_that_does_not_parse(self):
        check = xv.AlwaysOn()
        self.assertIsNone(check.sent(0, b"\x40\x00"))
        self.assertIn("does not parse", check.found[0])
        self.assertIsNone(check.sent(0, b"\x42\xa7\xc2\x01\x5e\x00\x00"))  # a sender sends bits 1 to 4 as zero
        self.assertEqual(len(check.found), 2)


def step(op, at, to=None, line=1, **fields):
    return {"op": op, "at": at, "to": at if to is None else to, "line": line, **fields}


def run_of(datagrams=(), recvs=(), ends=()):
    run = xv.Run()
    run.datagrams = [(t, d, xv.read_datagram(d)) for t, d in datagrams]
    run.recvs = [xv.Recv(t, "accept", tuple(m), dict(deliv)) for t, m, deliv in recvs]
    run.ends = list(ends)
    return run


ACK_ONLY = datagram(b"\x41" + CONN.to_bytes(4, "little") + b"\x00\x00" + b"\x00\x00\x00\x00\x00\x00\x00")


class Evaluation(unittest.TestCase):
    def test_a_window_selects_by_time_and_both_ends_count(self):
        run = run_of(datagrams=[(100, ACK_ONLY)])
        want = [("ack", "=", 0)]
        self.assertEqual(xv.evaluate([step("expect_datagram", 100, 200, preds=want)], run), [])
        self.assertEqual(xv.evaluate([step("expect_datagram", 0, 100, preds=want)], run), [])
        self.assertEqual(len(xv.evaluate([step("expect_datagram", 101, 200, preds=want)], run)), 1)
        self.assertEqual(len(xv.evaluate([step("expect_datagram", 0, 99, preds=want)], run)), 1)

    def test_predicates_must_all_hold_in_one_datagram(self):
        run = run_of(datagrams=[(5, ACK_ONLY)])
        self.assertEqual(
            len(xv.evaluate([step("expect_datagram", 0, 10, preds=[("ack", "=", 0), ("close", 0)])], run)), 1
        )

    def test_count_of_datagrams_and_bytes(self):
        run = run_of(datagrams=[(5, ACK_ONLY), (6, ACK_ONLY), (50, ACK_ONLY)])  # three of 14 bytes
        at_most = lambda n, unit, to=10, preds=(): step(  # noqa: E731
            "expect_count", 0, to, mode="most", n=n, unit=unit, preds=list(preds)
        )
        at_least = lambda n, unit, to=10, preds=(): step(  # noqa: E731
            "expect_count", 0, to, mode="least", n=n, unit=unit, preds=list(preds)
        )
        self.assertEqual(xv.evaluate([at_most(2, "datagrams")], run), [])
        self.assertEqual(len(xv.evaluate([at_most(1, "datagrams")], run)), 1)
        self.assertEqual(xv.evaluate([at_most(28, "bytes")], run), [])
        self.assertEqual(len(xv.evaluate([at_most(27, "bytes")], run)), 1)
        self.assertEqual(xv.evaluate([at_least(3, "datagrams", to=50)], run), [])
        self.assertEqual(len(xv.evaluate([at_least(4, "datagrams", to=50)], run)), 1)
        self.assertEqual(xv.evaluate([at_least(42, "bytes", to=50)], run), [])
        self.assertEqual(len(xv.evaluate([at_least(43, "bytes", to=50)], run)), 1)
        self.assertEqual(xv.evaluate([at_least(0, "datagrams", preds=[("close", 0)])], run), [])
        self.assertEqual(len(xv.evaluate([at_least(1, "datagrams", preds=[("close", 0)])], run)), 1)
        self.assertEqual(xv.evaluate([at_most(0, "bytes", preds=[("close", 0)])], run), [])

    def test_repeat_expands_with_a_rising_sequence(self):
        first = bytes.fromhex("40A7C2015E" + "FEFF")
        recv = step("recv", 100, bytes=first, outcome="any", repeat=(3, 10))
        out = xv.expand([step("close", 0), recv])
        self.assertEqual([s["op"] for s in out], ["close", "recv", "recv", "recv"])
        self.assertEqual([s["at"] for s in out[1:]], [100, 110, 120])
        self.assertEqual([s["to"] for s in out[1:]], [100, 110, 120])
        self.assertEqual([int.from_bytes(s["bytes"][5:7], "little") for s in out[1:]], [65534, 65535, 0])
        self.assertTrue(all(s["repeat"] is None for s in out[1:]))
        send = step("send_stream", 5, stream=0, type=9, body=b"\x01", repeat=(2, 7))
        self.assertEqual([s["at"] for s in xv.expand([send])], [5, 12])

    def test_no_datagram(self):
        run = run_of(datagrams=[(5, ACK_ONLY)])
        self.assertEqual(len(xv.evaluate([step("expect_no_datagram", 0, 10, preds=[])], run)), 1)
        self.assertEqual(xv.evaluate([step("expect_no_datagram", 6, 10, preds=[])], run), [])
        self.assertEqual(xv.evaluate([step("expect_no_datagram", 0, 10, preds=[("close", 0)])], run), [])
        self.assertEqual(len(xv.evaluate([step("expect_no_datagram", 0, 10, preds=[("no_message",)])], run)), 1)

    def test_delivered_is_joined_per_datagram_and_exact(self):
        run = run_of(recvs=[(0, [], {0: b"ab"}), (5, [], {0: b"cd", 1: b"z"}), (9, [], {0: b"ef"})])
        self.assertEqual(xv.evaluate([step("expect_delivered", 5, stream=0, data=b"abcd")], run), [])
        self.assertEqual(xv.evaluate([step("expect_delivered", 5, stream=1, data=b"z")], run), [])
        self.assertEqual(xv.evaluate([step("expect_delivered", 4, stream=0, data=b"ab")], run), [])
        self.assertEqual(len(xv.evaluate([step("expect_delivered", 5, stream=0, data=b"abc")], run)), 1)
        self.assertEqual(len(xv.evaluate([step("expect_delivered", 5, stream=0, data=b"abcdef")], run)), 1)

    def test_message_is_handed_up_by_a_time(self):
        run = run_of(recvs=[(5, [(9, "S0", b"\x01")], {})])
        good = step("expect_message", 5, type=9, place="S0", body=b"\x01")
        self.assertEqual(xv.evaluate([good], run), [])
        self.assertEqual(len(xv.evaluate([{**good, "at": 4, "to": 4}], run)), 1)
        self.assertEqual(len(xv.evaluate([{**good, "place": "D"}], run)), 1)
        self.assertEqual(len(xv.evaluate([{**good, "body": b""}], run)), 1)

    def test_ended(self):
        run = run_of(ends=[(0, None), (10, ("peer", 3)), (20, ("peer", 3))])
        peer = step("expect_ended", 10, cause="peer", reason=3)
        self.assertEqual(xv.evaluate([peer], run), [])
        self.assertEqual(len(xv.evaluate([{**peer, "at": 9, "to": 9}], run)), 1)
        self.assertEqual(len(xv.evaluate([{**peer, "reason": 4}], run)), 1)
        self.assertEqual(len(xv.evaluate([{**peer, "cause": "closed"}], run)), 1)
        self.assertEqual(xv.evaluate([step("expect_ended", 9, cause="open", reason=None)], run), [])
        self.assertEqual(len(xv.evaluate([step("expect_ended", 10, cause="open", reason=None)], run)), 1)

    def test_timeout_has_no_reason(self):
        run = run_of(ends=[(0, ("timeout", None))])
        self.assertEqual(xv.evaluate([step("expect_ended", 0, cause="timeout", reason=None)], run), [])

    def test_faults_name_the_line(self):
        run = run_of()
        found = xv.evaluate([step("expect_datagram", 0, 1, line=42, preds=[("ack", "=", 0)])], run)
        self.assertTrue(found[0].startswith("line 42:"))

    def test_action_steps_are_not_evaluated(self):
        self.assertEqual(xv.evaluate([step("recv", 0), step("send_stream", 0)], run_of()), [])


if __name__ == "__main__":
    unittest.main()
