# SPDX-License-Identifier: GPL-2.0-or-later
# ruff: noqa: B905, RUF012, SIM105
# The rules above are excused for this file: independent codec kept as written.
"""Tests of kpnp_x09 against KP-RFC 0003 Draft -11, Appendix A.2.

Run:  python -I test_x09.py
"""

import os
import random
import struct
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import kpnp_x09 as k
from kpnp_x09 import Discard, Ignore, ProtocolError, Skip, Wait


def H(text):
    return bytes.fromhex(text)


# ---- the vectors of A.2 ------------------------------------------------

CONNECT_TEXT = b'connect 32 27901 1804289383 "\\name\\Joe Bloggs" kpnp=1'
CONNECT = b"\xff\xff\xff\xff" + CONNECT_TEXT + b"\n"

HELLO_C = H(
    "01 01 01  02 02 B0 09  03 03 A8 C3 01 "
    "0A 16 00 14 4B 50 5F 44 52 41 46 54 5F 48 41 53 48 46 45 54 43 "
    "48 5F 31  0D 07 63 6B 20 31 2E 32 33"
)
HELLO_S = H(
    "01 01 01  0A 2F 00 14 4B 50 5F 44 52 41 46 54 5F 48 41 53 48 "
    "46 45 54 43 48 5F 31 01 17 68 74 74 70 73 3A 2F 2F 63 64 6E 2E "
    "65 78 61 6D 70 6C 65 2F 6B 70 2F"
)
ACK_DGRAM = H("41 A7 C2 01 5E 07 00 04 00 0D 00 00 00 03")
PARAM = H("03 03 D0 86 03  0C 03 D0 86 03")
CLOSE_MSG = H("07 0B 06 6D 61 70 20 63 68 61 6E 67 65")
LEVEL = H("01 02 A0 8D 06 01 04 6D 61 69 6E 03 73 72 31 07 53 6B 69 64 726F 77 08 6B 70 2E 70 6D 6F 76 65 00")
CLASS1 = H(
    "01 01 09 6B 70 2E 65 6E 74 69 74 79 00 08 "
    "08 6F 72 69 67 69 6E 2E 78 00 02 08 00 "
    "08 6F 72 69 67 69 6E 2E 79 00 02 08 00 "
    "08 6F 72 69 67 69 6E 2E 7A 00 02 08 00 "
    "08 61 6E 67 6C 65 73 2E 79 00 03 10 00 "
    "0A 6D 6F 64 65 6C 69 6E 64 65 78 00 04 01 00 "
    "05 66 72 61 6D 65 00 00 00 00 "
    "05 73 63 61 6C 65 01 00 00 00 "
    "05 70 61 72 74 73 02 00 40 00"
)
CLASS2 = H(
    "02 02 09 6B 70 2E 70 6C 61 79 65 72 00 05 "
    "0B 70 6D 2E 6F 72 69 67 69 6E 2E 78 00 02 08 01 "
    "0B 70 6D 2E 6F 72 69 67 69 6E 2E 79 00 02 08 01 "
    "0B 70 6D 2E 6F 72 69 67 69 6E 2E 7A 00 02 08 01 "
    "0C 76 69 65 77 61 6E 67 6C 65 73 2E 79 00 03 10 00 "
    "03 66 6F 76 00 00 00 00"
)
CLASS5 = H(
    "05 05 0B 4D 59 4D 4F 44 5F 68 65 6C 6C 6F 02 02 "
    "0D 4D 59 4D 4F 44 5F 76 65 72 73 69 6F 6E 00 00 00 00 "
    "0A 4D 59 4D 4F 44 5F 64 61 74 61 02 00 10 00"
)
TABLEDEF = H("01 09 6B 70 2E 6D 6F 64 65 6C 73 08 3F")
TABLESET = H("01 01 6D 6F 64 65 6C 73 2F 61 6B 2E 6D 64 33")
BASELINE = H("05 01 5C C0 0C 50 C0 01 01")
SNAP1 = H(
    "01 01 00 64 01  00  7E 04 C0 0C 50 C0 01 80 80 02 5A  02 03 00 "
    "05 86 01 03 08 1F "
    "04 CE 02 02 80 19 A0 01 02 00 00 C0 3F"
)
SNAP2 = H("01 02 01 69 01  01  04 10  0005 0107 C6 01 02 30 03 01")
SNAP3_0 = H("01 03 01 6E 00  02  00  00  09 20 80 01")
SNAP3_1 = H("01 03 01 6E 03  14 46 02 10 01")
INPUT = H("01 03 0C 03  2C 32 01 C8 01  10 80 01  18 00 80 01")
INPUT_ACK = H("01 03 0C 00")
COMMAND = H("0C 73 61 79 20 68 69")
EVENT = H("01 6E  03 1C 01 05 02  03 3E 0C 02 01 01 CB 01")
CEVENT = H("01 00  05 0C 03 02 6F 6B")
LEGACY = H("01  0C 02 68 69 0A 00")
GAMEDATA = H("01  01 08  01 14  06 80 A6 1D 0F C0 01  07 05")
MANIFEST = H(
    "01 0C 6D 61 70 73 2F 73 72 31 2E 62 73 70 87 AD 4B "
    "00 01 02 03 04 05 06 07 08 09 0A 0B 0C 0D 0E 0F "
    "10 11 12 13 14 15 16 17 18 19 1A 1B 1C 1D 1E 1F 03"
)
FILEREQ = H("01 00 00")
DEMO = (
    H("4B 50 4E 50 0D 0A 1A 0A")
    + H("01 00 2D")
    + HELLO_C
    + H("02 00 34")
    + HELLO_S
    + H("03 00 23 0B 21")
    + LEVEL
    + H("05 C0 84 3D 00")
)


def fld(name, form, enc, param=0, flags=0):
    return {"name": name, "form": form, "enc": enc, "param": param, "flags": flags}


CLASS3_VALUE = {
    "class": 3,
    "kind": 3,
    "name": b"kp.sound",
    "rate": 0,
    "fields": [
        fld(b"index", 0, 4, 2),
        fld(b"entity", 0, 5),
        fld(b"channel", 0, 0),
        fld(b"volume", 0, 1, 255),
        fld(b"attenuation", 0, 1, 64),
    ],
}
CLASS4_VALUE = {
    "class": 4,
    "kind": 4,
    "name": b"kp.usercmd",
    "rate": 0,
    "fields": [fld(b"msec", 0, 0), fld(b"buttons", 0, 0), fld(b"angles.y", 0, 3, 16), fld(b"forwardmove", 0, 1)],
}
TABLE2_VALUE = {"table": 2, "name": b"kp.sounds", "entries": 8, "length": 63}


def make_ctx():
    """The declarations of the vectors, read through the decoder."""
    ctx = {"limits": {}, "level": None, "classes": {}, "tables": {}, "baselines": {}, "base": None}
    k.ctx_apply(ctx, "LEVEL", k.decode_body("LEVEL", LEVEL, ctx, "server"))
    k.ctx_apply(ctx, "TABLEDEF", k.decode_body("TABLEDEF", TABLEDEF, ctx, "server"))
    t2 = k.encode_body("TABLEDEF", TABLE2_VALUE, ctx)
    k.ctx_apply(ctx, "TABLEDEF", k.decode_body("TABLEDEF", t2, ctx, "server"))
    for body in (
        CLASS1,
        CLASS2,
        k.encode_body("CLASSDEF", CLASS3_VALUE, ctx),
        k.encode_body("CLASSDEF", CLASS4_VALUE, ctx),
        CLASS5,
    ):
        k.ctx_apply(ctx, "CLASSDEF", k.decode_body("CLASSDEF", body, ctx, "server"))
    k.ctx_apply(ctx, "BASELINE", k.decode_body("BASELINE", BASELINE, ctx, "server"))
    return ctx


def strip(value):
    """A decoded value without what the decoder derived, to test that
    the encoder works from rows alone."""
    if isinstance(value, dict):
        return {
            key: strip(v)
            for key, v in value.items()
            if key not in ("head", "sent", "ref", "step", "count") or (key == "head" and 0 in v)
        }
    if isinstance(value, list):
        return [strip(v) for v in value]
    return value


class Primitives(unittest.TestCase):
    VARINTS = [
        (0, "00"),
        (1, "01"),
        (127, "7F"),
        (128, "80 01"),
        (300, "AC 02"),
        (16383, "FF 7F"),
        (16384, "80 80 01"),
        (4294967295, "FF FF FF FF 0F"),
        (2**63, "80 80 80 80 80 80 80 80 80 01"),
        (2**64 - 1, "FF FF FF FF FF FF FF FF FF 01"),
    ]
    ZIGZAGS = [
        (0, "00"),
        (-1, "01"),
        (1, "02"),
        (-2, "03"),
        (12, "18"),
        (-12, "17"),
        (2**63 - 1, "FE FF FF FF FF FF FF FF FF 01"),
        (-(2**63), "FF FF FF FF FF FF FF FF FF 01"),
    ]
    BITS = [(set(), "00"), ({0}, "01"), ({6}, "40"), ({7}, "80 01"), ({2, 8}, "84 02"), ({258}, "80 " * 36 + "40")]

    def test_varints(self):
        for value, text in self.VARINTS:
            self.assertEqual(k.enc_varint(value), H(text))
            self.assertEqual(k.dec_varint(H(text), 0), (value, len(H(text))))
            self.assertEqual(k.dec_varint(b"\xaa" + H(text) + b"\x55", 1), (value, 1 + len(H(text))))

    def test_malformed_varints(self):
        for bad in (H("80 00"), b"\x80" * 10 + b"\x01", b"\x80" * 9 + b"\x02", b"\x80" * 10, H("FF 80 00")):
            with self.assertRaises(ProtocolError):
                k.dec_varint(bad, 0)
        with self.assertRaises(k.Truncated):
            k.dec_varint(H("80"), 0)
        with self.assertRaises(k.Truncated):
            k.dec_varint(b"", 0)
        for bad in (-1, 2**64, True, 1.0):
            with self.assertRaises(ValueError):
                k.enc_varint(bad)

    def test_zigzag(self):
        for value, text in self.ZIGZAGS:
            self.assertEqual(k.enc_zigzag(value), H(text))
            self.assertEqual(k.dec_zigzag(H(text), 0), (value, len(H(text))))
        for bad in (2**63, -(2**63) - 1):
            with self.assertRaises(ValueError):
                k.enc_zigzag(bad)

    def test_bits(self):
        for value, text in self.BITS:
            self.assertEqual(k.enc_bits(value), H(text))
            self.assertEqual(k.dec_bits(H(text), 0), (value, len(H(text))))
        self.assertEqual(len(k.enc_bits({258})), 37)
        with self.assertRaises(ProtocolError):
            k.dec_bits(H("80 00"), 0)
        with self.assertRaises(ProtocolError):
            k.dec_bits(b"\x80" * 37 + b"\x01", 0)
        with self.assertRaises(k.Truncated):
            k.dec_bits(b"\x80" * 5, 0)
        with self.assertRaises(ValueError):
            k.enc_bits({259})

    def test_runs_strings_names(self):
        self.assertEqual(k.enc_string(b"abc"), H("03 61 62 63"))
        self.assertEqual(k.dec_string(H("03 61 62 63"), 0), (b"abc", 4))
        self.assertEqual(k.dec_run(H("02 00 01"), 0), (b"\x00\x01", 3))
        self.assertEqual(k.enc_run(b"\x00\x01"), H("02 00 01"))
        with self.assertRaises(ProtocolError):
            k.dec_string(H("02 00 01"), 0)
        with self.assertRaises(ProtocolError):
            k.dec_run(H("05 61"), 0)
        self.assertEqual(k.dec_name(k.enc_name(b"kp.pmove"), 0), (b"kp.pmove", 9))
        for bad in (b"", b"1abc", b"a-b", b"a" * 64, b"_a", b"a b"):
            with self.assertRaises(ProtocolError):
                k.dec_name(k.enc_run(bad), 0)
            with self.assertRaises(ValueError):
                k.enc_name(bad)
        self.assertEqual(k.dec_name(k.enc_run(b"a" * 63), 0)[0], b"a" * 63)

    def test_random_round_trips(self):
        rnd = random.Random(9)
        for _ in range(2000):
            v = rnd.getrandbits(rnd.randint(0, 64))
            self.assertEqual(k.dec_varint(k.enc_varint(v), 0)[0], v)
            z = v - 2**63
            self.assertEqual(k.dec_zigzag(k.enc_zigzag(z), 0)[0], z)
            bits = {rnd.randint(0, 258) for _ in range(rnd.randint(0, 12))}
            self.assertEqual(k.dec_bits(k.enc_bits(bits), 0)[0], bits)


class ConnectText(unittest.TestCase):
    def test_request_vector(self):
        self.assertEqual(len(CONNECT), 58)
        self.assertEqual(CONNECT[-9:], H("22 20 6B 70 6E 70 3D 31 0A"))
        self.assertEqual(
            k.split_arguments(CONNECT_TEXT),
            [b"connect", b"32", b"27901", b"1804289383", b"\\name\\Joe Bloggs", b"kpnp=1"],
        )
        self.assertEqual(k.find_connect_word(CONNECT), b"kpnp=1")
        self.assertEqual(k.parse_connect_word(b"kpnp=1"), [1])
        plain = CONNECT[:-9] + b'"\n'
        self.assertIsNone(k.find_connect_word(plain))
        self.assertEqual(k.append_connect_word(plain, [1]), CONNECT)
        self.assertEqual(k.append_connect_word(plain[:-1], [1]), CONNECT[:-1])

    def test_endings_without_word(self):
        stem = CONNECT[:-9]
        self.assertIsNone(k.find_connect_word(stem + H("22 2F 2F 6B 70 6E 70 3D 31 0A")))
        self.assertIsNone(k.find_connect_word(stem + H("22 00 6B 70 6E 70 3D 31 0A")))
        self.assertIsNone(k.find_connect_word(stem + H("22 FF 6B 70 6E 70 3D 31 0A")))
        self.assertIsNone(k.find_connect_word(stem + H("22 0A 6B 70 6E 70 3D 31 0A")))
        # the byte after the closing quote begins the next argument
        self.assertEqual(k.find_connect_word(stem + b'"kpnp=2,1\n'), b"kpnp=2,1")

    def test_word_place_and_grammar(self):
        p = b"\xff\xff\xff\xffconnect 32 1 2 "
        self.assertIsNone(k.find_connect_word(p + b"kpnp=1"))  # the fourth
        self.assertEqual(k.find_connect_word(p + b'"" kpnp=1'), b"kpnp=1")
        self.assertEqual(k.find_connect_word(p + b'"" kpx=1 kpnp=3,1 kpnp=1'), b"kpnp=3,1")
        self.assertEqual(k.find_connect_word(p + b'"" "kpnp=1"'), b"kpnp=1")
        # "KPNP=1" does not begin with "kpnp=": it is not the word at all
        self.assertEqual(k.find_connect_word(p + b'"" KPNP=1 kpnp=1'), b"kpnp=1")
        for bad in (
            b"kpnp=",
            b"kpnp=0",
            b"kpnp=01",
            b"kpnp=1000",
            b"kpnp=1,",
            b"KPNP=1",
            b"kpnp=1,2,3,4,5,6,7,8,9",
            b"kpnp=1 ",
            b"kpnp=1;2",
        ):
            if b" " not in bad and bad.startswith(b"kpnp="):
                # a malformed first word hides a later good one
                self.assertIsNone(k.find_connect_word(p + b'"" ' + bad + b" kpnp=1"), bad)
            with self.assertRaises(Ignore):
                k.parse_connect_word(bad)
        self.assertEqual(k.parse_connect_word(b"kpnp=2,1"), [2, 1])
        self.assertEqual(k.parse_connect_word(b"kpnp=1,2,3,4,5,6,7,999"), [1, 2, 3, 4, 5, 6, 7, 999])

    def test_split_rules(self):
        s = k.split_arguments
        self.assertEqual(s(b"  a\tb\x01c  "), [b"a", b"b", b"c"])
        self.assertEqual(s(b'a "" b'), [b"a", b"", b"b"])
        self.assertEqual(s(b'a "b c'), [b"a", b"b c"])
        self.assertEqual(s(b'a"b" c'), [b'a"b"', b"c"])
        self.assertEqual(s(b'"a"b'), [b"a", b"b"])
        self.assertEqual(s(b"a //b c"), [b"a"])
        self.assertEqual(s(b"a/ /b a//b"), [b"a/", b"/b", b"a//b"])
        self.assertEqual(s(b"a \x80\xff\x00 b"), [b"a", b"\x80\xff\x00", b"b"])
        self.assertEqual(s(b""), [])
        self.assertEqual(s(b'"//" x'), [b"//", b"x"])

    def test_544(self):
        base = b'\xff\xff\xff\xffconnect 32 1 2 "'
        word = b" kpnp=1"
        for total, sent in ((544, True), (545, False)):
            fill = total - len(base) - len(b'"\n') - len(word)
            req = base + b"a" * fill + b'"\n'
            out = k.append_connect_word(req, [1])
            if sent:
                self.assertEqual(len(out), 544)
                self.assertEqual(k.find_connect_word(out), b"kpnp=1")
            else:
                self.assertIsNone(out)
        for bad in ([], [1, 1], [0], [1000], list(range(1, 10))):
            with self.assertRaises(ValueError):
                k.append_connect_word(b"x", bad)

    def test_choose_and_accept(self):
        self.assertEqual(k.choose_version([2, 1], [1]), 1)
        self.assertEqual(k.choose_version([2, 1], [1, 2]), 2)
        self.assertIsNone(k.choose_version([3], [1, 2]))
        line = k.format_accept(1, 0x5E01C2A7)
        self.assertEqual(line, b"client_connect kpnp=1 cid=5e01c2a7")
        self.assertEqual(k.format_accept(1, 0x1F), b"client_connect kpnp=1 cid=0000001f")
        with self.assertRaises(ValueError):
            k.format_accept(1, 0)
        c = k.classify_answer
        self.assertEqual(c(line, [1]), ("kpnp", 1, 0x5E01C2A7))
        self.assertEqual(c(line + b"\n", [2, 1]), ("kpnp", 1, 0x5E01C2A7))
        self.assertEqual(c(b"\xff\xff\xff\xff" + line, b"kpnp=1"), ("kpnp", 1, 0x5E01C2A7))
        self.assertEqual(c(b"client_connect", [1])[0], "protocol32")
        self.assertEqual(c(b"client_connect\n", [1])[0], "protocol32")
        self.assertEqual(c(b"client_connect dlserver=x", [1])[0], "protocol32")
        self.assertEqual(c(line, [2])[0], "abandon")  # not listed
        self.assertEqual(c(b"client_connect kpnp=1 cid=00000000", [1])[0], "abandon")
        self.assertEqual(c(b"client_connect kpnp=1 cid=5E01C2A7", [1])[0], "abandon")
        self.assertEqual(c(b"client_connect kpnp=1", [1])[0], "abandon")
        self.assertEqual(c(b"client_connect cid=5e01c2a7", [1])[0], "abandon")
        self.assertEqual(c(line + b" x", [1])[0], "abandon")
        self.assertEqual(c(b"client_connect  kpnp=1 cid=5e01c2a7", [1])[0], "abandon")
        self.assertEqual(c(b"print\nhello", [1])[0], "other")

    def test_refusal(self):
        text = b"This server needs a newer Kingpin client"
        out = k.build_refusal(text, [1], 30)
        self.assertEqual(out, b"\xff\xff\xff\xffprint\nThis serve (kpnp=1)\n")
        self.assertEqual(len(out), 30)
        self.assertIsNone(k.build_refusal(text, [1], 19))
        self.assertEqual(k.build_refusal(text, [1], 20), b"\xff\xff\xff\xffprint\n (kpnp=1)\n")
        full = k.build_refusal(text, [1], 544)
        self.assertEqual(full, b"\xff\xff\xff\xffprint\n" + text + b" (kpnp=1)\n")
        self.assertEqual(k.build_refusal(text, [1], len(full)), full)  # equal length is sent
        self.assertEqual(len(k.build_refusal(text, [1], len(full) - 1)), len(full) - 1)
        # a UTF-8 sequence is not cut
        euro = "a€b".encode()
        self.assertEqual(k.build_refusal(euro, [1], 20 + 3), b"\xff\xff\xff\xffprint\na (kpnp=1)\n")
        self.assertEqual(k.read_refusal(out), [1])
        self.assertEqual(k.read_refusal(b"This serve (kpnp=1)\n"), [1])
        self.assertEqual(k.read_refusal(b" (kpnp=2,1)\n"), [2, 1])
        self.assertEqual(k.read_refusal(b"x (kpnp=1)"), [1])  # 4.3: the final line feed can be missing
        for bad in (
            b"x(kpnp=1)\n",
            b"x (kpnp=0)\n",
            b"x (kpnp=1) \n",
            b"server full\n",
            b"\xff\xff\xff\xffclient_connect (kpnp=1)\n",
        ):
            self.assertIsNone(k.read_refusal(bad), bad)
        with self.assertRaises(ValueError):
            k.build_refusal(b"a\xffb", [1], 100)


