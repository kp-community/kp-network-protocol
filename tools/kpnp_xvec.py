# SPDX-License-Identifier: GPL-2.0-or-later
"""The reader and the checker of the exchange vectors (vectors/README.md, "Exchange vectors").

The reader decodes a datagram's header, its framing and the bodies of STREAM and CLOSE itself, so that a checker never
trusts the testee to describe its own datagrams. The checker has three parts:

    read_datagram(data)         the header and messages of one datagram (Sections 5.1, 6.1, 6.2, 6.4, 5.6)
    matches(datagram, pred)     one predicate of an `expect datagram` step over a decoded datagram (a session vector's
                                `snap` and `input` read the head of a SNAP or INPUT body, Sections 8.1 and 10)
    AlwaysOn                    the rules every datagram a testee sends must keep, whatever the vector asserts
    evaluate(steps, run)        the `expect` steps of a vector over what a run recorded, by meaning and within windows

A run is what the driver (kpnp_vectors.py xcheck) recorded while it fed the vector's steps and polled the testee:
Run.datagrams (time, bytes), Run.recvs and Run.ends. For a session vector (vectors/README.md, "Session vectors")
SessionCheck adds the rules of the messages an endpoint sends, read from its stream 0 and its datagrams, and
evaluate_session the expect steps of events and sent messages. Standard library only.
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


SNAP_TYPE = 3
INPUT_TYPE = 5


def read_heads(body, count):
    """The first count varints of a body, or None when they are not all whole and in their fewest bytes."""
    out = []
    pos = 0
    try:
        for _ in range(count):
            value, pos = read_varint(body, pos)
            out.append(value)
    except Malformed:
        return None
    return out


def snap_values(body):
    """The head of a SNAP body (Section 8.1) by the names of the `snap` predicate: level, number, base (the number of
    the base, 0 for none, None for a "base" not below the number, which names no snapshot), tick, part, parts (part + 1
    for the part marked last, else None) and input (the "input" field of part 0, else None); None when the head is
    not whole."""
    head = read_heads(body, 5)
    if head is None:
        return None
    level, number, back, tick, pf = head
    base = 0 if back == 0 else (number - back if back < number else None)
    part = pf >> 1
    with_input = read_heads(body, 6) if part == 0 else None
    return {
        "level": level,
        "number": number,
        "base": base,
        "tick": tick,
        "part": part,
        "parts": part + 1 if pf & 1 else None,
        "input": with_input[5] if with_input is not None else None,
    }


def input_values(body):
    """The head of an INPUT body (Section 10) by the names of the `input` predicate: level, snap, newest, count; None
    when it is not whole."""
    head = read_heads(body, 4)
    return None if head is None else dict(zip(("level", "snap", "newest", "count"), head, strict=True))


MESSAGE_PREDS = {"snap": (SNAP_TYPE, snap_values), "input": (INPUT_TYPE, input_values)}


def message_matches(dg, kind, wanted):
    """Whether a message of the predicate's type in dg has every value wanted, a tuple of (name, value)."""
    mtype, read = MESSAGE_PREDS[kind]
    for m in dg.messages:
        values = read(m.body) if m.type == mtype else None
        if values is not None and all(values[name] == value for name, value in wanted):
            return True
    return False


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
    if kind in MESSAGE_PREDS:
        return message_matches(dg, kind, pred[1])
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
        self.events = []  # session vectors: (time, kind, {name: value}) of every event the testee gave
        self.sent = []  # session vectors: (time, type, body) of every message of the testee's stream 0
        self.sent_in = []  # session vectors: for each of sent, the index in datagrams of the datagram that carried it

    def delivered(self, stream, by):
        return b"".join(r.delivered.get(stream, b"") for r in self.recvs if r.time <= by)

    def state_at(self, when):
        """None while open; else (cause, reason): the last answer of `ended` at or before when ("open" if none yet)."""
        known = [state for t, state in self.ends if t <= when]
        return known[-1] if known else None


def show(pred):
    if pred[0] in MESSAGE_PREDS:
        return f"{pred[0]} " + ", ".join(f"{k} = {v}" for k, v in pred[1]) if pred[1] else pred[0]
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


# ---- session vectors: the endpoint's messages, read from its datagrams ----------------------------------------------

