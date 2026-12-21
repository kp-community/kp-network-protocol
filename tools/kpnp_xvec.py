# SPDX-License-Identifier: GPL-2.0-or-later
"""The reader and the checker of the exchange vectors (vectors/README.md, "Exchange vectors").

The reader decodes a datagram's header, its framing and the bodies of STREAM and CLOSE itself, so that a checker never
trusts the testee to describe its own datagrams. The checker has three parts:

    read_datagram(data)         the header and messages of one datagram (Sections 5.1, 6.1, 6.2, 6.4, 5.6)
    matches(datagram, pred)     one predicate of an `expect datagram` step over a decoded datagram
    AlwaysOn                    the rules every datagram a testee sends must keep, whatever the vector asserts
    evaluate(steps, run)        the `expect` steps of a vector over what a run recorded, by meaning and within windows

A run is what the driver (kpnp_vectors.py xcheck) recorded while it fed the vector's steps and polled the testee:
Run.datagrams (time, bytes), Run.recvs and Run.ends. Standard library only.
"""

from typing import NamedTuple

MAX_VARINT_BYTES = 10
CLOSE_REPEAT_US = 5_000_000  # the CLOSE repeats go out no later than five seconds after the first (5.6)
DEFAULT_PEER = {"mtu": 1200, "rate": 25000, "window": 65536, "max_message": 65536, "ack_delay": 25}
PRE_HELLO_MTU = 576  # 4.5: until the peer's HELLO is read
PRE_HELLO_WINDOW_END = 4096  # an absolute offset, not U + 4096


class Malformed(Exception):
    """Bytes that are not what a sender may send, or a datagram that Section 5.1 or 6.2 discards."""


class Message(NamedTuple):
    type: int
    body: bytes


class Datagram(NamedTuple):
    size: int
    flags: int
    conn: int
    seq: int
    ack: int | None  # None when flags bit 0 is clear
    ack_bits: int | None
    ack_delay: int | None
    messages: tuple  # of Message
    streams: tuple  # of (stream, offset, data), one for each STREAM message, in order
    closes: tuple  # of (reason, text), one for each CLOSE message, in order


def read_varint(data, pos):
    """(value, next position) of the varint at data[pos]; Malformed when it is cut short or not in its fewest bytes."""
    value = 0
    for i in range(MAX_VARINT_BYTES):
        if pos + i >= len(data):
            raise Malformed("a varint cut short")
        byte = data[pos + i]
        if i == MAX_VARINT_BYTES - 1 and byte > 1:
            raise Malformed("a varint of more than 64 bits")
        value |= (byte & 0x7F) << (7 * i)
        if not byte & 0x80:
            if i > 0 and byte == 0:
                raise Malformed("a varint not in its fewest bytes")
            return value, pos + i + 1
    raise Malformed("a varint of more than ten bytes")


def read_messages(data, pos):
    """The messages that fill data[pos:] (Section 6.2): Malformed when a type or length is, or a body passes the end."""
    out = []
    while pos < len(data):
        mtype, pos = read_varint(data, pos)
        length, pos = read_varint(data, pos)
        if pos + length > len(data):
            raise Malformed("a body passes the end of the datagram")
        out.append(Message(mtype, bytes(data[pos : pos + length])))
        pos += length
    return out


def read_stream_body(body):
    """(stream, offset, data) of a STREAM body (Section 6.4)."""
    stream, pos = read_varint(body, 0)
    offset, pos = read_varint(body, pos)
    return stream, offset, bytes(body[pos:])


def read_close_body(body):
    """(reason, text) of a CLOSE body: a body with no well-formed reason is reason 1 with no text (Section 5.6)."""
    try:
        reason, pos = read_varint(body, 0)
    except Malformed:
        return 1, b""
    return reason, bytes(body[pos:])


