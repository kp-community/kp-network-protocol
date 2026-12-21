# SPDX-License-Identifier: GPL-2.0-or-later
# ruff: noqa: B007, B905, RUF005, RUF059, SIM113, UP022, UP031
# The rules above are excused for this file: an independent model kept as written.
"""Tests of the delivery model kpnp_xd11 and of its pipe adapter.

Each test cites the sentence of KP-RFC 0003 that it holds the model to,
by section number and words.  Every time is given explicitly; nothing
here sleeps or reads a clock.
"""

import heapq
import os
import random
import subprocess
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import kpnp_xd11 as kpnp  # noqa: E402
from kpnp_xd11 import (  # noqa: E402
    Delivery,
    decode_close_body,
    decode_datagram,
    decode_stream_body,
    decode_varint,
    encode_header,
    encode_message,
    encode_stream_body,
    encode_varint,
)

CONN = 0x5E01C2A7
MS = 1000
SEC = 1000000

# A peer whose limits do not get in the way.
WIDE = {"mtu": 1200, "rate": 10000000, "window": 65536, "max_message": 65536, "ack_delay": 25}

A2_HELLO_BODY = bytes.fromhex(
    "010101 0202B009 0303A8C3010A1600144B505F44524146545F4841534846455443485F310D07636B20312E3233"
)


def stream_msg(stream, offset, data):
    return encode_message(1, encode_stream_body(stream, offset, data))


def dgram(seq, body=b"", ack=None, conn=CONN):
    """A datagram from the peer: ack is None or (ack, bits, delay)."""
    return encode_header(conn, seq, ack) + body


def streams_of(data):
    """The (stream, offset, bytes) of each STREAM message of a datagram."""
    out = []
    for mtype, body in decode_datagram(data).messages:
        if mtype == 1:
            out.append(decode_stream_body(body))
    return out


def pump(d, start, until, limit=64):
    """Poll d at start and at each wake it reports, up to until.  Answers
    [(time, datagram)]."""
    out = []
    now = start
    same = 0
    while now <= until:
        data, wake = d.poll(now)
        if data is not None:
            out.append((now, data))
        if wake <= now:
            same += 1
            if same > limit:
                raise AssertionError("the wake does not move at %d" % now)
        else:
            same = 0
            now = wake
    return out


def drain(d, now):
    """Every datagram d has to send at this one time."""
    out = []
    for _ in range(64):
        data, wake = d.poll(now)
        if data is None:
            return out
        out.append(data)
        if wake > now:
            return out
    raise AssertionError("more than 64 datagrams at one time")


def new_server(peer=WIDE, own=None, now=0):
    return Delivery("server", CONN, own or {}, now, peer)


def new_client(peer=WIDE, own=None, now=0):
    return Delivery("client", CONN, own or {}, now, peer)