class Datagrams(unittest.TestCase):
    def test_first_datagram(self):
        msg = k.frame("HELLO", HELLO_C)
        self.assertEqual(msg, H("09 2D") + HELLO_C)
        self.assertEqual(len(HELLO_C), 45)
        stream = k.encode_body("STREAM", {"stream": 0, "offset": 0, "data": msg})
        dgram = k.encode_datagram({"connection_identifier": 0x5E01C2A7, "sequence": 0}, [{"type": 1, "body": stream}])
        self.assertEqual(dgram, H("40 A7 C2 01 5E 00 00  01 31 00 00  09 2D") + HELLO_C)
        d = k.decode_datagram(dgram, 0x5E01C2A7, "client")
        self.assertEqual(d["header"], {"flags": 0x40, "connection_identifier": 0x5E01C2A7, "sequence": 0})
        self.assertEqual([(m["type"], m["name"], m["rule"]) for m in d["messages"]], [(1, "STREAM", "read")])
        s = k.decode_body("STREAM", d["messages"][0]["body"], {}, "client")
        self.assertEqual(s, {"stream": 0, "offset": 0, "data": msg})
        self.assertEqual(k.stream_next(s["data"], 65536), (9, HELLO_C, 47))

    def test_message_cut_discards_the_datagram(self):
        # 6.2: a type or length that is malformed or cut, or a body that passes the end, discards the whole datagram
        head = H("40 A7 C2 01 5E 00 00")
        for tail in ("07", "07 80", "07 80 00", "07 05 01", "07 01 00 07"):
            with self.assertRaises(k.Discard, msg=tail):
                k.decode_datagram(head + H(tail), 0x5E01C2A7, "server")
            with self.assertRaises(k.Discard, msg=tail):
                k.split_messages(H(tail))
        self.assertEqual(k.split_messages(H("07 01 00")), [(7, H("00"))])

    def test_ack_datagram(self):
        ack, bits = k.ack_fields({0, 1, 3, 4})
        self.assertEqual((ack, bits), (4, 0x0D))
        fields = {"connection_identifier": 0x5E01C2A7, "sequence": 7, "ack": 4, "ack_bits": 0x0D, "ack_delay": 3}
        self.assertEqual(k.encode_header(fields), ACK_DGRAM)
        self.assertEqual(k.encode_datagram(fields, []), ACK_DGRAM)
        fields["flags"] = 0x41
        self.assertEqual(k.decode_header(ACK_DGRAM, 0x5E01C2A7, False), fields)
        self.assertEqual(k.decode_datagram(ACK_DGRAM, 0x5E01C2A7, "server")["messages"], [])
        self.assertEqual(sorted(k.acked_sequences(4, 0x0D)), [0, 1, 3, 4])
        self.assertEqual(k.ack_fields({65535, 0, 1}), (1, 0b11))
        self.assertEqual(k.encode_header({"conn": 1, "sequence": 0, "ack": 0, "ack_delay": 999})[-1], 255)

    def test_sequence_compare(self):
        self.assertTrue(k.seq_newer(1, 0))
        self.assertTrue(k.seq_newer(0, 65535))
        self.assertTrue(k.seq_newer(32767, 0))
        self.assertFalse(k.seq_newer(32768, 0))
        self.assertFalse(k.seq_newer(5, 5))
        self.assertFalse(k.seq_newer(4, 5))

    def test_header_discards(self):
        good = H("40 A7 C2 01 5E 00 00")
        k.decode_header(good, 0x5E01C2A7, False)
        k.decode_header(H("5E A7 C2 01 5E 00 00"), 0x5E01C2A7, False)  # bits 1-4 ignored
        k.decode_header(H("60 A7 C2 01 5E 00 00"), 0x5E01C2A7, True)
        cases = [
            b"",
            good[:6],  # shorter than its header
            H("41 A7 C2 01 5E 00 00 04 00 0D 00 00 00"),  # ack fields cut
            H("00 A7 C2 01 5E 00 00"),  # bit 6 clear
            H("C0 A7 C2 01 5E 00 00"),  # bit 7 set
            H("FF FF FF FF FF 00 00"),
            H("60 A7 C2 01 5E 00 00"),  # sealed, no sealing extension
            H("40 A8 C2 01 5E 00 00"),  # another identifier
        ]
        for bad in cases:
            with self.assertRaises(Discard):
                k.decode_header(bad, 0x5E01C2A7, False)
        for flags in (0x00, 0x80, 0x60, 0x42):
            with self.assertRaises(ValueError):
                k.encode_header({"conn": 1, "sequence": 0, "flags": flags})

    def test_framing_discards(self):
        head = H("40 A7 C2 01 5E 00 00")
        for tail in (
            H("00"),
            H("00 05 00"),
            H("80 00 00"),
            H("00 80 00"),
            H("00 80"),
            H("00 00 02"),
            b"\x80" * 11 + b"\x00",
        ):
            with self.assertRaises(Discard):
                k.decode_datagram(head + tail, 0x5E01C2A7, "server")
        # a good message and then a bad one: the whole datagram goes
        with self.assertRaises(Discard):
            k.decode_datagram(head + CLOSE_MSG + H("07 05 00"), 0x5E01C2A7, "server")

    def test_message_rules(self):
        r = k.message_rule
        self.assertEqual(r(1, "D", "client"), "read")
        self.assertEqual(r(0, "D", "server"), "read")
        self.assertEqual(r(3, "D", "server"), "read")
        self.assertEqual(r(3, "D", "client"), "refuse")  # wrong side
        self.assertEqual(r(3, "S0", "server"), "refuse")  # wrong place
        self.assertEqual(r(2, "S0", "server"), "read")
        self.assertEqual(r(2, "S1", "server"), "refuse")
        self.assertEqual(r(35, "S1", "server"), "read")
        self.assertEqual(r(35, "S0", "server"), "refuse")
        self.assertEqual(r(9, "S0", "client"), "read")
        self.assertEqual(r(9, "D", "client"), "refuse")
        self.assertEqual(r(41, "D", "client"), "read")
        self.assertEqual(r(41, "S0", "client"), "read")
        self.assertEqual(r(41, "S0", "server"), "refuse")
        for t in range(48, 63, 2):
            self.assertEqual(r(t, "D", "client"), "skip")
            self.assertEqual(r(t, "S0", "server"), "skip")
        for t in (4, 6, 8, 46, 64, 1000):
            self.assertEqual(r(t, "D", "server"), "skip")
        for t in (43, 45, 63, 65, 1001):
            self.assertEqual(r(t, "D", "server"), "refuse")
        head = H("40 A7 C2 01 5E 00 00")
        d = k.decode_datagram(head + H("30 02 AA BB") + H("00 01 00"), 0x5E01C2A7, "server")
        self.assertEqual([m["rule"] for m in d["messages"]], ["skip", "read"])
        for bad in (H("2B 00"), H("05 00"), H("09 00")):  # unknown odd; INPUT from server; HELLO in D
            with self.assertRaises(ProtocolError):
                k.decode_datagram(head + bad, 0x5E01C2A7, "server")
        with self.assertRaises(Skip):
            k.decode_body(48, b"anything", {}, "server")
        with self.assertRaises(ProtocolError):
            k.decode_body(43, b"", {}, "server")

    def test_stream_next(self):
        msg = k.frame(9, HELLO_C)
        for cut in range(len(msg)):
            with self.assertRaises(Wait):
                k.stream_next(msg[:cut], 65536)
        self.assertEqual(k.stream_next(msg + b"\x0b", 65536), (9, HELLO_C, len(msg)))
        with self.assertRaises(ProtocolError):
            k.stream_next(H("0B 80 00"), 65536)
        with self.assertRaises(ProtocolError):
            k.stream_next(H("0B 81 20"), 4096)  # 4097 bytes, before they arrive
        with self.assertRaises(Wait):
            k.stream_next(H("0B 80 20"), 4096)

    def test_stream_message(self):
        self.assertEqual(
            k.decode_body("STREAM", H("01 05 AA"), {}, "server"), {"stream": 1, "offset": 5, "data": b"\xaa"}
        )
        with self.assertRaises(ProtocolError):
            k.decode_body("STREAM", H("01 05 AA"), {}, "client")  # the client's stream 1
        with self.assertRaises(ProtocolError):
            k.decode_body("STREAM", H("02 05 AA"), {}, "server")
        with self.assertRaises(ProtocolError):
            k.decode_body("STREAM", H("00"), {}, "server")
        w = {"delivered": 10, "window": 4096}
        k.decode_body("STREAM", H("00 0A") + bytes(4096), w, "server")
        with self.assertRaises(ProtocolError):
            k.decode_body("STREAM", H("00 0B") + bytes(4096), w, "server")


class Hello(unittest.TestCase):
    CLIENT = {
        "offered": [1],
        "mtu": 1200,
        "rate": 25000,
        "ext": [{"base": 0, "name": b"KP_DRAFT_HASHFETCH_1", "data": b""}],
        "software": b"ck 1.23",
    }

    def test_client_hello(self):
        self.assertEqual(k.decode_body("HELLO", HELLO_C, {}, "client"), self.CLIENT)
        self.assertEqual(k.encode_body("HELLO", self.CLIENT), HELLO_C)
        k.decode_body("HELLO", HELLO_C, {"offered": [1]}, "client")
        with self.assertRaises(ProtocolError):
            k.decode_body("HELLO", HELLO_C, {"offered": [2, 1]}, "client")

    def test_server_hello(self):
        self.assertEqual(len(HELLO_S), 52)
        v = k.decode_body("HELLO", HELLO_S, {"version": 1}, "server")
        data = k.encode_hashfetch([b"https://cdn.example/kp/"])
        self.assertEqual(v, {"offered": [1], "ext": [{"base": 0, "name": b"KP_DRAFT_HASHFETCH_1", "data": data}]})
        self.assertEqual(k.encode_body("HELLO", v), HELLO_S)
        self.assertEqual(k.decode_hashfetch(v["ext"][0]["data"]), [b"https://cdn.example/kp/"])
        k.decode_body("HELLO", HELLO_S, {"client_ext": {b"KP_DRAFT_HASHFETCH_1"}}, "server")
        with self.assertRaises(ProtocolError):
            k.decode_body("HELLO", HELLO_S, {"client_ext": {b"KP_SEAL_V1"}}, "server")
        with self.assertRaises(ProtocolError):
            k.decode_body("HELLO", HELLO_S, {"version": 2}, "server")

    def hello(self, *params, sender="client"):
        body = b"".join(k.enc_varint(p) + k.enc_run(v) for p, v in params)
        return k.decode_body("HELLO", body, {}, sender)

    def test_rules(self):
        off = (1, H("01"))
        v = k.enc_varint
        self.assertEqual(self.hello(off, (3, v(100)))["rate"], 2500)
        self.assertEqual(
            self.hello(off, (27, b"x"), (58, b""), (11, b"zz"))["unknown"], [(27, b"x"), (58, b""), (11, b"zz")]
        )
        # for the other side only: ignored, value and all
        self.assertEqual(self.hello(off, (6, b"\xff"), (16, v(0)), sender="server"), {"offered": [1]})
        self.assertEqual(self.hello((1, H("02 01")))["offered"], [2, 1])
        good = [
            (2, 576),
            (2, 1392),
            (4, 4096),
            (5, 4096),
            (6, 1),
            (6, 4294967295),
            (12, 0),
            (12, 1000000),
            (15, 16),
            (15, 1024),
            (16, 1),
            (16, 255),
            (18, 0),
            (18, 100),
            (4, 4294967295),  # 4.5 (B.42)
        ]
        for pid, value in good:
            self.hello(off, (pid, v(value)))
        bad = [
            [],  # offered absent
            [(1, b"")],
            [off, off],  # twice
            [off, (27, b""), (27, b"")],  # twice, even unknown
            [off, (2, v(575))],
            [off, (2, v(1393))],
            [off, (4, v(4095))],
            [off, (5, v(4095))],
            [off, (6, v(0))],
            [off, (7, v(4294967296))],
            [off, (12, v(1000001))],
            [off, (15, v(15))],
            [off, (15, v(1025))],
            [off, (16, v(0))],
            [off, (16, v(256))],
            [off, (18, v(101))],
            [off, (2, v(1200) + b"\x00")],  # other bytes in the value
            [off, (2, b"")],
            [off, (2, H("B0 89 00"))],  # not the shortest varint
            [off, (13, b"x" * 65)],
            [off, (10, H("00 02 4B"))],  # ext name cut short
            [off, (10, H("00 0A") + b"KP_SEAL_V1"), (10, H("00 0A") + b"KP_SEAL_V1")],
        ]
        for params in bad:
            with self.assertRaises(ProtocolError, msg=params):
                self.hello(*params)
        self.hello(off, (13, b"x" * 64))
        with self.assertRaises(ProtocolError):
            self.hello((1, H("02 01")), sender="server")
        with self.assertRaises(ProtocolError):
            k.decode_body("HELLO", H("01 01 01 02"), {}, "client")  # half a parameter
        with self.assertRaises(ProtocolError):
            k.decode_body("HELLO", H("01 01 01 02 05 01"), {}, "client")
        with self.assertRaises(ProtocolError):
            k.decode_body("HELLO", H("01 01 01") + H("1B 80 20") + bytes(4096), {}, "client")

    def test_ext(self):
        off = (1, H("01"))

        def ext(base, name, data=b""):
            return (10, k.enc_varint(base) + k.enc_run(name) + data)

        # from a client: a bad name is ignored, and so is the base
        out = self.hello(off, ext(5, b"not a name"), ext(96, b"KP_SEAL_V1"))
        self.assertEqual(out["ext"], [{"base": 0, "name": b"KP_SEAL_V1", "data": b""}])
        ok = self.hello(
            off,
            ext(64, b"KP_SEAL_V1"),
            ext(96, b"MYMOD_DRAFT_RAGDOLL_2"),
            ext(0, b"AB_X_V1"),
            ext(0, b"AB_Y_V1"),
            sender="server",
        )
        self.assertEqual([e["base"] for e in ok["ext"]], [64, 96, 0, 0])
        for a, b in (
            ((32, b"KP_SEAL_V1"), None),
            ((65, b"KP_SEAL_V1"), None),
            ((64, b"KP_SEAL_V1"), (64, b"AB_X_V1")),
            ((64, b"KP_SEAL_V1"), (96, b"KP_SEAL_V1")),
            ((0, b"kp_seal_v1"), None),
        ):
            params = [off, ext(*a)] + ([ext(*b)] if b else [])
            with self.assertRaises(ProtocolError, msg=(a, b)):
                self.hello(*params, sender="server")
        for name in (
            b"KP_SEAL_V1",
            b"MYMOD_DRAFT_RAGDOLL_2",
            b"KP_DRAFT_HASHFETCH_1",
            b"AB_A_V10",
            b"A2345678_A_B_C9_V1",
        ):
            self.assertTrue(k.is_ext_name(name), name)
        for name in (
            b"K_SEAL_V1",
            b"KP_SEAL_V0",
            b"KP_SEAL_V01",
            b"KP__SEAL_V1",
            b"KP_SEAL",
            b"A23456789_A_V1",
            b"KP_1SEAL_V1",
            b"kp_SEAL_V1",
            b"KP_SEAL_V1 ",
            b"KP_" + b"A" * 58 + b"_V1",
        ):
            self.assertFalse(k.is_ext_name(name), name)

    def test_hashfetch(self):
        d = k.encode_hashfetch([b"https://a/", b"ftp://b/", b"http://c/x/", b"http://u@d/"])
        self.assertEqual(k.decode_hashfetch(d), [b"https://a/", b"http://c/x/"])
        for u in (b"https://a", b"https://a/?q", b"https://a/#f", b"https://", b"HTTPS://a/"):
            self.assertFalse(k.url_ok(u), u)
        with self.assertRaises(ProtocolError):
            k.decode_hashfetch(H("00"))
        with self.assertRaises(ProtocolError):
            k.decode_hashfetch(H("05"))
        with self.assertRaises(ProtocolError):
            k.decode_hashfetch(H("01 80 02") + b"h" * 256)

    def test_param(self):
        v = {"rate": 50000, "snap_usec": 50000}
        self.assertEqual(k.decode_body("PARAM", PARAM, {}, "client"), v)
        self.assertEqual(k.encode_body("PARAM", v), PARAM)
        d = k.decode_body
        self.assertEqual(d("PARAM", H("03 01 05  02 01 00  1B 00"), {}, "client"), {"rate": 2500})
        with self.assertRaises(ProtocolError):
            d("PARAM", PARAM + H("03 01 05"), {}, "client")
        with self.assertRaises(ProtocolError):
            d("PARAM", H("02 01 00 02 01 00"), {}, "client")
        with self.assertRaises(ProtocolError):
            d("PARAM", H("03 02 05"), {}, "client")
        with self.assertRaises(ProtocolError):
            d("PARAM", H("03 02 05 00"), {}, "client")
        tick = {"tick_usec": 100000}
        for sent, read in ((0, 100000), (1, 100000), (100000, 100000), (100001, 200000), (250000, 300000)):
            body = H("0C") + k.enc_run(k.enc_varint(sent))
            self.assertEqual(d("PARAM", body, tick, "server"), {"snap_usec": read})
        with self.assertRaises(ValueError):
            k.encode_body("PARAM", {"mtu": 1200})

    def test_offered_versions(self):
        # 4.5 with the connect word of 4.1: 1 to 8 versions, each 1 to 999, whatever the context holds
        for bad in ("01 01 00", "01 02 E8 07", "01 09 01 02 03 04 05 06 07 08 09"):
            with self.assertRaises(ProtocolError):
                k.decode_body("HELLO", H(bad), {}, "client")
        self.assertEqual(k.decode_body("HELLO", H("01 02 E7 07"), {}, "client")["offered"], [999])
        self.assertEqual(len(k.decode_body("HELLO", H("01 08 01 02 03 04 05 06 07 08"), {}, "client")["offered"]), 8)