def read_datagram(data, sender=False):
    """The Datagram of data. With sender=True the flags must be what a sender sends (bit 6 one, bits 7, 5 and 1 to 4
    zero); Malformed for any datagram that Section 5.1 or 6.2 discards, and for a STREAM body that has no
    stream number and offset."""
    data = bytes(data)
    if len(data) < 7:
        raise Malformed("shorter than the header")
    flags = data[0]
    if flags & 0xC0 != 0x40:
        raise Malformed("bits 6 and 7 are not as given")
    if sender and flags & 0x3E:
        raise Malformed("a sender sends bits 1 to 5 as zero")
    head = 14 if flags & 1 else 7
    if len(data) < head:
        raise Malformed("shorter than the header")
    conn = int.from_bytes(data[1:5], "little")
    seq = int.from_bytes(data[5:7], "little")
    ack = ack_bits = ack_delay = None
    if flags & 1:
        ack = int.from_bytes(data[7:9], "little")
        ack_bits = int.from_bytes(data[9:13], "little")
        ack_delay = data[13]
    messages = read_messages(data, head)
    streams = tuple(read_stream_body(m.body) for m in messages if m.type == 1)
    closes = tuple(read_close_body(m.body) for m in messages if m.type == 7)
    return Datagram(len(data), flags, conn, seq, ack, ack_bits, ack_delay, tuple(messages), streams, closes)


def acked_sequences(dg):
    """The sequences a datagram acknowledges (Section 5.3), or none when it carries no acknowledgement."""
    if dg.ack is None:
        return []
    out = [dg.ack]
    out += [(dg.ack - 1 - n) & 0xFFFF for n in range(32) if (dg.ack_bits >> n) & 1]
    return out


# ---- the predicates of `expect datagram` --------------------------------------------------------------------------


def covers(dg, stream, first, end):
    """True when the STREAM messages of stream in dg together hold every byte from first to end - 1."""
    spans = sorted((off, off + len(data)) for sid, off, data in dg.streams if sid == stream and data)
    at = first
    for low, high in spans:
        if low <= at < high:
            at = high
    return at >= end


def compare(have, op, want):
    return have == want if op == "=" else have <= want


def matches(dg, pred):
    """Whether the decoded datagram dg satisfies one predicate of the parser's step form (kpnp_vecfmt.parse_pred)."""
    kind = pred[0]
    if kind in ("ack", "ack_bits", "ack_delay"):
        have = getattr(dg, kind)
        return have is not None and compare(have, pred[1], pred[2])
    if kind == "seq":
        return compare(dg.seq, pred[1], pred[2])
    if kind == "msg":
        return any(m.type == pred[1] for m in dg.messages)
    if kind == "flags_has":
        return bool(dg.flags >> pred[1] & 1)
    if kind == "size":
        return dg.size <= pred[2]
    if kind == "stream_covers":
        return covers(dg, pred[1], pred[2], pred[3])
    if kind == "stream_below":
        held = [off + len(data) for sid, off, data in dg.streams if sid == pred[1] and data]
        return bool(held) and max(held) <= pred[2]
    if kind == "close":
        return any(reason == pred[1] for reason, _ in dg.closes)
    if kind == "no_stream":
        return not dg.streams
    if kind == "no_message":
        return not dg.messages
    raise ValueError(f"not a predicate: {pred!r}")


def matches_all(dg, preds):
    return all(matches(dg, p) for p in preds)


# ---- the rules that hold for every datagram a testee sends ----------------------------------------------------------