class Varints(unittest.TestCase):
    def test_a2_varints(self):
        """A.2, "Varints": the listed values and their bytes."""
        table = [
            (0, "00"),
            (1, "01"),
            (127, "7F"),
            (128, "8001"),
            (300, "AC02"),
            (16383, "FF7F"),
            (16384, "808001"),
            (4294967295, "FFFFFFFF0F"),
            (2**63, "80808080808080808001"),
            (2**64 - 1, "FFFFFFFFFFFFFFFFFF01"),
        ]
        for value, text in table:
            self.assertEqual(encode_varint(value), bytes.fromhex(text))
            self.assertEqual(decode_varint(bytes.fromhex(text), 0), (value, len(text) // 2))

    def test_malformed_varints(self):
        """6.1: "A varint is malformed when it has more than ten bytes,
        when its tenth byte is greater than one, or when it has more than
        one byte and the last is zero."  A.2: "80 00 ...; eleven bytes;
        ten bytes of which the last is 02."""
        for text in ("8000", "8080808080808080808001", "80808080808080808002"):
            with self.assertRaises(kpnp.Malformed):
                decode_varint(bytes.fromhex(text), 0)

    def test_cut_varint(self):
        """6.1: a varint "that the end of the datagram cuts short"."""
        with self.assertRaises(kpnp.Cut):
            decode_varint(bytes.fromhex("8080"), 0)


class Header(unittest.TestCase):
    def test_a2_first_datagram(self):
        """A.2: "The client's first datagram, with connection identifier
        5e01c2a7 and sequence 0, carries that message at offset 0 of
        stream 0: 40 A7 C2 01 5E 00 00  01 31 00 00  09 2D ..."."""
        data = bytes.fromhex("40A7C2015E0000 01310000 092D") + A2_HELLO_BODY
        dg = decode_datagram(data)
        self.assertEqual((dg.flags, dg.conn, dg.seq), (0x40, CONN, 0))
        self.assertIsNone(dg.ack)
        self.assertEqual(len(dg.messages), 1)
        self.assertEqual(dg.messages[0][0], 1)
        stream, offset, inner = decode_stream_body(dg.messages[0][1])
        self.assertEqual((stream, offset), (0, 0))
        self.assertEqual(inner, bytes.fromhex("092D") + A2_HELLO_BODY)
        self.assertEqual(len(A2_HELLO_BODY), 45)
        # A server's delivery hands the HELLO up from stream 0.
        got = new_server(peer=None).recv(0, data)
        self.assertEqual(got.status, "ok")
        self.assertEqual(got.messages, [(9, "S0", A2_HELLO_BODY)])
        self.assertEqual(got.delivered, {0: inner})
        # The model's own client produces the same bytes.
        c = new_client(peer=None)
        c.send_stream(0, 0, 9, A2_HELLO_BODY)
        self.assertEqual(c.poll(0)[0], data)

    def test_a2_ack_datagram(self):
        """A.2: "A datagram with no message, sequence 7, from a side that
        has received sequences 0, 1, 3 and 4 and held the last for 3
        milliseconds (ack 4, ack bits 0000000D, ack delay 3): 41 A7 C2 01
        5E 07 00 04 00 0D 00 00 00 03"."""
        data = bytes.fromhex("41A7C2015E0700 0400 0D000000 03")
        dg = decode_datagram(data)
        self.assertEqual((dg.flags, dg.conn, dg.seq), (0x41, CONN, 7))
        self.assertEqual((dg.ack, dg.ack_bits, dg.ack_delay), (4, 0xD, 3))
        self.assertEqual(dg.messages, [])
        self.assertEqual(encode_header(CONN, 7, (4, 0xD, 3)), data)

    def test_ack_fields_of_the_model(self):
        """5.3: "The 'ack' field is the highest sequence it has received
        ... Bit n of 'ack bits', for n from 0 to 31, is set when the
        datagram with sequence ack - 1 - n was received."  As in A.2: a
        side that has received 0, 1, 3 and 4 sends ack 4, bits 0000000D."""
        s = new_server()
        for seq in (0, 1, 3):
            self.assertEqual(s.recv(0, dgram(seq)).status, "ok")
        s.recv(0, dgram(4, stream_msg(0, 0, b"")))
        out = pump(s, 0, 25 * MS)
        self.assertTrue(out)
        dg = decode_datagram(out[0][1])
        self.assertEqual((dg.ack, dg.ack_bits), (4, 0xD))

    def test_identifier_bytes(self):
        """5.1: "The identifier written '5e01c2a7' is sent as the bytes
        A7 C2 01 5E."""
        s = new_server()
        s.send_direct(0, 2, b"\x01")
        data = s.poll(0)[0]
        self.assertEqual(data[1:5], bytes.fromhex("A7C2015E"))

    def test_sender_flags(self):
        """5.1: "a sender MUST send it as zero.  A sender MUST send bit 6
        as one and bit 7 as zero.  Bits 1 to 4 are reserved; a sender MUST
        send them as zero".  5.3: "A side MUST set flags bit 0 in every
        datagram it sends after it has received a datagram on the
        connection."""
        s = new_server()
        s.send_direct(0, 2, b"\x01")
        first = s.poll(0)[0]
        self.assertEqual(first[0], 0x40)
        self.assertEqual(len(first), 7 + 3)
        self.assertEqual(s.recv(1, dgram(0)).status, "ok")
        for i in range(5):
            s.send_direct(2 + i, 2, b"\x01")
            data = s.poll(2 + i)[0]
            self.assertEqual(data[0], 0x41)
        # and so do datagrams of every other kind: keepalive, CLOSE
        for now, data in pump(s, 10, 5 * SEC):
            self.assertEqual(data[0], 0x41)
        s.close(6 * SEC, 0, "bye")
        for now, data in pump(s, 6 * SEC, 8 * SEC):
            self.assertEqual(data[0], 0x41)

    def test_sequence_counts_from_zero(self):
        """5.1: "Each side numbers its datagrams from zero and adds one
        for each datagram it sends"."""
        s = new_server()
        for i in range(5):
            s.send_direct(i, 2, b"\x01")
            self.assertEqual(decode_datagram(s.poll(i)[0]).seq, i)

    def test_sequence_wraps(self):
        """5.1: "the number wraps after 65535".  5.3: "Each side keeps a
        count of how often its sequence has wrapped"."""
        s = new_server()
        s._sent_count = 65535
        s._newest_acked = 65534
        s.send_direct(0, 2, b"\x01")
        self.assertEqual(decode_datagram(s.poll(0)[0]).seq, 65535)
        self.assertEqual(s.sequence_wraps, 0)
        s.send_direct(1, 2, b"\x01")
        self.assertEqual(decode_datagram(s.poll(1)[0]).seq, 0)
        self.assertEqual(s.sequence_wraps, 1)


class Discards(unittest.TestCase):
    """5.1: "A receiver MUST discard a datagram that is shorter than its
    header, whose bits 6 and 7 are not as given, whose bit 5 is set while
    no sealing extension is active, whose connection identifier is not
    that of the connection, or whose messages are not framed as Section
    6.2 requires."""

    def check_discarded(self, data):
        s = new_server()
        self.assertEqual(s.recv(0, data).status, "discard")
        # 5.1: "A discarded datagram has no effect at all: the receiver
        # does not record its sequence, does not acknowledge it and does
        # not use its acknowledgement fields."
        self.assertEqual(s._rx_count, 0)
        self.assertFalse(s._owed)
        self.assertIsNone(s.ended())
        s.send_direct(0, 2, b"\x01")
        self.assertEqual(s.poll(0)[0][0], 0x40)

    def test_shorter_than_header(self):
        self.check_discarded(dgram(0)[:6])
        self.check_discarded(b"")
        # with flags bit 0 the header is fourteen bytes
        self.check_discarded(dgram(0, ack=(0, 0, 0))[:13])

    def test_bits_6_and_7(self):
        good = dgram(0, stream_msg(0, 0, b"\x30\x00"))
        self.check_discarded(bytes([0x00]) + good[1:])
        self.check_discarded(bytes([0xC0]) + good[1:])
        self.check_discarded(bytes([0x80]) + good[1:])
        self.check_discarded(bytes([0xFF]) + good[1:])

    def test_bit_5(self):
        good = dgram(0, stream_msg(0, 0, b"\x30\x00"))
        self.check_discarded(bytes([0x60]) + good[1:])

    def test_other_identifier(self):
        self.check_discarded(dgram(0, stream_msg(0, 0, b"\x30\x00"), conn=CONN ^ 1))

    def test_bad_framing(self):
        """6.2: "A receiver MUST read the types and lengths of all the
        messages of a datagram before it acts on any of them; when a type
        or length is malformed ... the whole datagram is discarded".  The
        good STREAM message that stands first is not acted on."""
        good = stream_msg(0, 0, b"\x30\x00")
        self.check_discarded(dgram(0, good + b"\x02\x05\x01"))  # body cut
        self.check_discarded(dgram(0, good + b"\x02"))  # no length
        self.check_discarded(dgram(0, good + b"\x80\x00\x00"))  # bad type
        self.check_discarded(dgram(0, good + b"\x02\x80\x00"))  # bad length
        self.check_discarded(dgram(0, good + b"\x80"))  # type cut
        s = new_server()
        self.assertEqual(s.recv(0, dgram(0, good + b"\x02\x05\x01")).status, "discard")
        self.assertEqual(s.delivered_count(0), 0)

    def test_discard_uses_no_ack_fields(self):
        """5.1: the receiver "does not use its acknowledgement fields"."""
        s = new_server()
        s.send_stream(0, 0, 9, b"abc")
        s.poll(0)
        bad = dgram(0, b"\x02", ack=(0, 0, 0))
        self.assertEqual(s.recv(10 * MS, bad).status, "discard")
        self.assertEqual(s.unacked_offset(0), 0)
        self.assertEqual(s.recv(10 * MS, dgram(0, ack=(0, 0, 0))).status, "ok")
        self.assertEqual(s.unacked_offset(0), 5)

    def test_reserved_bits_ignored(self):
        """5.1: "Bits 1 to 4 are reserved; ... a receiver MUST ignore
        them."""
        s = new_server()
        data = dgram(0, stream_msg(0, 0, b"\x30\x00"))
        got = s.recv(0, bytes([0x5E]) + data[1:])
        self.assertEqual(got.status, "ok")
        self.assertEqual(got.delivered, {0: b"\x30\x00"})

    def test_header_alone_is_valid(self):
        """5.1: "A datagram with a header and no message is valid"."""
        self.assertEqual(new_server().recv(0, dgram(0)).status, "ok")


class Acknowledgement(unittest.TestCase):
    def test_duplicate_sequence_discarded(self):
        """5.3: "A side MUST discard, as Section 5.1 describes, a datagram
        whose sequence it has received before"."""
        s = new_server()
        data = dgram(3, stream_msg(0, 0, b"\x30\x01\x41"))
        self.assertEqual(s.recv(0, data).status, "ok")
        self.assertEqual(s.recv(1, data).status, "discard")
        self.assertEqual(s._rx_count, 1)
        self.assertEqual(s.recv(2, dgram(1)).status, "ok")
        self.assertEqual(s.recv(3, dgram(1)).status, "discard")

    def test_more_than_32_older_discarded(self):
        """5.3: "and one whose sequence is more than 32 older than H,
        since its acknowledgement could no longer be reported"."""
        s = new_server()
        self.assertEqual(s.recv(0, dgram(100)).status, "ok")
        self.assertEqual(s.recv(1, dgram(67)).status, "discard")  # 33 older
        self.assertEqual(s.recv(2, dgram(68)).status, "ok")  # 32 older
        self.assertEqual(s.recv(3, dgram(68)).status, "discard")
        s.send_direct(4, 2, b"\x01")
        dg = decode_datagram(s.poll(4)[0])
        self.assertEqual((dg.ack, dg.ack_bits), (100, 1 << 31))

    def test_sequences_compared_modulo_65536(self):
        """5.3: "With H the highest sequence received, a sequence S is
        newer than H when (S - H) modulo 65536 lies from 1 to 32767, and
        is otherwise older or equal."""
        s = new_server()
        self.assertEqual(s.recv(0, dgram(65530)).status, "ok")
        self.assertEqual(s.recv(1, dgram(5)).status, "ok")  # newer
        self.assertEqual(s._rx_high, 5)
        self.assertEqual(s.recv(2, dgram(65534)).status, "ok")  # 7 older
        self.assertEqual(s.recv(3, dgram(65530)).status, "discard")
        self.assertEqual(s.recv(4, dgram(5 + 32768)).status, "discard")
        self.assertEqual(s.recv(5, dgram(5 + 32767)).status, "ok")
        self.assertEqual(s._rx_high, 5 + 32767)

    def test_ack_of_unsent_sequence_ignored(self):
        """5.3: "A side MUST ignore an acknowledgement of a sequence it
        has not sent"."""
        s = new_server()
        s.send_stream(0, 0, 9, b"abc")
        s.poll(0)
        got = s.recv(10 * MS, dgram(0, ack=(7, 0x0000000F, 0)))
        self.assertEqual(got.status, "ok")
        self.assertEqual(s.unacked_offset(0), 0)
        self.assertIsNone(s._rtt_latest)
        self.assertIsNone(s._newest_acked)
        self.assertIsNone(s.ended())
        # 65535 is "ack - 1" of an ack of 0 and was never sent either
        s.recv(11 * MS, dgram(1, ack=(1, 0x3, 0)))
        self.assertEqual(s.unacked_offset(0), 5)

    def test_ack_more_than_16384_older_ignored(self):
        """5.3: "or of one more than 16384 older than the last it
        sent."""
        s = new_server()
        now = 0
        for i in range(16400):
            if i % 4000 == 3999:
                # keep the connection from being treated as lost
                s.recv(now, dgram(i // 4000, ack=(i - 1, 0, 0)))
            s.send_direct(now, 2, b"\x01")
            self.assertIsNotNone(s.poll(now)[0])
            now += 100
        self.assertIsNone(s.ended())
        last = s._sent_count - 1
        newest = s._newest_acked
        old = last - 16385
        s.recv(now, dgram(100, ack=(old & 0xFFFF, 0, 0)))
        self.assertEqual(s._newest_acked, newest)
        edge = last - 16384
        self.assertFalse(s._sent[edge].acked)
        s.recv(now, dgram(101, ack=(edge & 0xFFFF, 0, 0)))
        self.assertTrue(s._sent[edge].acked)

    def test_lost_after_16384_unacknowledged(self):
        """5.3: "A side that has sent 16384 datagrams since the newest one
        that was acknowledged MUST treat the connection as lost (Section
        5.6) ... Until one of its datagrams has been acknowledged, the
        count is of every datagram the side has sent."""
        s = new_server()
        now = 0
        for i in range(16384):
            self.assertIsNone(s.ended(), i)
            s.send_direct(now, 2, b"\x01")
            self.assertIsNotNone(s.poll(now)[0])
            now += 100
        self.assertEqual(s.ended().cause, "lost")
        # 5.6: it "gives it up in the same way": nothing more is sent
        self.assertEqual(pump(s, now, now + 3 * SEC), [])

    def test_lost_counts_from_newest_acknowledged(self):
        """5.3: "16384 datagrams since the newest one that was
        acknowledged"."""
        s = new_server()
        now = 0
        for i in range(10):
            s.send_direct(now, 2, b"\x01")
            s.poll(now)
            now += 100
        s.recv(now, dgram(0, ack=(9, 0, 0)))
        for i in range(16384):
            self.assertIsNone(s.ended(), i)
            s.send_direct(now, 2, b"\x01")
            self.assertIsNotNone(s.poll(now)[0])
            now += 100
        self.assertEqual(s.ended().cause, "lost")

    def test_ack_owed_within_default_delay(self):
        """5.3: "A side that has received a datagram that asks for
        acknowledgement, and has not yet sent a datagram that acknowledges
        it, MUST send one no later than ... the time 'ack_delay', as that
        side declared it in its HELLO, after that datagram arrived".
        "Until a side has sent its HELLO its 'ack_delay' is the default"
        (25 milliseconds), whatever it is going to declare."""
        for own in ({}, {"ack_delay": 100}):
            s = new_server(peer=None, own=own)
            s.recv(0, bytes.fromhex("40A7C2015E0000") + stream_msg(0, 0, b"\x09\x00"))
            out = pump(s, 0, 25 * MS)
            self.assertEqual(len(out), 1)
            when, data = out[0]
            self.assertLessEqual(when, 25 * MS)
            dg = decode_datagram(data)
            self.assertTrue(dg.flags & 1)
            self.assertEqual((dg.ack, dg.ack_bits), (0, 0))
            self.assertEqual(dg.messages, [])

    def test_ack_owed_within_declared_delay(self):
        """5.3: "the time 'ack_delay', as that side declared it in its
        HELLO, after that datagram arrived"; "A side has sent its HELLO,
        for this rule, when it has sent for the first time a datagram that
        carries the last byte of that HELLO."""
        for delay in (0, 7, 100):
            s = new_server(own={"ack_delay": delay})
            s.recv(0, dgram(0))
            s.send_stream(0, 0, 9, b"\x01\x01\x01")
            self.assertFalse(s._hello_sent)
            self.assertIsNotNone(s.poll(0)[0])
            self.assertTrue(s._hello_sent)
            start = 500 * MS
            pump(s, 1, start - 1)
            s.recv(start, dgram(1, stream_msg(0, 0, b"\x30\x00")))
            out = [(t, d) for t, d in pump(s, start, start + SEC) if decode_datagram(d).ack == 1]
            self.assertLessEqual(out[0][0], start + delay * MS)

    def test_ack_owed_by_sixteenth_datagram(self):
        """5.3: "no later than the earlier of: ... the arrival of the
        sixteenth datagram it receives after that one, whatever those
        datagrams hold."""
        s = new_server(own={"ack_delay": 100})
        s.recv(0, dgram(0))
        s.send_stream(0, 0, 9, b"")
        s.poll(0)
        start = 10 * MS
        s.recv(start, dgram(1, stream_msg(0, 0, b"\x30\x00")))
        self.assertEqual(drain(s, start), [])
        acked = None
        for i in range(16):
            now = start + (i + 1) * MS
            self.assertEqual(s.recv(now, dgram(2 + i)).status, "ok")
            sent = drain(s, now)
            if sent:
                acked = (i + 1, sent)
                break
        self.assertIsNotNone(acked)
        self.assertLessEqual(acked[0], 16)
        dg = decode_datagram(acked[1][0])
        covered = [dg.ack] + [(dg.ack - 1 - n) & 0xFFFF for n in range(32) if dg.ack_bits >> n & 1]
        self.assertIn(1, covered)

    def test_any_datagram_acknowledges(self):
        """5.3: "has not yet sent a datagram that acknowledges it": a
        datagram that carries messages acknowledges as well, and no
        further one is owed."""
        s = new_server()
        s.recv(0, dgram(0, stream_msg(0, 0, b"\x30\x00")))
        s.send_direct(1 * MS, 2, b"\x01")
        dg = decode_datagram(s.poll(1 * MS)[0])
        self.assertEqual(dg.ack, 0)
        self.assertEqual(pump(s, 1 * MS, 100 * MS), [])

    def test_only_stream_asks(self):
        """5.3: "A datagram asks for acknowledgement when it holds a
        STREAM message.  Other messages need none"."""
        s = new_server()
        s.recv(0, dgram(0, encode_message(5, b"\x01\x00\x00\x00")))
        self.assertFalse(s._owed)
        self.assertEqual(pump(s, 0, 500 * MS), [])
        s.recv(600 * MS, dgram(1, stream_msg(0, 0, b"")))
        self.assertTrue(s._owed)

    def test_ack_delay_field(self):
        """5.3: "The 'ack delay' field is the time, in milliseconds,
        between the arrival of the datagram numbered 'ack' and the sending
        of this datagram; 255 stands for 255 or more.  The time is sent in
        whole milliseconds; a part of a millisecond is dropped."""
        s = new_server()
        s.recv(0, dgram(0))
        s.send_direct(3999, 2, b"\x01")
        self.assertEqual(decode_datagram(s.poll(3999)[0]).ack_delay, 3)
        s.send_direct(254999, 2, b"\x01")
        self.assertEqual(decode_datagram(s.poll(254999)[0]).ack_delay, 254)
        s.send_direct(255000, 2, b"\x01")
        self.assertEqual(decode_datagram(s.poll(255000)[0]).ack_delay, 255)
        s.send_direct(700 * MS, 2, b"\x01")
        self.assertEqual(decode_datagram(s.poll(700 * MS)[0]).ack_delay, 255)
        # an older datagram does not restart the time of the highest
        s.recv(800 * MS, dgram(5))
        s.recv(810 * MS, dgram(4))
        s.send_direct(812 * MS, 2, b"\x01")
        dg = decode_datagram(s.poll(812 * MS)[0])
        self.assertEqual((dg.ack, dg.ack_delay), (5, 12))

    def test_round_trip_samples(self):
        """5.3: "Each side takes a sample of the round-trip time when an
        'ack' field names, for the first time, a datagram it sent: the
        time since it sent that datagram, less the 'ack delay' unless that
        is 255, in which case no sample is taken.  No sample is taken
        either when the 'ack delay' is longer than the time since the
        datagram was sent ...  A datagram that is acknowledged only by a
        bit of 'ack bits' gives no sample"."""
        s = new_server()
        for i in range(6):
            s.send_direct(i, 2, b"\x01")
            s.poll(i)
        self.assertEqual(s.round_trip_usec, 250 * MS)
        s.recv(40 * MS, dgram(0, ack=(0, 0, 10)))
        self.assertEqual(s._rtt_latest, 30 * MS)
        s.recv(50 * MS, dgram(1, ack=(0, 0, 0)))  # named before
        self.assertEqual(s._rtt_latest, 30 * MS)
        s.recv(60 * MS, dgram(2, ack=(1, 0, 255)))  # 255: no sample
        self.assertEqual(s._rtt_latest, 30 * MS)
        s.recv(70 * MS, dgram(3, ack=(2, 0, 200)))  # longer than the time
        self.assertEqual(s._rtt_latest, 30 * MS)
        s.recv(80 * MS, dgram(4, ack=(4, 1, 0)))  # 3 by a bit only
        self.assertEqual(s._rtt_latest, 80 * MS - 4)
        self.assertTrue(s._sent[3].acked)
        self.assertFalse(s._sent[3].named)

    def test_round_trip_smoothing(self):
        """5.4: "The round-trip time used is the larger of the latest
        sample and a smoothed value ...  The smoothed value starts as the
        first sample, and each later sample moves it one eighth of the way
        to that sample."""
        s = new_server()
        s._sample(80 * MS)
        self.assertEqual(s.round_trip_usec, 80 * MS)
        s._sample(160 * MS)
        self.assertEqual(s._rtt_smoothed, 90 * MS)
        self.assertEqual(s.round_trip_usec, 160 * MS)
        s._sample(40 * MS)
        self.assertEqual(s._rtt_smoothed, 83750)
        self.assertEqual(s.round_trip_usec, 83750)


def stream_times(out):
    return [(t, streams_of(d)) for t, d in out if streams_of(d)]


class Loss(unittest.TestCase):
    def test_lost_when_three_higher_acknowledged(self):
        """5.4: "The sender MUST treat such a datagram as lost, and send
        again the stream bytes it carried that have not been acknowledged
        since (Section 6.4), as soon as ... a datagram whose sequence is
        at least three higher has been acknowledged, counting every
        datagram the sender sent and not only those with stream bytes"."""
        s = new_server()
        s.send_stream(0, 0, 9, b"A" * 10)
        first = s.poll(0)[0]
        self.assertEqual(streams_of(first)[0][:2], (0, 0))
        for i in (1, 2, 3):  # three datagrams with no stream
            s.send_direct(i, 2, b"\x01")
            s.poll(i)
        # sequence 2 acknowledged: two higher, not lost
        s.recv(10 * MS, dgram(0, ack=(2, 0, 0)))
        self.assertEqual(stream_times(pump(s, 10 * MS, 11 * MS)), [])
        # sequence 3 acknowledged: three higher, lost, sent again at once
        s.recv(12 * MS, dgram(1, ack=(3, 0, 0)))
        again = drain(s, 12 * MS)
        self.assertEqual(len(again), 1)
        self.assertEqual(streams_of(again[0]), streams_of(first))

    def test_lost_after_period(self):
        """5.4: lost when "a period P has" gone by "since it was sent,
        where P is nine eighths of the round-trip time plus the peer's
        'ack_delay'"; "before the first sample it is 250 milliseconds".
        "the period for the datagram that carries its stream bytes again
        is twice the period that just ran out, up to two seconds".  4.4:
        "sent again after about 300 milliseconds, then after 600, and so
        on."""
        s = new_server(peer=None)
        s.send_stream(0, 0, 9, b"A" * 10)
        out = stream_times(pump(s, 0, 9 * SEC))
        times = [t for t, _ in out]
        self.assertEqual(times[:6], [0, 306250, 918750, 2143750, 4143750, 6143750])
        for _, content in out:
            self.assertEqual(content, [(0, 0, b"\x09\x0a" + b"A" * 10)])

    def test_period_uses_samples_and_peer_ack_delay(self):
        """5.4: "P is nine eighths of the round-trip time plus the peer's
        'ack_delay'"."""
        peer = dict(WIDE, ack_delay=10)
        s = new_server(peer=peer)
        s.send_direct(0, 2, b"\x01")
        s.poll(0)
        s.recv(80 * MS, dgram(0, ack=(0, 0, 0)))  # sample 80 ms
        s.send_stream(100 * MS, 0, 9, b"A" * 10)
        out = stream_times(pump(s, 100 * MS, 250 * MS))
        self.assertEqual([t for t, _ in out][:2], [100 * MS, 200 * MS])

    def test_acknowledged_since_is_not_sent_again(self):
        """5.4: "send again the stream bytes it carried that have not been
        acknowledged since".  6.4: "A sender keeps every stream byte until
        a datagram that carried it has been acknowledged."""
        s = new_server(peer=None)
        s.send_stream(0, 0, 9, b"A" * 10)
        out = stream_times(pump(s, 0, 400 * MS))
        self.assertEqual(len(out), 2)  # sent, sent again
        # the first datagram is acknowledged late; the second never is
        s.recv(450 * MS, dgram(0, ack=(0, 0, 255)))
        self.assertEqual(s.unacked_offset(0), 12)
        self.assertEqual(stream_times(pump(s, 450 * MS, 8 * SEC)), [])

    def test_doubling_ends_when_acknowledged(self):
        """5.4: "the doubling applies to the whole of P and ends for those
        bytes when they are acknowledged."""
        s = new_server(peer=None)
        s.send_stream(0, 0, 9, b"A" * 10)
        out = stream_times(pump(s, 0, 400 * MS))
        self.assertEqual(len(out), 2)
        seq = s._sent_count - 1
        s.recv(400 * MS, dgram(0, ack=(seq, 0, 255)))
        s.send_stream(500 * MS, 0, 37, b"B" * 10)
        out = stream_times(pump(s, 500 * MS, 900 * MS))
        self.assertEqual([t for t, _ in out], [500 * MS, 500 * MS + 306250])

    def test_period_above_two_seconds(self):
        """5.4: "The doubled period is at most two seconds, unless P as it
        then stands is longer, in which case the period is P."""
        s = new_server()
        s._sample(4 * SEC)
        s.send_stream(0, 0, 9, b"A" * 10)
        out = stream_times(pump(s, 0, 15 * SEC))
        p = 4500 * MS + 25 * MS
        self.assertEqual([t for t, _ in out][:3], [0, p, 2 * p])

    def test_longest_period_of_several(self):
        """5.4: "A datagram that carries again the bytes of several lost
        datagrams takes the longest of their periods."""
        s = new_server()
        s.send_stream(0, 0, 9, b"A" * 10)
        s.poll(0)
        s._flight[0].period = 100 * MS  # as if set under another P
        s.send_stream(50 * MS, 0, 37, b"B" * 10)
        s.poll(50 * MS)
        s._flight[1].period = 50 * MS
        out = stream_times(pump(s, 51 * MS, 100 * MS))
        self.assertEqual(len(out), 1)
        self.assertEqual(out[0][0], 100 * MS)
        self.assertEqual([(m[0], m[1], len(m[2])) for m in out[0][1]], [(0, 0, 12), (0, 12, 12)])  # both, in one
        rec = s._flight[s._sent_count - 1]
        self.assertEqual(rec.period, max(200 * MS, 306250))

    def test_resend_is_cut_to_fit(self):
        """6.4: "it MAY cut them differently".  The bytes sent again are
        the same bytes at the same offsets."""
        s = new_server(peer=None)
        payload = bytes(range(256)) * 2
        s.send_stream(0, 0, 9, payload)
        whole = b"\x09\x80\x04" + payload
        first = streams_of(s.poll(0)[0])
        self.assertEqual(first[0][2], whole[: len(first[0][2])])
        s.send_direct(1, 2, b"\x01" * 100)
        out = stream_times(pump(s, 1, 400 * MS))
        for _, content in out:
            for stream, offset, data in content:
                self.assertEqual(data, whole[offset : offset + len(data)])


def paced_ok(test, sends, rate, burst):
    """5.5: "in any period of T seconds it MUST NOT send more than
    rate * T + B bytes of UDP payload"."""
    for i in range(len(sends)):
        total = 0
        for j in range(i, len(sends)):
            total += sends[j][1]
            span = sends[j][0] - sends[i][0]
            test.assertLessEqual(total * SEC, rate * span + burst * SEC, (sends[i][0], sends[j][0]))


class SizeAndRate(unittest.TestCase):
    def test_not_larger_than_peer_mtu(self):
        """5.5: "A side MUST NOT send a datagram larger than the peer's
        'mtu'."""
        for mtu in (576, 600, 1200, 1392):
            s = new_server(peer=dict(WIDE, mtu=mtu))
            s.recv(0, dgram(0))
            s.send_stream(0, 0, 9, b"H" * 4000)
            s.send_stream(0, 1, 35, b"F" * 4000)
            for i in range(20):
                s.send_direct(0, 2, b"\x01" * (25 * i + 1))
            out = pump(s, 0, 300 * MS)
            self.assertGreater(len(out), 5)
            sizes = [len(d) for _, d in out]
            self.assertLessEqual(max(sizes), mtu)
            self.assertEqual(max(sizes), mtu)  # and it fills them

    def test_pre_hello_size(self):
        """4.5: "Until a side has read the peer's HELLO it MUST NOT send a
        datagram longer than 576 bytes"."""
        c = new_client(peer=None, own={"mtu": 1392})
        c.send_stream(0, 0, 9, b"H" * 4000)
        out = pump(c, 0, 2 * SEC)
        self.assertEqual(max(len(d) for _, d in out), 576)
        c.hello_peer(2 * SEC, dict(WIDE, mtu=1000))
        c.recv(2 * SEC, dgram(0))
        out = pump(c, 2 * SEC, 3 * SEC)
        self.assertEqual(max(len(d) for _, d in out), 1000)

    def test_pre_hello_stream_limit(self):
        """4.5: "nor a stream byte at an offset of 4096 or more"."""
        s = new_server(peer=None)
        s.send_stream(0, 0, 9, b"H" * 4000)
        s.send_stream(0, 0, 37, b"P" * 4000)
        seq = 0
        top = 0
        for now, data in pump(s, 0, 3 * SEC):
            for stream, offset, chunk in streams_of(data):
                top = max(top, offset + len(chunk))
            # the peer acknowledges all of it, so U moves; the limit of
            # 4096 does not
            s.recv(now, dgram(seq, ack=(decode_datagram(data).seq, 0xFFFFFFFF, 0)))
            seq += 1
        self.assertEqual(top, 4096)
        self.assertEqual(s.unacked_offset(0), 4096)

    def test_pre_hello_rate(self):
        """4.5: "and it paces what it sends to 25000 bytes per second."""
        s = new_server(peer=None)
        s.send_stream(0, 0, 9, b"H" * 4000)
        s.send_stream(0, 1, 35, b"F" * 4000)
        for i in range(400):
            s.send_direct(0, 2, b"\x01" * 500)
        out = pump(s, 0, 3 * SEC)
        sends = [(t, len(d)) for t, d in out if decode_datagram(d).messages]
        self.assertGreater(sum(n for _, n in sends), 60000)
        paced_ok(self, sends, 25000, 2500)

    def check_rate(self, rate, mtu, burst, seconds=6):
        s = new_server(peer=dict(WIDE, rate=rate, mtu=mtu))
        s.recv(0, dgram(0))
        s.send_stream(0, 0, 9, b"H" * 60000)
        s.send_stream(0, 1, 35, b"F" * 60000)
        for i in range(50):
            s.send_direct(0, 2, b"\x01" * 300)
        out = pump(s, 0, seconds * SEC)
        sends = [(t, len(d)) for t, d in out if decode_datagram(d).messages]
        paced_ok(self, sends, max(rate, 2500), burst)
        # it does use most of what it may
        self.assertGreater(sum(n for _, n in sends) + mtu, max(rate, 2500) * seconds * 9 // 10)
        return sends

    def test_paced_to_peer_rate(self):
        """5.5: "A side MUST pace what it sends to the peer's 'rate': in
        any period of T seconds it MUST NOT send more than rate * T + B
        bytes of UDP payload, where the burst B is one tenth of the rate
        or two datagrams of the peer's 'mtu', whichever is larger."""
        self.check_rate(2500, 576, 1152)
        self.check_rate(8000, 1200, 2400)
        self.check_rate(40000, 1200, 4000)
        self.check_rate(30000, 576, 3000, seconds=3)

    def test_rate_below_2500(self):
        """4.5: "A receiver reads a value below 2500 as 2500."""
        sends = self.check_rate(100, 576, 1152)
        self.assertGreater(sum(n for _, n in sends), 2500 * 5)

    def test_rate_change(self):
        """4.6: "rate (3): From either side: replaces the sender's
        'rate'."  5.5 holds for the new rate from the change on."""
        s = new_server(peer=dict(WIDE, rate=40000, mtu=1200))
        s.recv(0, dgram(0))
        for i in range(400):
            s.send_direct(0, 2, b"\x01" * 500)
        pump(s, 0, 1 * SEC - 1)
        s.rate(1 * SEC, 5000)
        out = pump(s, 1 * SEC, 5 * SEC)
        sends = [(t, len(d)) for t, d in out if decode_datagram(d).messages]
        paced_ok(self, sends, 5000, 2400)
        self.assertGreater(sum(n for _, n in sends), 15000)

    def test_empty_datagrams_not_held_back(self):
        """5.5: "A datagram that carries no message is not counted against
        the allowance and is never held back by it, so that an
        acknowledgement is not late because of the peer's rate."""
        s = new_server(peer=dict(WIDE, rate=2500, mtu=576))
        s.recv(0, dgram(0))
        for i in range(40):
            s.send_direct(0, 2, b"\x01" * 500)
        pump(s, 0, 100 * MS)  # the burst is used up
        start = 101 * MS
        s.recv(start, dgram(1, stream_msg(0, 0, b"\x30\x00")))
        out = pump(s, start, start + 25 * MS)
        self.assertEqual(len(out), 1)
        dg = decode_datagram(out[0][1])
        self.assertEqual((dg.ack, dg.messages), (1, []))
        self.assertEqual(len(out[0][1]), 14)

    def test_no_more_empty_datagrams_than_received(self):
        """5.5: "A side MUST NOT send more such datagrams than it has
        received datagrams from the peer ...  Only a datagram that was
        received (Section 2) is counted here; a discarded datagram earns
        nothing."""
        s = new_server(own={"ack_delay": 0})
        received = 0
        empties = 0
        now = 0
        for i in range(200):
            now += 3 * MS
            data = dgram(i // 2, stream_msg(0, 0, b"\x30\x00"))
            if s.recv(now, data).status == "ok":  # every second is a
                received += 1  # repeat: discarded
            for _, sent in pump(s, now, now + 2 * MS):
                if not decode_datagram(sent).messages:
                    empties += 1
                self.assertLessEqual(empties, received)
        self.assertEqual(received, 100)
        self.assertGreater(empties, 40)
        # with nothing received, no datagram without a message at all
        quiet = new_server()
        for now, sent in pump(quiet, 0, 20 * SEC):
            self.assertTrue(decode_datagram(sent).messages)

    def test_direct_message_is_never_split(self):
        """5.5: "No message other than the bytes of a stream is split
        across datagrams.  A server that has an EVENT, LEGACY or GAMEDATA
        message too large for one datagram of the client's 'mtu' MUST send
        it inside stream 0."  6.2: "A sender MUST place a message that
        travels directly in a datagram wholly inside that datagram."  The
        model refuses such a message as a direct one."""
        s = new_server(peer=dict(WIDE, mtu=576))
        with self.assertRaises(ValueError):
            s.send_direct(0, 2, b"\x01" * 600)
        s.send_direct(0, 2, b"\x01" * 559)  # 14 + 3 + 559 = 576
        s.send_direct(0, 2, b"\x02" * 300)
        s.send_direct(0, 2, b"\x03" * 300)
        seen = []
        for _, data in pump(s, 0, SEC):
            self.assertLessEqual(len(data), 576)
            seen += [m for m in decode_datagram(data).messages if m[0] == 2]
        self.assertEqual(seen, [(2, b"\x01" * 559), (2, b"\x02" * 300), (2, b"\x03" * 300)])
        s.send_stream(0, 0, 2, b"\x01" * 600)  # inside stream 0 instead

    def test_direct_message_expires(self):
        """A direct message is sent once, or dropped when its time is
        over; it is never sent again (3: "A message travels either
        directly in a datagram, where it can be lost")."""
        s = new_server(peer=dict(WIDE, rate=2500, mtu=576))
        for i in range(10):
            s.send_direct(0, 2, bytes([i]) * 500, expires=500 * MS)
        seen = []
        for now, data in pump(s, 0, 5 * SEC):
            for mtype, body in decode_datagram(data).messages:
                if mtype == 2:
                    self.assertLessEqual(now, 500 * MS)
                    seen.append(body[0])
        self.assertEqual(seen, sorted(set(seen)))
        self.assertTrue(0 < len(seen) < 10)


class IdleAndClosing(unittest.TestCase):
    def test_not_given_up_before_30_seconds(self):
        """5.6: "A side MUST NOT give a connection up for silence until it
        has received nothing for 30 seconds"."""
        for side in ("server", "client"):
            d = Delivery(side, CONN, {}, 0, WIDE)
            d.send_stream(0, 0, 9, b"\x01\x01\x01")
            d.poll(0)
            d.recv(2 * SEC, dgram(0, ack=(0, 0, 0)))
            now = 2 * SEC
            while now < 32 * SEC - 1:
                data, wake = d.poll(now)
                self.assertIsNone(d.ended(), now)
                if wake > now:
                    now = min(wake, 32 * SEC - 1)
            d.poll(32 * SEC - 1)
            self.assertIsNone(d.ended())
            pump(d, 32 * SEC, 100 * SEC)
            self.assertEqual(d.ended().cause, "silence")
            # 5.6: "A side that gives a connection up need not send CLOSE"
            self.assertEqual(pump(d, 100 * SEC, 110 * SEC), [])
            self.assertEqual(d.recv(111 * SEC, dgram(1)).status, "discard")

    def test_a_datagram_restarts_the_wait(self):
        """5.6: "until it has received nothing for 30 seconds": the time
        runs from the last datagram received."""
        s = new_server()
        seq = 0
        for now in range(0, 200 * SEC, 29 * SEC):
            pump(s, max(now - 29 * SEC, 0), now)
            self.assertEqual(s.recv(now, dgram(seq)).status, "ok")
            seq += 1
        self.assertIsNone(s.ended())

    def test_one_datagram_a_second(self):
        """5.6: "A side SHOULD send at least one datagram a second on an
        open connection"."""
        s = new_server()
        s.recv(0, dgram(0))
        times = [t for t, _ in pump(s, 0, 20 * SEC)]
        self.assertGreaterEqual(len(times), 20)
        for a, b in zip([0] + times, times):
            self.assertLessEqual(b - a, SEC)

    def test_client_abandons_after_five_seconds(self):
        """4.4: "A client that has received no datagram from the server
        five seconds after the answer MUST abandon the connection"."""
        c = new_client(peer=None, now=1000)
        c.send_stream(1000, 0, 9, b"\x01\x01\x01")
        out = pump(c, 1000, 5 * SEC + 999)
        self.assertIsNone(c.ended())
        self.assertGreaterEqual(len(out), 4)
        pump(c, 5 * SEC + 1000, 5 * SEC + 1000)
        self.assertEqual(c.ended().cause, "abandoned")
        self.assertEqual(pump(c, 5 * SEC + 1000, 20 * SEC), [])
        # a datagram in time keeps it
        c = new_client(peer=None, now=1000)
        c.send_stream(1000, 0, 9, b"\x01\x01\x01")
        c.poll(1000)
        self.assertEqual(c.recv(4 * SEC, dgram(0)).status, "ok")
        pump(c, 4 * SEC, 20 * SEC)
        self.assertIsNone(c.ended())
        # one that comes after the five seconds is too late
        c = new_client(peer=None, now=0)
        self.assertEqual(c.recv(5 * SEC, dgram(0)).status, "discard")
        self.assertEqual(c.ended().cause, "abandoned")

    def test_client_first_datagram(self):
        """4.5: "The client's first datagram MUST carry the bytes of
        stream 0 from offset zero, which begin its HELLO."  4.4: "A client
        that has received the tokens sends its first datagram at once and
        applies the loss rule of Section 5.4 to it, so the datagram's
        content is sent again after about 300 milliseconds, then after
        600".  Until it has stream 0 bytes the client sends nothing."""
        c = new_client(peer=None)
        c.send_direct(0, 5, b"\x01\x00\x00\x00")
        self.assertEqual(pump(c, 0, 2 * SEC), [])
        c.send_stream(2 * SEC, 0, 9, A2_HELLO_BODY)
        out = pump(c, 2 * SEC, 3 * SEC)
        first = decode_datagram(out[0][1])
        self.assertEqual(out[0][0], 2 * SEC)
        self.assertEqual(first.seq, 0)
        self.assertEqual(first.messages[0][0], 1)
        self.assertEqual(decode_stream_body(first.messages[0][1]), (0, 0, b"\x09\x2d" + A2_HELLO_BODY))
        again = [t - 2 * SEC for t, d in out if streams_of(d)]
        self.assertEqual(again, [0, 306250, 918750])

    def test_close_text_limit(self):
        """5.6: "A sender MUST NOT send a text longer than 255 bytes"."""
        s = new_server()
        with self.assertRaises(ValueError):
            s.close(0, 0, b"x" * 256)
        self.assertIsNone(s.ended())
        s.close(0, 0, b"x" * 255)
        data = s.poll(0)[0]
        self.assertEqual(decode_datagram(data).messages, [(7, b"\x00" + b"x" * 255)])

    def test_close_is_sent_and_nothing_after(self):
        """5.6: "The sender SHOULD send it in three datagrams".  "A side
        that has sent or received CLOSE MUST NOT send anything further on
        the connection."  A.2: "A CLOSE message, reason 6, text 'map
        change': 07 0B 06 6D 61 70 20 63 68 61 6E 67 65"."""
        s = new_server()
        s.recv(0, dgram(0, stream_msg(0, 0, b"\x30\x00")))
        s.send_stream(0, 0, 9, b"H" * 3000)
        s.send_stream(0, 1, 35, b"F" * 3000)
        s.send_direct(0, 2, b"\x01")
        s.close(0, 6, "map change")
        self.assertEqual(s.ended().cause, "closed")
        self.assertEqual(s.ended().reason, 6)
        out = pump(s, 0, 60 * SEC)
        self.assertEqual(len(out), 3)
        for _, data in out:
            self.assertEqual(data[14:], bytes.fromhex("070B066D6170206368616E6765"))
        self.assertEqual(out[0][0], 0)
        self.assertLessEqual(out[2][0], SEC)
        with self.assertRaises(ValueError):
            s.send_stream(SEC, 0, 37, b"")
        with self.assertRaises(ValueError):
            s.send_direct(SEC, 2, b"")
        # a datagram that asks for acknowledgement gets none
        self.assertEqual(s.recv(61 * SEC, dgram(1, stream_msg(0, 2, b"\x30\x00"))).status, "discard")
        self.assertEqual(pump(s, 61 * SEC, 120 * SEC), [])

    def test_nothing_sent_after_close_received(self):
        """5.6: "A side that has sent or received CLOSE MUST NOT send
        anything further on the connection."  "A CLOSE takes effect where
        it stands in its datagram.  The receiver acts on the messages
        before it ... and ignores the messages after it."""
        s = new_server()
        s.send_stream(0, 0, 9, b"H" * 3000)
        s.send_direct(0, 2, b"\x01")
        body = (
            stream_msg(0, 0, b"\x1f\x01\x41")
            + encode_message(7, b"\x00bye")
            + stream_msg(0, 3, b"\x1f\x01\x42")
            + encode_message(5, b"\x01\x00\x00\x00")
        )
        got = s.recv(0, dgram(0, body))
        self.assertEqual(got.status, "ok")
        self.assertEqual(got.messages, [(31, "S0", b"\x41")])
        self.assertEqual(got.delivered, {0: b"\x1f\x01\x41"})
        end = s.ended()
        self.assertEqual((end.cause, end.reason, end.text), ("peer", 0, b"bye"))
        self.assertEqual(pump(s, 0, 60 * SEC), [])

    def test_close_body_reading(self):
        """5.6: "a receiver shows at most the first 255 and closes all the
        same ... the receiver shows the text up to its first zero byte.  A
        receiver reads the reason of a CLOSE whose body does not hold a
        well-formed reason as reason 1, takes the CLOSE to carry no text
        for the user, and does not answer."""
        cases = [
            (b"\x04", (4, b"")),
            (b"\x06map change", (6, b"map change")),
            (b"\x00" + b"y" * 300, (0, b"y" * 255)),
            (b"\x02ab\x00cd", (2, b"ab")),
            (b"", (1, b"")),
            (b"\x80", (1, b"")),
            (b"\x80\x00text", (1, b"")),
        ]
        for body, want in cases:
            self.assertEqual(decode_close_body(body), want)
            s = new_server()
            got = s.recv(0, dgram(0, encode_message(7, body)))
            self.assertEqual(got.status, "ok")
            end = s.ended()
            self.assertEqual((end.cause, end.reason, end.text), ("peer",) + want)
            self.assertEqual(pump(s, 0, 10 * SEC), [])

    def test_client_reads_unknown_reason_as_1(self):
        """5.6: of a client, "It reads a reason it does not know as reason
        1"."""
        c = new_client()
        c.recv(0, dgram(0, encode_message(7, b"\x09later")))
        self.assertEqual(c.ended().reason, 1)
        c = new_client()
        c.recv(0, dgram(0, encode_message(7, b"\x07full")))
        self.assertEqual(c.ended().reason, 7)

    def test_discards_after_closing(self):
        """5.6: "For five seconds after a connection is closed or given
        up, a side MUST discard datagrams that belong to it"."""
        s = new_server()
        s.recv(0, dgram(0))
        s.close(SEC, 0, "")
        for i, now in enumerate((SEC, SEC + 1, 3 * SEC, 6 * SEC - 1)):
            got = s.recv(now, dgram(1 + i, stream_msg(0, 0, b"\x30\x00")))
            self.assertEqual(got.status, "discard")
            self.assertEqual(got.delivered, {})
        self.assertEqual(s.delivered_count(0), 0)
        c = new_client()
        c.recv(0, dgram(0, encode_message(7, b"\x00")))
        self.assertEqual(c.recv(SEC, dgram(1)).status, "discard")

    def test_protocol_error_closes_with_reason_1(self):
        """2: "Protocol error: A fault that ends the connection.  The side
        that finds it MUST close the connection with reason 1 (Section
        5.6)."""
        s = new_server()
        got = s.recv(0, dgram(0, stream_msg(1, 0, b"x")))
        self.assertEqual((got.status, got.reason), ("close", 1))
        end = s.ended()
        self.assertEqual((end.cause, end.reason), ("error", 1))
        out = pump(s, 0, 30 * SEC)
        self.assertEqual(len(out), 3)
        for _, data in out:
            dg = decode_datagram(data)
            self.assertEqual(len(dg.messages), 1)
            self.assertEqual(dg.messages[0][0], 7)
            reason, text = decode_close_body(dg.messages[0][1])
            self.assertEqual(reason, 1)
            self.assertLessEqual(len(text), 255)
            self.assertEqual(dg.ack, 0)

    def test_error_before_close_in_one_datagram(self):
        """5.6: "A protocol error ends the reading of its datagram in the
        same way: the receiver ignores the messages after the fault, a
        CLOSE among them included, and closes with reason 1 as for any
        other protocol error."  The CLOSE after the fault is not acted on:
        the side ends with the fault and sends its own CLOSE."""
        s = new_server()
        body = stream_msg(1, 0, b"x") + encode_message(7, b"\x00")
        got = s.recv(0, dgram(0, body))
        self.assertEqual((got.status, got.reason), ("close", 1))
        end = s.ended()
        self.assertEqual((end.cause, end.reason), ("error", 1))
        out = pump(s, 0, 30 * SEC)
        self.assertEqual(len(out), 3)
        for _, data in out:
            dg = decode_datagram(data)
            self.assertEqual([m[0] for m in dg.messages], [7])
            self.assertEqual(decode_close_body(dg.messages[0][1])[0], 1)
        # the other way round the CLOSE stands first and the fault is
        # among "the messages after it"
        s = new_server()
        body = encode_message(7, b"\x00") + stream_msg(1, 0, b"x")
        self.assertEqual(s.recv(0, dgram(0, body)).status, "ok")
        self.assertEqual(s.ended().cause, "peer")


class Streams(unittest.TestCase):
    def test_sender_keeps_inside_window(self):
        """6.4: "For the sender, let U be the lowest offset of the stream
        that it has not seen acknowledged.  The sender MUST NOT send a
        byte whose offset is U + W or more."""
        s = new_server(peer=dict(WIDE, window=4096))
        s.recv(0, dgram(0))
        s.send_stream(0, 0, 9, b"H" * 4000)
        s.send_stream(0, 0, 37, b"P" * 9000)
        s.send_stream(0, 1, 35, b"F" * 9000)
        out = pump(s, 0, 3 * SEC)
        tops = {0: 0, 1: 0}
        for _, data in out:
            for stream, offset, chunk in streams_of(data):
                tops[stream] = max(tops[stream], offset + len(chunk))
        self.assertEqual(tops, {0: 4096, 1: 4096})
        # acknowledge the first datagram only: U moves by what it carried
        first = decode_datagram(out[0][1])
        carried = {0: 0, 1: 0}
        for stream, offset, chunk in streams_of(out[0][1]):
            self.assertEqual(offset, 0)
            carried[stream] = len(chunk)
        s.recv(3 * SEC, dgram(1, ack=(first.seq, 0, 0)))
        for stream in (0, 1):
            self.assertEqual(s.unacked_offset(stream), carried[stream])
        for _, data in pump(s, 3 * SEC, 6 * SEC):
            for stream, offset, chunk in streams_of(data):
                tops[stream] = max(tops[stream], offset + len(chunk))
                self.assertLess(offset + len(chunk) - 1, carried[stream] + 4096)
        self.assertEqual(tops, {0: carried[0] + 4096, 1: carried[1] + 4096})

    def test_receiver_holds_any_order(self):
        """6.4: "The receiver MUST accept and hold every byte whose offset
        is below D + W, in whatever order it arrives".  2: "Delivered: Of
        a stream byte: received, together with every byte of the same
        stream that has a lower offset."""
        payload = bytes((i * 7 + 3) & 0xFF for i in range(3000))
        stream = b"\x1f\xb8\x17" + payload  # USERINFO, 3000
        pieces = [(o, stream[o : o + 250]) for o in range(0, len(stream), 250)]
        order = list(range(len(pieces)))
        random.Random(5).shuffle(order)
        c_side = new_server(own={"window": 4096})
        delivered = b""
        messages = []
        for seq, index in enumerate(order):
            offset, chunk = pieces[index]
            got = c_side.recv(seq, dgram(seq, stream_msg(0, offset, chunk)))
            self.assertEqual(got.status, "ok")
            delivered += got.delivered.get(0, b"")
            messages += got.messages
            self.assertEqual(delivered, stream[: len(delivered)])
        self.assertEqual(delivered, stream)
        self.assertEqual(messages, [(31, "S0", payload)])
        self.assertEqual(c_side.delivered_count(0), len(stream))

    def test_held_bytes_accepted_without_effect(self):
        """6.4: "and MUST accept bytes it already holds without any
        effect.  It does not compare them with what it holds."""
        s = new_server()
        got = s.recv(0, dgram(0, stream_msg(0, 4, b"CCDD")))
        self.assertEqual((got.status, got.delivered), ("ok", {}))
        # the same offsets again with other bytes, and an overlap
        got = s.recv(1, dgram(1, stream_msg(0, 4, b"xxxx")))
        self.assertEqual((got.status, got.delivered), ("ok", {}))
        got = s.recv(2, dgram(2, stream_msg(0, 2, b"\x00\x00yyzzEE")))
        self.assertEqual((got.status, got.delivered), ("ok", {}))
        got = s.recv(3, dgram(3, stream_msg(0, 0, b"\x30\x08")))
        self.assertEqual(got.status, "ok")
        self.assertEqual(got.delivered, {0: b"\x30\x08\x00\x00CCDDEE"})
        # bytes already delivered, again
        got = s.recv(4, dgram(4, stream_msg(0, 0, b"zzzzzzzzzz")))
        self.assertEqual((got.status, got.delivered, got.messages), ("ok", {}, []))
        self.assertEqual(s.delivered_count(0), 10)
        self.assertIsNone(s.ended())
        # each of them asked for acknowledgement all the same
        self.assertTrue(s._owed)

    def test_byte_beyond_window_is_protocol_error(self):
        """6.4: "A STREAM message with a byte at offset D + W or beyond is
        therefore a protocol error; the receiver MUST NOT drop it
        silently, because its datagram is acknowledged and the bytes would
        never come again."""
        s = new_server(own={"window": 4096})
        got = s.recv(0, dgram(0, stream_msg(0, 4095, b"a")))  # D + W - 1
        self.assertEqual(got.status, "ok")
        got = s.recv(1, dgram(1, stream_msg(0, 4096, b"b")))  # D + W
        self.assertEqual((got.status, got.reason), ("close", 1))
        self.assertEqual(s.ended().cause, "error")
        closes = pump(s, 1, 10 * SEC)
        self.assertEqual(len(closes), 3)
        dg = decode_datagram(closes[0][1])
        self.assertEqual(decode_close_body(dg.messages[0][1])[0], 1)
        self.assertEqual(dg.ack, 1)  # "its datagram is
        #                                         acknowledged"
        # the bound moves with D
        s = new_server(own={"window": 4096})
        s.recv(0, dgram(0, stream_msg(0, 0, b"\x30\x62" + b"p" * 98)))
        self.assertEqual(s.delivered_count(0), 100)
        self.assertEqual(s.recv(1, dgram(1, stream_msg(0, 4195, b"a"))).status, "ok")
        self.assertEqual(s.recv(2, dgram(2, stream_msg(0, 4190, b"a" * 7))).status, "close")

    def test_offset_beyond_64_bits(self):
        """6.4: "A STREAM message whose offset plus the number of its
        bytes is greater than 2^64 - 1 is a protocol error as well"."""
        s = new_server(own={"window": 4294967295})
        got = s.recv(0, dgram(0, stream_msg(0, 2**64 - 2, b"ab")))
        self.assertEqual((got.status, got.reason), ("close", 1))
        self.assertIn(b"2^64", s.ended().text)

    def test_empty_stream_message(self):
        """6.4: "A STREAM message with no byte carries nothing, and is
        accepted at any offset."""
        s = new_server(own={"window": 4096})
        for seq, offset in enumerate((0, 4096, 10**9, 2**64 - 1)):
            got = s.recv(seq, dgram(seq, stream_msg(0, offset, b"")))
            self.assertEqual((got.status, got.delivered), ("ok", {}))
        self.assertIsNone(s.ended())

    def test_other_streams_are_protocol_errors(self):
        """6.4: "Each side sends stream 0; the server also sends stream 1
        ...  A STREAM message for any other stream, the client's stream 1
        included, is a protocol error unless an active extension defines
        that stream."""
        s = new_server()
        self.assertEqual(s.recv(0, dgram(0, stream_msg(1, 0, b"x"))).status, "close")
        for number in (2, 300):
            for d in (new_server(), new_client()):
                self.assertEqual(d.recv(0, dgram(0, stream_msg(number, 0, b"x"))).status, "close")
        c = new_client()
        got = c.recv(0, dgram(0, stream_msg(1, 0, b"\x23\x02ab")))
        self.assertEqual(got.status, "ok")
        self.assertEqual(got.messages, [(35, "S1", b"ab")])
        with self.assertRaises(ValueError):
            c.send_stream(0, 1, 35, b"x")
        with self.assertRaises(ValueError):
            s.send_stream(0, 2, 35, b"x")

    def test_stream_body_faults(self):
        """6.2: "A body that ends before a field the receiver needs is a
        protocol error."  6.1: "Anywhere else a malformed one is a
        protocol error."""
        for body in (b"", b"\x00", b"\x00\x80", b"\x80\x00\x00", b"\x00\x80\x00"):
            s = new_server()
            got = s.recv(0, dgram(0, encode_message(1, body)))
            self.assertEqual((got.status, got.reason), ("close", 1), body)

    def test_acceptance_depends_on_nothing_else(self):
        """6.4: "It MUST NOT make the acceptance of stream bytes depend on
        anything else, such as the progress of loading."  The model has no
        call by which a user could hold acceptance back: a whole window of
        each stream is taken while nothing is done with the messages."""
        c = new_client(own={"window": 8192, "max_message": 8192})
        seq = 0
        for stream, mtype in ((0, 11), (1, 35)):
            body = encode_message(mtype, b"m" * 500)
            data = (body * 20)[:8192]
            for offset in range(0, 8192, 512):
                got = c.recv(seq, dgram(seq, stream_msg(stream, offset, data[offset : offset + 512])))
                self.assertEqual(got.status, "ok")
                seq += 1
            self.assertEqual(c.delivered_count(stream), 8192)

    def test_offsets_run_on(self):
        """6.4: "Stream offsets run for the life of the connection ... a
        byte once sent at an offset is never replaced by another."""
        s = new_server()
        sent = b""
        seen = {}
        seq = 0
        for i in range(30):
            now = i * 20 * MS
            body = bytes([i]) * (i * 13 + 1)
            s.send_stream(now, 0, 37, body)
            sent += encode_message(37, body)
            for _, data in pump(s, now, now + 20 * MS - 1):
                for stream, offset, chunk in streams_of(data):
                    for k, byte in enumerate(chunk):
                        self.assertEqual(seen.setdefault(offset + k, byte), byte)
                if i % 3:  # some are never acknowledged
                    s.recv(now + 1, dgram(seq, ack=(decode_datagram(data).seq, 0, 0)))
                    seq += 1
        pump(s, 600 * MS, 5 * SEC)
        self.assertEqual(bytes(seen[k] for k in range(len(sent))), sent)


class Messages(unittest.TestCase):
    def test_stream_message_over_several_datagrams(self):
        """6.2: "The messages of a stream follow one another in the
        stream's bytes."  6.1: "In a stream, a varint or a message body
        that the bytes delivered so far cut short is not malformed: the
        receiver waits for the rest."""
        body = b"q" * 300
        stream = encode_message(31, body) + encode_message(29, b"\x00say") + encode_message(25, b"\x01")
        s = new_server()
        messages = []
        for seq, offset in enumerate(range(0, len(stream))):
            got = s.recv(seq, dgram(seq, stream_msg(0, offset, stream[offset : offset + 1])))
            self.assertEqual(got.status, "ok")
            messages += got.messages
            if offset < 302:
                self.assertEqual(messages, [])
        self.assertEqual(messages, [(31, "S0", body), (29, "S0", b"\x00say"), (25, "S0", b"\x01")])

    def test_max_message(self):
        """6.2: "A sender MUST NOT send inside a stream a message whose
        body is longer than the receiver's 'max_message'.  A longer one is
        a protocol error.  The receiver finds it as soon as it has read
        the length, without waiting for the body."""
        s = new_server(own={"max_message": 5000})
        got = s.recv(0, dgram(0, stream_msg(0, 0, b"\x1f\x88\x27")))  # 5000
        self.assertEqual(got.status, "ok")
        s = new_server(own={"max_message": 5000})
        got = s.recv(0, dgram(0, stream_msg(0, 0, b"\x1f\x89\x27")))  # 5001
        self.assertEqual((got.status, got.reason), ("close", 1))
        # the sender's side of the rule
        c = new_client(peer=dict(WIDE, max_message=5000))
        c.send_stream(0, 0, 9, b"x" * 5000)
        with self.assertRaises(ValueError):
            c.send_stream(0, 0, 31, b"x" * 5001)

    def test_malformed_varint_in_stream(self):
        """6.1: "Anywhere else a malformed one is a protocol error."""
        for data in (b"\x80\x00", b"\x1f\x80\x00"):
            s = new_server()
            got = s.recv(0, dgram(0, stream_msg(0, 0, data)))
            self.assertEqual((got.status, got.reason), ("close", 1))

    def test_unknown_types(self):
        """6.3: "When the bit is zero the receiver MUST skip the message,
        using its length, and carry on.  When the bit is one the receiver
        cannot carry on without the message: it is a protocol error."
        "A type below 64 that Section 6.5 does not list is one the
        receiver does not implement"."""
        s = new_server()
        body = (
            encode_message(48, b"junk")
            + encode_message(4, b"")
            + encode_message(200, b"abc")
            + stream_msg(0, 0, encode_message(62, b"zz") + encode_message(31, b"\\a\\b") + encode_message(1000, b""))
            + encode_message(5, b"\x01\x00\x00\x00")
        )
        got = s.recv(0, dgram(0, body))
        self.assertEqual(got.status, "ok")
        self.assertEqual(got.messages, [(31, "S0", b"\\a\\b"), (5, "D", b"\x01\x00\x00\x00")])
        for mtype in (43, 63, 65, 201):
            s = new_server()
            got = s.recv(0, dgram(0, encode_message(mtype, b"")))
            self.assertEqual((got.status, got.reason), ("close", 1), mtype)
            s = new_server()
            got = s.recv(0, dgram(0, stream_msg(0, 0, encode_message(mtype, b""))))
            self.assertEqual((got.status, got.reason), ("close", 1), mtype)

    def test_wrong_side_or_place(self):
        """6.5: "A core message that arrives from the wrong side, or in
        the wrong place, is a protocol error."""
        d_ok = [
            ("server", 5),
            ("server", 41),
            ("client", 3),
            ("client", 2),
            ("client", 27),
            ("client", 39),
            ("server", 0),
            ("client", 0),
        ]
        for side, mtype in d_ok:
            d = Delivery(side, CONN, {}, 0, WIDE)
            got = d.recv(0, dgram(0, encode_message(mtype, b"\x01")))
            self.assertEqual(got.status, "ok", (side, mtype))
        d_bad = [
            ("server", 3),
            ("server", 2),
            ("client", 5),
            ("client", 41),
            ("server", 9),
            ("client", 9),
            ("server", 37),
            ("client", 11),
            ("client", 35),
            ("server", 29),
        ]
        for side, mtype in d_bad:
            d = Delivery(side, CONN, {}, 0, WIDE)
            got = d.recv(0, dgram(0, encode_message(mtype, b"\x01")))
            self.assertEqual((got.status, got.reason), ("close", 1), (side, mtype))
        s0_ok = [
            ("server", 9),
            ("client", 9),
            ("server", 25),
            ("server", 41),
            ("client", 11),
            ("client", 2),
            ("client", 37),
        ]
        for side, mtype in s0_ok:
            d = Delivery(side, CONN, {}, 0, WIDE)
            got = d.recv(0, dgram(0, stream_msg(0, 0, encode_message(mtype, b"\x01"))))
            self.assertEqual(got.messages, [(mtype, "S0", b"\x01")])
        s0_bad = [
            ("server", 11),
            ("client", 25),
            ("server", 0),
            ("client", 1),
            ("server", 7),
            ("client", 3),
            ("server", 5),
            ("client", 35),
        ]
        for side, mtype in s0_bad:
            d = Delivery(side, CONN, {}, 0, WIDE)
            got = d.recv(0, dgram(0, stream_msg(0, 0, encode_message(mtype, b"\x01"))))
            self.assertEqual((got.status, got.reason), ("close", 1), (side, mtype))
        c = new_client()
        got = c.recv(0, dgram(0, stream_msg(1, 0, encode_message(9, b""))))
        self.assertEqual(got.status, "close")

    def test_pad_is_ignored(self):
        """6.5: "The body of PAD has no meaning; a receiver ignores it."
        A.2: "00 03 00 00 00"."""
        s = new_server()
        got = s.recv(0, dgram(0, bytes.fromhex("0003000000") + bytes.fromhex("0003FFFFFF")))
        self.assertEqual((got.status, got.messages), ("ok", []))


# ---------------------------------------------------------------------
# Two instances over a scripted link
# ---------------------------------------------------------------------


class Link:
    """A link with scripted faults, driven by a seeded generator."""

    def __init__(self, seed, loss=0, dup=0, delay=10 * MS, jitter=0):
        self.rng = random.Random(seed)
        self.loss = loss  # per cent
        self.dup = dup  # per cent
        self.delay = delay
        self.jitter = jitter
        self.queue = []
        self.count = 0

    def send(self, now, dest, data):
        copies = 1
        if self.rng.randrange(100) < self.loss:
            copies = 0
        elif self.rng.randrange(100) < self.dup:
            copies = 2
        for _ in range(copies):
            when = now + self.delay
            if self.jitter:
                when += self.rng.randrange(self.jitter)
            self.count += 1
            heapq.heappush(self.queue, (when, self.count, dest, data))


class Pair:
    def __init__(self, test, link, client_own=None, server_own=None, exchange_hello=False):
        self.test = test
        self.link = link
        self.own = {
            "client": dict(kpnp.DEFAULTS, **(client_own or {})),
            "server": dict(kpnp.DEFAULTS, **(server_own or {})),
        }
        known = not exchange_hello
        self.side = {
            "client": Delivery("client", CONN, self.own["client"], 0, self.own["server"] if known else None),
            "server": Delivery("server", CONN, self.own["server"], 0, self.own["client"] if known else None),
        }
        self.knows = {"client": known, "server": known}
        self.delivered = {("client", 0): b"", ("server", 0): b"", ("client", 1): b""}
        self.messages = {"client": [], "server": []}
        self.sent = {("client", 0): b"", ("server", 0): b"", ("server", 1): b""}
        self.received = {"client": 0, "server": 0}
        self.empties = {"client": 0, "server": 0}
        self.script = []
        self.exchange_hello = exchange_hello
        self.server_hello = None

    def queue(self, now, name, stream, mtype, body):
        self.script.append((now, len(self.script), name, stream, mtype, body))

    def check_sent(self, name, data):
        """The rules that hold for every datagram."""
        other = kpnp._other(name)
        limit = self.own[other]["mtu"] if self.knows[name] else 576
        self.test.assertLessEqual(len(data), limit)
        dg = decode_datagram(data)
        if not dg.messages:
            self.empties[name] += 1
            self.test.assertLessEqual(self.empties[name], self.received[name])
        for mtype, body in dg.messages:
            if mtype == 1:
                stream, offset, chunk = decode_stream_body(body)
                top = self.side[other].delivered_count(stream) + self.own[other]["window"]
                if not self.knows[name]:
                    top = min(top, 4096)
                self.test.assertLessEqual(offset + len(chunk), top)

    def take(self, now, name, got):
        other = kpnp._other(name)
        self.test.assertNotEqual(got.status, "close", got)
        if got.status == "ok":
            self.received[name] += 1
        for stream, chunk in got.delivered.items():
            self.delivered[(name, stream)] += chunk
        self.messages[name] += got.messages
        if self.exchange_hello:
            for mtype, place, body in got.messages:
                if mtype == 9 and not self.knows[name]:
                    self.side[name].hello_peer(now, self.own[other])
                    self.knows[name] = True
                    if name == "server":
                        # 4.5: "The server sends its HELLO after it has
                        # read the client's."
                        self.send(now, "server", 0, 9, b"\x01\x01\x01")

    def send(self, now, name, stream, mtype, body):
        self.side[name].send_stream(now, stream, mtype, body)
        self.sent[(name, stream)] += encode_message(mtype, body)

    def done(self):
        if self.script or self.link.queue:
            return False
        for (name, stream), data in self.sent.items():
            other = kpnp._other(name)
            if self.delivered[(other, stream)] != data:
                return False
            if self.side[name].unacked_offset(stream) != len(data):
                return False
        return True

    def run(self, until, stop_when_done=True):
        self.script.sort()
        now = 0
        wakes = {"client": 0, "server": 0}
        while now <= until:
            while self.script and self.script[0][0] <= now:
                _, _, name, stream, mtype, body = self.script.pop(0)
                self.send(now, name, stream, mtype, body)
            while self.link.queue and self.link.queue[0][0] <= now:
                _, _, dest, data = heapq.heappop(self.link.queue)
                self.take(now, dest, self.side[dest].recv(now, data))
            for name in ("client", "server"):
                for _ in range(65):
                    data, wake = self.side[name].poll(now)
                    wakes[name] = wake
                    if data is not None:
                        self.check_sent(name, data)
                        self.link.send(now, kpnp._other(name), data)
                    if wake > now:
                        break
                else:
                    self.test.fail("more than 64 polls at one time")
            if stop_when_done and self.done():
                return now
            times = list(wakes.values())
            if self.script:
                times.append(self.script[0][0])
            if self.link.queue:
                times.append(self.link.queue[0][0])
            self.test.assertGreater(min(times), now)
            now = min(times)
        return None

    def check_all_delivered(self):
        for (name, stream), data in self.sent.items():
            other = kpnp._other(name)
            self.test.assertEqual(self.delivered[(other, stream)], data, (name, stream))


def fill(pair, seed, count, largest, spread):
    """Script messages both ways: PARAM and USERINFO or EVENT on stream 0
    and FILEDATA on the server's stream 1.  Answers the messages each
    side is to hand up, in order for each place."""
    rng = random.Random(seed)
    want = {"client": [], "server": []}
    for i in range(count):
        now = rng.randrange(spread)
        for name, stream, mtype in (("client", 0, 31), ("server", 0, 2), ("server", 1, 35)):
            body = bytes(rng.randrange(256) for _ in range(rng.randrange(largest + 1)))
            pair.queue(now, name, stream, mtype, body)
    return want


class Pairs(unittest.TestCase):
    def check_messages(self, pair):
        """Every message sent in a stream is handed up once, in order."""
        for (name, stream), data in pair.sent.items():
            other = kpnp._other(name)
            want = []
            pos = 0
            while pos < len(data):
                mtype, pos = decode_varint(data, pos)
                length, pos = decode_varint(data, pos)
                want.append((mtype, "S%d" % stream, data[pos : pos + length]))
                pos += length
            got = [m for m in pair.messages[other] if m[1] == "S%d" % stream]
            self.assertEqual(got, want)

    def test_clean_link(self):
        """6.4: "A stream is a sequence of bytes that the peer receives
        complete and in order."  A link without faults."""
        pair = Pair(self, Link(1))
        pair.send(0, "client", 0, 9, b"\x01\x01\x01")
        pair.send(0, "server", 0, 9, b"\x01\x01\x01")
        fill(pair, 11, 30, 3000, 2 * SEC)
        self.assertIsNotNone(pair.run(60 * SEC))
        pair.check_all_delivered()
        self.check_messages(pair)

    def test_hello_exchange(self):
        """4.5: before the peer's HELLO is read the limits of 576 bytes,
        offset 4096 and 25000 bytes a second hold; afterwards the peer's
        own.  Both sides start without the other's values."""
        pair = Pair(
            self,
            Link(2, delay=20 * MS),
            client_own={"mtu": 1392, "window": 8192, "ack_delay": 5},
            server_own={"mtu": 700, "window": 4096, "ack_delay": 60},
            exchange_hello=True,
        )
        pair.send(0, "client", 0, 9, b"\x01\x01\x01")
        for i in range(6):
            pair.queue(0, "client", 0, 31, bytes([i]) * 2500)
        for i in range(6):
            pair.queue(100 * MS, "server", 0, 2, bytes([i]) * 3900)
            pair.queue(100 * MS, "server", 1, 35, bytes([i]) * 3900)
        self.assertIsNotNone(pair.run(120 * SEC))
        pair.check_all_delivered()
        self.check_messages(pair)
        self.assertTrue(pair.knows["client"] and pair.knows["server"])

    def test_loss(self):
        """5.4 and 6.4: with one datagram in five lost each way, every
        stream byte is delivered once, in order, both ways."""
        for seed in (3, 4, 5):
            pair = Pair(self, Link(seed, loss=20))
            pair.send(0, "client", 0, 9, b"\x01\x01\x01")
            pair.send(0, "server", 0, 9, b"\x01\x01\x01")
            fill(pair, seed, 20, 2500, 2 * SEC)
            self.assertIsNotNone(pair.run(300 * SEC), seed)
            pair.check_all_delivered()
            self.check_messages(pair)

    def test_reordering_and_duplicates(self):
        """5.3: a repeated datagram is discarded; 6.4: bytes are held "in
        whatever order" they arrive.  A link that delays each datagram by
        a different time and repeats one in five."""
        for seed in (6, 7):
            pair = Pair(self, Link(seed, dup=20, jitter=80 * MS))
            pair.send(0, "client", 0, 9, b"\x01\x01\x01")
            pair.send(0, "server", 0, 9, b"\x01\x01\x01")
            fill(pair, seed, 20, 2500, 2 * SEC)
            self.assertIsNotNone(pair.run(300 * SEC), seed)
            pair.check_all_delivered()
            self.check_messages(pair)

    def test_all_faults_together(self):
        """Loss, reordering and duplication at once."""
        pair = Pair(
            self, Link(8, loss=15, dup=15, jitter=60 * MS), client_own={"ack_delay": 0}, server_own={"ack_delay": 100}
        )
        pair.send(0, "client", 0, 9, b"\x01\x01\x01")
        pair.send(0, "server", 0, 9, b"\x01\x01\x01")
        fill(pair, 8, 25, 2000, 3 * SEC)
        self.assertIsNotNone(pair.run(400 * SEC))
        pair.check_all_delivered()
        self.check_messages(pair)

    def test_message_larger_than_window(self):
        """6.4: "What a receiver holds for a stream is thus bounded by its
        own 'window' and 'max_message'."  Messages of 60000 bytes through
        windows of 4096, with loss."""
        for loss in (0, 10):
            own = {"window": 4096, "rate": 1000000}
            pair = Pair(self, Link(9, loss=loss), client_own=own, server_own=own)
            pair.send(0, "client", 0, 9, b"\x01\x01\x01")
            pair.send(0, "server", 0, 9, b"\x01\x01\x01")
            rng = random.Random(9)
            for name, stream, mtype in (("client", 0, 31), ("server", 0, 2), ("server", 1, 35)):
                for i in range(2):
                    pair.queue(0, name, stream, mtype, bytes(rng.randrange(256) for _ in range(60000)))
            self.assertIsNotNone(pair.run(600 * SEC), loss)
            pair.check_all_delivered()
            self.check_messages(pair)

    def test_close_between_two(self):
        """5.6: "Either side closes a connection with the CLOSE message"
        and "A side that has sent or received CLOSE MUST NOT send anything
        further on the connection."""
        for closer in ("client", "server"):
            other = kpnp._other(closer)
            pair = Pair(self, Link(10))
            pair.send(0, "client", 0, 9, b"\x01\x01\x01")
            pair.send(0, "server", 0, 9, b"\x01\x01\x01")
            pair.run(1 * SEC, stop_when_done=False)
            pair.side[closer].close(1 * SEC + 1, 0, "bye")
            sent = {"client": [], "server": []}
            now = 1 * SEC + 1
            heard = None
            while now < 20 * SEC:
                while pair.link.queue and pair.link.queue[0][0] <= now:
                    _, _, dest, data = heapq.heappop(pair.link.queue)
                    pair.side[dest].recv(now, data)
                    if dest == other and heard is None and pair.side[other].ended() is not None:
                        heard = now
                wakes = []
                for name in ("client", "server"):
                    for _ in range(65):
                        data, wake = pair.side[name].poll(now)
                        if data is not None:
                            sent[name].append((now, data))
                            pair.link.send(now, kpnp._other(name), data)
                        if wake > now:
                            wakes.append(wake)
                            break
                if pair.link.queue:
                    wakes.append(pair.link.queue[0][0])
                now = min(wakes)
            end = pair.side[other].ended()
            self.assertEqual((end.cause, end.reason, end.text), ("peer", 0, b"bye"))
            self.assertEqual(pair.side[closer].ended().cause, "closed")
            closes = [d for _, d in sent[closer]]
            self.assertEqual(len(closes), 3)
            for data in closes:
                self.assertEqual([m[0] for m in decode_datagram(data).messages], [7])
            self.assertEqual([t for t, _ in sent[other] if t >= heard], [])


# ---------------------------------------------------------------------
# The pipe adapter
# ---------------------------------------------------------------------


def read_response(lines):
    status = lines.pop(0)
    params = {}
    while True:
        line = lines.pop(0)
        if line == "end":
            return status, params
        path, _, value = line.partition(" = ")
        params[path] = value


class Adapter(unittest.TestCase):
    def talk(self, text):
        """Start the adapter, give it the requests, read every answer."""
        proc = subprocess.run(
            [sys.executable, "-I", os.path.join(HERE, "testee_xd11.py")],
            input=text.encode("utf-8"),
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            cwd=HERE,
            timeout=60,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(proc.stderr, b"")
        self.assertNotIn(b"\r", proc.stdout)
        lines = proc.stdout.decode("utf-8").split("\n")
        self.assertEqual(lines.pop(), "")
        out = []
        while lines:
            out.append(read_response(lines))
        return out

    def test_hello(self):
        out = self.talk("op hello\nend\n")
        self.assertEqual(out, [("ok", {"testee": '"xd11"', "draft": '"-13"'})])

    def test_empty_input(self):
        self.assertEqual(self.talk(""), [])

    def test_session(self):
        """The exchange "ack-owed-by-delay": a server receives a datagram
        with a STREAM message at 0 and acknowledges it within its
        'ack_delay' (5.3)."""
        text = (
            "op hello\nend\n"
            'op open\nside = "server"\nconn = 0x5E01C2A7\nnow = 0\n'
            "own/ack_delay = 25000\nown/window = 4096\nend\n"
            "op ended\nend\n"
            'op recv\nnow = 0\nbytes = x"40A7C2015E0000 0104 0000 0900"\n'
            "end\n"
            "op poll\nnow = 0\nend\n"
            "op poll\nnow = 12500\nend\n"
            "op poll\nnow = 12500\nend\n"
            "op stats\nend\n"
            "op nonesuch\nend\n"
            "op send\nnow = 13000\nstream = 0\ntype = 9\n"
            'body = x"010101"\nend\n'
            "op poll\nnow = 13000\nend\n"
            'op send\nnow = 13000\ndirect = 1\ntype = 2\nbody = x"01"\n'
            "expires = 20000\nend\n"
            "op poll\nnow = 13000\nend\n"
            "op hello_peer\nnow = 14000\npeer/mtu = 600\npeer/rate = 3000\n"
            "peer/ack_delay = 10\nend\n"
            "op rate\nnow = 14000\nrate = 5000\nend\n"
            'op recv\nnow = 15000\nbytes = x"40A7C2015E0000"\nend\n'
            'op recv\nnow = 15000\nbytes = x"40A7C2015E0100 0103 010041"\n'
            "end\n"
            "op ended\nend\n"
            "op poll\nnow = 15000\nend\n"
            'op recv\nnow = 16000\nbytes = x"40A7C2015E0200"\nend\n'
        )
        out = self.talk(text)
        self.assertEqual(out[0][0], "ok")
        self.assertEqual(out[1], ("ok", {}))
        self.assertEqual(out[2], ("open", {}))
        self.assertEqual(
            out[3], ("ok", {"msg/0/type": "9", "msg/0/place": '"S0"', "msg/0/body": 'x""', "delivered/0": 'x"0900"'})
        )
        self.assertEqual(out[4], ("ok", {"bytes": "none", "wake": "12500"}))
        self.assertEqual(out[5][0], "ok")
        self.assertEqual(out[5][1]["bytes"], 'x"41A7C2015E' + "0000" + "0000" + "00000000" + '0C"')
        self.assertEqual(out[6][1]["bytes"], "none")
        self.assertEqual(out[7], ("unsupported", {}))
        self.assertEqual(out[8], ("unsupported", {}))
        self.assertEqual(out[9], ("ok", {}))
        data = bytes.fromhex(out[10][1]["bytes"][2:-1])
        self.assertEqual(streams_of(data), [(0, 0, b"\x09\x03\x01\x01\x01")])
        self.assertEqual(out[11], ("ok", {}))
        data = bytes.fromhex(out[12][1]["bytes"][2:-1])
        self.assertEqual(decode_datagram(data).messages, [(2, b"\x01")])
        self.assertEqual(out[13], ("ok", {}))
        self.assertEqual(out[14], ("ok", {}))
        self.assertEqual(out[15], ("discard", {}))
        self.assertEqual(out[16][0], "close 1")
        self.assertEqual(out[16][1], {})
        self.assertEqual(out[17][0], "ok")
        self.assertEqual(out[17][1]["cause"], '"error"')
        self.assertEqual(out[17][1]["reason"], "1")
        close = bytes.fromhex(out[18][1]["bytes"][2:-1])
        dg = decode_datagram(close)
        self.assertEqual(dg.messages[0][0], 7)
        self.assertEqual(decode_close_body(dg.messages[0][1])[0], 1)
        self.assertEqual(out[19], ("discard", {}))

    def test_close_and_errors(self):
        text = (
            "op poll\nnow = 0\nend\n"
            "op open\nside = client\nconn = 1\nnow = 0\npeer = none\nend\n"
            'op send\nnow = 0\nstream = 1\ntype = 35\nbody = x"00"\nend\n'
            'op recv\nnow = 0\nbytes = x"40 01 00 00 00 00 00 07 04 06 '
            '62 79 65"\nend\n'
            "op ended\nend\n"
            "op poll\nnow = 0\nend\n"
            'op open\nside = "server"\nconn = 1\nnow = 0\n'
            "peer/window = 4096\nend\n"
            'op close\nnow = 5\nreason = 4\ntext = "kicked"\nend\n'
            "op ended\nend\n"
            "op poll\nnow = 5\nend\n"
        )
        out = self.talk(text)
        self.assertTrue(out[0][0].startswith("error "))
        self.assertEqual(out[1], ("ok", {}))
        self.assertTrue(out[2][0].startswith("error "))
        self.assertEqual(out[3], ("ok", {}))
        self.assertEqual(out[4], ("ok", {"cause": '"peer"', "reason": "6", "text": '"bye"'}))
        self.assertEqual(out[5][1]["bytes"], "none")
        self.assertEqual(out[6], ("ok", {}))
        self.assertEqual(out[7], ("ok", {}))
        self.assertEqual(out[8], ("ok", {"cause": '"closed"', "reason": "4", "text": '"kicked"'}))
        self.assertEqual(out[9][1]["bytes"], 'x"400100000000000707046B69636B6564"')

    def test_interactive(self):
        """One request at a time, each answered and flushed before the
        next is given."""
        proc = subprocess.Popen(
            [sys.executable, "-I", os.path.join(HERE, "testee_xd11.py")],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            cwd=HERE,
        )
        try:

            def ask(text):
                proc.stdin.write(text.encode("utf-8"))
                proc.stdin.flush()
                lines = []
                while not lines or lines[-1] != "end":
                    line = proc.stdout.readline()
                    self.assertTrue(line)
                    lines.append(line.decode("utf-8").rstrip("\r\n"))
                return read_response(lines)

            self.assertEqual(ask("op hello\r\nend\r\n")[0], "ok")
            self.assertEqual(ask('op open\nside = "client"\nconn = 7\nnow = 0\nend\n'), ("ok", {}))
            self.assertEqual(ask("op ended\nend\n"), ("open", {}))
            self.assertEqual(ask('op send\nnow = 0\nstream = 0\ntype = 9\nbody = x"01 01 01"\nend\n'), ("ok", {}))
            status, params = ask("op poll\nnow = 0\nend\n")
            self.assertEqual(params["bytes"], 'x"40070000000000010700000903010101"')
            self.assertEqual(params["wake"], "306250")
            status, params = ask("op poll\nnow = 0\nend\n")
            self.assertEqual(params, {"bytes": "none", "wake": "306250"})
            proc.stdin.close()
            self.assertEqual(proc.wait(timeout=30), 0)
        finally:
            if not proc.stdin.closed:
                proc.stdin.close()
            proc.stdout.close()
            if proc.poll() is None:
                proc.kill()
                proc.wait()


if __name__ == "__main__":
    unittest.main()