class Bodies(unittest.TestCase):
    def setUp(self):
        self.ctx = make_ctx()

    def both(self, name, body, value, ctx=None, sender=None):
        ctx = self.ctx if ctx is None else ctx
        side = sender or (
            "client" if name in ("INPUT", "ENTER", "COMMAND", "USERINFO", "FILEREQ", "CEVENT") else "server"
        )
        got = k.decode_body(name, body, ctx, side)
        if value is not None:
            self.assertEqual(got, value)
        self.assertEqual(k.encode_body(name, got, ctx), body)
        return got

    def bad(self, name, body, ctx=None, sender="server", exc=ProtocolError):
        with self.assertRaises(exc):
            k.decode_body(name, body, self.ctx if ctx is None else ctx, sender)

    def test_close(self):
        self.assertEqual(k.frame("CLOSE", k.encode_body("CLOSE", {"reason": 6, "text": b"map change"})), CLOSE_MSG)
        t, body, used = k.stream_next(CLOSE_MSG, None)
        self.assertEqual((t, used), (7, 13))
        self.assertEqual(k.decode_body("CLOSE", body, {}, "server"), {"reason": 6, "text": b"map change"})
        long = k.decode_body("CLOSE", H("00") + b"x" * 300, {}, "client")
        self.assertEqual(len(long["text"]), 255)
        self.assertEqual(k.decode_body("CLOSE", H("63"), {}, "client")["reads_as"], 1)
        for bad in (b"", H("80 00 78")):  # 5.6: no well-formed reason: read as reason 1, no text, no error
            self.assertEqual(k.decode_body("CLOSE", bad, {}, "client"), {"reason": 1, "text": b""})
        with self.assertRaises(ValueError):
            k.encode_body("CLOSE", {"reason": 0, "text": b"x" * 256})

    def test_level(self):
        value = {
            "serial": 1,
            "flags": 2,
            "tick_usec": 100000,
            "player": 1,
            "game": b"main",
            "map": b"sr1",
            "title": b"Skidrow",
            "movement": b"kp.pmove",
            "move_id": b"",
        }
        self.assertEqual(len(LEVEL), 33)
        fresh = {"level": 0}
        self.both("LEVEL", LEVEL, value, fresh)
        self.assertEqual(k.decode_body("LEVEL", LEVEL + b"later", fresh, "server"), value)

        def lv(**change):
            v = dict(value)
            v.update(change)
            body = (
                k.enc_varint(v["serial"])
                + k.enc_varint(v["flags"])
                + k.enc_varint(v["tick_usec"])
                + k.enc_varint(v["player"])
                + k.enc_run(v["game"])
                + k.enc_run(v["map"])
                + k.enc_run(v["title"])
                + k.enc_run(v["movement"])
                + k.enc_run(v["move_id"])
            )
            return body

        k.decode_body("LEVEL", lv(serial=2), self.ctx, "server")
        k.decode_body(
            "LEVEL",
            lv(tick_usec=1000, flags=255, move_id=b"\x00" * 64, map=b"m" * 63, title=b"t" * 255, game=b"a-b_C9"),
            fresh,
            "server",
        )
        for change in (
            dict(serial=2),
            dict(serial=0),
            dict(tick_usec=999),
            dict(tick_usec=1000001),
            dict(player=2048),
            dict(game=b""),
            dict(game=b"a.b"),
            dict(game=b"g" * 64),
            dict(map=b"m" * 64),
            dict(title=b"t" * 256),
            dict(move_id=b"i" * 65),
            dict(movement=b"9x"),
            dict(movement=b""),
            dict(title=b"a\x00"),
            dict(map=b"\x00"),
        ):
            self.bad("LEVEL", lv(**change), fresh)
        self.bad("LEVEL", lv(serial=1), self.ctx)  # not one more
        self.bad("LEVEL", lv(serial=2, game=b"other"), self.ctx)  # game directory changed
        self.bad("LEVEL", LEVEL[:-1], fresh)
        self.bad("LEVEL", LEVEL, fresh, sender="client")
        k.decode_body("LEVEL", lv(player=3), {"level": 0, "limits": {"max_entities": 4}}, "server")
        self.bad("LEVEL", lv(player=4), {"level": 0, "limits": {"max_entities": 4}})

    def test_classdefs(self):
        base = {"tables": self.ctx["tables"], "classes": {}}
        c1 = self.both("CLASSDEF", CLASS1, None, base)
        self.assertEqual((c1["class"], c1["kind"], c1["name"], c1["rate"], c1["count"]), (1, 1, b"kp.entity", 0, 8))
        self.assertEqual(
            [(f["name"], f["form"], f["enc"], f["param"], f["flags"]) for f in c1["fields"]],
            [
                (b"origin.x", 0, 2, 8, 0),
                (b"origin.y", 0, 2, 8, 0),
                (b"origin.z", 0, 2, 8, 0),
                (b"angles.y", 0, 3, 16, 0),
                (b"modelindex", 0, 4, 1, 0),
                (b"frame", 0, 0, 0, 0),
                (b"scale", 1, 0, 0, 0),
                (b"parts", 2, 0, 64, 0),
            ],
        )
        c2 = self.both("CLASSDEF", CLASS2, None, base)
        self.assertEqual([f["flags"] for f in c2["fields"]], [1, 1, 1, 0, 0])
        self.assertEqual(c2["fields"][3], fld(b"viewangles.y", 0, 3, 16))
        c5 = self.both("CLASSDEF", CLASS5, None, base)
        self.assertEqual(
            c5,
            {
                "class": 5,
                "kind": 5,
                "name": b"MYMOD_hello",
                "rate": 2,
                "count": 2,
                "fields": [fld(b"MYMOD_version", 0, 0), fld(b"MYMOD_data", 2, 0, 16)],
            },
        )
        # bytes after the last counted item are ignored
        self.assertEqual(k.decode_body("CLASSDEF", CLASS5 + b"\xff\xff", base, "server"), c5)
        self.assertEqual(k.record_max_size(c5), 3 + 37 + 10 + 16 + 1)
        self.assertEqual(k.record_max_size(self.ctx["classes"][3]), 3 + 37 + 10 + 5 * 10)
        self.assertEqual(k.record_max_size(c1), 10 + 37 + 10 + 6 * 10 + 4 + 64 + 1)  # 9.1: an entity record
        odd = dict(c5, fields=[fld(b"MYMOD_x", 2, 7, 5)])
        self.assertIsNone(k.record_max_size(odd))
        big = dict(c5, fields=[fld(b"MYMOD_x", 2, 0, 128)])
        self.assertEqual(k.record_max_size(big), 3 + 37 + 128 + 2)

    def classdef(self, number=9, kind=1, name=b"X_c", rate=0, fields=(), ctx=None, count=None):
        body = (
            k.enc_varint(number)
            + k.enc_varint(kind)
            + k.enc_run(name)
            + k.enc_varint(rate)
            + k.enc_varint(len(fields) if count is None else count)
        )
        for f in fields:
            body += (
                k.enc_run(f["name"])
                + k.enc_varint(f["form"])
                + k.enc_varint(f["enc"])
                + k.enc_varint(f["param"])
                + k.enc_varint(f["flags"])
            )
        return k.decode_body("CLASSDEF", body, self.ctx if ctx is None else ctx, "server")

    def test_classdef_rules(self):
        self.classdef()
        self.classdef(kind=77, fields=[fld(b"origin.x", 2, 0, 1)])  # unknown kind is stored
        self.classdef(fields=[fld(b"X_a", 0, 9, 99, 0xFE), fld(b"X_b", 1, 3), fld(b"X_c", 2, 5, 9)])
        self.classdef(kind=5, rate=1)
        self.classdef(number=65535)
        self.classdef(fields=[fld(b"X_f%d" % i, 0, 0) for i in range(255)])
        cases = [
            dict(number=0),
            dict(number=65536),
            dict(number=1),  # zero, too high, twice
            dict(name=b"kp.entity"),  # name twice
            dict(kind=4),  # a second input class
            dict(kind=5, rate=0),
            dict(name=b"9bad"),
            dict(name=b""),
            dict(count=256),
            dict(fields=[fld(b"X_a", 0, 0), fld(b"X_a", 1, 0)]),
            dict(fields=[fld(b"X_a", 3, 0)]),  # form
            dict(fields=[fld(b"X_a", 0, 3, 7)]),
            dict(fields=[fld(b"X_a", 0, 3, 33)]),
            dict(fields=[fld(b"X_a", 0, 4, 9)]),  # table not declared
            dict(fields=[fld(b"X_a", 0, 4, 0)]),
            dict(fields=[fld(b"bad name", 0, 0)]),
            dict(count=1),  # body ends
            # registered names against their type
            dict(fields=[fld(b"origin.x", 2, 0, 4)]),
            dict(fields=[fld(b"origin.x", 0, 3, 16)]),
            dict(fields=[fld(b"frame", 1, 0)]),
            dict(fields=[fld(b"frame", 0, 0, 8)]),
            dict(fields=[fld(b"angles.x", 0, 5)]),
            dict(fields=[fld(b"modelindex", 0, 0)]),
            dict(fields=[fld(b"modelindex", 0, 4, 2)]),  # the table has another name
            dict(fields=[fld(b"parts", 0, 0)]),
            dict(kind=3, fields=[fld(b"entity", 0, 0)]),
            dict(kind=3, fields=[fld(b"index", 0, 4, 1)]),
            dict(kind=2, fields=[fld(b"stats.31", 1, 0)]),
            dict(kind=2, fields=[fld(b"gunindex", 0, 4, 2)]),
        ]
        for case in cases:
            with self.assertRaises(ProtocolError, msg=case):
                self.classdef(**case)
        # the same names are free in another kind, or in an encoding nobody defines
        self.classdef(kind=5, rate=1, fields=[fld(b"frame", 1, 0), fld(b"entity", 2, 0, 3)])
        self.classdef(kind=4 + 2, fields=[fld(b"frame", 1, 0)])
        self.classdef(fields=[fld(b"frame", 1, 9), fld(b"origin.x", 2, 9, 0)])
        self.classdef(kind=2, fields=[fld(b"stats.32", 1, 0), fld(b"angles.x", 2, 0, 1)])
        self.classdef(
            fields=[
                fld(b"angles.x", 1, 0),
                fld(b"angles.y", 0, 1, 8),
                fld(b"angles.z", 0, 3, 8),
                fld(b"scale", 0, 0, 0),
                fld(b"sound", 0, 4, 2),
                fld(b"lighting", 2, 1, 0),
            ]
        )
        full = dict(self.ctx, limits={"max_classes": 5})
        with self.assertRaises(ProtocolError):
            self.classdef(ctx=full)

    def test_tables(self):
        fresh = {"tables": {}}
        self.both("TABLEDEF", TABLEDEF, {"table": 1, "name": b"kp.models", "entries": 8, "length": 63}, fresh)
        self.both("TABLESET", TABLESET, {"table": 1, "index": 1, "value": b"models/ak.md3"})
        self.both("TABLESET", H("01 07"), {"table": 1, "index": 7, "value": b""})
        self.bad("TABLEDEF", TABLEDEF)  # declared twice
        self.bad("TABLEDEF", H("00 01 61 01 01"), fresh)
        self.bad("TABLEDEF", H("80 80 04 01 61 01 01"), fresh)  # 65536
        self.bad("TABLEDEF", H("03 01 2D 01 01"), fresh)  # not a name
        self.bad("TABLEDEF", H("03 01 61 01"), fresh)
        k.decode_body("TABLEDEF", H("03 01 61 00 00 FF"), fresh, "server")
        self.bad("TABLEDEF", H("03 01 61 01 01"), dict(self.ctx, limits={"max_tables": 2}))
        k.decode_body("TABLEDEF", H("03 01 61 04 01"), dict(self.ctx, limits={"max_table_entries": 20}), "server")
        self.bad("TABLEDEF", H("03 01 61 05 01"), dict(self.ctx, limits={"max_table_entries": 20}))
        self.bad("TABLESET", H("09 01 61"))  # not declared
        self.bad("TABLESET", H("01 08 61"))  # index at entries
        self.bad("TABLESET", H("01 01") + b"a" * 64)  # longer than length
        self.bad("TABLESET", H("01 01 61 00 62"))  # a zero byte
        self.bad("TABLESET", H("01"))
        small = dict(self.ctx, limits={"max_table_bytes": 5})
        k.ctx_apply(small, "TABLESET", {"table": 1, "index": 1, "value": b"abc"})
        k.decode_body("TABLESET", H("01 02 61 62"), small, "server")
        k.decode_body("TABLESET", H("01 01 61 62 63 64 65"), small, "server")  # replaces
        self.bad("TABLESET", H("01 02 61 62 63"), small)

    def test_baseline(self):
        ctx = dict(self.ctx, baselines={})
        row = {
            b"origin.x": 800,
            b"origin.y": 40,
            b"origin.z": 96,
            b"angles.y": 0,
            b"modelindex": 1,
            b"frame": 0,
            b"scale": bytes(4),
            b"parts": b"",
        }
        got = self.both("BASELINE", BASELINE, None, ctx)
        self.assertEqual(
            got,
            {
                "entity": 5,
                "class": 1,
                "head": {2, 3, 4, 6},
                "start": "zero",
                "sent": {b"origin.x": 800, b"origin.y": 40, b"origin.z": 96, b"modelindex": 1},
                "row": row,
            },
        )
        self.assertEqual(
            k.encode_body(
                "BASELINE",
                {
                    "entity": 5,
                    "class": 1,
                    "row": {b"origin.x": 800, b"origin.y": 40, b"origin.z": 96, b"modelindex": 1},
                },
                ctx,
            ),
            BASELINE,
        )
        self.bad("BASELINE", BASELINE)  # a second one for entity 5
        self.bad("BASELINE", H("00 01 00"), ctx)  # entity zero
        self.bad("BASELINE", H("80 10 01 00"), ctx)  # 2048
        self.bad("BASELINE", H("06 02 00"), ctx)  # a player class
        self.bad("BASELINE", H("06 09 00"), ctx)  # not declared
        self.bad("BASELINE", H("06 01 01"), ctx)  # head bit 0
        self.bad("BASELINE", H("06 01 02 02"), ctx)  # head bit 1
        self.bad("BASELINE", H("06 01 80 08 01"), ctx)  # bit 10: beyond the fields
        self.bad("BASELINE", H("06 01 00 00"), ctx)  # bytes after the record
        self.bad("BASELINE", H("06 01 04"), ctx)  # value missing
        self.bad("BASELINE", H("06 01 40 08"), ctx)  # index at entries
        self.bad("BASELINE", H("06 01 80 04 41") + b"p" * 65, ctx)  # parts longer than 64
        k.decode_body("BASELINE", H("06 01 80 04 40") + b"p" * 64, ctx, "server")

    def snap_ctx(self, base=None):
        return dict(self.ctx, base=base)

    def test_snapshots(self):
        ctx = self.snap_ctx()
        s1 = self.both("SNAP", SNAP1, None, ctx)
        prow = {b"pm.origin.x": 800, b"pm.origin.y": 40, b"pm.origin.z": 96, b"viewangles.y": 16384, b"fov": 90}
        self.assertEqual(
            {key: s1[key] for key in ("level", "number", "base", "tick", "pf", "input", "vis")},
            {"level": 1, "number": 1, "base": 0, "tick": 100, "pf": 1, "input": 0, "vis": H("03 00")},
        )
        self.assertEqual(
            s1["player"], {"head": {1, 2, 3, 4, 5, 6}, "ref": 4, "class": 2, "start": "zero", "sent": prow, "row": prow}
        )
        e5, e9 = s1["records"]
        self.assertEqual(
            (e5["step"], e5["entity"], e5["head"], e5["ref"], e5["class"], e5["start"], e5["sent"]),
            (5, 5, {1, 2, 7}, 3, 1, "baseline", {b"origin.x": 4, b"frame": 31}),
        )
        self.assertEqual(
            e5["row"],
            {
                b"origin.x": 804,
                b"origin.y": 40,
                b"origin.z": 96,
                b"angles.y": 0,
                b"modelindex": 1,
                b"frame": 31,
                b"scale": bytes(4),
                b"parts": b"",
            },
        )
        self.assertEqual(
            (e9["step"], e9["entity"], e9["head"], e9["ref"], e9["start"]), (4, 9, {1, 2, 3, 6, 8}, 2, "zero")
        )
        self.assertEqual(
            e9["row"],
            {
                b"origin.x": 1600,
                b"origin.y": 80,
                b"origin.z": 0,
                b"angles.y": 0,
                b"modelindex": 2,
                b"frame": 0,
                b"scale": struct.pack("<f", 1.5),
                b"parts": b"",
            },
        )
        self.assertEqual(k.encode_body("SNAP", strip(s1), ctx), SNAP1)
        st1 = k.snapshot_state([s1])
        self.assertEqual(sorted(st1), [0, 5, 9])

        ctx2 = self.snap_ctx(st1)
        s2 = self.both("SNAP", SNAP2, None, ctx2)
        self.assertEqual((s2["number"], s2["base"], s2["tick"], s2["input"], s2["vis"]), (2, 1, 105, 1, b""))
        self.assertEqual(s2["player"]["row"][b"pm.origin.x"], 808)
        self.assertEqual(s2["player"]["row"][b"fov"], 90)
        self.assertEqual((s2["player"]["start"], s2["player"]["class"]), ("base", 2))
        self.assertEqual(s2["records"][0], {"step": 5, "entity": 5, "head": {0}})
        e12 = s2["records"][1]
        self.assertEqual(
            (e12["entity"], e12["start"], e12["sent"]), (12, "zero", {b"origin.x": 24, b"modelindex": 3, b"frame": 1})
        )
        self.assertEqual(k.encode_body("SNAP", strip(s2), ctx2), SNAP2)
        st2 = k.snapshot_state([s2], st1)
        self.assertEqual(sorted(st2), [0, 9, 12])

        ctx3 = self.snap_ctx(st2)
        p0 = self.both("SNAP", SNAP3_0, None, ctx3)
        p1 = self.both("SNAP", SNAP3_1, None, ctx3)
        self.assertEqual((p0["pf"], p0["input"], p0["player"]["head"], p0["vis"]), (0, 2, set(), b""))
        self.assertEqual(p0["records"][0]["row"][b"angles.y"], 64)
        self.assertEqual(p0["records"][0]["row"][b"origin.x"], 1600)
        self.assertEqual((p1["pf"], p1["records"][0]["entity"]), (3, 20))
        self.assertNotIn("player", p1)
        self.assertEqual(k.encode_body("SNAP", strip(p0), ctx3), SNAP3_0)
        self.assertEqual(k.encode_body("SNAP", strip(p1), ctx3), SNAP3_1)
        for parts in ([p0, p1], [p1, p0]):
            st3 = k.snapshot_state(parts, st2)
            self.assertEqual(sorted(st3), [0, 9, 12, 20])
            self.assertEqual(st3[0][1][b"pm.origin.x"], 808)
        for parts in ([p0], [p1]):
            with self.assertRaises(Wait):
                k.snapshot_state(parts, st2)
        with self.assertRaises(ProtocolError):
            k.snapshot_state([p0, p1, p1], st2)
        # without the base's player record an unchanged player still reads
        nobase = self.snap_ctx({9: st2[9]})
        self.assertIsNone(k.decode_body("SNAP", SNAP3_0, nobase, "server")["player"]["class"])

    def test_snapshot_rules(self):
        ctx = self.snap_ctx()
        st1 = k.snapshot_state([k.decode_body("SNAP", SNAP1, ctx, "server")])
        ctx2 = self.snap_ctx(st1)
        head = H("01 02 01 69")  # level 1, number 2, base 1, tick 105
        part0 = head + H("01 01 00 00")  # pf 1, input 1, player unchanged, vis empty
        k.decode_body("SNAP", part0, ctx2, "server")
        cases = [
            part0 + H("00 00"),  # a step of zero
            part0 + H("05 03 02"),  # bit 0 with another bit
            part0 + H("06 01"),  # a removal of what the base lacks
            part0 + H("06 00"),  # no bit 1 for what the base lacks
            part0 + H("06 02 12"),  # class 9 is not declared
            part0 + H("06 02 04"),  # class 2 is a player class
            part0 + H("06 02 03"),  # no baseline for entity 6
            part0 + H("05 80 08"),  # head bit beyond the fields
            part0 + H("05 04"),  # value missing
            part0 + H("05"),  # head missing
            part0 + H("05 40 08"),  # modelindex at entries
            part0 + H("80 10 02 02"),  # entity 2048
            head + H("01 01 01 00"),  # player head bit 0
            head + H("01 01 02 05 00"),  # player ref to a baseline
            head + H("01 01 02 02 00"),  # player class of the wrong kind
            head + H("01 01 80 01 00 00"),  # player head bit beyond the fields
            head + H("01 01 00"),  # vis missing
            head + H("41 00 00 00"),  # part 32 of at most 32
            H("01 02 00 69 01 01 00 00"),  # no base: player without bit 1
            H("01 02 00 69 03 05 00"),  # no base: record without bit 1
            H("01 02 00 69 03 05 01"),  # no base: a removal
            H("01 02"),
        ]
        for body in cases:
            self.bad("SNAP", body, ctx2)
        k.decode_body("SNAP", head + H("3F"), ctx2, "server")  # part 31, last
        # dropped without error
        self.bad("SNAP", H("02") + SNAP2[1:], ctx2, exc=Ignore)  # another level
        self.bad("SNAP", SNAP2, self.snap_ctx(None), exc=Ignore)  # base not held
        self.bad("SNAP", H("01 02 02 69 01 01 00 00"), ctx2, exc=Ignore)
        self.bad("SNAP", SNAP1, ctx2, sender="client")
        # a record with bit 1 replaces what the base holds
        r = k.decode_body("SNAP", part0 + H("09 02 02"), ctx2, "server")["records"][0]
        self.assertEqual(r["row"][b"origin.x"], 0)
        # 2^16 angle steps wrap; any difference is accepted
        r = k.decode_body("SNAP", part0 + H("09 20 FE FF 07"), ctx2, "server")["records"][0]
        self.assertEqual(r["sent"][b"angles.y"], 65535)
        self.assertEqual(r["row"][b"angles.y"], 65535)
        with self.assertRaises(ValueError):
            k.encode_body(
                "SNAP",
                {
                    "level": 1,
                    "number": 2,
                    "base": 1,
                    "tick": 1,
                    "pf": 3,
                    "records": [{"entity": 9, "start": "base", "row": {}}, {"entity": 9, "start": "base", "row": {}}],
                },
                ctx2,
            )

    def test_record_on_its_own(self):
        cls = {
            "class": 6,
            "kind": 1,
            "name": b"X_other",
            "rate": 0,
            "fields": [fld(b"origin.x", 0, 2, 8)]
            + [fld(b"X_f%d" % i, 0, 0) for i in range(1, 6)]
            + [fld(b"frame", 0, 0)],
        }
        ctx = dict(self.ctx)
        ctx["classes"] = dict(ctx["classes"])
        ctx["classes"][6] = k.decode_body("CLASSDEF", k.encode_body("CLASSDEF", cls), ctx, "server")
        zero = {f["name"]: 0 for f in cls["fields"]}
        ctx["base"] = {5: (6, dict(zero)), 7: (6, {**zero, b"origin.x": 100, b"frame": 30})}
        value = {
            "level": 1,
            "number": 2,
            "base": 1,
            "tick": 1,
            "pf": 3,
            "records": [
                {"entity": 5, "start": "base", "head": set()},
                {"entity": 7, "start": "base", "row": {b"origin.x": 112, b"frame": 31}},
            ],
        }
        body = k.encode_body("SNAP", value, ctx)
        self.assertEqual(body[-5:], H("02 84 02 18 1F"))
        rec = k.decode_body("SNAP", body, ctx, "server")["records"][1]
        self.assertEqual(
            (rec["step"], rec["entity"], rec["head"], rec["sent"]), (2, 7, {2, 8}, {b"origin.x": 12, b"frame": 31})
        )

    def test_nonfinite_real_reads_as_zero(self):
        # 7.3: a form 1 value that is not finite is read as zero in a field of the type real or angle, and kept in
        # an exact field; 7.4: the fields of an input class, and those of a player class with flags bit 0
        nan, zero = H("00 00 C0 7F"), H("00 00 00 00")
        cases = [  # (class kind, field name, flags, kept)
            (1, b"scale", 0, False),
            (1, b"scale", 1, False),  # an entity field is never exact
            (1, b"angles.y", 0, False),
            (1, b"X_free", 0, True),  # no registered name: no type
            (2, b"pm.origin.x", 0, False),
            (2, b"pm.origin.x", 1, True),
            (2, b"viewangles.y", 1, True),
            (3, b"origin.x", 1, False),
            (4, b"angles.y", 0, True),
        ]
        for kind, name, flags, kept in cases:
            f = fld(name, 1, 0, 0, flags)
            self.assertEqual(k._full_row({"fields": [f]}, kind, {name: nan})[name], nan if kept else zero, (kind, name))

        # and through a snapshot: the row holds zero, sent is the wire's bits
        cls = {"class": 7, "kind": 1, "name": b"X_nf", "rate": 0, "fields": [fld(b"scale", 1, 0)]}
        ctx = dict(self.ctx)
        ctx["classes"] = {**ctx["classes"], 7: cls}
        ctx["base"] = {3: (7, {b"scale": H("00 00 C0 3F")})}
        body = H("01 02 01 01 03") + H("03 04 00 00 C0 7F")  # entity 3, field 0: a NaN
        rec = k.decode_body("SNAP", body, ctx, "server")["records"][0]
        self.assertEqual((rec["row"][b"scale"], rec["sent"][b"scale"]), (zero, nan))

    def test_event_field_is_not_state(self):
        cls = {"class": 7, "kind": 1, "name": b"X_ev", "rate": 0, "fields": [fld(b"event", 0, 2), fld(b"frame", 0, 2)]}
        ctx = dict(self.ctx)
        ctx["classes"] = {**ctx["classes"], 7: cls}
        ctx["base"] = {3: (7, {b"event": 5, b"frame": 5})}
        body = H("01 02 01 01 03") + H("03 0C 02 02")  # entity 3: event +1, frame +1
        rec = k.decode_body("SNAP", body, ctx, "server")["records"][0]
        self.assertEqual(rec["row"], {b"event": 1, b"frame": 6})
        rec = k.decode_body("SNAP", H("01 02 01 01 03 03 00"), ctx, "server")["records"][0]
        self.assertEqual(rec["row"], {b"event": 0, b"frame": 5})

    def test_input(self):
        got = self.both("INPUT", INPUT, None)
        self.assertEqual((got["level"], got["snap"], got["newest"], got["count"]), (1, 3, 12, 3))
        rows = [c["row"] for c in got["commands"]]
        self.assertEqual(
            rows,
            [
                {b"msec": 50, b"buttons": 1, b"angles.y": 0, b"forwardmove": 100},
                {b"msec": 50, b"buttons": 1, b"angles.y": 64, b"forwardmove": 100},
                {b"msec": 50, b"buttons": 0, b"angles.y": 128, b"forwardmove": 100},
            ],
        )
        self.assertEqual([c["head"] for c in got["commands"]], [{2, 3, 5}, {4}, {3, 4}])
        self.assertEqual([c["start"] for c in got["commands"]], ["zero", "before", "before"])
        self.assertEqual(
            k.encode_body(
                "INPUT", {"level": 1, "snap": 3, "newest": 12, "commands": [{"row": r} for r in rows]}, self.ctx
            ),
            INPUT,
        )
        self.both("INPUT", INPUT_ACK, {"level": 1, "snap": 3, "newest": 12, "count": 0, "commands": []})
        c = "client"
        self.bad("INPUT", H("01 03 40 21") + H("00") * 33, sender=c)  # count 33
        k.decode_body("INPUT", H("01 03 40 20") + H("00") * 32, self.ctx, c)
        self.bad("INPUT", H("01 03 02 03 00 00 00"), sender=c)  # count above newest
        self.bad("INPUT", INPUT + H("00"), sender=c)  # bytes after
        self.bad("INPUT", INPUT_ACK + H("00"), sender=c)
        self.bad("INPUT", H("01 03 0C 01 01"), sender=c)  # head bit 0
        self.bad("INPUT", H("01 03 0C 01 02"), sender=c)  # head bit 1
        self.bad("INPUT", H("01 03 0C 01 40"), sender=c)  # bit 6: beyond
        self.bad("INPUT", H("01 03 0C 02 00"), sender=c)  # a command missing
        self.bad("INPUT", INPUT, sender="server")
        self.bad("INPUT", H("02") + INPUT[1:], sender=c, exc=Ignore)
        self.bad("INPUT", INPUT, dict(self.ctx, newest_snap=2), sender=c)
        k.decode_body("INPUT", INPUT, dict(self.ctx, newest_snap=3), c)
        noclass = dict(self.ctx, classes={})
        k.decode_body("INPUT", INPUT_ACK, noclass, c)
        self.bad("INPUT", INPUT, noclass, sender=c)

    def test_command_userinfo(self):
        self.both("COMMAND", COMMAND, {"after": 12, "text": b"say hi"})
        self.both("COMMAND", H("00"), {"after": 0, "text": b""})
        k.decode_body("COMMAND", H("00") + b"x" * 1023, {}, "client")
        self.bad("COMMAND", H("00") + b"x" * 1024, sender="client")
        self.bad("COMMAND", b"", sender="client")
        self.bad("COMMAND", COMMAND, sender="server")
        self.both("USERINFO", b"\\name\\Joe", {"userinfo": b"\\name\\Joe"})
        k.decode_body("USERINFO", b"x" * 511, {}, "client")
        self.bad("USERINFO", b"x" * 512, sender="client")

    def test_event(self):
        got = self.both("EVENT", EVENT, None)
        self.assertEqual((got["level"], got["tick"]), (1, 110))
        a, b = got["records"]
        self.assertEqual(
            a,
            {
                "class": 3,
                "head": {2, 3, 4},
                "start": "zero",
                "sent": {b"index": 1, b"entity": 5, b"channel": 2},
                "row": {b"index": 1, b"entity": 5, b"channel": 2, b"volume": 255, b"attenuation": 64},
            },
        )
        self.assertEqual((b["head"], b["cmd"]), ({1, 2, 3, 4, 5}, 12))
        self.assertEqual(b["sent"], {b"index": 2, b"entity": 1, b"channel": 1, b"volume": -102})
        self.assertEqual(b["row"], {b"index": 2, b"entity": 1, b"channel": 1, b"volume": 153, b"attenuation": 64})
        self.assertEqual(k.encode_body("EVENT", strip(got), self.ctx), EVENT)
        self.both("EVENT", H("01 6E"), {"level": 1, "tick": 110, "records": []})
        e = H("01 6E")
        k.decode_body("EVENT", e + H("03 20 01"), self.ctx, "server")  # volume 0
        k.decode_body("EVENT", e + H("03 20 FD 03"), self.ctx, "server")  # volume 1
        k.decode_body("EVENT", e + H("03 10 07"), self.ctx, "server")  # channel 7
        for body in (
            e + H("03 20 FF 03"),  # volume -256/255: below 0
            e + H("03 20 02"),  # volume 256/255: above 1
            e + H("03 10 08"),  # channel 8
            e + H("03 04 08"),  # index at entries
            e + H("03 08 80 10"),  # entity 2048
            e + H("03 01"),  # head bit 0
            e + H("03 80 01 00"),  # head bit 7: beyond the fields
            e + H("01 00"),  # an entity class
            e + H("09 00"),  # not declared
            e + H("03"),
            e + H("03 02"),
            e + H("03 04"),
        ):
            self.bad("EVENT", body)
        self.bad("EVENT", H("02 6E 03 00"), exc=Ignore)
        self.bad("EVENT", EVENT, sender="client")

    def test_event_form1_default(self):
        cls = {
            "class": 8,
            "kind": 3,
            "name": b"X_snd",
            "rate": 0,
            "fields": [fld(b"volume", 1, 0), fld(b"attenuation", 1, 0), fld(b"X_free", 1, 0)],
        }
        ctx = dict(self.ctx)
        ctx["classes"] = {**ctx["classes"], 8: cls}
        f = lambda x: struct.pack("<f", x)  # noqa: E731
        e = H("01 6E 08")
        r = k.decode_body("EVENT", e + H("00"), ctx, "server")["records"][0]
        self.assertEqual(r["row"], {b"volume": f(1.0), b"attenuation": f(1.0), b"X_free": bytes(4)})
        r = k.decode_body("EVENT", e + H("1C") + f(-0.5) + f(2.0) + f(7.0), ctx, "server")["records"][0]
        self.assertEqual(r["row"], {b"volume": f(0.5), b"attenuation": f(3.0), b"X_free": f(7.0)})
        self.assertEqual(r["sent"][b"volume"], f(-0.5))
        # not a finite number reads as zero before the default is added
        r = k.decode_body("EVENT", e + H("04") + f(float("nan")), ctx, "server")["records"][0]
        self.assertEqual(r["row"][b"volume"], f(1.0))
        k.decode_body("EVENT", e + H("04") + f(-1.0), ctx, "server")
        for x in (0.25, -1.5):
            self.bad("EVENT", e + H("04") + f(x), ctx)
        self.assertEqual(
            k.encode_body(
                "EVENT",
                {
                    "level": 1,
                    "tick": 110,
                    "records": [{"class": 8, "row": {b"volume": f(0.5), b"attenuation": f(1.0)}}],
                },
                ctx,
            ),
            e + H("04") + f(-0.5),
        )

    def test_cevent(self):
        got = self.both("CEVENT", CEVENT, None)
        self.assertEqual(
            got,
            {
                "level": 1,
                "after": 0,
                "records": [
                    {
                        "class": 5,
                        "head": {2, 3},
                        "start": "zero",
                        "sent": {b"MYMOD_version": 3, b"MYMOD_data": b"ok"},
                        "row": {b"MYMOD_version": 3, b"MYMOD_data": b"ok"},
                    }
                ],
            },
        )
        self.assertEqual(k.encode_body("CEVENT", strip(got), self.ctx), CEVENT)
        c = "client"
        for body in (
            H("01 00 05 01"),
            H("01 00 05 02 00"),
            H("01 00 05 10 00"),
            H("01 00 03 00"),
            H("01 00 09 00"),
            H("01 00 05"),
            H("01 00 05 08 11") + b"x" * 17,
            H("01 00 05 08 03 6F"),
        ):
            self.bad("CEVENT", body, sender=c)
        k.decode_body("CEVENT", H("01 00 05 08 10") + b"\x00" * 16, self.ctx, c)
        self.bad("CEVENT", H("03 00 05 00"), sender=c, exc=Ignore)
        self.bad("CEVENT", CEVENT, sender="server")

    def test_legacy(self):
        self.both("LEGACY", LEGACY, {"level": 1, "data": H("0C 02 68 69 0A 00")})
        self.both("LEGACY", H("01"), {"level": 1, "data": b""})
        for n in (0, 8, 9, 10, 11, 14, 16, 18, 255):
            self.bad("LEGACY", bytes([1, n, 0]))
        self.bad("LEGACY", H("02 0C 00"), exc=Ignore)
        with self.assertRaises(NotImplementedError):
            k.legacy_messages(H("0C 02 68 69 0A 00"))
        v = k.unit_verdict
        self.assertEqual(v("legacy", H("0C 02 68 69 0A 00")), "send")
        self.assertEqual([v("legacy", bytes([n])) for n in (1, 2, 3, 4, 5, 6, 7, 12, 13, 17)], ["send"] * 10)
        self.assertEqual(v("legacy", H("09")), "close-0")
        self.assertEqual(v("legacy", H("0A")), "close-6")
        self.assertEqual([v("legacy", bytes([n])) for n in (0, 8, 11, 14, 15, 16, 18, 20, 255)], ["never"] * 9)

    def test_gamedata(self):
        items = [
            {"kind": 1, "value": 4},
            {"kind": 1, "value": 10},
            {"kind": 6, "value": [240000, -8, 96]},
            {"kind": 7, "value": 5},
        ]
        self.both("GAMEDATA", GAMEDATA, {"level": 1, "items": items})
        self.assertEqual(k.decode_gamedata_items(GAMEDATA[1:]), items)
        self.assertEqual(k.encode_gamedata_items(items), GAMEDATA[1:])
        more = [
            {"kind": 1, "value": -1},
            {"kind": 2, "value": -32768},
            {"kind": 3, "value": 2**31 - 1},
            {"kind": 4, "value": struct.pack("<f", 1.5)},
            {"kind": 5, "value": b"hello"},
            {"kind": 5, "value": b""},
            {"kind": 6, "value": [0, 2**40, -(2**40)]},
            {"kind": 8, "value": 255},
        ]
        enc = k.encode_gamedata_items(more)
        self.assertEqual(enc[:2], H("01 01"))
        self.assertEqual(k.decode_gamedata_items(enc), more)
        for bad in (H("00"), H("09 00"), H("01"), H("04 00 00 00"), H("05 61 62"), H("06 00 00"), H("07"), H("01 80")):
            with self.assertRaises(ProtocolError):
                k.decode_gamedata_items(bad)
        self.bad("GAMEDATA", H("01 01 12"))  # a byte 9
        self.both("GAMEDATA", H("01 02 18"), {"level": 1, "items": [{"kind": 2, "value": 12}]})  # 9.3 (Draft -10)
        self.bad("GAMEDATA", H("01 04 00 00 00 00"))  # a first item that is no integer
        self.bad("GAMEDATA", H("02") + GAMEDATA[1:], exc=Ignore)
        self.both("GAMEDATA", H("01"), {"level": 1, "items": []})
        v = k.unit_verdict
        self.assertEqual(v("gamedata", GAMEDATA[1:]), "send")
        self.assertEqual(v("gamedata", items), "send")
        self.assertEqual(v("gamedata", [{"kind": 1, "value": 9}]), "close-0")
        self.assertEqual(v("gamedata", H("01 14")), "close-6")
        self.assertEqual(v("gamedata", H("01 16")), "never")
        self.assertEqual(v("gamedata", b""), "never")  # 9.2: no byte, no unit, nothing sent
        with self.assertRaises(NotImplementedError):
            k.gamedata_messages(items)

    def test_manifest_and_files(self):
        entry = {"path": b"maps/sr1.bsp", "size": 1234567, "hash": bytes(range(32)), "flags": 3}
        self.both("MANIFEST", MANIFEST, {"count": 1, "entries": [entry]})
        self.both("MANIFEST", H("00"), {"count": 0, "entries": []})
        self.assertEqual(k.decode_body("MANIFEST", MANIFEST + b"more", {}, "server")["count"], 1)

        def man(*paths):
            return k.enc_varint(len(paths)) + b"".join(k.enc_run(p) + H("00") + bytes(32) + H("00") for p in paths)

        k.decode_body("MANIFEST", man(b"a" * 127, b"b"), {}, "server")
        self.bad("MANIFEST", man(b"a" * 128), {})
        self.bad("MANIFEST", man(b"maps/a.bsp", b"MAPS/A.BSP"), {})
        self.bad("MANIFEST", man(b"Maps/SR1.bsp"), {"manifest": [entry]})
        self.bad("MANIFEST", MANIFEST[:-2], {})
        self.bad("MANIFEST", H("02") + MANIFEST[1:], {})
        self.bad("MANIFEST", MANIFEST, {"limits": {"max_manifest": len(MANIFEST) - 1}})
        k.decode_body("MANIFEST", MANIFEST, {"limits": {"max_manifest": len(MANIFEST)}}, "server")
        self.bad("MANIFEST", MANIFEST, {"limits": {"max_manifest": len(MANIFEST)}, "manifest_bytes": 1})
        withman = dict(self.ctx, manifest=[entry])
        self.both("FILEREQ", FILEREQ, {"serial": 1, "entry": 0, "offset": 0}, withman)
        self.both("FILEREQ", FILEREQ, {"serial": 1, "entry": 0, "offset": 0}, {})
        k.decode_body("FILEREQ", H("01 00 87 AD 4B"), withman, "client")
        self.bad("FILEREQ", H("01 00 88 AD 4B"), withman, sender="client")
        self.bad("FILEREQ", H("01 01 00"), withman, sender="client")
        self.bad("FILEREQ", H("02 00 00"), withman, sender="client", exc=Ignore)
        self.bad("FILEREQ", H("01 00"), sender="client")
        self.both(
            "FILEDATA", H("01 00 05 00 AA BB"), {"serial": 1, "entry": 0, "offset": 5, "status": 0, "data": H("AA BB")}
        )
        self.both("FILEDATA", H("01 00 00 01"), {"serial": 1, "entry": 0, "offset": 0, "status": 1, "data": b""})
        k.decode_body("FILEDATA", H("01 00 00 00") + bytes(16384), {}, "server")
        self.bad("FILEDATA", H("01 00 00 00") + bytes(16385))
        self.bad("FILEDATA", H("01 00 00"))

    def test_ready_enter_pad(self):
        self.both("READY", H("01"), {"serial": 1})
        self.both("ENTER", H("01"), {"serial": 1})
        self.assertEqual(k.decode_body("READY", H("01 FF FF"), self.ctx, "server"), {"serial": 1})
        self.bad("READY", H("02"), exc=Ignore)
        self.bad("ENTER", H("02"), sender="client", exc=Ignore)
        self.bad("READY", b"")
        self.bad("ENTER", H("01"), sender="server")
        self.assertEqual(k.decode_body("PAD", b"\x01\x02\x03", {}, "client"), {})
        self.assertEqual(k.encode_body("PAD", 3), bytes(3))

    def test_generated_round_trips(self):
        rnd = random.Random(2026)
        ctx = self.snap_ctx()
        cls1 = self.ctx["classes"][1]
        for _ in range(300):
            base = {}
            for e in rnd.sample(range(1, 200), 12):
                base[e] = (1, self.random_row(rnd, cls1))
            base[0] = (
                2,
                {
                    b"pm.origin.x": rnd.randint(-9999, 9999),
                    b"pm.origin.y": 0,
                    b"pm.origin.z": -5,
                    b"viewangles.y": rnd.randint(0, 65535),
                    b"fov": rnd.randint(0, 180),
                },
            )
            c = dict(ctx, base=base)
            records = []
            for e in sorted(rnd.sample(range(1, 200), 10)):
                if e in base and rnd.random() < 0.3:
                    records.append({"entity": e, "remove": True})
                elif e in base and rnd.random() < 0.6:
                    records.append({"entity": e, "start": "base", "row": self.random_row(rnd, cls1)})
                else:
                    records.append({"entity": e, "class": 1, "start": "zero", "row": self.random_row(rnd, cls1)})
            value = {
                "level": 1,
                "number": 9,
                "base": 3,
                "tick": rnd.randint(0, 10**6),
                "pf": 1,
                "input": rnd.randint(0, 10**6),
                "player": {
                    "start": "base",
                    "row": {b"pm.origin.x": rnd.randint(-9999, 9999), b"viewangles.y": rnd.randint(0, 65535)},
                },
                "vis": bytes(rnd.randrange(256) for _ in range(rnd.randint(0, 9))),
                "records": records,
            }
            body = k.encode_body("SNAP", value, c)
            got = k.decode_body("SNAP", body, c, "server")
            self.assertEqual(k.encode_body("SNAP", got, c), body)
            self.assertEqual(k.encode_body("SNAP", strip(got), c), body)
            for want, rec in zip(records, got["records"]):
                self.assertEqual(rec["entity"], want["entity"])
                if want.get("remove"):
                    self.assertEqual(rec["head"], {0})
                else:
                    self.assertEqual(rec["row"], want["row"])
            for name, val in value["player"]["row"].items():
                self.assertEqual(got["player"]["row"][name], val)
            # a cut body never reads as a whole one of the same bytes
            cut = body[: rnd.randrange(len(body))]
            try:
                again = k.decode_body("SNAP", cut, c, "server")
                self.assertEqual(k.encode_body("SNAP", again, c), cut)
            except ProtocolError:
                pass

    @staticmethod
    def random_row(rnd, cls):
        row = {}
        for f in cls["fields"]:
            n = f["name"]
            if f["form"] == 1:
                row[n] = struct.pack("<f", rnd.uniform(-100, 100))
            elif f["form"] == 2:
                row[n] = bytes(rnd.randrange(256) for _ in range(rnd.randint(0, 6)))
            elif f["enc"] == 2:
                row[n] = rnd.choice([0, 1, -1, rnd.randint(-(2**63), 2**63 - 1), rnd.randint(-70000, 70000)])
            elif f["enc"] == 3:
                row[n] = rnd.randrange(1 << f["param"])
            elif f["enc"] == 4:
                row[n] = rnd.randrange(8)
            else:
                row[n] = rnd.choice([0, rnd.randrange(300), rnd.getrandbits(64)])
        return row

    def test_damaged_inputs_give_only_defined_errors(self):
        rnd = random.Random(3)
        ctx = self.snap_ctx()
        st1 = k.snapshot_state([k.decode_body("SNAP", SNAP1, ctx, "server")])
        ctx = self.snap_ctx(st1)
        ctx["baselines"] = {}
        samples = [
            ("SNAP", SNAP1, "server"),
            ("SNAP", SNAP2, "server"),
            ("EVENT", EVENT, "server"),
            ("INPUT", INPUT, "client"),
            ("CEVENT", CEVENT, "client"),
            ("HELLO", HELLO_C, "client"),
            ("HELLO", HELLO_S, "server"),
            ("LEVEL", LEVEL, "server"),
            ("CLASSDEF", CLASS1, "server"),
            ("CLASSDEF", CLASS5, "server"),
            ("MANIFEST", MANIFEST, "server"),
            ("BASELINE", BASELINE, "server"),
            ("GAMEDATA", GAMEDATA, "server"),
            ("LEGACY", LEGACY, "server"),
            ("PARAM", PARAM, "client"),
            ("TABLEDEF", TABLEDEF, "server"),
            ("TABLESET", TABLESET, "server"),
            ("CLOSE", CLOSE_MSG[2:], "server"),
            ("FILEREQ", FILEREQ, "client"),
        ]
        for _ in range(4000):
            name, body, side = rnd.choice(samples)
            b = bytearray(body)
            for _ in range(rnd.randint(1, 3)):
                how = rnd.randrange(3)
                if how == 0 and b:
                    b[rnd.randrange(len(b))] = rnd.randrange(256)
                elif how == 1 and b:
                    del b[rnd.randrange(len(b)) :]
                else:
                    b.insert(rnd.randint(0, len(b)), rnd.randrange(256))
            c = dict(ctx)
            if name in ("LEVEL", "CLASSDEF", "TABLEDEF"):
                c = {"level": 0, "tables": ctx["tables"] if name == "CLASSDEF" else {}}
            try:
                k.decode_body(name, bytes(b), c, side)
            except (ProtocolError, Ignore):
                pass
        head = H("41 A7 C2 01 5E 07 00 04 00 0D 00 00 00 03")
        for _ in range(2000):
            b = bytearray(head + CLOSE_MSG + k.frame(1, H("00 00") + HELLO_C))
            for _ in range(rnd.randint(1, 3)):
                b[rnd.randrange(len(b))] = rnd.randrange(256)
            try:
                k.decode_datagram(bytes(b), 0x5E01C2A7, "client")
            except (Discard, ProtocolError):
                pass