# 6.5: each core type's sender and the places it may travel in (D: directly in a datagram, S0 and S1: in a stream).
CORE_TYPES = {
    0: ("either", ("D",)),
    1: ("either", ("D",)),
    2: ("server", ("D", "S0")),
    3: ("server", ("D",)),
    5: ("client", ("D",)),
    7: ("either", ("D",)),
    9: ("either", ("S0",)),
    11: ("server", ("S0",)),
    13: ("server", ("S0",)),
    15: ("server", ("S0",)),
    17: ("server", ("S0",)),
    19: ("server", ("S0",)),
    21: ("server", ("S0",)),
    23: ("server", ("S0",)),
    25: ("client", ("S0",)),
    27: ("server", ("D", "S0")),
    29: ("client", ("S0",)),
    31: ("client", ("S0",)),
    33: ("client", ("S0",)),
    35: ("server", ("S1",)),
    37: ("either", ("S0",)),
    39: ("server", ("D", "S0")),
    41: ("client", ("D", "S0")),
}
HELLO_TYPE = 9
HELLO_LIMIT_IDS = {2: "mtu", 3: "rate", 4: "window", 5: "max_message", 18: "ack_delay"}  # 4.5, what AlwaysOn uses
STREAM_HELD_MAX = 1 << 24  # the most stream bytes a session check keeps of one side
HEAD_MAX = 2 * MAX_VARINT_BYTES  # the most bytes of a message's type and length


def read_hello_limits(body):
    """The values of a HELLO body that bound what the reader of the HELLO sends (mtu, rate, window, max_message,
    ack_delay), by name; None when the body is not a list of whole parameters with one varint each for those."""
    out = {}
    pos = 0
    try:
        while pos < len(body):
            ident, pos = read_varint(body, pos)
            length, pos = read_varint(body, pos)
            if pos + length > len(body):
                return None
            if ident in HELLO_LIMIT_IDS:
                value, end = read_varint(body, pos)
                if end != pos + length:
                    return None
                out[HELLO_LIMIT_IDS[ident]] = value
            pos += length
    except Malformed:
        return None
    return out


class StreamBytes:
    """One side's stream 0 as its datagrams carried it: the first copy of each byte kept (6.4), and the messages read
    off the front as their bytes become whole, each with the time it became whole."""

    def __init__(self):
        self.held = {}  # offset -> byte
        self.whole = 0  # the bytes from offset 0 on that are all held
        self.read_to = 0  # the offset of the next message to read
        self.messages = []  # (time, type, body)
        self.broken = False  # a type or length that is no varint, or bytes past what a check keeps

    def take(self, offset, data, when):
        """Holds the bytes of one STREAM message; returns the messages they made whole, as (type, body)."""
        if self.broken or offset + len(data) > STREAM_HELD_MAX:
            self.broken = True
            return []
        for i, byte in enumerate(data):
            self.held.setdefault(offset + i, byte)
        while self.whole in self.held:
            self.whole += 1
        return self.read(when)

    def read(self, when):
        new = []
        while not self.broken and self.read_to < self.whole:
            head = bytes(self.held[i] for i in range(self.read_to, min(self.whole, self.read_to + HEAD_MAX)))
            try:
                mtype, pos = read_varint(head, 0)
                length, pos = read_varint(head, pos)
            except Malformed:
                self.broken = len(head) == HEAD_MAX
                return new
            end = self.read_to + pos + length
            if end > self.whole:
                return new
            body = bytes(self.held[i] for i in range(self.read_to + pos, end))
            self.messages.append((when, mtype, body))
            new.append((mtype, body))
            self.read_to = end
        return new


class SessionCheck:
    """The rules every datagram of an endpoint under a session vector must keep: the always-on rules of the delivery
    layer (AlwaysOn), with the peer's values taken from the HELLO the vector feeds, and the rules of the messages it
    sends: its first message on stream 0 is HELLO and it sends no second one (4.5), and every core message it sends is
    one its side sends, in a place 6.5 allows. A client's first datagram carries stream 0 from offset 0 unless it
    carries a CLOSE (4.5)."""

    def __init__(self, side):
        self.side = side
        self.always = AlwaysOn(None)
        self.found = self.always.found
        self.peer_stream = StreamBytes()
        self.own_stream = StreamBytes()
        self.first = True
        self.read = 0  # the messages of the testee's stream 0 judged so far
        self.broken_told = False
        self.datagrams = 0  # the datagrams the testee has sent
        self.carried_in = []  # for each message of own_stream, the index of the datagram that made it whole

    def received(self, when, outcome, data):
        """A datagram fed to the side, with the outcome the testee gave; the peer's HELLO, once whole in an accepted
        datagram, gives the peer's values."""
        self.always.received(when, outcome, data)
        if outcome != "accept":
            return
        try:
            dg = read_datagram(data)
        except Malformed:
            return
        for stream, offset, payload in dg.streams:
            if stream != 0:
                continue
            for mtype, body in self.peer_stream.take(offset, payload, when):
                if mtype == HELLO_TYPE and self.always.peer is None:
                    limits = read_hello_limits(body)
                    if limits is not None:
                        self.always.set_peer(limits)

    def sent(self, when, data):
        """Checks one datagram the testee sent; returns its Datagram (None when it does not parse)."""
        index = self.datagrams
        self.datagrams += 1
        dg = self.always.sent(when, data)
        if dg is None:
            return None
        carries_start = any(stream == 0 and offset == 0 and payload for stream, offset, payload in dg.streams)
        if self.first and self.side == "client" and not dg.closes and not carries_start:
            self.always.fault(when, "the client's first datagram does not carry stream 0 from offset 0")
        self.first = False
        for m in dg.messages:
            self.judge(when, m.type, "D")
        for stream, offset, payload in dg.streams:
            if stream != 0:
                continue
            for mtype, _ in self.own_stream.take(offset, payload, when):
                self.carried_in.append(index)
                self.judge(when, mtype, "S0")
                self.order(when, mtype)
            if self.own_stream.broken and not self.broken_told:
                self.broken_told = True
                self.always.fault(
                    when,
                    "stream 0 cannot be read back: a type or length that is no varint, or more "
                    f"than {STREAM_HELD_MAX} bytes",
                )
        return dg

    def judge(self, when, mtype, place):
        row = CORE_TYPES.get(mtype)
        if row is None:
            return
        sender, places = row
        if sender not in ("either", self.side):
            self.always.fault(when, f"the {self.side} sent message type {mtype}, which only the {sender} sends")
        elif place not in places:
            self.always.fault(when, f"message type {mtype} sent in {place}, where Section 6.5 does not allow it")

    def order(self, when, mtype):
        """One message of stream 0, in stream order: the first is HELLO, and no later one is."""
        first = self.read == 0
        self.read += 1
        if first and mtype != HELLO_TYPE:
            self.always.fault(when, f"the first message on stream 0 is type {mtype}, not HELLO")
        elif not first and mtype == HELLO_TYPE:
            self.always.fault(when, "a second HELLO on stream 0")


