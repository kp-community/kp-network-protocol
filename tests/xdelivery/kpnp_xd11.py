# SPDX-License-Identifier: GPL-2.0-or-later
# ruff: noqa: B007, RUF059, SIM108, UP031
# The rules above are excused for this file: an independent model kept as written.
"""A model of one side's delivery of a Kingpin Network Protocol connection.

Written from the text of KP-RFC 0003 (Kingpin Network Protocol, Version 1).
It covers Section 5.1 (the header and its discard rules), 5.3
(acknowledgement), 5.4 (loss), 5.5 (size and rate), 5.6 (idle connections
and closing), 6.1 (varints), 6.2 (framing), 6.3 (types a receiver does not
know), 6.4 (reliable streams) and the table of 6.5 (who may send what,
where), with the last paragraph of 4.4 and the rules of 4.5 that hold
"Until a side has read the peer's HELLO".

Times are integer microseconds, sizes integer bytes; nothing here reads a
clock, sleeps or opens a socket.  The caller gives the time to every call.

Ids such as G3 or U2 in comments name rows of guesses.md, the list of
points where the text left the choice to this model.
"""

USEC_PER_SEC = 1_000_000
USEC_PER_MSEC = 1_000

# Section 4.5, the parameter table: the defaults of the parameters that
# delivery uses.  "ack_delay" is in milliseconds, as in a HELLO.
DEFAULTS = {
    "mtu": 1200,
    "rate": 25000,
    "window": 65536,
    "max_message": 65536,
    "ack_delay": 25,
}

# Section 4.5: "Until a side has read the peer's HELLO it MUST NOT send a
# datagram longer than 576 bytes, nor a stream byte at an offset of 4096
# or more, and it paces what it sends to 25000 bytes per second."
PRE_HELLO_MTU = 576
PRE_HELLO_STREAM_LIMIT = 4096
PRE_HELLO_RATE = 25000

# G7: the text gives no "max_message" for the time before the peer's
# HELLO is read.  The smallest value a peer can declare is used (4.5:
# "From 4096, so that a HELLO always fits").
PRE_HELLO_MAX_MESSAGE = 4096

# Section 4.5, "rate": "A receiver reads a value below 2500 as 2500."
MIN_RATE = 2500

# Section 5.4: "before the first sample it is 250 milliseconds".
FIRST_RTT_USEC = 250 * USEC_PER_MSEC
# Section 5.4: "twice the period that just ran out, up to two seconds".
BACKOFF_CAP_USEC = 2 * USEC_PER_SEC
# Section 5.4, first rule: "a datagram whose sequence is at least three
# higher has been acknowledged".
REORDER_THRESHOLD = 3

# Section 5.3: "A side that has sent 16384 datagrams since the newest one
# that was acknowledged MUST treat the connection as lost".
LOST_AFTER_DATAGRAMS = 16384
# Section 5.3: "the arrival of the sixteenth datagram it receives after
# that one".
ACK_AFTER_DATAGRAMS = 16

# Section 4.4, last paragraph: "A client that has received no datagram
# from the server five seconds after the answer MUST abandon the
# connection".
CLIENT_ABANDON_USEC = 5 * USEC_PER_SEC

# Section 5.6: "A sender MUST NOT send a text longer than 255 bytes".
CLOSE_TEXT_MAX = 255

# ---------------------------------------------------------------------
# The sender's and the side's own choices.  Each is something the text
# leaves to the implementation; the section that leaves it is cited.
# ---------------------------------------------------------------------

# G15.  Own choice (5.6: "A side MUST NOT give a connection up for silence
# until it has received nothing for 30 seconds ... beyond that, how long
# it waits is its own policy").  Forty seconds keeps clear of the bound.
SILENCE_GIVE_UP_USEC = 40 * USEC_PER_SEC

# G15.  Own choice (5.6: "A side SHOULD send at least one datagram a second
# on an open connection").  A datagram is sent when nothing has been sent
# for this long; nine tenths of a second keeps inside the second.
KEEPALIVE_USEC = 900 * USEC_PER_MSEC

# G4.  Own choice (5.6: "The sender SHOULD send it in three datagrams";
# the text does not say how far apart).  The first goes at once.  C2: the
# second and third are sent although the side "has sent ... CLOSE"; they
# hold the CLOSE and nothing else.
CLOSE_DATAGRAMS = 3
CLOSE_SPACING_USEC = 50 * USEC_PER_MSEC

# G2.  Own choice (5.3: "A side MAY acknowledge sooner or more often").  A
# second datagram that asks for acknowledgement, while one is already
# owed, is answered at once.
ACK_AFTER_ASKING = 2

# G20.  Own choice: no more than this many datagrams are produced for one
# value of the clock; the rest wait INSTANT_REST_USEC.  It spreads a
# burst and bounds the work of one moment.  The allowance of 5.5 is
# kept in any case.
MAX_PER_INSTANT = 32
INSTANT_REST_USEC = 1 * USEC_PER_MSEC

# G18.  What wake() answers when nothing at all is scheduled: a time this
# far ahead.  It is not a protocol value.
FAR_USEC = 3600 * USEC_PER_SEC


def early_ack_delay(limit_usec):
    """G2.  Own choice (5.3: "A side MAY acknowledge sooner or more
    often").

    The acknowledgement that is owed "no later than ... the time
    'ack_delay' ... after that datagram arrived" is sent after half of
    that time, so that a late poll still keeps the bound.
    """
    return limit_usec // 2