class GameText(unittest.TestCase):
    def one(self, text):
        out = k.stuffed_commands(text)
        self.assertEqual(len(out), 1, out)
        return out[0]

    def test_cmd_examples(self):
        a = self.one(b"cmd //x")
        self.assertEqual((a["action"], a["text"]), ("cmd", None))
        b = self.one(b'cmd ""')
        self.assertEqual((b["action"], b["text"], b["words"]), ("cmd", H("22 22"), [b"cmd", b""]))

    def test_cutting(self):
        acts = [
            (c["action"], c["words"])
            for c in k.stuffed_commands(b'play a;play b\nPLAY c ; ;\n\r\n disconnect now; set x 1; cmd say "a;b" ; x')
        ]
        self.assertEqual(
            acts,
            [
                ("play", [b"play", b"a"]),
                ("play", [b"play", b"b"]),
                ("play", [b"PLAY", b"c"]),
                ("disconnect", [b"disconnect", b"now"]),
                ("discard", [b"set", b"x", b"1"]),
                ("cmd", [b"cmd", b"say", b"a;b"]),
                ("discard", [b"x"]),
            ],
        )
        # a double quote that is never closed keeps later semicolons
        out = k.stuffed_commands(b'cmd say "a; play b\nplay c')
        self.assertEqual([(c["action"], c.get("text")) for c in out], [("cmd", b'say "a; play b'), ("play", None)])
        # the quote count is of the command, whatever the place in a word
        out = k.stuffed_commands(b'cmd a"b;c"d;play x')
        self.assertEqual([c["action"] for c in out], ["cmd", "play"])
        self.assertEqual(out[0]["text"], b'a"b;c"d')
        self.assertEqual(k.stuffed_commands(b""), [])
        self.assertEqual(k.stuffed_commands(b" ;\n; // x\n"), [])

    def test_cmd_text(self):
        self.assertEqual(self.one(b"cmd  say  hi \r")["text"], b"say  hi")
        self.assertEqual(self.one(b'"cmd"say $x')["text"], b"say $x")
        self.assertEqual(self.one(b"CMD x")["text"], b"x")
        self.assertEqual(self.one(b"cmd")["text"], None)
        self.assertEqual(self.one(b"cmd " + b"x" * 1023)["text"], b"x" * 1023)
        self.assertEqual(self.one(b"cmd " + b"x" * 1024)["action"], "discard")
        self.assertEqual(self.one(b"cmdx y")["action"], "discard")

    def test_play(self):
        self.assertEqual(self.one(b"play world/x misc/y.wav ../z a/b.")["sounds"], [b"world/x.wav", b"misc/y.wav"])
        self.assertEqual(self.one(b"play")["sounds"], [])
        s = k.stuffed_sound
        self.assertEqual(s(b"boss/hit"), b"boss/hit.wav")
        self.assertEqual(s(b"a.b/c"), b"a.b/c")  # the name holds a "."
        for bad in (
            b"/abs",
            b"a//b",
            b"./a",
            b"a/../b",
            b"a/b.",
            b"con",
            b"x/NUL.wav",
            b"com1/x",
            b"lpt9.x/y",
            b"a\\b",
            b"a b",
            b"a:b",
            b"a/aux",
        ):
            self.assertIsNone(s(bad), bad)
        for good in (b"conx", b"com", b"com10", b"lptx", b"a-b_c/D9"):
            self.assertIsNotNone(s(good), good)