class AlwaysOn:
    """The always-on rules of Sections 4.5, 5.3, 5.5 and 5.6, kept for one side while a run goes on:

    a datagram within the peer's mtu (576 until its HELLO is read); no stream byte at offset U + W or beyond (4096,
    absolute, until the HELLO is read); nothing after a CLOSE but the datagrams that repeat it, within five seconds of
    the first; nothing at all after the peer's CLOSE was received; and no more datagrams with no message than datagrams
    received. U is what the acknowledgements the run fed back (received) prove acknowledged."""

    def __init__(self, peer=None):
        self.peer = None
        self.set_peer(peer)
        self.found = []
        self.received_count = 0
        self.empty_count = 0
        self.sent_streams = {}  # sequence -> [(stream, offset, end)]
        self.floor = {}  # stream -> U
        self.pending = {}  # stream -> acknowledged (offset, end) spans above U
        self.close_first = None  # (time, the CLOSE message) of the first datagram that carried a CLOSE
        self.peer_closed = False
        self.next_seq = 0

    def set_peer(self, values):
        """The peer's HELLO values reached the side (`hello`, or a setup that names them); None: not read yet."""
        self.peer = None if values is None else {**DEFAULT_PEER, **values}

    def fault(self, when, text):
        self.found.append(f"at {when}: {text}")

    def received(self, when, outcome, data):
        """A datagram fed to the side, with the outcome the testee gave."""
        if outcome == "discard":
            return
        self.received_count += 1
        try:
            dg = read_datagram(data)
        except Malformed:
            return
        for seq in acked_sequences(dg):
            for stream, low, high in self.sent_streams.get(seq, ()):
                self.acknowledge(stream, low, high)
        if outcome == "accept" and dg.closes:
            self.peer_closed = True

    def acknowledge(self, stream, low, high):
        spans = self.pending.setdefault(stream, [])
        spans.append((low, high))
        spans.sort()
        floor = self.floor.get(stream, 0)
        while spans and spans[0][0] <= floor:
            floor = max(floor, spans.pop(0)[1])
        self.floor[stream] = floor

    def limit(self, stream):
        if self.peer is None:
            return PRE_HELLO_WINDOW_END
        return self.floor.get(stream, 0) + self.peer["window"]

    def sent(self, when, data):
        """Checks one datagram the testee sent at time when and returns its Datagram (None when it does not parse)."""
        try:
            dg = read_datagram(data, sender=True)
        except Malformed as err:
            self.fault(when, f"the testee sent a datagram that does not parse ({err})")
            return None
        mtu = PRE_HELLO_MTU if self.peer is None else self.peer["mtu"]
        if dg.size > mtu:
            self.fault(when, f"a datagram of {dg.size} bytes, over the peer's mtu {mtu}")
        for stream, offset, payload in dg.streams:
            if payload and offset + len(payload) > self.limit(stream):
                self.fault(when, f"stream {stream} byte {offset + len(payload) - 1} at or beyond {self.limit(stream)}")
        if dg.seq != self.next_seq:
            self.fault(
                when,
                f"sequence {dg.seq}, where each side numbers its datagrams from zero and adds one: {self.next_seq}",
            )
        self.next_seq = (dg.seq + 1) & 0xFFFF
        self.check_close(when, dg)
        if self.peer_closed:
            self.fault(when, "a datagram sent after the peer's CLOSE was received")
        if not dg.messages:
            self.empty_count += 1
            if self.empty_count > self.received_count:
                self.fault(when, f"{self.empty_count} datagrams with no message and {self.received_count} received")
        self.sent_streams[dg.seq] = [(s, off, off + len(d)) for s, off, d in dg.streams if d]
        return dg

    def check_close(self, when, dg):
        closing = [m for m in dg.messages if m.type == 7]
        if self.close_first is not None:
            first_time, first = self.close_first
            if len(dg.messages) != 1 or dg.messages[0] != first:
                self.fault(when, "a datagram after a CLOSE that is not a repeat of it")
            elif when > first_time + CLOSE_REPEAT_US:
                self.fault(when, "a repeat of the CLOSE more than five seconds after the first")
        elif closing:
            self.close_first = (when, closing[0])


# ---- what a run recorded, and the expect steps --------------------------------------------------------------------


class Recv(NamedTuple):
    time: int
    outcome: str  # accept, discard, close 1
    messages: tuple  # of (type, place, body)
    delivered: dict  # stream -> bytes this datagram made delivered