def in_window(step, when):
    """A session expect at one time holds "by that time"; one with a window holds "within the window"."""
    if step["to"] == step["at"]:
        return when <= step["at"]
    return step["at"] <= when <= step["to"]


def window_text(step):
    return f"by {step['at']}" if step["to"] == step["at"] else f"from {step['at']} to {step['to']}"


def expect_event(step, run):
    def hit(event):
        when, kind, values = event
        same = all(values.get(k) == v for k, v in step["values"].items())
        return in_window(step, when) and kind == step["kind"] and same

    found = [e for e in run.events if hit(e)]
    shown = ", ".join(f"{k} = {v!r}" for k, v in step["values"].items())
    what = f"event {step['kind']}" + (f" with {shown}" if shown else "")
    if step["op"] == "expect_event" and not found:
        seen = ", ".join(sorted({e[1] for e in run.events if in_window(step, e[0])})) or "none"
        return f"no {what} {window_text(step)} (events: {seen})"
    if step["op"] == "expect_no_event" and found:
        return f"an {what} {window_text(step)}, which must not be there"
    return None


def expect_sent_before(step, run, what):
    """`expect sent ... before datagram: <predicates>`: a datagram that satisfies the predicates is sent in the window,
    and the message is on stream 0 in a datagram no later than the first of them (the message may come before the
    window)."""

    def named(item):
        when, _, dg = item
        return in_window(step, when) and dg is not None and matches_all(dg, step["before"])

    first = next((i for i, item in enumerate(run.datagrams) if named(item)), None)
    if first is None:
        return f"no datagram as the step's before names {window_text(step)}"
    prefix = step["prefix"] or b""
    for (_, mtype, body), index in zip(run.sent, run.sent_in, strict=True):
        if mtype == step["type"] and body.startswith(prefix) and index <= first:
            return None
    return f"no {what} on stream 0 by the first datagram as the step's before names {window_text(step)}"


def expect_sent(step, run):
    prefix = step["prefix"] or b""
    what = f"message type {step['type']}" + (f" beginning {prefix.hex().upper()}" if prefix else "")
    if step.get("before"):
        return expect_sent_before(step, run, what)

    def hit(message):
        when, mtype, body = message
        return in_window(step, when) and mtype == step["type"] and body.startswith(prefix)

    found = [m for m in run.sent if hit(m)]
    if step["op"] == "expect_sent" and not found:
        return f"no {what} sent on stream 0 {window_text(step)}"
    if step["op"] == "expect_not_sent" and found:
        return f"a {what} sent on stream 0 {window_text(step)}, which must not be"
    return None


SESSION_EXPECTS = {
    **EXPECTS,
    "expect_event": expect_event,
    "expect_no_event": expect_event,
    "expect_sent": expect_sent,
    "expect_not_sent": expect_sent,
}


def evaluate_session(steps, run):
    """The faults of the expect steps of a session vector over a run: run.events holds (time, kind, values) and
    run.sent the testee's stream 0 messages as (time, type, body)."""
    out = []
    for step in steps:
        check = SESSION_EXPECTS.get(step["op"])
        problem = check(step, run) if check else None
        if problem:
            out.append(f"line {step['line']}: {problem}")
    return out