class Demos(unittest.TestCase):
    RECORDS = [
        {"kind": 1, "time": 0, "body": HELLO_C},
        {"kind": 2, "time": 0, "body": HELLO_S},
        {"kind": 3, "time": 0, "body": H("0B 21") + LEVEL},
        {"kind": 5, "time": 1000000, "body": b""},
    ]

    def test_vector(self):
        self.assertEqual(k.write_demo(self.RECORDS), DEMO)
        self.assertEqual(k.read_demo(DEMO), (self.RECORDS, "end"))
        self.assertEqual(k.split_messages(self.RECORDS[2]["body"]), [(11, LEVEL)])
        self.assertEqual(k.decode_body("HELLO", self.RECORDS[0]["body"], {}, "client")["offered"], [1])

    def test_short_files(self):
        whole = len(DEMO) - 5
        for cut in range(8, len(DEMO)):
            records, end = k.read_demo(DEMO[:cut])
            self.assertEqual(end, "cut")
            self.assertEqual(records, [r for r, stop in zip(self.RECORDS, (8 + 48, 8 + 48 + 55, whole)) if cut >= stop])
        with self.assertRaises(ValueError):
            k.read_demo(DEMO[:7])
        with self.assertRaises(ValueError):
            k.read_demo(b"KPND" + DEMO[4:])

    def test_unknown_kinds_and_order(self):
        extra = DEMO[:-5] + H("40 05 02 AA BB") + H("07 00 00") + DEMO[-5:]
        # Section 13: a record of a kind the reader does not know is returned, with its time, which counts
        # ("microseconds since the record before"); the caller skips its body.
        unknown = [{"kind": 64, "time": 5, "body": bytes([0xAA, 0xBB])}, {"kind": 7, "time": 0, "body": b""}]
        self.assertEqual(k.read_demo(extra), (self.RECORDS[:3] + unknown + self.RECORDS[3:], "end"))
        with self.assertRaises(ProtocolError):
            k.read_demo(k.write_demo(self.RECORDS[1:]))
        with self.assertRaises(ProtocolError):
            k.read_demo(k.write_demo([self.RECORDS[0], self.RECORDS[2]]))
        # 13: a record header with a malformed varint ends the file as a cut does, and a reader can report it apart
        self.assertEqual(k.read_demo(DEMO[:8] + H("80 00 00 00")), ([], "broken"))