class Run:
    def __init__(self):
        self.datagrams = []  # (time, bytes, Datagram or None), in the order polled
        self.recvs = []
        self.ends = []  # (time, None while open, else (cause, reason))
        self.faults = []  # the always-on rules broken, and anything else the driver found

    def delivered(self, stream, by):
        return b"".join(r.delivered.get(stream, b"") for r in self.recvs if r.time <= by)

    def state_at(self, when):
        """None while open; else (cause, reason): the last answer of `ended` at or before when ("open" if none yet)."""
        known = [state for t, state in self.ends if t <= when]
        return known[-1] if known else None


def show(pred):
    return " ".join(str(w) for w in pred)


def expect_datagram(step, run):
    window = [dg for t, _, dg in run.datagrams if step["at"] <= t <= step["to"] and dg is not None]
    hit = [dg for dg in window if matches_all(dg, step["preds"])]
    wanted = ", ".join(show(p) for p in step["preds"])
    if step["op"] == "expect_datagram":
        if not hit:
            return f"no datagram from {step['at']} to {step['to']} with {wanted} ({len(window)} polled in the window)"
    elif hit:
        return f"a datagram from {step['at']} to {step['to']} that must not be there ({wanted or 'any'})"
    return None


def expect_delivered(step, run):
    got = run.delivered(step["stream"], step["at"])
    if got != step["data"]:
        have, want = got.hex().upper(), step["data"].hex().upper()
        return f"stream {step['stream']} delivered {have!r} by {step['at']}, wanted {want!r}"
    return None


def expect_message(step, run):
    want = (step["type"], step["place"], step["body"])
    if not any(want == m for r in run.recvs if r.time <= step["at"] for m in r.messages):
        return f"no message {step['type']} in {step['place']} with that body handed up by {step['at']}"
    return None


def expect_ended(step, run):
    state = run.state_at(step["at"])
    if step["cause"] == "open":
        return None if state is None else f"the connection had ended by {step['at']} ({state[0]} {state[1]})"
    want = (step["cause"], step["reason"])
    if state != want:
        have = "open" if state is None else f"ended {state[0]} {state[1]}"
        return f"at {step['at']} the connection is {have}, wanted {want[0]} {want[1]}"
    return None


def expect_count(step, run):
    window = [dg for t, _, dg in run.datagrams if step["at"] <= t <= step["to"] and dg is not None]
    hit = [dg for dg in window if matches_all(dg, step["preds"])]
    have = sum(dg.size for dg in hit) if step["unit"] == "bytes" else len(hit)
    wanted = f"at {step['mode']} {step['n']} {step['unit']}"
    if (step["mode"] == "most" and have > step["n"]) or (step["mode"] == "least" and have < step["n"]):
        return f"from {step['at']} to {step['to']} {have} {step['unit']} were sent, wanted {wanted}"
    return None


def expand(steps):
    """The steps with every repeat written out: copy i of a step is at at + i * every, and a recv copy has the
    sequence of its datagram i higher than the first (modulo 65536; bytes 5 and 6 of the datagram)."""
    out = []
    for step in steps:
        if not step.get("repeat"):
            out.append(step)
            continue
        count, every = step["repeat"]
        for i in range(count):
            copy = {**step, "at": step["at"] + i * every, "to": step["at"] + i * every, "repeat": None}
            if step["op"] == "recv":
                data = bytearray(step["bytes"])
                data[5:7] = ((int.from_bytes(data[5:7], "little") + i) & 0xFFFF).to_bytes(2, "little")
                copy["bytes"] = bytes(data)
            out.append(copy)
    return out


EXPECTS = {
    "expect_count": expect_count,
    "expect_datagram": expect_datagram,
    "expect_no_datagram": expect_datagram,
    "expect_delivered": expect_delivered,
    "expect_message": expect_message,
    "expect_ended": expect_ended,
}


def evaluate(steps, run):
    """The faults of the expect steps over a run, as lines naming the step; empty when all hold."""
    out = []
    for step in steps:
        check = EXPECTS.get(step["op"])
        problem = check(step, run) if check else None
        if problem:
            out.append(f"line {step['line']}: {problem}")
    return out