def burst_bytes(rate, mtu):
    """Section 5.5: "the burst B is one tenth of the rate or two datagrams
    of the peer's 'mtu', whichever is larger".  G23, own choice of rounding:
    the tenth is rounded down, which only ever sends less.
    """
    return max(rate // 10, 2 * mtu)


def loss_period(rtt_usec, peer_ack_delay_usec):
    """Section 5.4: "P is nine eighths of the round-trip time plus the
    peer's 'ack_delay'".  G23, own choice of rounding: down to a
    microsecond.
    """
    return (9 * rtt_usec) // 8 + peer_ack_delay_usec


def smooth(smoothed_usec, sample_usec):
    """Section 5.4: "each later sample moves it one eighth of the way to
    that sample".  G23, own choice of rounding: the step is rounded down.
    """
    return smoothed_usec + (sample_usec - smoothed_usec) // 8


# ---------------------------------------------------------------------
# Section 6.1: varints
# ---------------------------------------------------------------------


class Cut(Exception):
    """The bytes end inside an item (6.1: "one that the end of the
    datagram cuts short"; in a stream "the receiver waits for the rest")."""


class Malformed(Exception):
    """Section 6.1: "A varint is malformed when it has more than ten
    bytes, when its tenth byte is greater than one, or when it has more
    than one byte and the last is zero."""


def encode_varint(value):
    """Section 6.1: seven bits to a byte, least significant group first,
    top bit set when another byte follows, "the fewest bytes that hold
    the value"."""
    if not 0 <= value < (1 << 64):
        raise ValueError("a varint is an unsigned integer of up to 64 bits")
    out = bytearray()
    while True:
        group = value & 0x7F
        value >>= 7
        if value:
            out.append(group | 0x80)
        else:
            out.append(group)
            return bytes(out)


def decode_varint(data, pos):
    """Read one varint of data at pos; answer (value, next position).
    Raises Cut when the bytes end first, Malformed as 6.1 defines it."""
    value = 0
    for i in range(10):
        if pos + i >= len(data):
            raise Cut()
        byte = data[pos + i]
        if i == 9 and byte > 1:
            # "its tenth byte is greater than one"; a tenth byte with the
            # top bit set would also begin an eleventh.
            raise Malformed()
        value |= (byte & 0x7F) << (7 * i)
        if not byte & 0x80:
            if i > 0 and byte == 0:
                raise Malformed()
            return value, pos + i + 1
    raise Malformed()


def encode_message(mtype, body):
    """Section 6.2: "A message is a type (varint), the length of its body
    in bytes (varint), and the body."""
    return encode_varint(mtype) + encode_varint(len(body)) + bytes(body)


# ---------------------------------------------------------------------
# Section 5.1: the header; Section 6.2: the framing of a datagram
# ---------------------------------------------------------------------

FLAG_ACK = 0x01
FLAG_SEALED = 0x20
FLAG_ONE = 0x40
FLAG_ZERO = 0x80
HEADER_SHORT = 7
HEADER_LONG = 14

TYPE_PAD = 0
TYPE_STREAM = 1
TYPE_CLOSE = 7
TYPE_HELLO = 9


class Discard(Exception):
    """The datagram is one that Section 5.1 discards."""


class Datagram:
    """A decoded datagram: the header fields and the framed messages."""

    __slots__ = (
        "ack",
        "ack_bits",
        "ack_delay",
        "conn",
        "flags",
        "messages",
        "seq",
    )

    def __init__(self, flags, conn, seq, ack, ack_bits, ack_delay, messages):
        self.flags = flags
        self.conn = conn
        self.seq = seq
        self.ack = ack  # None when flags bit 0 is clear
        self.ack_bits = ack_bits
        self.ack_delay = ack_delay
        self.messages = messages  # list of (type, body)


def encode_header(conn, seq, ack=None):
    """Section 5.1.  ack is None or (ack, ack bits, ack delay).  Bit 6 is
    sent as one, bits 1 to 5 and 7 as zero ("a sender MUST send it as
    zero ... MUST send bit 6 as one and bit 7 as zero")."""
    flags = FLAG_ONE | (FLAG_ACK if ack is not None else 0)
    out = bytes([flags]) + conn.to_bytes(4, "little") + (seq & 0xFFFF).to_bytes(2, "little")
    if ack is not None:
        out += (
            (ack[0] & 0xFFFF).to_bytes(2, "little")
            + (ack[1] & 0xFFFFFFFF).to_bytes(4, "little")
            + bytes([min(ack[2], 255)])
        )
    return out


def decode_datagram(data):
    """Decode a datagram by 5.1 and 6.2, or raise Discard.

    Section 5.1: "A receiver MUST discard a datagram that is shorter than
    its header, whose bits 6 and 7 are not as given, whose bit 5 is set
    while no sealing extension is active ... or whose messages are not
    framed as Section 6.2 requires."  The connection identifier is
    answered and left for the caller to compare.
    """
    data = bytes(data)
    if len(data) < HEADER_SHORT:
        raise Discard("shorter than its header")
    flags = data[0]
    if not flags & FLAG_ONE or flags & FLAG_ZERO:
        raise Discard("bits 6 and 7 are not as given")
    if flags & FLAG_SEALED:
        raise Discard("bit 5 is set and no sealing extension is active")
    conn = int.from_bytes(data[1:5], "little")
    seq = int.from_bytes(data[5:7], "little")
    ack = ack_bits = ack_delay = None
    pos = HEADER_SHORT
    if flags & FLAG_ACK:
        if len(data) < HEADER_LONG:
            raise Discard("shorter than its header")
        ack = int.from_bytes(data[7:9], "little")
        ack_bits = int.from_bytes(data[9:13], "little")
        ack_delay = data[13]
        pos = HEADER_LONG
    # Section 6.2: "A receiver MUST read the types and lengths of all the
    # messages of a datagram before it acts on any of them; when a type or
    # length is malformed", or a body runs beyond the end of the datagram,
    # "the whole datagram is discarded".
    messages = []
    while pos < len(data):
        try:
            mtype, pos = decode_varint(data, pos)
            length, pos = decode_varint(data, pos)
        except Cut:
            raise Discard("a type or length is cut short") from None
        except Malformed:
            raise Discard("a type or length is malformed") from None
        if length > len(data) - pos:
            raise Discard("a body runs beyond the end of the datagram")
        messages.append((mtype, data[pos : pos + length]))
        pos += length
    return Datagram(flags, conn, seq, ack, ack_bits, ack_delay, messages)


def decode_stream_body(body):
    """Section 6.4: "Its body is the stream number (varint), the offset of
    its first byte from the start of the stream (varint), and the bytes
    themselves".  Answers (stream, offset, bytes); raises Cut or
    Malformed."""
    stream, pos = decode_varint(body, 0)
    offset, pos = decode_varint(body, pos)
    return stream, offset, bytes(body[pos:])


def encode_stream_body(stream, offset, data):
    return encode_varint(stream) + encode_varint(offset) + bytes(data)


def decode_close_body(body):
    """Section 5.6: "Its body is a reason (varint) and a text for the
    user, which is the rest of the body and can be empty."  "A receiver
    reads the reason of a CLOSE whose body does not hold a well-formed
    reason as reason 1, takes the CLOSE to carry no text".  The text is
    cut to "at most the first 255" bytes and "up to its first zero
    byte".  Answers (reason, text bytes)."""
    try:
        reason, pos = decode_varint(body, 0)
    except (Cut, Malformed):
        return 1, b""
    text = bytes(body[pos : pos + CLOSE_TEXT_MAX])
    zero = text.find(b"\x00")
    if zero >= 0:
        text = text[:zero]
    return reason, text


def encode_close_body(reason, text=b""):
    return encode_varint(reason) + bytes(text)


# ---------------------------------------------------------------------
# Section 6.5: who may send what, where
# ---------------------------------------------------------------------

# type: (name, from, places).  "D" is directly in a datagram, "S0" and
# "S1" inside stream 0 or stream 1.
CORE_TYPES = {
    0: ("PAD", "either", ("D",)),
    1: ("STREAM", "either", ("D",)),
    2: ("EVENT", "server", ("D", "S0")),
    3: ("SNAP", "server", ("D",)),
    5: ("INPUT", "client", ("D",)),
    7: ("CLOSE", "either", ("D",)),
    9: ("HELLO", "either", ("S0",)),
    11: ("LEVEL", "server", ("S0",)),
    13: ("CLASSDEF", "server", ("S0",)),
    15: ("TABLEDEF", "server", ("S0",)),
    17: ("TABLESET", "server", ("S0",)),
    19: ("BASELINE", "server", ("S0",)),
    21: ("MANIFEST", "server", ("S0",)),
    23: ("READY", "server", ("S0",)),
    25: ("ENTER", "client", ("S0",)),
    27: ("LEGACY", "server", ("D", "S0")),
    29: ("COMMAND", "client", ("S0",)),
    31: ("USERINFO", "client", ("S0",)),
    33: ("FILEREQ", "client", ("S0",)),
    35: ("FILEDATA", "server", ("S1",)),
    37: ("PARAM", "either", ("S0",)),
    39: ("GAMEDATA", "server", ("D", "S0")),
    41: ("CEVENT", "client", ("D", "S0")),
}


class ProtocolError(Exception):
    """Section 2: "A fault that ends the connection.  The side that finds
    it MUST close the connection with reason 1"."""


def classify(mtype, sender, place):
    """What a receiver does with a message of this type from this sender
    in this place: "hand" (a core type in its place), "skip", or raises
    ProtocolError.

    Section 6.3: "When the bit is zero the receiver MUST skip the message,
    using its length, and carry on.  When the bit is one the receiver
    cannot carry on without the message: it is a protocol error."
    Section 6.5: "A core message that arrives from the wrong side, or in
    the wrong place, is a protocol error."  No extension is active in
    this model, so every type that the table does not list is one the
    receiver does not implement (G12).
    """
    entry = CORE_TYPES.get(mtype)
    if entry is None:
        if mtype & 1:
            raise ProtocolError("unknown message type %d with the lowest bit set" % mtype)
        return "skip"
    name, origin, places = entry
    if origin != "either" and origin != sender:
        raise ProtocolError("%s from the wrong side" % name)
    if place not in places:
        raise ProtocolError("%s in the wrong place" % name)
    return "hand"


# ---------------------------------------------------------------------
# Intervals: sorted lists of disjoint [start, end) ranges
# ---------------------------------------------------------------------


def interval_add(ivs, start, end):
    """Add [start, end) to the sorted disjoint list ivs, merging."""
    if start >= end:
        return
    out = []
    placed = False
    for a, b in ivs:
        if b < start:
            out.append((a, b))
        elif end < a:
            if not placed:
                out.append((start, end))
                placed = True
            out.append((a, b))
        else:
            start = min(start, a)
            end = max(end, b)
    if not placed:
        out.append((start, end))
    ivs[:] = out


def interval_holes(ivs, start, end):
    """The parts of [start, end) that ivs does not cover."""
    out = []
    at = start
    for a, b in ivs:
        if b <= at:
            continue
        if a >= end:
            break
        if a > at:
            out.append((at, a))
        at = max(at, b)
        if at >= end:
            break
    if at < end:
        out.append((at, end))
    return out


# ---------------------------------------------------------------------
# One stream, receiving (Section 6.4)
# ---------------------------------------------------------------------


class _RxStream:
    def __init__(self):
        self.delivered = 0  # D: "the number of bytes of the stream
        #                             delivered ... the lowest offset not
        #                             yet delivered"
        self.have = []  # held ranges above D
        self.store = bytearray()  # the bytes from offset D on
        self.unread = bytearray()  # delivered bytes not yet read as
        #                             messages

    def accept(self, offset, data):
        """Hold the bytes; answer the bytes that this makes delivered.

        Section 6.4: the receiver "MUST accept and hold every byte whose
        offset is below D + W, in whatever order it arrives, and MUST
        accept bytes it already holds without any effect.  It does not
        compare them with what it holds."  The caller has checked the
        window.
        """
        end = offset + len(data)
        start = max(offset, self.delivered)
        if start >= end:
            return b""
        need = end - self.delivered
        if len(self.store) < need:
            self.store.extend(bytes(need - len(self.store)))
        for a, b in interval_holes(self.have, start, end):
            self.store[a - self.delivered : b - self.delivered] = data[a - offset : b - offset]
        interval_add(self.have, start, end)
        if self.have[0][0] != self.delivered:
            return b""
        upto = self.have.pop(0)[1]
        count = upto - self.delivered
        out = bytes(self.store[:count])
        del self.store[:count]
        self.delivered = upto
        self.unread += out
        return out


# ---------------------------------------------------------------------
# One stream, sending (Sections 5.4 and 6.4)
# ---------------------------------------------------------------------


class _TxStream:
    def __init__(self, number):
        self.number = number
        self.unacked = 0  # U: "the lowest offset of the stream
        #                             that it has not seen acknowledged"
        self.buf = bytearray()  # the bytes from offset U on
        self.end = 0  # offset after the last byte queued
        self.next_new = 0  # lowest offset never sent
        self.acked = []  # acknowledged ranges above U
        self.again = []  # (start, end, hint): bytes to send
        #                             again; hint is None or the period
        #                             the next datagram is to double from

    def append(self, data):
        self.buf += data
        self.end += len(data)

    def read(self, start, count):
        at = start - self.unacked
        return bytes(self.buf[at : at + count])

    def mark_acked(self, start, end):
        """Section 6.4: "A sender keeps every stream byte until a datagram
        that carried it has been acknowledged."""
        start = max(start, self.unacked)
        if start >= end:
            return
        interval_add(self.acked, start, end)
        kept = []
        for a, b, hint in self.again:
            for c, d in interval_holes([(start, end)], a, b):
                kept.append((c, d, hint))
        self.again = kept
        if self.acked[0][0] <= self.unacked:
            upto = self.acked.pop(0)[1]
            del self.buf[: upto - self.unacked]
            self.unacked = upto

    def mark_lost(self, start, end, hint):
        """Section 5.4: "send again the stream bytes it carried that have
        not been acknowledged since"."""
        start = max(start, self.unacked)
        if start >= end:
            return
        queued = [(a, b) for a, b, _ in self.again]
        for a, b in interval_holes(self.acked, start, end):
            for c, d in interval_holes(queued, a, b):
                self.again.append((c, d, hint))
        self.again.sort(key=lambda item: item[0])

    def mark_sent(self, start, end):
        kept = []
        for a, b, hint in self.again:
            for c, d in interval_holes([(start, end)], a, b):
                kept.append((c, d, hint))
        self.again = kept
        if end > self.next_new:
            self.next_new = end


class _Sent:
    """What a sender remembers of one datagram it sent."""

    __slots__ = (
        "acked",
        "backed",
        "named",
        "number",
        "period",
        "segs",
        "time",
    )

    def __init__(self, number, time, segs, period, backed):
        self.number = number  # the count of datagrams before it; the
        #                             sequence on the wire is its low 16 bits
        self.time = time
        self.segs = segs  # (stream, start, end) carried
        self.period = period  # the period of 5.4 for this datagram
        self.backed = backed  # the period was a doubled one
        self.acked = False
        self.named = False  # an "ack" field has named it


class Received:
    """What recv() answers.

    status: "ok" (the datagram was received), "discard" (5.1: "A
        discarded datagram has no effect at all"), or "close" (this side
        found a protocol error in it and closes with the reason given).
    messages: (type, place, body) for each message handed up, in order;
        place is "D", "S0" or "S1" as in the table of 6.5.
    delivered: stream number -> the bytes that this datagram made
        delivered (Section 2, "Delivered").

    G16: every message of a core type is handed up but PAD, STREAM and
    CLOSE, which delivery uses itself; HELLO and PARAM are handed up
    unread.  A skipped message is not handed up.  G17: with "close" the
    messages and bytes that came before the fault are still answered.
    """

    def __init__(self, status):
        self.status = status
        self.reason = None
        self.messages = []
        self.delivered = {}

    def __repr__(self):
        return "Received(%r, reason=%r, messages=%r, delivered=%r)" % (
            self.status,
            self.reason,
            self.messages,
            self.delivered,
        )


class Ended:
    """How a connection ended.  cause is one of:

    "closed"     this side closed it with close() (reason and text as
                 given to close()).
    "peer"       a CLOSE from the peer was received (reason and text as
                 read by 5.6).
    "error"      this side found a protocol error and closed with
                 reason 1 (the text says what it found).
    "lost"       5.3: 16384 datagrams sent since the newest that was
                 acknowledged (no reason).
    "silence"    5.6: given up after a silence (no reason).
    "abandoned"  4.4: a client that received no datagram within five
                 seconds of the server's answer (no reason).

    G18: the words are this model's own; reason is None where no CLOSE
    gave one.
    """

    def __init__(self, cause, reason, text):
        self.cause = cause
        self.reason = reason
        self.text = text

    def __repr__(self):
        return "Ended(%r, %r, %r)" % (self.cause, self.reason, self.text)


def _other(side):
    return "server" if side == "client" else "client"


class Delivery:
    """One side's delivery of a connection.

    side: "client" or "server".  conn: the connection identifier as a
    number (5.1).  own: this side's HELLO values by the names of 4.5
    ("mtu", "rate", "window", "max_message", "ack_delay"; absent ones
    have their defaults).  now: the time the connection begins to exist
    for this side: for a client, the time it received the server's
    answer (4.4).  peer: the peer's HELLO values when they are already
    known, else None, and hello_peer() gives them later.
    """

    def __init__(self, side, conn, own=None, now=0, peer=None):
        if side not in ("client", "server"):
            raise ValueError("side is client or server")
        self.side = side
        self.conn = conn & 0xFFFFFFFF
        self.own = dict(DEFAULTS)
        self.own.update(own or {})
        self._peer = None
        self._opened = now
        self._now = now
        self._end = None

        # receiving (5.3)
        self._rx_count = 0  # datagrams received (Section 2)
        self._rx_high = 0  # H, the highest sequence received
        self._rx_high_time = now
        self._rx_mask = 0  # bit k: sequence H - k was received
        self._last_heard = now
        self._owed = False  # an acknowledgement is owed
        self._owed_since = now
        self._owed_count = 0  # datagrams received after the first
        self._owed_asking = 0  # of them and it, those that ask
        self._ack_due = now
        self._rx = {0: _RxStream(), 1: _RxStream()}

        # sending
        self._sent_count = 0  # datagrams sent; also the next number
        self._sent = {}  # number -> _Sent, the last 16385
        self._flight = {}  # number -> _Sent with stream bytes,
        #                             neither acknowledged nor lost
        self._newest_acked = None
        self._empties = 0  # datagrams sent with no message
        self._last_send = None
        self._alive_since = None
        self._tx = {0: _TxStream(0), 1: _TxStream(1)}
        self._direct = []  # [encoded message, expires or None]
        self._hello_end = None  # offset after this side's HELLO
        self._hello_sent = False
        self._rtt_latest = None
        self._rtt_smoothed = None

        # the allowance of 5.5, in bytes times a million
        self._rate = PRE_HELLO_RATE
        self._tokens = burst_bytes(PRE_HELLO_RATE, PRE_HELLO_MTU) * USEC_PER_SEC
        self._tokens_time = now

        # closing (5.6)
        self._close_left = 0
        self._close_at = now
        self._close_message = b""

        self._instant = now
        self._instant_count = 0

        if peer is not None:
            self.hello_peer(now, peer)

    # -- small readers --------------------------------------------------

    @property
    def sequence_wraps(self):
        """Section 5.3: "Each side keeps a count of how often its sequence
        has wrapped"."""
        return max(self._sent_count - 1, 0) >> 16

    @property
    def round_trip_usec(self):
        """Section 5.4: "The round-trip time used is the larger of the
        latest sample and a smoothed value; before the first sample it is
        250 milliseconds."""
        if self._rtt_latest is None:
            return FIRST_RTT_USEC
        return max(self._rtt_latest, self._rtt_smoothed)

    def delivered_count(self, stream):
        """D of 6.4 for a stream this side receives."""
        return self._rx[stream].delivered

    def unacked_offset(self, stream):
        """U of 6.4 for a stream this side sends."""
        return self._tx[stream].unacked

    def _size_limit(self):
        # 5.5: "A side MUST NOT send a datagram larger than the peer's
        # 'mtu'"; 4.5: not "longer than 576 bytes" before the HELLO.
        return PRE_HELLO_MTU if self._peer is None else self._peer["mtu"]

    def _effective_rate(self):
        return PRE_HELLO_RATE if self._peer is None else self._rate

    def _burst(self):
        # G5: before the peer's HELLO the burst is counted with the
        # smallest "mtu" a peer can declare.
        return burst_bytes(self._effective_rate(), self._size_limit())

    def _peer_ack_delay_usec(self):
        # 5.3: "until a side has read the peer's HELLO it takes the peer's
        # to be the default".
        if self._peer is None:
            return DEFAULTS["ack_delay"] * USEC_PER_MSEC
        return self._peer["ack_delay"] * USEC_PER_MSEC

    def _own_ack_delay_usec(self):
        # 5.3: "Until a side has sent its HELLO its 'ack_delay' is the
        # default".
        if not self._hello_sent:
            return DEFAULTS["ack_delay"] * USEC_PER_MSEC
        return self.own["ack_delay"] * USEC_PER_MSEC

    def _stream_limit(self, tx):
        # 6.4: "The sender MUST NOT send a byte whose offset is U + W or
        # more."  4.5: no "stream byte at an offset of 4096 or more"
        # before the peer's HELLO is read.
        if self._peer is None:
            return PRE_HELLO_STREAM_LIMIT
        return tx.unacked + self._peer["window"]

    def _refill(self, now):
        if now > self._tokens_time:
            cap = self._burst() * USEC_PER_SEC
            self._tokens = min(cap, self._tokens + self._effective_rate() * (now - self._tokens_time))
            self._tokens_time = now

    def _token_time(self, now, size):
        """The earliest time at which size bytes are within the allowance
        (5.5: "in any period of T seconds it MUST NOT send more than
        rate * T + B bytes")."""
        need = size * USEC_PER_SEC - self._tokens
        if need <= 0:
            return now
        rate = self._effective_rate()
        return now + (need + rate - 1) // rate

    def _enter(self, now):
        if now > self._now:
            self._now = now
        self._refill(self._now)
        return self._now

    def _finish(self, cause, reason, text):
        if self._end is None:
            self._end = Ended(cause, reason, text)

    # -- the calls ------------------------------------------------------

    def ended(self):
        """None while the connection is open, else an Ended."""
        return self._end

    def hello_peer(self, now, peer):
        """The peer's HELLO values reach delivery (names as in 4.5).  From
        here on the peer's "mtu", "rate", "window", "max_message" and
        "ack_delay" hold in place of the values of 4.5's last rule."""
        now = self._enter(now)
        values = dict(DEFAULTS)
        for name in DEFAULTS:
            if name in peer and peer[name] is not None:
                values[name] = peer[name]
        self._peer = values
        self._set_rate(values["rate"])
        # 5.5: "No message other than the bytes of a stream is split
        # across datagrams."  A direct message queued earlier that cannot
        # fit one datagram of the peer's "mtu" can never be sent, and is
        # dropped (G10).
        self._direct = [item for item in self._direct if HEADER_LONG + len(item[0]) <= values["mtu"]]

    def rate(self, now, rate):
        """The peer changed its "rate" (4.6: "rate (3): From either side:
        replaces the sender's 'rate'")."""
        # G25: before the peer's HELLO the value is kept, and 25000 holds
        # until hello_peer(), which brings the HELLO's own "rate".
        self._enter(now)
        self._set_rate(rate)

    def _set_rate(self, rate):
        # 4.5: "A receiver reads a value below 2500 as 2500."
        self._rate = max(rate, MIN_RATE)
        # G6: what is saved of the old allowance is cut to the new burst.
        self._tokens = min(self._tokens, self._burst() * USEC_PER_SEC)

    def send_stream(self, now, stream, mtype, body):
        """Queue one message on a stream this side sends (6.4)."""
        self._enter(now)
        if self._end is not None:
            raise ValueError("the connection has ended")
        if stream != 0 and not (stream == 1 and self.side == "server"):
            # 6.4: "Each side sends stream 0; the server also sends
            # stream 1."
            raise ValueError("this side does not send stream %r" % (stream,))
        # G19: the type is the caller's affair; who may send which type
        # where (6.3, 6.5) is checked on the receiving side only.
        body = bytes(body)
        limit = PRE_HELLO_MAX_MESSAGE if self._peer is None else self._peer["max_message"]
        if len(body) > limit:
            # 6.2: "A sender MUST NOT send inside a stream a message whose
            # body is longer than the receiver's 'max_message'."  (G7)
            raise ValueError("the body is longer than the receiver's max_message")
        tx = self._tx[stream]
        encoded = encode_message(mtype, body)
        if tx.end + len(encoded) > (1 << 64) - 1:
            # 6.4: "the byte at offset 2^64 - 1 is never sent".
            raise ValueError("the stream is full")
        if stream == 0 and self._hello_end is None and tx.end == 0 and mtype == TYPE_HELLO:
            # 4.5: "The first message each side sends on stream 0
            # (Section 6.4) is HELLO."  (G8)
            self._hello_end = len(encoded)
        tx.append(encoded)

    def send_direct(self, now, mtype, body, expires=None):
        """Queue one message to travel directly in a datagram.  It is sent
        once, in the first datagram with room for it; when expires is
        given and the time is later than that, it is dropped unsent."""
        self._enter(now)
        if self._end is not None:
            raise ValueError("the connection has ended")
        encoded = encode_message(mtype, bytes(body))
        if self._peer is not None and HEADER_LONG + len(encoded) > self._peer["mtu"]:
            # 5.5: "No message other than the bytes of a stream is split
            # across datagrams.  A server that has an EVENT, LEGACY or
            # GAMEDATA message too large for one datagram of the client's
            # 'mtu' MUST send it inside stream 0."
            raise ValueError("the message is too large for one datagram of the peer's mtu")
        self._direct.append([encoded, expires])

    def close(self, now, reason, text=b""):
        """Close the connection with a CLOSE message (5.6)."""
        now = self._enter(now)
        if isinstance(text, str):
            text = text.encode("utf-8")
        text = bytes(text)
        if len(text) > CLOSE_TEXT_MAX:
            # 5.6: "A sender MUST NOT send a text longer than 255 bytes".
            # G24: a longer text is refused, not cut.
            raise ValueError("a CLOSE text is at most 255 bytes")
        if self._end is not None:
            return
        self._finish("closed", reason, text)
        self._begin_close(now, reason, text)

    def _begin_close(self, now, reason, text):
        self._close_message = encode_message(TYPE_CLOSE, encode_close_body(reason, text))
        self._close_left = CLOSE_DATAGRAMS
        self._close_at = now

    # -- receiving ------------------------------------------------------

    def recv(self, now, data):
        """Take one datagram from the peer; answers a Received."""
        now = self._enter(now)
        if (
            self._end is None
            and self.side == "client"
            and self._rx_count == 0
            and now - self._opened >= CLIENT_ABANDON_USEC
        ):
            # 4.4: "A client that has received no datagram from the server
            # five seconds after the answer MUST abandon the connection".
            # G22: a first datagram that arrives at five seconds exactly is
            # too late.
            self._finish("abandoned", None, b"")
        if self._end is not None:
            # 5.6: "For five seconds after a connection is closed or given
            # up, a side MUST discard datagrams that belong to it".  This
            # model goes on discarding after the five seconds (G14).
            return Received("discard")
        try:
            dg = decode_datagram(data)
        except Discard:
            return Received("discard")
        if dg.conn != self.conn:
            # 5.1: "whose connection identifier is not that of the
            # connection".
            return Received("discard")
        # 5.3: "A side MUST discard, as Section 5.1 describes, a datagram
        # whose sequence it has received before, and one whose sequence is
        # more than 32 older than H".
        ahead = 0
        back = 0
        if self._rx_count:
            ahead = (dg.seq - self._rx_high) & 0xFFFF
            if not 1 <= ahead <= 32767:
                ahead = 0
                back = (self._rx_high - dg.seq) & 0xFFFF
                if back > 32 or (self._rx_mask >> back) & 1:
                    return Received("discard")
        # The datagram is received (Section 2).  G13: its size is not
        # compared with this side's own "mtu"; 5.1 does not list that
        # among the reasons to discard.
        if self._rx_count == 0:
            self._rx_high = dg.seq
            self._rx_high_time = now
            self._rx_mask = 1
        elif ahead:
            self._rx_high = dg.seq
            self._rx_high_time = now
            self._rx_mask = ((self._rx_mask << ahead) | 1) & ((1 << 33) - 1)
        else:
            self._rx_mask |= 1 << back
        self._rx_count += 1
        self._last_heard = now
        if self._alive_since is None:
            self._alive_since = now

        # 5.3: "the arrival of the sixteenth datagram it receives after
        # that one, whatever those datagrams hold".
        if self._owed:
            self._owed_count += 1
            if self._owed_count >= ACK_AFTER_DATAGRAMS:
                self._ack_due = min(self._ack_due, now)
        # 5.3: "A datagram asks for acknowledgement when it holds a STREAM
        # message."
        if any(mtype == TYPE_STREAM for mtype, _ in dg.messages):
            if not self._owed:
                self._owed = True
                self._owed_since = now
                self._owed_count = 0
                self._owed_asking = 1
                self._ack_due = now + early_ack_delay(self._own_ack_delay_usec())
            else:
                self._owed_asking += 1
                if self._owed_asking >= ACK_AFTER_ASKING:
                    self._ack_due = min(self._ack_due, now)

        if dg.ack is not None:
            self._on_ack(now, dg.ack, dg.ack_bits, dg.ack_delay)

        result = Received("ok")
        sender = _other(self.side)
        for index, (mtype, body) in enumerate(dg.messages):
            try:
                if classify(mtype, sender, "D") == "skip":
                    continue
                if mtype == TYPE_PAD:
                    # 6.5: "The body of PAD has no meaning; a receiver
                    # ignores it."
                    continue
                if mtype == TYPE_STREAM:
                    self._on_stream(body, sender, result)
                elif mtype == TYPE_CLOSE:
                    # 5.6: "A CLOSE takes effect where it stands in its
                    # datagram.  The receiver acts on the messages before
                    # it ... and ignores the messages after it."
                    reason, text = decode_close_body(body)
                    if self.side == "client" and reason > 7:
                        # 5.6: a client "reads a reason it does not know
                        # as reason 1" (U6).
                        reason = 1
                    # U9: recv() answers "ok" for it; ended() tells.
                    self._finish("peer", reason, text)
                    break
                else:
                    result.messages.append((mtype, "D", body))
            except ProtocolError as fault:
                result.status = "close"
                result.reason = 1
                text = ("protocol error: %s" % fault).encode("ascii", "replace")
                text = text[:CLOSE_TEXT_MAX]
                self._finish("error", 1, text)
                # 5.6, Draft -13: "A protocol error ends the reading of
                # its datagram ... a CLOSE among them included, and closes
                # with reason 1": a CLOSE after the fault is not acted on.
                self._begin_close(now, 1, text)
                break
        return result

    def _on_stream(self, body, sender, result):
        try:
            stream, offset, data = decode_stream_body(body)
        except (Cut, Malformed):
            # 6.1: "Anywhere else a malformed one is a protocol error";
            # 6.2: "A body that ends before a field the receiver needs is
            # a protocol error."
            raise ProtocolError("a STREAM body without a well-formed stream number and offset") from None
        if stream != 0 and not (stream == 1 and sender == "server"):
            # 6.4: "A STREAM message for any other stream, the client's
            # stream 1 included, is a protocol error".
            raise ProtocolError("a STREAM message for stream %d" % stream)
        if not data:
            # 6.4: "A STREAM message with no byte carries nothing, and is
            # accepted at any offset."  U4: its stream number was checked
            # above all the same.
            return
        if offset + len(data) > (1 << 64) - 1:
            raise ProtocolError("a STREAM message that runs beyond offset 2^64 - 1")
        rx = self._rx[stream]
        # U10: D is as it stands when this message is reached, after the
        # STREAM messages before it in the same datagram.
        if offset + len(data) > rx.delivered + self.own["window"]:
            # 6.4: "A STREAM message with a byte at offset D + W or beyond
            # is therefore a protocol error; the receiver MUST NOT drop it
            # silently".
            raise ProtocolError("a stream byte at or beyond the window")
        fresh = rx.accept(offset, data)
        if fresh:
            result.delivered[stream] = result.delivered.get(stream, b"") + fresh
            self._read_stream(stream, sender, result)

    def _read_stream(self, stream, sender, result):
        """6.4: "A receiver reads each message of a stream as soon as its
        bytes are delivered."

        U7: the rules of 4.5 on the order and size of HELLO ("a first
        message of another type is a protocol error", "A HELLO body longer
        than 4096 bytes, or a second HELLO") are left to the reader of
        HELLO; delivery hands the messages up.
        """
        rx = self._rx[stream]
        place = "S%d" % stream
        buf = rx.unread
        while True:
            # 6.1: "In a stream, a varint or a message body that the bytes
            # delivered so far cut short is not malformed: the receiver
            # waits for the rest."
            try:
                mtype, pos = decode_varint(buf, 0)
            except Cut:
                return
            except Malformed:
                raise ProtocolError("a malformed type in stream %d" % stream) from None
            action = classify(mtype, sender, place)  # G11
            try:
                length, pos = decode_varint(buf, pos)
            except Cut:
                return
            except Malformed:
                raise ProtocolError("a malformed length in stream %d" % stream) from None
            if length > self.own["max_message"]:
                # 6.2: "A longer one is a protocol error.  The receiver
                # finds it as soon as it has read the length, without
                # waiting for the body."
                raise ProtocolError("a message body longer than max_message")
            if len(buf) - pos < length:
                return
            body = bytes(buf[pos : pos + length])
            del buf[: pos + length]
            if action == "hand":
                result.messages.append((mtype, place, body))

    def _on_ack(self, now, ack, bits, delay):
        if self._sent_count == 0:
            return
        last = self._sent_count - 1

        def number_of(seq):
            # 5.3: "A side MUST ignore an acknowledgement of a sequence it
            # has not sent, or of one more than 16384 older than the last
            # it sent."
            age = (last - seq) & 0xFFFF
            if age > LOST_AFTER_DATAGRAMS or age > last:
                return None
            return last - age

        number = number_of(ack)
        if number is not None:
            rec = self._sent.get(number)
            if rec is not None:
                if not rec.named:
                    # 5.3: "Each side takes a sample of the round-trip
                    # time when an 'ack' field names, for the first time,
                    # a datagram it sent" (U1).
                    rec.named = True
                    elapsed = now - rec.time
                    held = delay * USEC_PER_MSEC
                    if delay != 255 and held <= elapsed:
                        self._sample(elapsed - held)
                self._mark_acked(rec)
        for n in range(32):
            if (bits >> n) & 1:
                number = number_of((ack - 1 - n) & 0xFFFF)
                if number is not None:
                    rec = self._sent.get(number)
                    if rec is not None:
                        self._mark_acked(rec)
        # 5.4, first rule: "a datagram whose sequence is at least three
        # higher has been acknowledged, counting every datagram the sender
        # sent and not only those with stream bytes".
        if self._newest_acked is not None:
            edge = self._newest_acked - REORDER_THRESHOLD
            for rec in list(self._flight.values()):
                if rec.number > edge:
                    break
                self._mark_lost(rec, False)

    def _sample(self, sample):
        self._rtt_latest = sample
        if self._rtt_smoothed is None:
            # 5.4: "The smoothed value starts as the first sample".
            self._rtt_smoothed = sample
        else:
            self._rtt_smoothed = smooth(self._rtt_smoothed, sample)

    def _mark_acked(self, rec):
        if rec.acked:
            return
        rec.acked = True
        if self._newest_acked is None or rec.number > self._newest_acked:
            self._newest_acked = rec.number
        self._flight.pop(rec.number, None)
        for stream, start, end in rec.segs:
            self._tx[stream].mark_acked(start, end)

    def _mark_lost(self, rec, by_timer):
        self._flight.pop(rec.number, None)
        if by_timer:
            # 5.4: "the period for the datagram that carries its stream
            # bytes again is twice the period that just ran out".
            hint = 2 * rec.period
        elif rec.backed:
            # G3: lost by the first rule while its period was a doubled
            # one: the bytes keep that period, without a further doubling
            # ("the doubling ... ends for those bytes when they are
            # acknowledged").
            hint = rec.period
        else:
            hint = None
        for stream, start, end in rec.segs:
            self._tx[stream].mark_lost(start, end, hint)

    # -- sending --------------------------------------------------------

    def _timers(self, now):
        if self._end is not None:
            return
        if self.side == "client" and self._rx_count == 0 and now - self._opened >= CLIENT_ABANDON_USEC:
            self._finish("abandoned", None, b"")
            return
        # G21: a server's connection that has received nothing yet is
        # treated like any other here; the removal of a pending connection
        # (4.4) belongs to the code that answers connect requests.
        if now - self._last_heard >= SILENCE_GIVE_UP_USEC:
            # 5.6: "A side that gives a connection up need not send CLOSE,
            # and MAY send it."  Own choice: it sends none.
            self._finish("silence", None, b"")
            return
        # 5.4, second rule: "a period P has" run "since it was sent".
        for rec in list(self._flight.values()):
            if now - rec.time >= rec.period:
                self._mark_lost(rec, True)
        # G9: a direct message is dropped once the time is later than its
        # "expires".
        self._direct = [item for item in self._direct if item[1] is None or now <= item[1]]

    def _compose(self, now):
        """Choose what the next datagram with messages would carry.

        G1.  Own choice (5.5: "How a sender divides its allowance between
        stream data and other messages is its own policy"): direct
        messages first, oldest first, each whole; then stream 0, then
        stream 1; within a stream the bytes to send again before new
        ones.  The client's first datagram is the exception (4.5: "The
        client's first datagram MUST carry the bytes of stream 0 from
        offset zero"): there stream 0 comes first.

        Answers (direct items, stream chunks, size of the messages); a
        chunk is (stream, start, count, hint).
        """
        header = HEADER_LONG if self._rx_count else HEADER_SHORT
        room = self._size_limit() - header
        first = self.side == "client" and self._sent_count == 0
        directs = []
        chunks = []
        used = 0

        def add_streams(room):
            total = 0
            for number in (0, 1):
                tx = self._tx[number]
                ranges = list(tx.again)
                limit = min(tx.end, self._stream_limit(tx))
                if tx.next_new < limit:
                    ranges.append((tx.next_new, limit, None))
                for start, end, hint in ranges:
                    count, cost = _stream_fit(room - total, number, start, end - start)
                    if count == 0:
                        return total
                    chunks.append((number, start, count, hint))
                    total += cost
                    if count < end - start:
                        return total
            return total

        if first:
            used += add_streams(room - used)
        for item in self._direct:
            if len(item[0]) <= room - used:
                directs.append(item)
                used += len(item[0])
        if not first:
            used += add_streams(room - used)
        return directs, chunks, header, used

    def _decide(self, now):
        """What to do at this time: ("send", kind, plan) or ("wait", time).
        It changes nothing."""
        if self._end is not None:
            if self._close_left > 0:
                # C1: 5.6 lets CLOSE go "at any time after the connection
                # exists", so a client that closes before its first
                # datagram sends a CLOSE that carries no stream 0 bytes,
                # against the wording of 4.5 for "The client's first
                # datagram".
                size = HEADER_LONG + len(self._close_message)
                when = max(self._close_at, self._token_time(now, size))
                if when <= now:
                    return ("send", "close", None)
                return ("wait", when)
            return ("wait", now + FAR_USEC)

        waits = [self._last_heard + SILENCE_GIVE_UP_USEC]
        if self.side == "client" and self._rx_count == 0:
            waits.append(self._opened + CLIENT_ABANDON_USEC)
        for rec in self._flight.values():
            waits.append(rec.time + rec.period)

        if self._instant == now and self._instant_count >= MAX_PER_INSTANT:
            return ("wait", now + INSTANT_REST_USEC)

        if self.side == "client" and self._sent_count == 0 and self._tx[0].end == 0:
            # 4.5: "The client's first datagram MUST carry the bytes of
            # stream 0 from offset zero, which begin its HELLO."  Until
            # there are such bytes the client sends nothing.
            return ("wait", min(waits))

        plan = self._compose(now)
        directs, chunks, header, used = plan
        if used:
            when = self._token_time(now, header + used)
            if when <= now:
                return ("send", "data", plan)
            waits.append(when)
        elif self._alive_since is not None:
            # 5.6: "A side SHOULD send at least one datagram a second on
            # an open connection".  Own choice: the datagram holds one
            # empty PAD, so that it does not use the credit of 5.5 for
            # datagrams with no message; it is counted against the rate.
            base = self._last_send if self._last_send is not None else self._alive_since
            when = max(base + KEEPALIVE_USEC, self._token_time(now, header + 2))
            if when <= now:
                return ("send", "pad", None)
            waits.append(when)
        if self._owed:
            if self._ack_due <= now:
                if self._rx_count > self._empties:
                    return ("send", "ack", None)
                # 5.5: "A side MUST NOT send more such datagrams than it
                # has received datagrams from the peer".  With no credit
                # the acknowledgement rides on a PAD, within the rate.
                when = self._token_time(now, header + 2)
                if when <= now:
                    return ("send", "pad", None)
                waits.append(when)
            else:
                waits.append(self._ack_due)
        return ("wait", min(waits))

    def poll(self, now):
        """Answer (datagram or None, wake): at most one datagram to send
        at this time, and the time at which to call again.  When wake is
        not later than now there is more to send at once."""
        now = self._enter(now)
        self._timers(now)
        data = None
        decision = self._decide(now)
        if decision[0] == "send":
            kind, plan = decision[1], decision[2]
            if kind == "close":
                data = self._emit(now, self._close_message)
                self._close_left -= 1
                self._close_at = now + CLOSE_SPACING_USEC
            elif kind == "ack":
                data = self._emit(now, b"")
            elif kind == "pad":
                data = self._emit(now, encode_message(TYPE_PAD, b""))
            else:
                data = self._emit_data(now, plan)
            decision = self._decide(now)
        if decision[0] == "send":
            wake = now
        else:
            wake = decision[1]
            if data is None and wake <= now:
                wake = now + 1
        return data, wake

    def wake(self):
        """The time at which poll() next has something to do, as far as is
        known at the time of the last call."""
        decision = self._decide(self._now)
        return self._now if decision[0] == "send" else decision[1]

    def _emit_data(self, now, plan):
        directs, chunks, header, used = plan
        first = self.side == "client" and self._sent_count == 0
        stream_part = bytearray()
        segs = []
        # U2: P is worked out when the datagram is sent and kept for it.
        base = loss_period(self.round_trip_usec, self._peer_ack_delay_usec())
        period = base
        backed = False
        for number, start, count, hint in chunks:
            tx = self._tx[number]
            stream_part += encode_message(TYPE_STREAM, encode_stream_body(number, start, tx.read(start, count)))
            tx.mark_sent(start, start + count)
            segs.append((number, start, start + count))
            if hint is not None:
                # 5.4: "twice the period that just ran out, up to two
                # seconds ... The doubled period is at most two seconds,
                # unless P as it then stands is longer, in which case the
                # period is P."  U3: the period is never shorter than P
                # as it stands (period starts at base above).
                backed = True
                mine = base if base > BACKOFF_CAP_USEC else min(hint, BACKOFF_CAP_USEC)
                # 5.4: "A datagram that carries again the bytes of several
                # lost datagrams takes the longest of their periods."
                period = max(period, mine)
            if number == 0 and self._hello_end is not None and start < self._hello_end <= start + count:
                # 5.3: "A side has sent its HELLO, for this rule, when it
                # has sent for the first time a datagram that carries the
                # last byte of that HELLO."
                self._hello_sent = True
        direct_part = b"".join(item[0] for item in directs)
        for item in directs:
            self._direct.remove(item)
        if first:
            body = bytes(stream_part) + direct_part
        else:
            body = direct_part + bytes(stream_part)
        return self._emit(now, body, tuple(segs), period, backed)

    def _emit(self, now, body, segs=(), period=0, backed=False):
        number = self._sent_count
        ack = None
        if self._rx_count:
            # 5.3: "A side MUST set flags bit 0 in every datagram it sends
            # after it has received a datagram on the connection."  "The
            # time is sent in whole milliseconds; a part of a millisecond
            # is dropped."
            bits = (self._rx_mask >> 1) & 0xFFFFFFFF
            held = (now - self._rx_high_time) // USEC_PER_MSEC
            ack = (self._rx_high, bits, min(held, 255))
        data = encode_header(self.conn, number & 0xFFFF, ack) + body
        self._sent_count += 1
        rec = _Sent(number, now, segs, period, backed)
        self._sent[number] = rec
        if segs:
            self._flight[number] = rec
        while self._sent:
            oldest = next(iter(self._sent))
            if oldest >= number - LOST_AFTER_DATAGRAMS:
                break
            del self._sent[oldest]
        if body:
            # 5.5: "A datagram that carries no message is not counted
            # against the allowance and is never held back by it".
            self._tokens -= len(data) * USEC_PER_SEC
        else:
            self._empties += 1
        self._last_send = now
        if self._alive_since is None:
            self._alive_since = now
        if ack is not None:
            self._owed = False
        if self._instant != now:
            self._instant = now
            self._instant_count = 0
        self._instant_count += 1
        if self._end is None:
            # 5.3: "A side that has sent 16384 datagrams since the newest
            # one that was acknowledged MUST treat the connection as lost
            # ... Until one of its datagrams has been acknowledged, the
            # count is of every datagram the side has sent."
            if self._newest_acked is None:
                since = number + 1
            else:
                since = number - self._newest_acked
            # U11: the 16384th datagram is sent; the connection is lost
            # from then on.
            if since >= LOST_AFTER_DATAGRAMS:
                # 5.6: "A side that treats a connection as lost (Section
                # 5.3) gives it up in the same way."  It sends no CLOSE.
                self._finish("lost", None, b"")
        return data


def _stream_fit(room, stream, offset, want):
    """How many of want stream bytes at offset fit a STREAM message of at
    most room bytes: answers (count, size of the message), or (0, 0).

    Own choice (6.4: the sender "MAY cut them differently"): a chunk is
    cut wherever the room in the datagram ends.
    """
    fixed = len(encode_varint(stream)) + len(encode_varint(offset))
    best = 0
    for length_bytes, most in ((1, 127), (2, 16383), (3, 2097151)):
        count = min(want, room - 1 - length_bytes - fixed, most - fixed)
        if count > best:
            best = count
    if best <= 0:
        return 0, 0
    return best, 1 + len(encode_varint(fixed + best)) + fixed + best