# ---- Draft -10: the rulings of Appendix C, one test to a section --------------------------------------------------

V = k.enc_varint
R = k.enc_run


def classdef_body(number, kind, name, rate, fields):
    body = V(number) + V(kind) + R(name) + V(rate) + V(len(fields))
    for f in fields:
        body += R(f["name"]) + V(f["form"]) + V(f["enc"]) + V(f["param"]) + V(f["flags"])
    return body


def cfield(name, form, enc, param=0, flags=0):
    return {"name": name, "form": form, "enc": enc, "param": param, "flags": flags}


def ctx_with(*steps):
    """A context with the LEVEL of the vectors and then the declarations given as (message name, body)."""
    ctx = {"limits": {}, "level": None, "classes": {}, "tables": {}, "baselines": {}, "base": None}
    k.ctx_apply(ctx, "LEVEL", k.decode_body("LEVEL", LEVEL, ctx, "server"))
    for name, body in steps:
        k.ctx_apply(ctx, name, k.decode_body(name, body, ctx, "server"))
    return ctx


class Draft10Negotiation(unittest.TestCase):
    P = b'\xff\xff\xff\xffconnect 32 27901 1804289383 "\\name\\Joe" '

    def test_4_1_word_read_once_and_lower_case(self):
        # 4.1: a word that lists a version twice is read as if listed once, at its first place; "kpnp=" in lower case
        self.assertEqual(k.find_connect_word(self.P + b"kpnp=2,1,2"), b"kpnp=2,1,2")
        self.assertEqual(k.parse_connect_word(b"kpnp=2,1,2"), [2, 1])
        self.assertEqual(k.parse_connect_word(b"kpnp=1,1,1"), [1])
        self.assertIsNone(k.find_connect_word(self.P + b"Kpnp=1"))
        self.assertIsNone(k.find_connect_word(self.P + b"KPNP=1"))
        with self.assertRaises(ValueError):  # a client MUST NOT list a version twice
            k.append_connect_word(self.P, [1, 1])

    def test_4_5_offered_counts_a_repeat_once(self):
        # 4.5: "offered" from a client holds one to eight versions, as written; the server compares it with the
        # list it read from the word, a repeated version counted once
        def body(*vs):
            return V(1) + R(b"".join(V(v) for v in vs))

        got = k.decode_body("HELLO", body(1, 1), {"offered": k.parse_connect_word(b"kpnp=1,1")}, "client")
        self.assertEqual(got["offered"], [1, 1])
        k.decode_body("HELLO", body(2, 1, 2), {"offered": [2, 1]}, "client")
        with self.assertRaises(ProtocolError):
            k.decode_body("HELLO", body(1, 2), {"offered": [2, 1]}, "client")
        k.decode_body("HELLO", body(*range(1, 9)), {}, "client")
        with self.assertRaises(ProtocolError):
            k.decode_body("HELLO", body(*range(1, 10)), {}, "client")
        with self.assertRaises(ProtocolError):
            k.decode_body("HELLO", V(1) + R(b""), {}, "client")

    def test_4_2_accept_line_without_line_feed(self):
        line = k.format_accept(1, 0x5E01C2A7)
        self.assertEqual(line, b"client_connect kpnp=1 cid=5e01c2a7")
        self.assertEqual(k.classify_answer(line, [1]), ("kpnp", 1, 0x5E01C2A7))
        self.assertEqual(k.classify_answer(line + b"\n", [1]), ("kpnp", 1, 0x5E01C2A7))
        self.assertEqual(k.classify_answer(b"\xff\xff\xff\xff" + line, [2, 1]), ("kpnp", 1, 0x5E01C2A7))

    def test_4_3_answer_line_and_refusal_end(self):
        # 4.3: the line ends at the first line feed, zero byte or 0xFF and is cut into words by the argument split
        c = k.classify_answer
        self.assertEqual(c(b"client_connect kpnp=1 cid=5e01c2a7\ntrailing", [1])[0], "kpnp")
        self.assertEqual(c(b"client_connect kpnp=1 cid=5e01c2a7\x00junk", [1])[0], "kpnp")
        self.assertEqual(c(b"client_connect kpnp=1 cid=5e01c2a7\xffjunk", [1])[0], "kpnp")
        self.assertEqual(c(b"client_connect\ncid=1", [1])[0], "protocol32")
        self.assertEqual(c(b"client_connect // kpnp=1 cid=00000001", [1])[0], "protocol32")
        self.assertEqual(c(b'client_connect "kpnp=1" cid=00000001', [1])[0], "abandon")
        self.assertEqual(c(b"client_connect kpnp=1 cid=00000000", [1])[0], "abandon")
        self.assertEqual(c(b"client_connect kpnp=2 cid=00000001", [1])[0], "abandon")
        # a refusal-end is recognised with or without its final line feed
        self.assertEqual(k.read_refusal(b"\xff\xff\xff\xffprint\nNeeds a newer client (kpnp=2,1)\n"), [2, 1])
        self.assertEqual(k.read_refusal(b"\xff\xff\xff\xffprint\nNeeds a newer client (kpnp=2,1)"), [2, 1])
        self.assertEqual(k.build_refusal(b"x", [1], 100)[-1:], b"\n")  # a server sends it with the line feed

    def test_4_5_ext_names_and_repeats(self):
        off = V(1) + R(V(1))

        def ext(name, base=0):
            return V(10) + R(V(base) + R(name))

        good = b"KP_" + b"A" * 57 + b"_V1"
        self.assertEqual(len(good), 63)
        h = k.decode_body("HELLO", off + ext(good), {}, "client")
        self.assertEqual([e["name"] for e in h["ext"]], [good])
        h = k.decode_body("HELLO", off + ext(good + b"X"), {}, "client")  # 64 bytes: no match, ignored
        self.assertNotIn("ext", h)
        for side in ("client", "server"):
            with self.assertRaises(ProtocolError):  # a zero byte in the name, before its syntax is considered
                k.decode_body("HELLO", off + ext(b"KP_A\x00B_V1"), {}, side)
        # a second parameter with an identifier: every identifier, those ignored included, values unchecked
        with self.assertRaises(ProtocolError):
            k.decode_body("HELLO", off + V(20) + R(b"") + V(20) + R(b"x"), {}, "client")
        with self.assertRaises(ProtocolError):
            k.decode_body("HELLO", off + V(6) + R(b"\xff") + V(6) + R(b""), {}, "server")
        k.decode_body("HELLO", off + V(6) + R(b"\xff\xff\xff"), {}, "server")  # an ignored value is not checked

    def test_4_6_param(self):
        self.assertEqual(k.decode_body("PARAM", V(3) + R(V(100)), {}, "server")["rate"], 2500)
        # the range of 4.5 is that of the client's value; the server's has no upper bound (B.44)
        big = V(12) + R(V(5000000))
        self.assertEqual(k.decode_body("PARAM", big, {}, "server")["snap_usec"], 5000000)
        self.assertEqual(k.decode_body("PARAM", big, {"tick_usec": 100000}, "server")["snap_usec"], 5000000)
        self.assertEqual(
            k.decode_body("PARAM", V(12) + R(V(5000001)), {"tick_usec": 100000}, "server")["snap_usec"], 5100000
        )
        with self.assertRaises(ProtocolError):
            k.decode_body("PARAM", big, {}, "client")
        self.assertEqual(k.decode_body("PARAM", V(12) + R(V(1000000)), {}, "client")["snap_usec"], 1000000)
        # a client that has read no LEVEL keeps the value as sent; a zero from the server too
        self.assertEqual(k.decode_body("PARAM", V(12) + R(V(0)), {}, "server")["snap_usec"], 0)
        self.assertEqual(k.decode_body("PARAM", V(12) + R(V(1500)), {"tick_usec": 1000}, "server")["snap_usec"], 2000)
        # duplicates of every identifier, and a body longer than 4096 bytes
        with self.assertRaises(ProtocolError):
            k.decode_body("PARAM", V(20) + R(b"") + V(20) + R(b""), {}, "server")

        def pad(n):
            return V(20) + R(b"x" * n)

        self.assertEqual(len(pad(4093)), 4096)
        k.decode_body("PARAM", pad(4093), {}, "server")
        with self.assertRaises(ProtocolError):
            k.decode_body("PARAM", pad(4094), {}, "server")

    def test_4_7_base_of_an_extension_that_adds_no_numbered_thing(self):
        off = V(1) + R(V(1))

        def ext(base, name=k.HASHFETCH):
            return V(10) + R(V(base) + R(name))

        h = k.decode_body("HELLO", off + ext(64), {}, "server")  # a well-formed non-zero base: ignored
        self.assertEqual(h["ext"][0]["base"], 64)
        for base in (32, 33, 65):  # a base that breaks the rules is an error whatever the extension
            with self.assertRaises(ProtocolError):
                k.decode_body("HELLO", off + ext(base), {}, "server")
        # a zero base for an extension that needs a block (the context says which: this document defines none)
        needs = {"needs_block": {b"KP_SEAL_V1"}}
        k.decode_body("HELLO", off + ext(0, b"KP_SEAL_V1"), {}, "server")
        with self.assertRaises(ProtocolError):
            k.decode_body("HELLO", off + ext(0, b"KP_SEAL_V1"), needs, "server")
        k.decode_body("HELLO", off + ext(96, b"KP_SEAL_V1"), needs, "server")

    def test_5_6_close(self):
        def d(body):
            return k.decode_body("CLOSE", body, {}, "server")

        self.assertEqual(d(V(7)), {"reason": 7, "text": b""})  # reason 7 is defined
        self.assertEqual(d(V(8))["reads_as"], 1)
        self.assertEqual(d(V(6) + b"x")["text"], b"x")
        self.assertNotIn("reads_as", d(V(6)))
        # a zero byte in the text is not an error: it ends what is shown
        self.assertEqual(d(V(1) + b"ab\x00cd")["text"], b"ab\x00cd")
        # a body with no well-formed reason is read as reason 1 with an empty text, not as an error (5.6)
        for bad in (b"", bytes([0x80]), bytes([0xFF, 0xFF]), bytes([0x80, 0x00, 0x78])):
            self.assertEqual(d(bad), {"reason": 1, "text": b""}, bad)


class Draft10Framing(unittest.TestCase):
    def test_6_1_texts_without_a_length(self):
        for name, body in (("COMMAND", V(0) + b"a\x00b"), ("USERINFO", b"a\x00b")):
            with self.assertRaises(ProtocolError):
                k.decode_body(name, body, {}, "client")
        k.decode_body("CLOSE", V(1) + b"a\x00b", {}, "client")  # except in CLOSE
        with self.assertRaises(ProtocolError):
            k.decode_body("HELLO", V(1) + R(V(1)) + V(13) + R(b"a\x00b"), {}, "client")
        for bad in (b"", b"1abc", b"a-b", b"a b", b"a" * 64, b"\xc3\xa9"):
            with self.assertRaises(ProtocolError):  # a name that breaks the rule of names
                k.dec_name(R(bad))
        self.assertEqual(k.dec_name(R(b"a" * 63))[0], b"a" * 63)

    def test_6_1_body_cut_short_in_a_stream_is_waited_for(self):
        whole = V(37) + V(4) + b"abcd"
        for cut in range(len(whole)):
            with self.assertRaises(Wait):
                k.stream_next(whole[:cut], None)
        self.assertEqual(k.stream_next(whole + b"x", None), (37, b"abcd", len(whole)))

    def test_6_2_max_message_tested_on_the_length(self):
        head = V(37) + V(5000)
        self.assertEqual(k.stream_next(head + b"x" * 5000, 5000)[1], b"x" * 5000)
        with self.assertRaises(ProtocolError):
            k.stream_next(head, 4096)  # no body delivered: the length decides
        with self.assertRaises(Wait):
            k.stream_next(head, 5000)

    def test_6_2_discarded_messages_are_read_no_further(self):
        ctx = make_ctx()
        junk = b"\xff"  # no well-formed field follows
        for name, sender in (("SNAP", "server"), ("EVENT", "server"), ("INPUT", "client"), ("CEVENT", "client")):
            with self.assertRaises(Ignore):
                k.decode_body(name, V(9) + junk, ctx, sender)
        for name in ("LEGACY", "GAMEDATA"):
            with self.assertRaises(Ignore):
                k.decode_body(name, V(9) + b"\x00", ctx, "server")
        # a SNAP whose base is not held is discarded for it (8.3): number and base decide, tick and part do not
        with self.assertRaises(Ignore):
            k.decode_body("SNAP", V(1) + V(2) + V(1), ctx, "server")  # base 1 not held
        with self.assertRaises(Ignore):
            k.decode_body("SNAP", V(1) + V(2) + V(2), ctx, "server")  # base not below the number
        with self.assertRaises(ProtocolError):
            k.decode_body("SNAP", V(1) + V(0) + V(0), ctx, "server")  # numbered 0: an error (8.1)

    def test_6_4_stream_message_bounds(self):
        def d(body, c=None):
            return k.decode_body("STREAM", body, c or {}, "client")

        # an empty STREAM message is accepted at any offset, past the window and the last offset too
        self.assertEqual(d(V(0) + V(2**64 - 1))["data"], b"")
        self.assertEqual(d(V(0) + V(2**64 - 1), {"delivered": 0, "window": 4096})["data"], b"")
        # a message that reaches past offset 2^64 - 1 is a protocol error (the vectors read the end, not the last
        # byte's offset, so the byte at offset 2^64 - 1 is refused too: open)
        with self.assertRaises(ProtocolError):
            d(V(0) + V(2**64 - 2) + b"xx")
        self.assertEqual(d(V(0) + V(2**64 - 2) + b"x")["offset"], 2**64 - 2)
        # a byte at offset D + W or beyond is an error; bytes already delivered are accepted without being compared
        ctx = {"delivered": 100, "window": 50}
        d(V(0) + V(60) + b"x" * 90, ctx)
        with self.assertRaises(ProtocolError):
            d(V(0) + V(60) + b"x" * 91, ctx)

    def test_6_5_before_the_first_level_everything_is_discarded(self):
        none = {"level": None}
        for serial in (0, 1, 2):
            for name, sender in (
                ("SNAP", "server"),
                ("EVENT", "server"),
                ("LEGACY", "server"),
                ("GAMEDATA", "server"),
                ("INPUT", "client"),
                ("CEVENT", "client"),
            ):
                with self.assertRaises(Ignore, msg=(name, serial)):
                    k.decode_body(name, V(serial) + b"\xff", none, sender)
        # the serial is read first: a body that is nothing else but a serial of another level is ignored too
        with self.assertRaises(Ignore):
            k.decode_body("EVENT", V(2), make_ctx(), "server")


class Draft10Declarations(unittest.TestCase):
    def level(self, map_name=b"sr1", game=b"main", serial=1):
        return V(serial) + V(0) + V(100000) + V(1) + R(game) + R(map_name) + R(b"") + R(b"kp.pmove") + R(b"")

    def test_7_1_map_name_and_game_directory(self):
        none = {"level": None}
        self.assertEqual(k.decode_body("LEVEL", self.level(b""), none, "server")["map"], b"")
        self.assertEqual(k.decode_body("LEVEL", self.level(b"\xff\x01"), none, "server")["map"], b"\xff\x01")
        with self.assertRaises(ProtocolError):
            k.decode_body("LEVEL", self.level(b"a\x00b"), none, "server")
        with self.assertRaises(ProtocolError):
            k.decode_body("LEVEL", self.level(b"x" * 64), none, "server")
        ctx = {"level": {"serial": 1, "game": b"main"}, "game": b"main"}
        k.decode_body("LEVEL", self.level(serial=2), ctx, "server")
        with self.assertRaises(ProtocolError):
            k.decode_body("LEVEL", self.level(game=b"other", serial=2), ctx, "server")
        # the first LEVEL of a connection has serial 1; a demo reader takes the first serial as it stands (13)
        with self.assertRaises(ProtocolError):
            k.decode_body("LEVEL", self.level(serial=5), none, "server")
        demo = {"level": None, "demo": True}
        self.assertEqual(k.decode_body("LEVEL", self.level(serial=5), demo, "server")["serial"], 5)
        with self.assertRaises(ProtocolError):
            k.decode_body("LEVEL", self.level(serial=0), demo, "server")

    def test_7_2_class_number_field_count_and_registered_names(self):
        ctx = ctx_with()
        k.decode_body("CLASSDEF", classdef_body(65535, 1, b"X_a", 0, []), ctx, "server")
        for body in (
            classdef_body(65536, 1, b"X_a", 0, []),
            classdef_body(0, 1, b"X_a", 0, []),
            V(9) + V(1) + R(b"X_a") + V(0) + V(256),
        ):
            with self.assertRaises(ProtocolError):
                k.decode_body("CLASSDEF", body, ctx, "server")
        fl = cfield(b"origin.x", 2, 0, 4)
        # a registered class name declared with another kind is not an error; its fields are those of that kind
        got = k.decode_body("CLASSDEF", classdef_body(9, 5, b"kp.entity", 2, [fl]), ctx, "server")
        self.assertEqual((got["kind"], got["fields"][0]["form"]), (5, 2))
        with self.assertRaises(ProtocolError):  # in kind 1 the same field is declared in a way its type forbids
            k.decode_body("CLASSDEF", classdef_body(9, 1, b"X_b", 0, [fl]), ctx, "server")

    def test_7_3_encoding_4_zero_in_a_table_of_no_entries(self):
        ctx = ctx_with(
            ("TABLEDEF", V(1) + R(b"kp.models") + V(0) + V(8)),
            ("CLASSDEF", classdef_body(1, 1, b"kp.entity", 0, [cfield(b"modelindex", 0, 4, 1)])),
        )
        got = k.decode_body("BASELINE", V(5) + V(1) + k.enc_bits({2}) + V(0), ctx, "server")
        self.assertEqual(got["row"][b"modelindex"], 0)
        with self.assertRaises(ProtocolError):
            k.decode_body("BASELINE", V(5) + V(1) + k.enc_bits({2}) + V(1), ctx, "server")

    def test_7_3_text_value_of_form_2_and_replacing_encodings(self):
        ctx = ctx_with(("CLASSDEF", classdef_body(6, 5, b"MYMOD_t", 1, [cfield(b"MYMOD_t", 2, 1, 8)])))

        def body(value):
            return V(1) + V(0) + V(6) + k.enc_bits({2}) + R(value)

        self.assertEqual(k.decode_body("CEVENT", body(b"ab"), ctx, "client")["records"][0]["row"][b"MYMOD_t"], b"ab")
        with self.assertRaises(ProtocolError):
            k.decode_body("CEVENT", body(b"a\x00"), ctx, "client")
        # encodings 0 and 1 send the value itself: the second command's value replaces the first's
        ctx = make_ctx()

        def cmd(msec, fwd):
            return k.enc_bits({2, 5}) + V(msec) + k.enc_zigzag(fwd)

        got = k.decode_body("INPUT", V(1) + V(0) + V(2) + V(2) + cmd(50, -100) + cmd(60, 7), ctx, "client")
        self.assertEqual([c["row"][b"msec"] for c in got["commands"]], [50, 60])
        self.assertEqual([c["row"][b"forwardmove"] for c in got["commands"]], [-100, 7])

    def test_7_4_declarations(self):
        ctx = ctx_with()

        def cd(kind, fields):
            return classdef_body(9, kind, b"X_c", 1 if kind == 5 else 0, fields)

        # an angle declared as a real takes any declaration of the type real
        for decl in (
            cfield(b"angles.y", 1, 0),
            cfield(b"angles.y", 0, 0, 64),
            cfield(b"angles.y", 0, 2, 8),
            cfield(b"angles.y", 0, 3, 16),
        ):
            k.decode_body("CLASSDEF", cd(1, [decl]), ctx, "server")
        # an integer field with a divisor other than zero is a protocol error
        k.decode_body("CLASSDEF", cd(1, [cfield(b"frame", 0, 0)]), ctx, "server")
        with self.assertRaises(ProtocolError):
            k.decode_body("CLASSDEF", cd(1, [cfield(b"frame", 0, 0, 2)]), ctx, "server")
        # a client does not reject a player class whose movement field lacks the exact mark
        fields = [cfield(b"pm.type", 0, 0), cfield(b"pm.origin.x", 0, 2, 8)]
        k.decode_body("CLASSDEF", cd(2, fields), ctx, "server")

    def event_row(self, field, value, with_value=True):
        ctx = ctx_with(("CLASSDEF", classdef_body(3, 3, b"kp.sound", 0, [field])))
        head = k.enc_bits({2}) if with_value else k.enc_bits(set())
        body = V(1) + V(0) + V(3) + head + (value if with_value else b"")
        return k.decode_body("EVENT", body, ctx, "server")["records"][0]["row"]

    def test_7_4_default_whatever_the_encoding(self):
        def f(enc, param):
            return cfield(b"volume", 0, enc, param)

        self.assertEqual(self.event_row(f(0, 255), V(0))[b"volume"], 255)  # the default 1 at the divisor 255
        self.assertEqual(self.event_row(f(0, 255), b"", False)[b"volume"], 255)
        self.assertEqual(self.event_row(f(1, 255), k.enc_zigzag(-255))[b"volume"], 0)
        with self.assertRaises(ProtocolError):  # 256 / 255 is beyond the range 0 to 1
            self.event_row(f(0, 255), V(1))
        with self.assertRaises(ProtocolError):
            self.event_row(f(1, 255), k.enc_zigzag(-256))

    def test_7_4_form_1_values(self):
        one_and_half = struct.pack("<f", 1.5)
        nan = struct.pack("<f", float("nan"))
        # no registered default: the value sent, bit for bit
        self.assertEqual(self.event_row(cfield(b"offset", 1, 0), one_and_half)[b"offset"], one_and_half)
        neg0 = struct.pack("<f", -0.0)
        self.assertEqual(self.event_row(cfield(b"offset", 1, 0), neg0)[b"offset"], neg0)
        # judged in order: not finite read as zero, the default added, the range checked
        vol = cfield(b"volume", 1, 0)
        self.assertEqual(self.event_row(vol, nan)[b"volume"], struct.pack("<f", 1.0))
        self.assertEqual(self.event_row(vol, struct.pack("<f", -1.0))[b"volume"], struct.pack("<f", 0.0))
        with self.assertRaises(ProtocolError):
            self.event_row(vol, struct.pack("<f", 0.5))  # 1.5 is beyond the range
        # a value that is not a finite number in an exact field is handed on unchanged
        ctx = ctx_with(("CLASSDEF", classdef_body(4, 4, b"kp.usercmd", 0, [cfield(b"angles.x", 1, 0)])))
        body = V(1) + V(0) + V(1) + V(1) + k.enc_bits({2}) + nan
        self.assertEqual(k.decode_body("INPUT", body, ctx, "client")["commands"][0]["row"][b"angles.x"], nan)

    def test_7_5_and_7_6_tables_and_class_count(self):
        ctx = ctx_with(("TABLEDEF", V(1) + R(b"kp.models") + V(0) + V(8)))
        k.decode_body("TABLEDEF", V(2) + R(b"kp.models") + V(0) + V(0), ctx, "server")  # same name, no entries
        ctx = ctx_with()
        ctx["limits"] = {"max_classes": 3}
        for n, kind in ((1, 1), (2, 77), (3, 3)):  # a kind the client does not know counts as well
            body = classdef_body(n, kind, b"X_%d" % n, 0, [])
            k.ctx_apply(ctx, "CLASSDEF", k.decode_body("CLASSDEF", body, ctx, "server"))
        with self.assertRaises(ProtocolError):
            k.decode_body("CLASSDEF", classdef_body(4, 77, b"X_4", 0, []), ctx, "server")


class Draft10Snapshots(unittest.TestCase):
    def test_8_1_to_8_4(self):
        ctx = make_ctx()
        zero = V(1) + V(0) + V(0) + V(100) + V(1) + V(0) + k.enc_bits(set()) + R(b"")
        with self.assertRaises(ProtocolError):
            k.decode_body("SNAP", zero, ctx, "server")  # 8.1: a SNAP numbered 0
        # 8.2: head bit 0 in a player record is a protocol error
        bad = V(1) + V(1) + V(0) + V(100) + V(1) + V(0) + k.enc_bits({0}) + R(b"")
        with self.assertRaises(ProtocolError):
            k.decode_body("SNAP", bad, ctx, "server")
        # 8.4: a part that arrives again after its snapshot is complete is a repeated part
        part = {"pf": 1, "base": 0, "tick": 1, "number": 1, "level": 1, "records": []}
        self.assertEqual(k.snapshot_state([part]), {})
        with self.assertRaises(ProtocolError):
            k.snapshot_state([part, dict(part)])

    def test_16_entity_without_a_record_has_event_zero(self):
        base = {7: (1, {b"event": 5, b"frame": 3}), 0: (2, {b"fov": 90})}
        part = {"pf": 1, "base": 1, "tick": 2, "number": 2, "level": 1, "records": []}
        state = k.snapshot_state([part], base)
        self.assertEqual(state[7], (1, {b"event": 0, b"frame": 3}))
        self.assertEqual(state[0], (2, {b"fov": 90}))
        self.assertEqual(base[7][1][b"event"], 5)


class Draft10Messages(unittest.TestCase):
    def test_9_1_record_sizes(self):
        fields = [cfield(b"x", 0, 0), cfield(b"x", 1, 0), cfield(b"x", 2, 1, 5)]
        rest = 10 + 4 + 5 + 1
        for kind, fixed in ((1, 10 + 37 + 10), (2, 37 + 10), (3, 3 + 37 + 10), (4, 37), (5, 3 + 37)):
            self.assertEqual(k.record_max_size({"kind": kind, "fields": fields}), fixed + rest, kind)
        self.assertIsNone(k.record_max_size({"kind": 9, "fields": fields}))  # a kind the receiver does not know
        self.assertIsNone(k.record_max_size({"kind": 1, "fields": [cfield(b"x", 2, 9, 5)]}))  # an unknown encoding

    def test_9_2_a_send_call_with_no_byte_makes_no_unit(self):
        self.assertEqual(k.unit_verdict("legacy", b""), "never")
        self.assertEqual(k.unit_verdict("gamedata", b""), "never")
        self.assertEqual(k.unit_verdict("legacy", b"\x0c"), "send")
        self.assertEqual(k.unit_verdict("legacy", b"\x09"), "close-0")
        self.assertEqual(k.unit_verdict("legacy", b"\x0a"), "close-6")
        self.assertEqual(k.unit_verdict("legacy", b"\x08"), "never")

    def test_9_3_gamedata_unit_tested_on_the_first_byte_protocol_32_would_write(self):
        def v(items):
            return k.unit_verdict("gamedata", items)

        for kind in (1, 2, 3):
            self.assertEqual(v([{"kind": kind, "value": 12}]), "send", kind)
            self.assertEqual(v([{"kind": kind, "value": 9}]), "close-0", kind)
            self.assertEqual(v([{"kind": kind, "value": 10}]), "close-6", kind)
        self.assertEqual(v([{"kind": 2, "value": 256 + 12}]), "send")  # the low eight bits
        self.assertEqual(v([{"kind": 3, "value": -256 + 10}]), "close-6")
        self.assertEqual(v([{"kind": 4, "value": b"\x00" * 4}]), "never")
        self.assertEqual(v([{"kind": 7, "value": 12}]), "never")
        self.assertEqual(v([{"kind": 5, "value": b"a"}]), "never")
        self.assertEqual(v([]), "never")
        # the server looks at the first item and at nothing else in the unit (9.2)
        self.assertEqual(v(H("01 18 00 FF")), "send")
        self.assertEqual(v(H("02 E7 03 09")), "send")
        self.assertEqual(v(H("01 12 80")), "close-0")

    def test_9_5_cevent_without_a_record(self):
        self.assertEqual(k.decode_body("CEVENT", V(1) + V(0), make_ctx(), "client")["records"], [])

    def test_10_signon_commands(self):
        for text in (
            b"new",
            b"configstrings 1 2",
            b"baselines",
            b"begin 5",
            b"download x",
            b"nextdl",
            b"download5 y",
            b"nextdl2",
        ):
            self.assertTrue(k.is_signon_command(text), text)
        self.assertTrue(k.is_signon_command(b'  "begin" now'))
        for text in (b"NEW", b"Begin", b"newx", b"say new", b"", b"// new", b"downloads"):
            self.assertFalse(k.is_signon_command(text), text)
        for text in (
            b"\xffbegin 5",
            b"begin\xff5",
            b"\x80new",
            b'\xff"download" x',
            b"\xa0nextdl2",
            b'\xff"begin',
            b"\xff \x80\tbegin",
        ):
            self.assertTrue(k.is_signon_command(text), text)
        for text in (
            b"say \xffbegin",
            b"beginx",
            b"\xff\xff",
            b"\xff// begin",
            b"\x7fbegin",
            b"begin\x7f",
            b'"begin\xff"',
            b"\xffBegin",
        ):
            self.assertFalse(k.is_signon_command(text), text)

    def test_11_1_the_serial_of_ready_is_tested_first(self):
        with self.assertRaises(Ignore):
            k.decode_body("READY", V(9), make_ctx(), "server")
        with self.assertRaises(Ignore):
            k.decode_body("ENTER", V(9), make_ctx(), "client")
        self.assertEqual(k.decode_body("READY", V(1) + b"junk", make_ctx(), "server"), {"serial": 1})

    def test_12_manifest_filedata_urls_and_device_names(self):
        def entry(path):
            return R(path) + V(0) + bytes(32) + V(0)

        ctx = make_ctx()
        self.assertEqual(k.decode_body("MANIFEST", V(1) + entry(b""), ctx, "server")["entries"][0]["path"], b"")
        for a, b in ((b"Maps/A.bsp", b"maps/a.bsp"), (b"x/A", b"x/a")):
            with self.assertRaises(ProtocolError):
                k.decode_body("MANIFEST", V(2) + entry(a) + entry(b), ctx, "server")
        # bytes from 0x80 up are compared as they are
        k.decode_body("MANIFEST", V(2) + entry(b"x/\xc9") + entry(b"x/\xe9"), ctx, "server")
        # 12.3: data longer than 16384 bytes
        fd = V(1) + V(0) + V(0) + V(0)
        k.decode_body("FILEDATA", fd + b"x" * 16384, ctx, "server")
        with self.assertRaises(ProtocolError):
            k.decode_body("FILEDATA", fd + b"x" * 16385, ctx, "server")

        # 12.4: a count outside 1 to 4, and a URL tested on its bytes
        def u(*urls):
            return V(len(urls)) + b"".join(R(x) for x in urls)

        got = k.decode_hashfetch(u(b"https://a/", b"HTTP://b/", b"http://c/x", b"https://u@h/"))
        self.assertEqual(got, [b"https://a/"])
        for bad in (V(0), u(*[b"https://a/"] * 5)):
            with self.assertRaises(ProtocolError):
                k.decode_hashfetch(bad)
        self.assertFalse(k.url_ok(b"https://a/b?c/"))
        self.assertFalse(k.url_ok(b"https://a/b#c/"))
        self.assertTrue(k.url_ok(b"https://a/b@c/"))  # the "@" comes after the first "/"
        # 12.5: COM and LPT followed by exactly one digit, 0 to 9
        for name in (b"com0", b"COM9", b"lpt5.x", b"a/Com3"):
            self.assertFalse(k.path_ok(name), name)
        for name in (b"com10", b"lpt", b"com", b"comx", b"lpt10.tga"):
            self.assertTrue(k.path_ok(name), name)

    def test_16_stuffed_text(self):
        s = k.stuffed_sound
        self.assertIsNone(s(b""))
        self.assertIsNone(s(b"dir/"))
        self.assertIsNone(s(b"a/b/"))
        self.assertEqual(s(b"dir/a"), b"dir/a.wav")
        out = k.stuffed_commands(b'play "" a dir/ b')
        self.assertEqual(out[0]["sounds"], [b"a.wav", b"b.wav"])
        # a "cmd" whose text is a sign-on command is discarded
        for text in (b"cmd new", b"cmd begin 1", b'cmd "download" x', b"cmd nextdl2;play a"):
            self.assertEqual(k.stuffed_commands(text)[0]["action"], "discard", text)
        self.assertEqual(k.stuffed_commands(b"cmd NEW")[0]["action"], "cmd")
        self.assertEqual(k.stuffed_commands(b"cmd say new")[0]["text"], b"say new")
        self.assertEqual(k.stuffed_commands(b"cmd nextdl2;play a")[1]["action"], "play")


class Draft10Demos(unittest.TestCase):
    HEAD = DEMO[:8]
    H1 = H("01 00 01 AA")
    H2 = H("02 00 01 BB")

    def test_13_malformed_header_ends_the_file(self):
        records, end = k.read_demo(self.HEAD + self.H1 + self.H2 + H("03 80 00"))
        self.assertEqual((len(records), end), (2, "broken"))
        self.assertEqual(k.read_demo(self.HEAD + self.H1 + self.H2 + H("03 00 80 00 00"))[1], "broken")
        self.assertEqual(k.read_demo(self.HEAD + self.H1 + self.H2 + H("03 00 05 AA"))[1], "cut")
        self.assertEqual(k.read_demo(self.HEAD + self.H1 + self.H2 + H("03"))[1], "cut")

    def test_13_kind_5_ends_play_whatever_its_body(self):
        tail = H("05 00 03 FF FF FF") + b"anything after it, even 0xFF\xff and a bad header \x80\x00"
        records, end = k.read_demo(self.HEAD + self.H1 + self.H2 + tail)
        self.assertEqual((end, [r["kind"] for r in records]), ("end", [1, 2, 5]))

    def test_13_refusals(self):
        with self.assertRaises(ValueError):  # no signature
            k.read_demo(b"KPNX" + self.HEAD[4:] + self.H1 + self.H2)
        # 13 (B.46): the time of the first record is ignored, and the order is tested on whole records only
        self.assertEqual(k.read_demo(self.HEAD + H("01 01 01 AA") + self.H2)[1], "cut")
        self.assertEqual(k.read_demo(self.HEAD + H("09 00 05 AA"))[1], "cut")  # a record cut inside its body
        # the first two records are not one of kind 1 and then one of kind 2, an unknown kind among them
        for first in (H("09 00 00"), H("02 00 00"), H("05 00 00")):
            with self.assertRaises(ProtocolError):
                k.read_demo(self.HEAD + first + self.H1 + self.H2)
        with self.assertRaises(ProtocolError):
            k.read_demo(self.HEAD + self.H1 + H("09 00 00") + self.H2)
        # nothing after the signature is a cut
        self.assertEqual(k.read_demo(self.HEAD), ([], "cut"))


class AppendixA2(unittest.TestCase):
    def test_classdef_bodies_of_classes_3_and_4_and_tabledef_2(self):
        c3 = H(
            "03 03 08 6B 70 2E 73 6F 75 6E 64 00 05 "
            "05 69 6E 64 65 78 00 04 02 00 "
            "06 65 6E 74 69 74 79 00 05 00 00 "
            "07 63 68 61 6E 6E 65 6C 00 00 00 00 "
            "06 76 6F 6C 75 6D 65 00 01 FF 01 00 "
            "0B 61 74 74 65 6E 75 61 74 69 6F 6E 00 01 40 00"
        )
        c4 = H(
            "04 04 0A 6B 70 2E 75 73 65 72 63 6D 64 00 04 "
            "04 6D 73 65 63 00 00 00 01 "
            "07 62 75 74 74 6F 6E 73 00 00 00 01 "
            "08 61 6E 67 6C 65 73 2E 79 00 03 10 01 "
            "0B 66 6F 72 77 61 72 64 6D 6F 76 65 00 01 00 01"
        )
        t2 = H("02 09 6B 70 2E 73 6F 75 6E 64 73 08 3F")
        ctx = ctx_with(("TABLEDEF", TABLEDEF), ("TABLEDEF", t2))
        got3 = k.decode_body("CLASSDEF", c3, ctx, "server")
        self.assertEqual(got3["fields"][0], fld(b"index", 0, 4, 2))
        self.assertEqual(k.encode_body("CLASSDEF", got3, ctx), c3)
        got4 = k.decode_body("CLASSDEF", c4, ctx, "server")
        self.assertTrue(all(f["flags"] == 1 for f in got4["fields"]))  # every field of an input class is exact
        self.assertEqual(k.encode_body("CLASSDEF", got4, ctx), c4)
        self.assertEqual(k.decode_body("TABLEDEF", t2, ctx_with(("TABLEDEF", TABLEDEF)), "server"), TABLE2_VALUE)
        self.assertEqual(k.encode_body("TABLEDEF", TABLE2_VALUE, ctx), t2)

    def test_demo_record_of_kind_3_holds_the_whole_message(self):
        records, end = k.read_demo(DEMO)
        self.assertEqual(end, "end")
        self.assertEqual(records[2]["body"][:2], H("0B 21"))  # type 11 and length 33
        self.assertEqual(k.split_messages(records[2]["body"]), [(11, LEVEL)])


# ---- Draft -11: the entry of Appendix C, one test to a section ----------------------------------------------------

U32 = 4294967295


def hello_body(*params):
    return b"".join(V(pid) + R(value) for pid, value in params)


class Draft11Negotiation(unittest.TestCase):
    P = b'\xff\xff\xff\xffconnect 32 27901 1804289383 "\\name\\Joe" '

    def test_4_1_a_line_with_no_fifth_argument_holds_no_word(self):
        # 4.1: no fifth argument, an empty line included, holds no word; bytes that do not begin with four 0xFF
        # bytes are no connect request at all
        self.assertIsNone(k.connect_request_word(b"\xff\xff\xff\xff"))
        self.assertIsNone(k.connect_request_word(b"\xff\xff\xff\xff\n"))
        self.assertIsNone(k.connect_request_word(b'\xff\xff\xff\xffconnect 32 27901 1804289383 "\\name\\Joe"'))
        self.assertIsNone(k.connect_request_word(b"\xff\xff\xff\xffconnect kpnp=1 2 3"))  # only four arguments
        self.assertEqual(k.connect_request_word(self.P + b"kpnp=1"), b"kpnp=1")
        for bad in (b"", b"\xff\xff\xff", b"connect 32 1 2 3 kpnp=1"):
            with self.assertRaises(Discard):
                k.connect_request_word(bad)

    def test_4_5_rate_window_max_message_bounds(self):
        # 4.5 (B.42): at most 4294967295; "rate" below 2500 is read as 2500
        off = (1, H("01"))
        for pid, name in ((3, "rate"), (4, "window"), (5, "max_message")):
            got = k.decode_body("HELLO", hello_body(off, (pid, V(U32))), {}, "client")
            self.assertEqual(got[name], U32)
            for sender in ("client", "server"):
                with self.assertRaises(ProtocolError, msg=(name, sender)):
                    k.decode_body("HELLO", hello_body(off, (pid, V(U32 + 1))), {}, sender)
        with self.assertRaises(ProtocolError):  # 0x7F << 28, a value far above the bound
            k.decode_body("HELLO", H("01 01 01 03 05 80 80 80 80 7F"), {}, "client")
        self.assertEqual(k.decode_body("HELLO", hello_body(off, (3, V(1))), {}, "client")["rate"], 2500)
        body = H("01 01 01 03 05 FF FF FF FF 0F 04 05 FF FF FF FF 0F 05 05 FF FF FF FF 0F")
        got = k.decode_body("HELLO", body, {}, "client")
        self.assertEqual((got["rate"], got["window"], got["max_message"]), (U32, U32, U32))

    def test_4_6_param_rate_and_snap_usec_bounds(self):
        # 4.6 (B.42, B.44): a PARAM "rate" above 4294967295 is a protocol error; a server's "snap_usec" is at most
        # 4294967295, tested on the value as sent, not on the value read as a whole number of ticks
        self.assertEqual(k.decode_body("PARAM", hello_body((3, V(U32))), {}, "client")["rate"], U32)
        self.assertEqual(k.decode_body("PARAM", hello_body((3, V(100))), {}, "server")["rate"], 2500)
        for sender in ("client", "server"):
            with self.assertRaises(ProtocolError):
                k.decode_body("PARAM", hello_body((3, V(U32 + 1))), {}, sender)
        ctx = {"tick_usec": 100000}
        got = k.decode_body("PARAM", hello_body((12, V(U32))), ctx, "server")
        self.assertEqual(got["snap_usec"], -(-U32 // 100000) * 100000)  # above 4294967295 once read in ticks: no error
        got = k.decode_body("PARAM", hello_body((12, V(5000000))), ctx, "server")  # a server's value can pass 1 second
        self.assertEqual(got["snap_usec"], 5000000)
        with self.assertRaises(ProtocolError):
            k.decode_body("PARAM", hello_body((12, V(U32 + 1))), ctx, "server")
        with self.assertRaises(ProtocolError):
            k.decode_body("PARAM", hello_body((12, V(U32 + 1))), {}, "server")  # with no LEVEL read, too

    def test_4_7_a_server_ext_name_that_does_not_match_the_syntax(self):
        # 4.7: a name in the server's "ext" that does not match the syntax is a protocol error found from the
        # server's HELLO alone; the same name in a client's HELLO is ignored
        off = (1, H("01"))
        for name in (b"x", b"kp_draft_x_1", b"KP_X", b""):
            body = hello_body(off, (10, V(0) + R(name)))
            with self.assertRaises(ProtocolError, msg=name):
                k.decode_body("HELLO", body, {}, "server")
            self.assertNotIn("ext", k.decode_body("HELLO", body, {}, "client"))
        good = hello_body(off, (10, V(0) + R(b"KP_DRAFT_HASHFETCH_1")))
        self.assertEqual(len(k.decode_body("HELLO", good, {}, "server")["ext"]), 1)


class Draft11Messages(unittest.TestCase):
    def test_5_6_close_without_a_well_formed_reason_carries_no_text(self):
        # 5.6: read as reason 1, no text for the user, and no answer
        for body in (b"", H("80"), H("80 80 80 80 80 80 80 80 80 80 01"), H("B0 89 00") + b"text"):
            got = k.decode_body("CLOSE", body, {}, "server")
            self.assertEqual((got["reason"], got["text"]), (1, b""), msg=body)
        got = k.decode_body("CLOSE", H("06") + b"map change", {}, "server")
        self.assertEqual((got["reason"], got["text"]), (6, b"map change"))

    def test_6_4_stream_offset_plus_bytes_beyond_2_64_less_1(self):
        # 6.4: offset plus the number of bytes greater than 2^64 - 1 is a protocol error; the byte at offset 2^64 - 1
        # is never sent; a message with no byte is accepted at any offset
        top = 2**64 - 1
        self.assertEqual(k.decode_body("STREAM", V(0) + V(top), {}, "server")["data"], b"")
        self.assertEqual(k.decode_body("STREAM", V(0) + V(top - 1) + b"x", {}, "server")["data"], b"x")
        with self.assertRaises(ProtocolError):
            k.decode_body("STREAM", V(0) + V(top) + b"x", {}, "server")
        with self.assertRaises(ProtocolError):
            k.decode_body("STREAM", V(0) + V(top - 1) + b"xy", {}, "server")

    def test_7_3_greatest_length_above_4294967295(self):
        # 7.3: in a field of form 2 and encoding 0 or 1; 4294967295 is allowed, and other encodings are not tested
        ctx = ctx_with()
        for enc in (0, 1):
            ok = classdef_body(5, 5, b"MYMOD_a", 1, [cfield(b"MYMOD_x", 2, enc, U32)])
            self.assertEqual(k.decode_body("CLASSDEF", ok, ctx, "server")["fields"][0]["param"], U32)
            bad = classdef_body(5, 5, b"MYMOD_a", 1, [cfield(b"MYMOD_x", 2, enc, U32 + 1)])
            with self.assertRaises(ProtocolError):
                k.decode_body("CLASSDEF", bad, ctx, "server")
        other = classdef_body(5, 5, b"MYMOD_a", 1, [cfield(b"MYMOD_x", 2, 7, U32 + 1)])
        k.decode_body("CLASSDEF", other, ctx, "server")  # an encoding the reader does not know: no length to test

    def test_9_3_gamedata_unit_with_a_cut_or_malformed_first_item(self):
        # 9.3: not sent; the same for a first item of kind 1 to 3 whose integer is cut or not the shortest form
        for unit in (H("01"), H("02 80"), H("03 B0 89 00"), H("01 80 80 80 80 80 80 80 80 80 80 80")):
            self.assertEqual(k.unit_verdict("gamedata", unit), "never", msg=unit)
        self.assertEqual(k.unit_verdict("gamedata", H("01 12")), "close-0")  # zigzag 0x12 is 9
        self.assertEqual(k.unit_verdict("gamedata", H("01 02")), "send")
        self.assertEqual(k.unit_verdict("gamedata", H("04")), "never")  # another kind, cut or not

    def test_12_4_base_url_with_no_host(self):
        # 12.4: the host is empty when no byte follows the scheme, or that byte is "/" or ":"
        for url in (b"https://", b"https:///", b"https:///x/", b"http://:80/", b"https://:/", b"http:///"):
            self.assertFalse(k.url_ok(url), msg=url)
        for url in (b"https://cdn.example/", b"http://127.0.0.1:8080/kp/", b"https://a/"):
            self.assertTrue(k.url_ok(url), msg=url)
        for url in (b"https://u@h/", b"https://h/?q", b"https://h/#f", b"ftp://h/", b"https://h"):
            self.assertFalse(k.url_ok(url), msg=url)

    def test_16_play_names_at_most_127_bytes_with_wav(self):
        # 16: ".wav" is added to a name with no ".", and the name is then at most 127 bytes; the others still play
        a = b"a" * 123
        self.assertEqual(k.stuffed_sound(a), a + b".wav")  # 127 bytes
        self.assertIsNone(k.stuffed_sound(b"a" * 124))  # 128 bytes with ".wav"
        self.assertEqual(k.stuffed_sound(b"a" * 125 + b".w"), b"a" * 125 + b".w")  # 127 bytes, no ".wav" added
        self.assertIsNone(k.stuffed_sound(b"a" * 126 + b".w"))
        got = k.stuffed_commands(b"play " + b"a" * 124 + b" ok")[0]
        self.assertEqual(got["sounds"], [b"ok.wav"])


class Draft11Demos(unittest.TestCase):
    HEAD = DEMO[:8]
    H1 = H("01 00 01 AA")
    H2 = H("02 00 01 BB")

    def test_13_time_of_the_first_record_is_ignored(self):
        records, end = k.read_demo(self.HEAD + H("01 80 01 01 AA") + self.H2 + H("05 00 00"))
        self.assertEqual((end, [r["kind"] for r in records]), ("end", [1, 2, 5]))
        self.assertEqual(records[0]["time"], 128)

    def test_13_order_tested_on_whole_records_only(self):
        # a file cut before the records that would be tested is a cut file, played up to its last whole record
        records, end = k.read_demo(self.HEAD + self.H1 + H("03 00 05 AA"))
        self.assertEqual(([r["kind"] for r in records], end), ([1], "cut"))
        self.assertEqual(
            k.read_demo(self.HEAD + self.H1 + H("03 80 00"))[1], "broken"
        )  # header malformed before record 2
        self.assertEqual(k.read_demo(self.HEAD + self.H1 + H("03 00"))[1], "cut")
        self.assertEqual(k.read_demo(self.HEAD + H("03 00 05 AA"))[1], "cut")  # a first record cut inside its body
        with self.assertRaises(ProtocolError):  # a whole record of the wrong kind is refused
            k.read_demo(self.HEAD + H("03 00 01 AA") + self.H2)
        with self.assertRaises(ProtocolError):
            k.read_demo(self.HEAD + self.H1 + H("03 00 01 AA"))
        # only the first two records are tested: a later record of kind 1 or 2 is a record like another
        records, end = k.read_demo(self.HEAD + self.H1 + self.H2 + self.H1 + H("05 00 00"))
        self.assertEqual(([r["kind"] for r in records], end), ([1, 2, 1, 5], "end"))


class AppendixA2Draft11(unittest.TestCase):
    CLASS6 = H(
        "06 01 0C 4D 59 4D 4F 44 5F 65 6E 74 69 74 79 00 07 "
        "08 6F 72 69 67 69 6E 2E 78 00 02 08 00 "
        "08 6F 72 69 67 69 6E 2E 79 00 02 08 00 "
        "08 6F 72 69 67 69 6E 2E 7A 00 02 08 00 "
        "08 61 6E 67 6C 65 73 2E 79 00 03 10 00 "
        "0A 6D 6F 64 65 6C 69 6E 64 65 78 00 04 01 00 "
        "05 73 63 61 6C 65 01 00 00 00 "
        "05 66 72 61 6D 65 00 00 00 00"
    )

    def test_classdef_of_class_6_and_the_entity_record_that_uses_it(self):
        ctx = ctx_with(("TABLEDEF", TABLEDEF))
        got = k.decode_body("CLASSDEF", self.CLASS6, ctx, "server")
        self.assertEqual((got["class"], got["kind"], got["name"], got["rate"]), (6, 1, b"MYMOD_entity", 0))
        self.assertEqual([f["name"] for f in got["fields"]][4:], [b"modelindex", b"scale", b"frame"])
        self.assertEqual(k.encode_body("CLASSDEF", got, ctx), self.CLASS6)
        k.ctx_apply(ctx, "CLASSDEF", got)
        zero = {f["name"]: (bytes(4) if f["form"] == 1 else 0) for f in got["fields"]}
        ctx["base"] = {5: (6, dict(zero)), 7: (6, {**zero, b"origin.x": 100, b"frame": 30})}
        value = {
            "level": 1,
            "number": 2,
            "base": 1,
            "tick": 1,
            "pf": 3,
            "records": [
                {"entity": 5, "start": "base", "head": set()},
                {"entity": 7, "start": "base", "row": {b"origin.x": 112, b"frame": 31}},
            ],
        }
        body = k.encode_body("SNAP", value, ctx)
        self.assertEqual(body[-5:], H("02 84 02 18 1F"))  # the five bytes of the example
        rec = k.decode_body("SNAP", body, ctx, "server")["records"][1]
        self.assertEqual((rec["step"], rec["entity"], rec["head"]), (2, 7, {2, 8}))
        self.assertEqual(rec["sent"], {b"origin.x": 12, b"frame": 31})

    def test_pad_userinfo_ready_enter_filedata(self):
        self.assertEqual(k.split_messages(H("00 03 00 00 00")), [(0, H("00 00 00"))])
        self.assertEqual(k.decode_body("PAD", H("00 00 00"), {}, "client"), {})
        self.assertEqual(k.decode_body("PAD", H("DE AD BE"), {}, "server"), {})  # whatever they hold
        self.assertEqual(k.encode_body("PAD", 3), H("00 00 00"))
        info = H("5C 6E 61 6D 65 5C 4A 6F 65 20 42 6C 6F 67 67 73")
        self.assertEqual(info, b"\\name\\Joe Bloggs")
        got = k.decode_body("USERINFO", info, {}, "client")
        self.assertEqual(got, {"userinfo": b"\\name\\Joe Bloggs"})
        self.assertEqual(k.encode_body("USERINFO", got), info)
        ctx = ctx_with()
        for name, sender in (("READY", "server"), ("ENTER", "client")):
            got = k.decode_body(name, H("01"), ctx, sender)
            self.assertEqual(got, {"serial": 1})
            self.assertEqual(k.encode_body(name, got, ctx), H("01"))
        data = H("01 03 80 20 00 DE AD BE EF")
        got = k.decode_body("FILEDATA", data, ctx, "server")
        self.assertEqual(got, {"serial": 1, "entry": 3, "offset": 4096, "status": 0, "data": H("DE AD BE EF")})
        self.assertEqual(k.encode_body("FILEDATA", got, ctx), data)


if __name__ == "__main__":
    unittest.main()
