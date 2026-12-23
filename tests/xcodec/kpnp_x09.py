# SPDX-License-Identifier: GPL-2.0-or-later
# ruff: noqa: SIM102, SIM108, UP031
# The rules above are excused for this file: independent codec kept as written.
"""kpnp_x09 - a codec for the Kingpin Network Protocol, version 1.

Written from the text of KP-RFC 0003, Draft -11, alone.  Python 3.12,
standard library only.

Value shapes
    integers            Python int
    bytes, strings      bytes
    form 1 values       their four bytes
    bit strings         a set of bit numbers
    bodies, records     dict keyed by the field names of the RFC tables
"""

import re
import struct

__all__ = [
    "Discard",
    "Ignore",
    "ProtocolError",
    "Skip",
    "Wait",
    "append_connect_word",
    "build_refusal",
    "choose_version",
    "classify_answer",
    "dec_bits",
    "dec_name",
    "dec_run",
    "dec_string",
    "dec_varint",
    "dec_zigzag",
    "decode_body",
    "decode_datagram",
    "decode_gamedata_items",
    "decode_header",
    "enc_bits",
    "enc_name",
    "enc_run",
    "enc_string",
    "enc_varint",
    "enc_zigzag",
    "encode_body",
    "encode_datagram",
    "encode_gamedata_items",
    "encode_header",
    "find_connect_word",
    "format_accept",
    "message_rule",
    "parse_connect_word",
    "read_demo",
    "read_refusal",
    "record_max_size",
    "split_arguments",
    "stream_next",
    "stuffed_commands",
    "stuffed_sound",
    "unit_verdict",
    "write_demo",
]

MASK64 = (1 << 64) - 1


# ---------------------------------------------------------------- errors


class KpnpError(Exception):
    """Base of the five outcomes below."""


class Discard(KpnpError):
    """The datagram has no effect at all (5.1, 5.3, 6.2)."""


class ProtocolError(KpnpError):
    """A fault that ends the connection; `reason` is the close reason."""

    def __init__(self, text="protocol error", reason=1):
        super().__init__(text)
        self.reason = reason
        self.text = text


class Truncated(ProtocolError):
    """The bytes end inside a varint, bit string or run.  In a body this
    is a protocol error; framing turns it into Discard or Wait."""


class Wait(KpnpError):
    """A stream message is not complete yet (6.1)."""


class Ignore(KpnpError):
    """The message is dropped without error (wrong serial, base not
    held, a READY or ENTER of another level)."""


class Skip(KpnpError):
    """A message of a type the receiver does not implement whose lowest
    bit is zero (6.3)."""


# ------------------------------------------------------------ primitives


def enc_varint(value):
    if isinstance(value, bool) or not isinstance(value, int):
        raise ValueError("varint needs an integer")
    if value < 0 or value > MASK64:
        raise ValueError("varint out of range")
    out = bytearray()
    while True:
        low = value & 0x7F
        value >>= 7
        if value:
            out.append(low | 0x80)
        else:
            out.append(low)
            return bytes(out)


def dec_varint(buf, pos=0):
    value = 0
    for i in range(10):
        if pos + i >= len(buf):
            raise Truncated("varint cut short")
        b = buf[pos + i]
        if i == 9 and b > 1:
            raise ProtocolError("malformed varint: too long")
        value |= (b & 0x7F) << (7 * i)
        if not b & 0x80:
            if i > 0 and b == 0:
                raise ProtocolError("malformed varint: not the shortest form")
            return value, pos + i + 1
    raise ProtocolError("malformed varint")  # not reached


def _signed(value):
    value &= MASK64
    return value - (1 << 64) if value >> 63 else value


def enc_zigzag(value):
    if isinstance(value, bool) or not isinstance(value, int):
        raise ValueError("zigzag needs an integer")
    if value < -(1 << 63) or value > (1 << 63) - 1:
        raise ValueError("zigzag out of range")
    return enc_varint(((value << 1) ^ (value >> 63)) & MASK64)


def dec_zigzag(buf, pos=0):
    v, pos = dec_varint(buf, pos)
    return (v >> 1) ^ -(v & 1), pos


def enc_bits(bits):
    value = 0
    for b in bits:
        if isinstance(b, bool) or not isinstance(b, int) or b < 0 or b > 258:
            raise ValueError("bit number out of range")
        value |= 1 << b
    out = bytearray()
    while True:
        low = value & 0x7F
        value >>= 7
        if value:
            out.append(low | 0x80)
        else:
            out.append(low)
            return bytes(out)


def dec_bits(buf, pos=0):
    bits = set()
    for i in range(37):
        if pos + i >= len(buf):
            raise Truncated("bit string cut short")
        b = buf[pos + i]
        for k in range(7):
            if (b >> k) & 1:
                bits.add(7 * i + k)
        if not b & 0x80:
            if i > 0 and b == 0:
                raise ProtocolError("malformed bit string: not the shortest form")
            return bits, pos + i + 1
    raise ProtocolError("malformed bit string: more than 37 bytes")


def enc_run(data):
    data = bytes(data)
    return enc_varint(len(data)) + data


def dec_run(buf, pos=0):
    n, pos = dec_varint(buf, pos)
    if pos + n > len(buf):
        raise Truncated("byte run cut short")
    return bytes(buf[pos : pos + n]), pos + n


def enc_string(data):
    data = bytes(data)
    if b"\x00" in data:
        raise ValueError("a string holds no zero byte")
    return enc_run(data)


def dec_string(buf, pos=0):
    data, pos = dec_run(buf, pos)
    if b"\x00" in data:
        raise ProtocolError("zero byte in a string")
    return data, pos


_NAME_RE = re.compile(rb"[A-Za-z][A-Za-z0-9_.]{0,62}")


def _is_name(data):
    return _NAME_RE.fullmatch(data) is not None


def enc_name(data):
    data = bytes(data)
    if not _is_name(data):
        raise ValueError("not a name")
    return enc_run(data)


def dec_name(buf, pos=0):
    data, pos = dec_run(buf, pos)
    if not _is_name(data):
        raise ProtocolError("not a name")
    return data, pos


# aliases for the primitive pairs (the contract names only the varint pair)
enc_bitstring = enc_bit_string = enc_bits
dec_bitstring = dec_bit_string = dec_bits
enc_byterun = enc_byte_run = enc_bytes = enc_run
dec_byterun = dec_byte_run = dec_bytes = dec_run


class _R:
    """A reader over one body."""

    def __init__(self, buf, pos=0):
        self.buf = bytes(buf)
        self.pos = pos

    def eof(self):
        return self.pos >= len(self.buf)

    def varint(self):
        v, self.pos = dec_varint(self.buf, self.pos)
        return v

    def zigzag(self):
        v, self.pos = dec_zigzag(self.buf, self.pos)
        return v

    def bits(self):
        v, self.pos = dec_bits(self.buf, self.pos)
        return v

    def run(self):
        v, self.pos = dec_run(self.buf, self.pos)
        return v

    def string(self):
        v, self.pos = dec_string(self.buf, self.pos)
        return v

    def name(self):
        v, self.pos = dec_name(self.buf, self.pos)
        return v

    def take(self, n):
        if self.pos + n > len(self.buf):
            raise Truncated("body ends inside a field")
        v = self.buf[self.pos : self.pos + n]
        self.pos += n
        return v

    def rest(self):
        v = self.buf[self.pos :]
        self.pos = len(self.buf)
        return v


# ---------------------------------------------------------- connect text

PREFIX = b"\xff\xff\xff\xff"
_VERSION = rb"[1-9][0-9]{0,2}"
_WORD_RE = re.compile(rb"kpnp=" + _VERSION + rb"(?:," + _VERSION + rb"){0,7}")
_ACCEPT_RE = re.compile(rb"client_connect kpnp=(" + _VERSION + rb") cid=([0-9a-f]{8})\n?")
_REFUSAL_END_RE = re.compile(rb" \((kpnp=" + _VERSION + rb"(?:," + _VERSION + rb"){0,7})\)\n?\Z")
MAX_CONNECT = 544


def _is_sep(b):
    return 0x01 <= b <= 0x20


def _is_signon_sep(b):
    """10: some protocol 32 servers read every byte from 0x80 on as a separator."""
    return _is_sep(b) or b >= 0x80


def _split(line, is_sep=_is_sep):
    """The argument split of 4.1.1 -> [(argument, start, end)]; is_sep names the separator bytes."""
    line = bytes(line)
    out = []
    i, n = 0, len(line)
    while True:
        while i < n and is_sep(line[i]):
            i += 1
        if i >= n or line[i : i + 2] == b"//":
            break
        if line[i] == 0x22:
            j = line.find(b'"', i + 1)
            if j < 0:
                out.append((line[i + 1 :], i, n))
                break
            out.append((line[i + 1 : j], i, j + 1))
            i = j + 1
        else:
            j = i
            while j < n and not is_sep(line[j]):
                j += 1
            out.append((line[i:j], i, j))
            i = j
    return out


def split_arguments(line):
    return [a for a, _, _ in _split(line)]


def _connect_line(request):
    request = bytes(request)
    if request.startswith(PREFIX):
        request = request[4:]
    end = len(request)
    for stop in (0x0A, 0x00, 0xFF):
        k = request.find(bytes([stop]))
        if 0 <= k < end:
            end = k
    return request[:end]


def find_connect_word(request):
    """The well-formed connect word of a connect request, or None."""
    args = split_arguments(_connect_line(request))
    # args[0] is the command name; the fifth argument is args[5].
    for a in args[5:]:
        if a.startswith(b"kpnp="):
            return a if _WORD_RE.fullmatch(a) else None
    return None


def connect_request_word(request):
    """The word of a payload that a server reads as a connect request (4.1): bytes that do not begin with the four
    bytes of all ones are no connect request and are discarded (Discard); otherwise the well-formed connect word, or
    None."""
    if not bytes(request).startswith(PREFIX):
        raise Discard("not a connect request")
    return find_connect_word(request)


def parse_connect_word(word):
    """The versions of a connect word, in order.  A word that does not
    match the grammar raises Ignore: it is as if absent."""
    word = bytes(word)
    if not _WORD_RE.fullmatch(word):
        raise Ignore("not a connect word")
    # 4.1: a word that lists a version twice is read as if it were listed once, at its first place.
    return _first_places([int(v) for v in word[5:].split(b",")])


def _first_places(versions):
    out = []
    for v in versions:
        if v not in out:
            out.append(v)
    return out


def _make_word(versions):
    versions = list(versions)
    if not 1 <= len(versions) <= 8:
        raise ValueError("a connect word lists 1 to 8 versions")
    if len(set(versions)) != len(versions):
        raise ValueError("a version is listed twice")
    for v in versions:
        if isinstance(v, bool) or not isinstance(v, int) or not 1 <= v <= 999:
            raise ValueError("version out of range")
    return b"kpnp=" + b",".join(str(v).encode() for v in versions)


def append_connect_word(request, versions):
    """The connect request (whole UDP payload) with the word added, or
    None when the result would be longer than 544 bytes."""
    request = bytes(request)
    word = _make_word(versions)
    if request.endswith(b"\n"):
        out = request[:-1] + b" " + word + b"\n"
    else:
        out = request + b" " + word
    if len(out) > MAX_CONNECT:
        return None
    return out


def choose_version(client, server):
    """The first version of the client's list that the server implements."""
    server = set(server)
    for v in client:
        if v in server:
            return v
    return None


def _conn_number(conn):
    if isinstance(conn, (bytes, bytearray)):
        if len(conn) != 4:
            raise ValueError("connection identifier is four bytes")
        return int.from_bytes(conn, "little")
    if isinstance(conn, bool) or not isinstance(conn, int) or not 0 <= conn <= 0xFFFFFFFF:
        raise ValueError("connection identifier out of range")
    return conn


def format_accept(version, conn):
    """The accept-line text, without the four bytes of all ones and
    without a line feed."""
    conn = _conn_number(conn)
    if conn == 0:
        raise ValueError("the connection identifier is not zero")
    if not 1 <= version <= 999:
        raise ValueError("version out of range")
    return b"client_connect kpnp=%d cid=%08x" % (version, conn)


def classify_answer(line, sent):
    """How a client that sent the connect word reads an answer (4.3).

    -> ("protocol32", None, None)   continue as a protocol 32 client
       ("kpnp", version, conn)      the connection uses KPNP
       ("abandon", None, None)      abandon the attempt
       ("other", None, None)        not a "client_connect" answer
    """
    line = bytes(line)
    if line.startswith(PREFIX):
        line = line[4:]
    if isinstance(sent, (bytes, bytearray)):
        sent = parse_connect_word(sent)
    line = re.split(rb"[\n\x00\xff]", line, maxsplit=1)[0]  # 4.3: the line ends at a line feed, zero byte or 0xFF
    words = split_arguments(line)
    if not words or words[0] != b"client_connect":
        return ("other", None, None)
    if not any(w.startswith(b"kpnp=") or w.startswith(b"cid=") for w in words[1:]):
        return ("protocol32", None, None)
    m = _ACCEPT_RE.fullmatch(line)
    if m:
        version = int(m.group(1))
        conn = int(m.group(2), 16)
        if version in list(sent) and conn != 0:
            return ("kpnp", version, conn)
    return ("abandon", None, None)


def build_refusal(text, versions, request_len):
    """The whole UDP payload of a refusal (4.3), or None when even the
    refusal-end alone would be longer than the request."""
    text = bytes(text)
    if b"\x00" in text or b"\xff" in text:
        raise ValueError("the text for the user holds no byte 00 or FF")
    head = PREFIX + b"print\n"
    tail = b" (" + _make_word(versions) + b")\n"
    room = request_len - len(head) - len(tail)
    if room < 0:
        return None
    cut = text[:room]
    # SHOULD NOT cut a UTF-8 sequence: back off to a character boundary.
    while cut and len(cut) < len(text) and (text[len(cut)] & 0xC0) == 0x80:
        cut = cut[:-1]
    return head + cut + tail


def read_refusal(text):
    """The versions a refusal lists, or None when the text is not one.
    Accepts the text alone or the whole "print" packet."""
    text = bytes(text)
    if text.startswith(PREFIX):
        if not text.startswith(PREFIX + b"print\n"):
            return None
        text = text[10:]
    m = _REFUSAL_END_RE.search(text)
    if not m:
        return None
    user = text[: m.start()]
    if b"\x00" in user or b"\xff" in user:
        return None
    return [int(v) for v in m.group(1)[5:].split(b",")]


# ------------------------------------------------------------- datagrams


def seq_newer(s, h):
    """True when sequence s is newer than h (5.3)."""
    return 1 <= ((s - h) & 0xFFFF) <= 32767


def ack_fields(received):
    """(ack, ack bits) for a set of received sequences with no wrap
    ambiguity: the highest is found by the comparison of 5.3."""
    received = set(received)
    if not received:
        raise ValueError("nothing received")
    high = next(iter(received))
    for s in received:
        if seq_newer(s, high):
            high = s
    bits = 0
    for n in range(32):
        if ((high - 1 - n) & 0xFFFF) in received:
            bits |= 1 << n
    return high, bits


def acked_sequences(ack, ack_bits):
    out = [ack]
    for n in range(32):
        if (ack_bits >> n) & 1:
            out.append((ack - 1 - n) & 0xFFFF)
    return out


def _hget(d, *names):
    for n in names:
        if n in d and d[n] is not None:
            return d[n]
    return None


def encode_header(fields):
    conn = _hget(fields, "connection_identifier", "conn", "cid", "connection identifier")
    if conn is None:
        raise ValueError("no connection identifier")
    conn = _conn_number(conn)
    seq = fields.get("sequence")
    if seq is None or not 0 <= seq <= 0xFFFF:
        raise ValueError("sequence out of range")
    ack = fields.get("ack")
    flags = 0x40 | (1 if ack is not None else 0)
    given = fields.get("flags")
    if given is not None:
        if given & 0xC0 != 0x40 or given & 0x20 or given & 0x1E:
            raise ValueError("flags a sender must not send")
        if (given & 1) != (flags & 1):
            raise ValueError("flags bit 0 disagrees with the ack fields")
    out = bytes([flags]) + struct.pack("<IH", conn, seq)
    if ack is not None:
        bits = _hget(fields, "ack_bits", "ack bits") or 0
        delay = _hget(fields, "ack_delay", "ack delay") or 0
        if not 0 <= ack <= 0xFFFF or not 0 <= bits <= 0xFFFFFFFF or delay < 0:
            raise ValueError("ack fields out of range")
        out += struct.pack("<HIB", ack, bits, min(delay, 255))
    return out


def _header_len(flags):
    return 14 if flags & 1 else 7


def decode_header(data, conn=None, sealing=False):
    """The header of a datagram.  `conn` is the identifier of the
    connection (None: not compared); `sealing` says whether a sealing
    extension is active.  Raises Discard as 5.1 requires."""
    data = bytes(data)
    if len(data) < 1:
        raise Discard("empty datagram")
    flags = data[0]
    if flags & 0xC0 != 0x40:
        raise Discard("bits 6 and 7 are not as given")
    if len(data) < _header_len(flags):
        raise Discard("shorter than its header")
    if flags & 0x20 and not sealing:
        raise Discard("sealed while no sealing extension is active")
    cid, seq = struct.unpack_from("<IH", data, 1)
    if conn is not None and cid != _conn_number(conn):
        raise Discard("not the identifier of the connection")
    out = {"flags": flags, "connection_identifier": cid, "sequence": seq}
    if flags & 1:
        ack, bits, delay = struct.unpack_from("<HIB", data, 7)
        out["ack"] = ack
        out["ack_bits"] = bits
        out["ack_delay"] = delay
    return out


# name -> (type, from, places, kind of body)
_CORE = {
    "PAD": (0, "either", ("D",), "none"),
    "STREAM": (1, "either", ("D",), "rest"),
    "EVENT": (2, "server", ("D", "S0"), "run"),
    "SNAP": (3, "server", ("D",), "run"),
    "INPUT": (5, "client", ("D",), "run"),
    "CLOSE": (7, "either", ("D",), "rest"),
    "HELLO": (9, "either", ("S0",), "params"),
    "LEVEL": (11, "server", ("S0",), "fixed"),
    "CLASSDEF": (13, "server", ("S0",), "counted"),
    "TABLEDEF": (15, "server", ("S0",), "fixed"),
    "TABLESET": (17, "server", ("S0",), "rest"),
    "BASELINE": (19, "server", ("S0",), "run"),
    "MANIFEST": (21, "server", ("S0",), "counted"),
    "READY": (23, "server", ("S0",), "fixed"),
    "ENTER": (25, "client", ("S0",), "fixed"),
    "LEGACY": (27, "server", ("D", "S0"), "run"),
    "COMMAND": (29, "client", ("S0",), "rest"),
    "USERINFO": (31, "client", ("S0",), "rest"),
    "FILEREQ": (33, "client", ("S0",), "fixed"),
    "FILEDATA": (35, "server", ("S1",), "rest"),
    "PARAM": (37, "either", ("S0",), "params"),
    "GAMEDATA": (39, "server", ("D", "S0"), "run"),
    "CEVENT": (41, "client", ("D", "S0"), "run"),
}
MESSAGE_TYPES = {name: info[0] for name, info in _CORE.items()}
MESSAGE_NAMES = {info[0]: name for name, info in _CORE.items()}


def _place(place):
    p = str(place).upper()
    if p in ("D", "DATAGRAM"):
        return "D"
    if p in ("S0", "0", "STREAM0"):
        return "S0"
    if p in ("S1", "1", "STREAM1"):
        return "S1"
    raise ValueError("place is D, S0 or S1")


def message_rule(type, place, sender):
    """What a receiver does with a message of this type that arrives in
    this place ("D", "S0", "S1") from this side ("client", "server"):
    "read", "skip" or "refuse" (a protocol error).  No extension is
    taken to be active."""
    place = _place(place)
    name = MESSAGE_NAMES.get(type)
    if name is None:
        return "refuse" if type & 1 else "skip"
    _, frm, places, _ = _CORE[name]
    if frm != "either" and sender != frm:
        return "refuse"
    if place not in places:
        return "refuse"
    return "read"


def frame(type, body):
    if isinstance(type, str):
        type = MESSAGE_TYPES[type.upper()]
    body = bytes(body)
    return enc_varint(type) + enc_varint(len(body)) + body


def _msg_pair(m):
    if isinstance(m, dict):
        return m["type"], m["body"]
    return m[0], m[1]


def encode_datagram(header, messages):
    """`messages` is a list of {"type", "body"} dicts or (type, body)
    pairs; a type can be a number or a core name."""
    out = encode_header(header)
    for m in messages:
        t, b = _msg_pair(m)
        out += frame(t, b)
    return out


def split_messages(data, pos=0):
    """The messages that fill data[pos:], as (type, body) pairs.  Raises
    Discard when they do not: 6.2, "when a type or length is malformed, or
    a body would pass the end of the datagram, the whole datagram is
    discarded"."""
    data = bytes(data)
    out = []
    while pos < len(data):
        try:
            t, pos = dec_varint(data, pos)
            n, pos = dec_varint(data, pos)
        except ProtocolError as e:  # Truncated too: a varint cut at the end of the datagram
            raise Discard("framing: %s" % e) from None
        if pos + n > len(data):
            raise Discard("framing: a body passes the end")
        out.append((t, data[pos : pos + n]))
        pos += n
    return out


def decode_datagram(data, conn=None, sender=None):
    """A received datagram: {"header", "messages"}.  Each message is
    {"type", "name", "body", "rule"}; a message with rule "skip" is one
    the receiver steps over.  Raises Discard for a datagram that 5.1 or
    6.2 discards, and ProtocolError for a message from the wrong side,
    in the wrong place, or of an unknown type that cannot be skipped."""
    data = bytes(data)
    header = decode_header(data, conn, False)
    pairs = split_messages(data, _header_len(header["flags"]))
    messages = []
    for t, body in pairs:
        rule = (
            message_rule(t, "D", sender)
            if sender is not None
            else ("read" if t in MESSAGE_NAMES else ("refuse" if t & 1 else "skip"))
        )
        if rule == "refuse":
            raise ProtocolError("message type %d cannot be read here" % t)
        messages.append({"type": t, "name": MESSAGE_NAMES.get(t), "body": body, "rule": rule})
    return {"header": header, "messages": messages}


def stream_next(run, max_message):
    """The first message of the delivered bytes `run` of a stream:
    (type, body, bytes used).  Raises Wait when it is not complete."""
    run = bytes(run)
    try:
        t, pos = dec_varint(run, 0)
        n, pos = dec_varint(run, pos)
    except Truncated:
        raise Wait("type or length not delivered yet") from None
    if max_message is not None and n > max_message:
        raise ProtocolError("body longer than max_message")
    if pos + n > len(run):
        raise Wait("body not delivered yet")
    return t, run[pos : pos + n], pos + n


# ------------------------------------------------------------ parameters

# id -> (name, from, kind)
_PARAMS = {
    1: ("offered", "both", "varints"),
    2: ("mtu", "both", "varint"),
    3: ("rate", "both", "varint"),
    4: ("window", "both", "varint"),
    5: ("max_message", "both", "varint"),
    6: ("max_entities", "client", "varint"),
    7: ("max_classes", "client", "varint"),
    8: ("max_table_bytes", "client", "varint"),
    9: ("max_table_entries", "client", "varint"),
    10: ("ext", "both", "ext"),
    12: ("snap_usec", "client", "varint"),
    13: ("software", "both", "text"),
    14: ("max_tables", "client", "varint"),
    15: ("history", "client", "varint"),
    16: ("max_parts", "client", "varint"),
    17: ("max_manifest", "client", "varint"),
    18: ("ack_delay", "both", "varint"),
}
_PARAM_IDS = {info[0]: pid for pid, info in _PARAMS.items()}
HELLO_DEFAULTS = {
    "mtu": 1200,
    "rate": 25000,
    "window": 65536,
    "max_message": 65536,
    "max_entities": 2048,
    "max_classes": 256,
    "max_table_bytes": 4194304,
    "max_table_entries": 65536,
    "snap_usec": 0,
    "max_tables": 64,
    "history": 32,
    "max_parts": 32,
    "max_manifest": 1048576,
    "ack_delay": 25,
}
_U32 = 4294967295
_RANGES = {
    "mtu": (576, 1392),
    "window": (4096, _U32),  # 4.5 (B.42)
    "max_message": (4096, _U32),  # 4.5 (B.42)
    "max_entities": (1, _U32),
    "max_classes": (1, _U32),
    "max_tables": (1, _U32),
    "max_table_entries": (1, _U32),
    "max_table_bytes": (1, _U32),
    "max_manifest": (1, _U32),
    "snap_usec": (0, 1000000),
    "history": (16, 1024),
    "max_parts": (1, 255),
    "ack_delay": (0, 100),
}

_EXT_FINAL = re.compile(rb"[A-Z][A-Z0-9]{1,7}_[A-Z](?:_?[A-Z0-9])*_V[1-9][0-9]*")
_EXT_DRAFT = re.compile(rb"[A-Z][A-Z0-9]{1,7}_DRAFT_[A-Z](?:_?[A-Z0-9])*_[1-9][0-9]*")
HASHFETCH = b"KP_DRAFT_HASHFETCH_1"
NO_NUMBERS = frozenset((HASHFETCH,))  # the extensions this codec knows that add no numbered thing (4.7)


def is_ext_name(name):
    name = bytes(name)
    if len(name) > 63:
        return False
    return bool(_EXT_FINAL.fullmatch(name) or _EXT_DRAFT.fullmatch(name))


def _read_params(body):
    r = _R(body)
    out = []
    while not r.eof():
        pid = r.varint()
        out.append((pid, r.run()))
    return out


def _one_varint(value, what):
    v, pos = dec_varint(value, 0)
    if pos != len(value):
        raise ProtocolError("other bytes in the value of %s" % what)
    return v


def _limit(ctx, name):
    lim = (ctx or {}).get("limits") or {}
    v = lim.get(name)
    return HELLO_DEFAULTS[name] if v is None else v


def _dec_ext(value):
    r = _R(value)
    base = r.varint()
    name = r.string()
    return {"base": base, "name": name, "data": r.rest()}


def _dec_hello(body, ctx, sender):
    if len(body) > 4096:
        raise ProtocolError("HELLO body longer than 4096 bytes")
    out = {}
    seen = set()
    for pid, value in _read_params(body):
        if pid in seen and pid != 10:
            raise ProtocolError("parameter %d twice" % pid)
        seen.add(pid)
        info = _PARAMS.get(pid)
        if info is None:
            out.setdefault("unknown", []).append((pid, value))
            continue
        name, frm, kind = info
        if frm == "client" and sender == "server":
            continue  # for the other side only
        if kind == "varint":
            v = _one_varint(value, name)
            if name == "rate":
                if v > _U32:
                    raise ProtocolError("rate above 4294967295")  # 4.5 (B.42)
                v = max(v, 2500)
            else:
                lo, hi = _RANGES[name]
                if not lo <= v <= hi:
                    raise ProtocolError("%s out of range" % name)
            out[name] = v
        elif kind == "varints":
            r = _R(value)
            versions = []
            while not r.eof():
                versions.append(r.varint())
            out[name] = versions
        elif kind == "text":
            if len(value) > 64:
                raise ProtocolError("software longer than 64 bytes")
            if b"\x00" in value:
                raise ProtocolError("zero byte in a text")
            out[name] = value
        else:
            ext = _dec_ext(value)
            if sender == "client":
                if not is_ext_name(ext["name"]):
                    continue  # ignored (4.5)
                ext["base"] = 0  # the base is ignored
            out.setdefault("ext", []).append(ext)
    if "offered" not in out or not out["offered"]:
        raise ProtocolError("offered is absent")
    if sender == "server" and len(out["offered"]) != 1:
        raise ProtocolError("the server offers the one version in use")
    # 4.5 "offered": the versions are those of the connect word, which holds 1 to 8 versions of 1 to 999 (4.1).
    if len(out["offered"]) > 8 or any(not 1 <= v <= 999 for v in out["offered"]):
        raise ProtocolError("offered holds a version a connect word cannot hold")
    c = ctx or {}
    if sender == "client" and c.get("offered") is not None:
        # 4.5: the server compares them with the list it read from the word, a repeated version counted once.
        if _first_places(c["offered"]) != _first_places(out["offered"]):
            raise ProtocolError("offered differs from the connect word")
    if sender == "server" and c.get("version") is not None:
        if out["offered"] != [c["version"]]:
            raise ProtocolError("offered differs from the answer")
    names = [e["name"] for e in out.get("ext", [])]
    if len(set(names)) != len(names):
        raise ProtocolError("an extension is listed twice")
    if sender == "server":
        bases = set()
        listed = c.get("client_ext")
        for e in out.get("ext", []):
            if not is_ext_name(e["name"]):
                raise ProtocolError("not an extension name")
            if listed is not None and e["name"] not in listed:
                raise ProtocolError("an extension the client did not list")
            b = e["base"]
            if b:
                if b % 32 or b < 64:
                    raise ProtocolError("extension base breaks the rules")
                if e["name"] in NO_NUMBERS:
                    continue  # 4.7: a well-formed base for an extension that adds no numbered thing is ignored
                if b in bases:
                    raise ProtocolError("extension base breaks the rules")
                bases.add(b)
            elif e["name"] in (c.get("needs_block") or ()):
                raise ProtocolError("a base of zero for an extension that needs a block")
    return out


def _enc_params(value, allowed):
    items = []
    for key, v in value.items():
        if key == "unknown":
            for pid, raw in v:
                items.append((pid, bytes(raw)))
            continue
        if key not in _PARAM_IDS or (allowed is not None and key not in allowed):
            raise ValueError("no such parameter: %r" % (key,))
        pid = _PARAM_IDS[key]
        kind = _PARAMS[pid][2]
        if kind == "varint":
            items.append((pid, enc_varint(v)))
        elif kind == "varints":
            items.append((pid, b"".join(enc_varint(x) for x in v)))
        elif kind == "text":
            items.append((pid, bytes(v)))
        else:
            for e in v:
                items.append((pid, enc_varint(e.get("base", 0)) + enc_string(e["name"]) + bytes(e.get("data", b""))))
    items.sort(key=lambda it: it[0])  # stable: ext order is kept
    return b"".join(enc_varint(pid) + enc_run(raw) for pid, raw in items)


def _tick_usec(ctx):
    c = ctx or {}
    lv = c.get("level")
    if isinstance(lv, dict) and lv.get("tick_usec"):
        return lv["tick_usec"]
    return c.get("tick_usec")


def _dec_param(body, ctx, sender):
    if len(body) > 4096:
        raise ProtocolError("PARAM body longer than 4096 bytes")
    out = {}
    seen = set()
    for pid, value in _read_params(body):
        if pid in seen:
            raise ProtocolError("parameter %d twice" % pid)
        seen.add(pid)
        if pid == 3:
            v = _one_varint(value, "rate")
            if v > _U32:
                raise ProtocolError("rate above 4294967295")  # 4.6 (B.42): as in a HELLO
            out["rate"] = max(v, 2500)
        elif pid == 12:
            v = _one_varint(value, "snap_usec")
            if sender == "server":
                if v > _U32:  # 4.6 (B.44): tested on the value as sent, before it is rounded to ticks
                    raise ProtocolError("snap_usec above 4294967295")
                tick = _tick_usec(ctx)
                if tick:
                    v = max(tick, -(-v // tick) * tick)
            elif v > 1000000:
                raise ProtocolError("snap_usec out of range")
            out["snap_usec"] = v
    return out


def decode_hashfetch(data):
    """The bytes after the name in the server's "ext" parameter of
    KP_DRAFT_HASHFETCH_1 -> the base URLs a client uses (12.4)."""
    r = _R(data)
    n = r.varint()
    if not 1 <= n <= 4:
        raise ProtocolError("1 to 4 base URLs")
    urls = []
    for _ in range(n):
        u = r.string()
        if len(u) > 255:
            raise ProtocolError("base URL longer than 255 bytes")
        if url_ok(u):
            urls.append(u)
    return urls


def encode_hashfetch(urls):
    urls = [bytes(u) for u in urls]
    if not 1 <= len(urls) <= 4:
        raise ValueError("1 to 4 base URLs")
    return enc_varint(len(urls)) + b"".join(enc_string(u) for u in urls)


def url_ok(url):
    url = bytes(url)
    if url.startswith(b"https://"):
        rest = url[8:]
    elif url.startswith(b"http://"):
        rest = url[7:]
    else:
        return False
    if not url.endswith(b"/") or b"?" in rest or b"#" in rest:
        return False
    authority = rest.split(b"/", 1)[0]
    # 12.4: the host is empty when no byte follows the scheme, or that byte is "/" or ":"
    return bool(authority) and authority[:1] != b":" and b"@" not in authority


# ------------------------------------------------------------- registry

_ENTITY = {}
_PLAYER = {}
_INPUT = {}
_EVENTF = {}


def _reg(table, typ, names, tname=None):
    for n in names.split():
        table[n.encode()] = (typ, tname)


_reg(_ENTITY, "real", "origin.x origin.y origin.z old_origin.x old_origin.y old_origin.z scale")
_reg(_ENTITY, "angle", "angles.x angles.y angles.z")
_reg(_ENTITY, "integer", "frame skinnum solid event effects renderfx renderfx2")
_reg(_ENTITY, "index", "modelindex", b"kp.models")
_reg(_ENTITY, "index", "sound", b"kp.sounds")
_reg(_ENTITY, "bytes", "parts lighting")
_reg(
    _PLAYER,
    "real",
    "pm.origin.x pm.origin.y pm.origin.z pm.velocity.x pm.velocity.y pm.velocity.z "
    "viewoffset.x viewoffset.y viewoffset.z kick_angles.x kick_angles.y kick_angles.z "
    "gunangles.x gunangles.y gunangles.z gunoffset.x gunoffset.y gunoffset.z "
    "blend.r blend.g blend.b blend.a fov",
)
_reg(_PLAYER, "angle", "pm.delta_angles.x pm.delta_angles.y pm.delta_angles.z viewangles.x viewangles.y viewangles.z")
_reg(
    _PLAYER,
    "integer",
    "pm.type pm.time pm.gravity gunframe pm.flags rdflags " + " ".join("stats.%d" % i for i in range(32)),
)
_reg(_PLAYER, "index", "gunindex", b"kp.models")
_reg(_PLAYER, "bytes", "parts")
_reg(_INPUT, "angle", "angles.x angles.y angles.z")
_reg(_INPUT, "integer", "msec forwardmove sidemove upmove impulse lightlevel buttons")
_reg(_EVENTF, "index", "index", b"kp.sounds")
_reg(_EVENTF, "entity", "entity")
_reg(_EVENTF, "integer", "channel flags")
_reg(_EVENTF, "real", "origin.x origin.y origin.z volume attenuation offset")

REGISTRY = {1: _ENTITY, 2: _PLAYER, 3: _EVENTF, 4: _INPUT}
EVENT_DEFAULTS = {b"volume": 1, b"attenuation": 1}
EVENT_RANGES = {b"channel": (0, 7), b"volume": (0, 1)}
LEGACY_NUMBERS = frozenset((1, 2, 3, 4, 5, 6, 7, 12, 13, 17))


def _enc_defined(form, enc):
    return (form == 0 and enc <= 5) or (form == 1 and enc == 0) or (form == 2 and enc <= 1)


def _table_of(tables, number):
    t = (tables or {}).get(number)
    return t


def _check_field(kind, f, tables):
    form, enc, param = f["form"], f["enc"], f["param"]
    if form not in (0, 1, 2):
        raise ProtocolError("a form other than 0, 1 or 2")
    if form == 0 and enc == 3 and not 8 <= param <= 32:
        raise ProtocolError("bits outside 8 to 32")
    if form == 2 and enc in (0, 1) and param > _U32:
        raise ProtocolError("a greatest length above 4294967295")  # 7.3
    if form == 0 and enc == 4 and _table_of(tables, param) is None:
        raise ProtocolError("a table number that has not been declared")
    reg = REGISTRY.get(kind, {}).get(f["name"])
    if reg is None or not _enc_defined(form, enc):
        return
    typ, tname = reg
    as_real = (form == 0 and enc in (0, 1, 2)) or form == 1
    if typ == "integer":
        ok = form == 0 and enc in (0, 1, 2) and param == 0
    elif typ == "real":
        ok = as_real
    elif typ == "angle":
        ok = as_real or (form == 0 and enc == 3)
    elif typ == "index":
        ok = form == 0 and enc == 4
        if ok and _table_of(tables, param).get("name") != tname:
            raise ProtocolError("an index field whose table has another name")
    elif typ == "entity":
        ok = form == 0 and enc == 5
    else:
        ok = form == 2
    if not ok:
        raise ProtocolError("field %r declared in a way its type does not allow" % f["name"].decode())


# ------------------------------------------------------------ records


def _fields(cls):
    return cls["fields"]


def _zero(f):
    if f["form"] == 0:
        return 0
    if f["form"] == 1:
        return b"\x00\x00\x00\x00"
    return b""


def _f32(raw):
    return struct.unpack("<f", raw)[0]


def _pack_f32(x):
    try:
        return struct.pack("<f", x)
    except OverflowError:
        return struct.pack("<f", float("inf") if x > 0 else float("-inf"))


def _finite(x):
    return x == x and x not in (float("inf"), float("-inf"))


def _divisor(f):
    return f["param"] or 1


def _has_meaning(kind, f):
    """True when the registry default and range of an event field apply."""
    return kind == 3 and f["name"] in _EVENTF and _enc_defined(f["form"], f["enc"])


def _add_default(kind, f, raw):
    """raw (the value by start and wire) -> the value of the field."""
    if not _has_meaning(kind, f):
        return raw
    name = f["name"]
    default = EVENT_DEFAULTS.get(name, 0)
    rng = EVENT_RANGES.get(name)
    if f["form"] == 0:
        d = _divisor(f)
        value = (raw + default * d) & MASK64
        if f["enc"] in (1, 2, 3):
            value = _signed(value)
        if rng and not rng[0] * d <= value <= rng[1] * d:
            raise ProtocolError("%s outside its registered range" % name.decode())
        return value
    if f["form"] == 1:
        if not default and not rng:
            return raw
        x = _f32(raw)
        if not _finite(x):
            if rng:  # 7.4: a value that is not a finite number, handed on unchanged, lies outside any stated range
                raise ProtocolError("%s outside its registered range" % name.decode())
            x = 0.0
        out = _pack_f32(x + default) if default else raw
        y = _f32(out) if default else x
        if rng and not rng[0] <= y <= rng[1]:
            raise ProtocolError("%s outside its registered range" % name.decode())
        return out
    return raw


def _sub_default(kind, f, value):
    if not _has_meaning(kind, f):
        return value
    default = EVENT_DEFAULTS.get(f["name"], 0)
    if not default:
        return value
    if f["form"] == 0:
        raw = (value - default * _divisor(f)) & MASK64
        return _signed(raw) if f["enc"] in (1, 2, 3) else raw
    if f["form"] == 1:
        return _pack_f32(_f32(value) - default)
    return value


def _start_row(cls, kind, row):
    """The start values of every field (without registry defaults)."""
    row = row or {}
    out = {}
    for f in _fields(cls):
        n = f["name"]
        v = row.get(n)
        out[n] = _zero(f) if v is None else v
    if kind == 1 and b"event" in out:
        out[b"event"] = 0  # "event" is not state (Section 16)
    return out


def _read_as_zero(kind, f, raw):
    """7.3: "a client reads [a form 1 value that is not finite] as zero where
    the registry gives the field the type "real" or "angle", and hands it on
    unchanged in an exact field".  7.4: "Every field of an input class is
    exact, and so is every field of a player class that the server declares
    with flags bit 0."  No field of an entity or an event class is exact,
    whatever its flags."""
    if f["form"] != 1 or kind == 4 or (kind == 2 and f.get("flags", 0) & 1):
        return raw
    reg = REGISTRY.get(kind, {}).get(f["name"])
    if reg is None or reg[0] not in ("real", "angle") or _finite(_f32(raw)):
        return raw
    return b"\x00\x00\x00\x00"


def _full_row(cls, kind, raw_row):
    """A row of raw values -> the row with registry defaults added."""
    out = {}
    for f in _fields(cls):
        n = f["name"]
        if f["form"] == 2 and f["enc"] > 1:
            continue  # not kept (7.3, 15)
        out[n] = _add_default(kind, f, _read_as_zero(kind, f, raw_row[n]))
    return out


def _read_value(r, f, start, ctx):
    """-> (the value sent, the raw value of the field)."""
    form, enc, param = f["form"], f["enc"], f["param"]
    if form == 0:
        if enc in (1, 2, 3):
            sent = r.zigzag()
            if enc == 1:
                return sent, sent
            if enc == 2:
                return sent, _signed(start + sent)
            return sent, (start + sent) % (1 << param)
        sent = r.varint()
        if enc == 4:
            t = _table_of((ctx or {}).get("tables"), param)
            if t is None:
                raise ProtocolError("a table number that has not been declared")
            if sent and sent >= t["entries"]:  # 7.3: zero is "none", even in a table of no entries
                raise ProtocolError("index at or beyond the table's entries")
        elif enc == 5:
            if sent >= _limit(ctx, "max_entities"):
                raise ProtocolError("entity number at or above max_entities")
        return sent, sent
    if form == 1:
        sent = r.take(4)
        return sent, sent
    sent = r.run()
    if enc in (0, 1) and len(sent) > param:
        raise ProtocolError("a form 2 value longer than its param")
    if enc == 1 and b"\x00" in sent:
        raise ProtocolError("zero byte in a text")
    return sent, sent


def _read_values(r, cls, kind, head, start, ctx):
    """Reads the values a head announces.  `start` is the raw start row.
    -> (sent, row)."""
    fields = _fields(cls)
    top = max(head) if head else 0
    if top >= 2 + len(fields):
        raise ProtocolError("a head bit beyond the fields of the class")
    sent = {}
    raw = dict(start)
    for i, f in enumerate(fields):
        if (2 + i) in head:
            n = f["name"]
            s, v = _read_value(r, f, start[n], ctx)
            sent[n] = s
            raw[n] = v
    return sent, _full_row(cls, kind, raw)


def _wire_value(f, value, start):
    """The value to send for the raw field value `value`."""
    form, enc, param = f["form"], f["enc"], f["param"]
    if form == 0:
        if enc == 2:
            return _signed(value - start)
        if enc == 3:
            m = 1 << param
            return ((value - start + m // 2) % m) - m // 2
        return value
    return value


def _write_value(f, sent):
    form, enc = f["form"], f["enc"]
    if form == 0:
        if enc in (1, 2, 3):
            return enc_zigzag(sent)
        return enc_varint(sent & MASK64 if sent < 0 else sent)
    if form == 1:
        sent = bytes(sent)
        if len(sent) != 4:
            raise ValueError("a form 1 value is four bytes")
        return sent
    return enc_run(sent)


def _raw_of(kind, f, row, start):
    n = f["name"]
    if n not in row or row[n] is None:
        return start[n]
    return _sub_default(kind, f, row[n])


def _write_values(cls, kind, rec, start):
    """-> (the set of field bits, the bytes of the values)."""
    fields = _fields(cls)
    sent = rec.get("sent") or {}
    row = rec.get("row") or {}
    head = rec.get("head")
    if head is not None:
        chosen = {b - 2 for b in head if b >= 2}
        if chosen and max(chosen) >= len(fields):
            raise ValueError("a head bit beyond the fields of the class")
    else:
        chosen = set()
        for i, f in enumerate(fields):
            n = f["name"]
            if n in sent or (n in row and _raw_of(kind, f, row, start) != start[n]):
                chosen.add(i)
    out = bytearray()
    for i in sorted(chosen):
        f = fields[i]
        n = f["name"]
        if n in sent:
            wire = sent[n]
        else:
            wire = _wire_value(f, _raw_of(kind, f, row, start), start[n])
        out += _write_value(f, wire)
    return {i + 2 for i in chosen}, bytes(out)


def _classes(ctx):
    return (ctx or {}).get("classes") or {}


def _class_of_kind(ctx, number, kind):
    cls = _classes(ctx).get(number)
    if cls is None:
        raise ProtocolError("class %d is not declared" % number)
    if cls["kind"] != kind:
        raise ProtocolError("class %d is of the wrong kind" % number)
    return cls


def _pair(entry):
    if entry is None:
        return None
    if isinstance(entry, dict):
        return entry["class"], entry["row"]
    return entry[0], entry[1]


def _base_player(ctx):
    c = ctx or {}
    if c.get("base_player") is not None:
        return _pair(c["base_player"])
    base = c.get("base")
    if base is not None:
        for key in (0, "player"):
            if base.get(key) is not None:
                return _pair(base[key])
    return None


# ------------------------------------------------------------- bodies


def _cur_serial(ctx):
    lv = (ctx or {}).get("level")
    if isinstance(lv, dict):
        return lv.get("serial")
    return lv


def _no_level(ctx):
    """True when ctx says that no LEVEL has been read: its key "level" is there and holds None or 0 (6.5)."""
    c = ctx or {}
    return "level" in c and _cur_serial(c) in (None, 0)


def _same_level(serial, ctx):
    if _no_level(ctx):
        raise Ignore("no LEVEL has been read: every message with a serial is discarded")
    cur = _cur_serial(ctx)
    if cur is not None and serial != cur:
        raise Ignore("serial %d is not that of the current level" % serial)


_GAME_RE = re.compile(rb"[A-Za-z0-9_-]{1,63}")


def _dec_level(r, ctx, sender):
    out = {}
    out["serial"] = r.varint()
    out["flags"] = r.varint()
    out["tick_usec"] = r.varint()
    out["player"] = r.varint()
    out["game"] = r.string()
    out["map"] = r.string()
    out["title"] = r.string()
    out["movement"] = r.name()
    out["move_id"] = r.run()
    cur = _cur_serial(ctx)
    if _no_level(ctx):
        # 7.1: 1 for the first level of a connection; 13: a demo takes its first serial as it stands (not zero).
        if out["serial"] == 0 or (out["serial"] != 1 and not (ctx or {}).get("demo")):
            raise ProtocolError("serial is not one more than the serial before")
    elif out["serial"] == 0 or (cur is not None and out["serial"] != cur + 1):
        raise ProtocolError("serial is not one more than the serial before")
    if not 1000 <= out["tick_usec"] <= 1000000:
        raise ProtocolError("tick_usec outside its range")
    if out["player"] >= _limit(ctx, "max_entities"):
        raise ProtocolError("player at or above max_entities")
    if not _GAME_RE.fullmatch(out["game"]):
        raise ProtocolError("game directory")
    if len(out["map"]) > 63 or len(out["title"]) > 255 or len(out["move_id"]) > 64:
        raise ProtocolError("map, title or move_id too long")
    prev = (ctx or {}).get("game")
    lv = (ctx or {}).get("level")
    if prev is None and isinstance(lv, dict):
        prev = lv.get("game")
    if prev is not None and prev != out["game"]:
        raise ProtocolError("another game directory on one connection")
    return out


def _enc_level(v, ctx):
    return (
        enc_varint(v["serial"])
        + enc_varint(v.get("flags", 0))
        + enc_varint(v["tick_usec"])
        + enc_varint(v.get("player", 0))
        + enc_string(v["game"])
        + enc_string(v["map"])
        + enc_string(v.get("title", b""))
        + enc_name(v["movement"])
        + enc_run(v.get("move_id", b""))
    )


def _dec_classdef(r, ctx, sender):
    out = {}
    out["class"] = r.varint()
    out["kind"] = r.varint()
    out["name"] = r.name()
    out["rate"] = r.varint()
    out["count"] = r.varint()
    if not 1 <= out["class"] <= 65535:
        raise ProtocolError("class number outside 1 to 65535")
    if out["count"] > 255:
        raise ProtocolError("more than 255 fields")
    if out["kind"] == 5 and out["rate"] == 0:
        raise ProtocolError("a rate of zero in a class of kind 5")
    fields = []
    names = set()
    tables = (ctx or {}).get("tables")
    for _ in range(out["count"]):
        f = {}
        f["name"] = r.name()
        f["form"] = r.varint()
        f["enc"] = r.varint()
        f["param"] = r.varint()
        f["flags"] = r.varint()
        if f["name"] in names:
            raise ProtocolError("two fields of one class with the same name")
        names.add(f["name"])
        _check_field(out["kind"], f, tables)
        fields.append(f)
    out["fields"] = fields
    classes = _classes(ctx)
    if out["class"] in classes:
        raise ProtocolError("a class number declared twice")
    if any(c["name"] == out["name"] for c in classes.values()):
        raise ProtocolError("two classes with the same name")
    if out["kind"] == 4 and any(c["kind"] == 4 for c in classes.values()):
        raise ProtocolError("a second class of kind 4")
    if len(classes) + 1 > _limit(ctx, "max_classes"):
        raise ProtocolError("more than max_classes classes")
    return out


def _enc_classdef(v, ctx):
    fields = v.get("fields", [])
    if "count" in v and v["count"] != len(fields):
        raise ValueError("count disagrees with the fields")
    out = (
        enc_varint(v["class"])
        + enc_varint(v["kind"])
        + enc_name(v["name"])
        + enc_varint(v.get("rate", 0))
        + enc_varint(len(fields))
    )
    for f in fields:
        out += (
            enc_name(f["name"])
            + enc_varint(f["form"])
            + enc_varint(f["enc"])
            + enc_varint(f.get("param", 0))
            + enc_varint(f.get("flags", 0))
        )
    return out


def _dec_tabledef(r, ctx, sender):
    out = {}
    out["table"] = r.varint()
    out["name"] = r.name()
    out["entries"] = r.varint()
    out["length"] = r.varint()
    if not 1 <= out["table"] <= 65535:
        raise ProtocolError("table number outside 1 to 65535")
    tables = (ctx or {}).get("tables") or {}
    if out["table"] in tables:
        raise ProtocolError("a table number declared twice")
    if len(tables) + 1 > _limit(ctx, "max_tables"):
        raise ProtocolError("more than max_tables tables")
    total = sum(t["entries"] for t in tables.values()) + out["entries"]
    if total > _limit(ctx, "max_table_entries"):
        raise ProtocolError("more than max_table_entries entries")
    return out


def _enc_tabledef(v, ctx):
    return enc_varint(v["table"]) + enc_name(v["name"]) + enc_varint(v["entries"]) + enc_varint(v["length"])


def _dec_tableset(r, ctx, sender):
    out = {}
    out["table"] = r.varint()
    out["index"] = r.varint()
    out["value"] = r.rest()
    t = _table_of((ctx or {}).get("tables"), out["table"])
    if t is None:
        raise ProtocolError("a TABLESET for a table that was not declared")
    if out["index"] >= t["entries"]:
        raise ProtocolError("an index at or beyond entries")
    if len(out["value"]) > t["length"]:
        raise ProtocolError("a value longer than length")
    if b"\x00" in out["value"]:
        raise ProtocolError("a value that holds a zero byte")
    values = t.get("values")
    if values is not None:
        used = sum(
            len(x)
            for tt in (ctx or {}).get("tables").values()
            for k, x in (tt.get("values") or {}).items()
            if not (tt is t and k == out["index"])
        )
        if used + len(out["value"]) > _limit(ctx, "max_table_bytes"):
            raise ProtocolError("table values pass max_table_bytes")
    return out


def _enc_tableset(v, ctx):
    return enc_varint(v["table"]) + enc_varint(v["index"]) + bytes(v.get("value", b""))


def _dec_baseline(r, ctx, sender):
    out = {}
    out["entity"] = r.varint()
    out["class"] = r.varint()
    out["head"] = r.bits()
    if out["entity"] == 0:
        raise ProtocolError("a baseline for entity number zero")
    if out["entity"] >= _limit(ctx, "max_entities"):
        raise ProtocolError("entity number at or above max_entities")
    cls = _class_of_kind(ctx, out["class"], 1)
    if out["head"] & {0, 1}:
        raise ProtocolError("head bits 0 and 1 are zero in a baseline")
    if out["entity"] in ((ctx or {}).get("baselines") or {}):
        raise ProtocolError("a second BASELINE for the same entity number")
    out["start"] = "zero"
    start = _start_row(cls, 1, None)
    out["sent"], out["row"] = _read_values(r, cls, 1, out["head"], start, ctx)
    if not r.eof():
        raise ProtocolError("bytes after the record")
    return out


def _enc_baseline(v, ctx):
    cls = _class_of_kind(ctx, v["class"], 1)
    start = _start_row(cls, 1, None)
    bits, values = _write_values(cls, 1, v, start)
    return enc_varint(v["entity"]) + enc_varint(v["class"]) + enc_bits(bits) + values


def _dec_player_record(r, ctx, base):
    rec = {}
    rec["head"] = r.bits()
    if 0 in rec["head"]:
        raise ProtocolError("head bit 0 in a player record")
    if 1 in rec["head"]:
        rec["ref"] = r.varint()
        if rec["ref"] & 1:
            raise ProtocolError("a player record that refers to a baseline")
        rec["class"] = rec["ref"] >> 1
        cls = _class_of_kind(ctx, rec["class"], 2)
        rec["start"] = "zero"
        start = _start_row(cls, 2, None)
    else:
        if base == 0:
            raise ProtocolError("a player record without head bit 1 and no base")
        rec["start"] = "base"
        bp = _base_player(ctx)
        if bp is None:
            if rec["head"]:
                raise ValueError("ctx holds no player record of the base (ctx['base'][0])")
            rec["class"] = None
            rec["sent"] = {}
            rec["row"] = {}
            return rec
        rec["class"] = bp[0]
        cls = _class_of_kind(ctx, rec["class"], 2)
        start = _start_row(cls, 2, bp[1])
    rec["sent"], rec["row"] = _read_values(r, cls, 2, rec["head"], start, ctx)
    return rec


def _starts_fresh(rec):
    """True when a record is to carry head bit 1."""
    head = rec.get("head")
    if head is not None:
        return 1 in head
    if rec.get("ref") is not None:
        return True
    return rec.get("start", "zero") in ("zero", "baseline")


def _enc_player_record(rec, ctx, base):
    if _starts_fresh(rec):
        number = rec["class"] if rec.get("class") is not None else rec["ref"] >> 1
        cls = _class_of_kind(ctx, number, 2)
        start = _start_row(cls, 2, None)
        bits, values = _write_values(cls, 2, rec, start)
        return enc_bits(bits | {1}) + enc_varint(number * 2) + values
    if base == 0:
        raise ValueError("a player record with no base carries head bit 1")
    bp = _base_player(ctx)
    if bp is None:
        if rec.get("head") or rec.get("sent") or rec.get("row"):
            raise ValueError("ctx holds no player record of the base (ctx['base'][0])")
        return enc_bits(set())
    cls = _class_of_kind(ctx, bp[0], 2)
    start = _start_row(cls, 2, bp[1])
    bits, values = _write_values(cls, 2, rec, start)
    return enc_bits(bits) + values


def _dec_snap(r, ctx, sender):
    out = {}
    out["level"] = r.varint()
    _same_level(out["level"], ctx)
    out["number"] = r.varint()
    if out["number"] == 0:
        raise ProtocolError("a SNAP numbered 0")
    out["base"] = r.varint()
    base = None
    if out["base"]:
        # 6.2, 8.3: the level, the number and the base decide; a SNAP discarded for its base is read no further.
        base = (ctx or {}).get("base")
        if base is None or out["base"] >= out["number"]:
            raise Ignore("a SNAP whose base is not held")
    out["tick"] = r.varint()
    out["pf"] = r.varint()
    if (out["pf"] >> 1) >= _limit(ctx, "max_parts"):
        raise ProtocolError("more parts than max_parts")
    if out["pf"] >> 1 == 0:
        out["input"] = r.varint()
        out["player"] = _dec_player_record(r, ctx, out["base"])
        out["vis"] = r.run()
    records = []
    entity = 0
    max_entities = _limit(ctx, "max_entities")
    baselines = (ctx or {}).get("baselines") or {}
    while not r.eof():
        rec = {}
        rec["step"] = r.varint()
        if rec["step"] == 0:
            raise ProtocolError("a step of zero")
        entity += rec["step"]
        if entity >= max_entities:
            raise ProtocolError("entity number at or above max_entities")
        rec["entity"] = entity
        rec["head"] = r.bits()
        held = _pair(base.get(entity)) if base is not None else None
        if 0 in rec["head"]:
            if rec["head"] != {0}:
                raise ProtocolError("head bit 0 together with another bit")
            if held is None:
                raise ProtocolError("a removal for an entity the base does not hold")
            records.append(rec)
            continue
        if 1 in rec["head"]:
            rec["ref"] = r.varint()
            rec["class"] = rec["ref"] >> 1
            cls = _class_of_kind(ctx, rec["class"], 1)
            if rec["ref"] & 1:
                bl = _pair(baselines.get(entity))
                if bl is None or bl[0] != rec["class"]:
                    raise ProtocolError("a ref to a baseline the client does not hold")
                rec["start"] = "baseline"
                start = _start_row(cls, 1, bl[1])
            else:
                rec["start"] = "zero"
                start = _start_row(cls, 1, None)
        else:
            if held is None:
                raise ProtocolError("a record without head bit 1 for an entity the base does not hold")
            rec["class"] = held[0]
            cls = _class_of_kind(ctx, rec["class"], 1)
            rec["start"] = "base"
            start = _start_row(cls, 1, held[1])
        rec["sent"], rec["row"] = _read_values(r, cls, 1, rec["head"], start, ctx)
        records.append(rec)
    out["records"] = records
    return out


def _is_removal(rec):
    head = rec.get("head")
    return bool(rec.get("remove")) or (head is not None and 0 in head)


def _enc_snap(v, ctx):
    out = bytearray()
    for key in ("level", "number", "base", "tick", "pf"):
        out += enc_varint(v[key])
    base = (ctx or {}).get("base") if v["base"] else None
    if v["pf"] >> 1 == 0:
        out += enc_varint(v.get("input", 0))
        out += _enc_player_record(v["player"], ctx, v["base"])
        out += enc_run(v.get("vis", b""))
    prev = 0
    baselines = (ctx or {}).get("baselines") or {}
    for rec in v.get("records", []):
        entity = rec["entity"] if rec.get("entity") is not None else prev + rec["step"]
        if entity <= prev:
            raise ValueError("entity records are in rising order")
        out += enc_varint(entity - prev)
        prev = entity
        if _is_removal(rec):
            out += enc_bits({0})
            continue
        if _starts_fresh(rec):
            number = rec["class"] if rec.get("class") is not None else rec["ref"] >> 1
            cls = _class_of_kind(ctx, number, 1)
            from_baseline = (
                rec.get("start") == "baseline" if rec.get("start") is not None else bool(rec.get("ref", 0) & 1)
            )
            if from_baseline:
                bl = _pair(baselines.get(entity))
                if bl is None or bl[0] != number:
                    raise ValueError("no baseline for that entity and class")
                start = _start_row(cls, 1, bl[1])
            else:
                start = _start_row(cls, 1, None)
            bits, values = _write_values(cls, 1, rec, start)
            out += enc_bits(bits | {1}) + enc_varint(number * 2 + (1 if from_baseline else 0))
            out += values
        else:
            held = _pair(base.get(entity)) if base is not None else None
            if held is None:
                raise ValueError("the base does not hold entity %d" % entity)
            cls = _class_of_kind(ctx, held[0], 1)
            start = _start_row(cls, 1, held[1])
            bits, values = _write_values(cls, 1, rec, start)
            out += enc_bits(bits) + values
    return bytes(out)


def _dec_event(r, ctx, sender):
    out = {}
    out["level"] = r.varint()
    _same_level(out["level"], ctx)
    out["tick"] = r.varint()
    records = []
    while not r.eof():
        rec = {}
        rec["class"] = r.varint()
        cls = _class_of_kind(ctx, rec["class"], 3)
        rec["head"] = r.bits()
        if 0 in rec["head"]:
            raise ProtocolError("head bit 0 in an event record")
        if 1 in rec["head"]:
            rec["cmd"] = r.varint()
        rec["start"] = "zero"
        start = _start_row(cls, 3, None)
        rec["sent"], rec["row"] = _read_values(r, cls, 3, rec["head"], start, ctx)
        records.append(rec)
    out["records"] = records
    return out


def _enc_event(v, ctx):
    out = bytearray(enc_varint(v["level"]) + enc_varint(v["tick"]))
    for rec in v.get("records", []):
        cls = _class_of_kind(ctx, rec["class"], 3)
        start = _start_row(cls, 3, None)
        bits, values = _write_values(cls, 3, rec, start)
        out += enc_varint(rec["class"])
        if rec.get("cmd") is not None:
            out += enc_bits(bits | {1}) + enc_varint(rec["cmd"])
        else:
            out += enc_bits(bits)
        out += values
    return bytes(out)


def _dec_cevent(r, ctx, sender):
    out = {}
    out["level"] = r.varint()
    _same_level(out["level"], ctx)
    out["after"] = r.varint()
    records = []
    while not r.eof():
        rec = {}
        rec["class"] = r.varint()
        cls = _class_of_kind(ctx, rec["class"], 5)
        rec["head"] = r.bits()
        if rec["head"] & {0, 1}:
            raise ProtocolError("head bits 0 and 1 are zero in a client event record")
        rec["start"] = "zero"
        start = _start_row(cls, 5, None)
        rec["sent"], rec["row"] = _read_values(r, cls, 5, rec["head"], start, ctx)
        records.append(rec)
    out["records"] = records
    return out


def _enc_cevent(v, ctx):
    out = bytearray(enc_varint(v["level"]) + enc_varint(v.get("after", 0)))
    for rec in v.get("records", []):
        cls = _class_of_kind(ctx, rec["class"], 5)
        start = _start_row(cls, 5, None)
        bits, values = _write_values(cls, 5, rec, start)
        out += enc_varint(rec["class"]) + enc_bits(bits) + values
    return bytes(out)


def _input_class(ctx):
    for cls in _classes(ctx).values():
        if cls["kind"] == 4:
            return cls
    return None


def _dec_input(r, ctx, sender):
    out = {}
    out["level"] = r.varint()
    _same_level(out["level"], ctx)
    out["snap"] = r.varint()
    out["newest"] = r.varint()
    out["count"] = r.varint()
    if out["count"] > 32:
        raise ProtocolError("a count above 32")
    if out["count"] > out["newest"]:
        raise ProtocolError("a count above newest")
    sent_newest = (ctx or {}).get("newest_snap")
    if sent_newest is not None and out["snap"] > sent_newest:
        raise ProtocolError("a snap above the newest snapshot sent")
    commands = []
    cls = _input_class(ctx)
    if out["count"] and cls is None:
        raise ProtocolError("no class of kind 4 is declared")
    start = _start_row(cls, 4, None) if cls else None
    for i in range(out["count"]):
        rec = {"class": cls["class"]}
        rec["head"] = r.bits()
        if rec["head"] & {0, 1}:
            raise ProtocolError("head bits 0 and 1 are zero in a command")
        rec["start"] = "zero" if i == 0 else "before"
        rec["sent"], rec["row"] = _read_values(r, cls, 4, rec["head"], start, ctx)
        start = _start_row(cls, 4, rec["row"])
        commands.append(rec)
    if not r.eof():
        raise ProtocolError("bytes after the last command")
    out["commands"] = commands
    return out


def _enc_input(v, ctx):
    commands = v.get("commands", [])
    if "count" in v and v["count"] != len(commands):
        raise ValueError("count disagrees with the commands")
    out = bytearray(
        enc_varint(v["level"])
        + enc_varint(v.get("snap", 0))
        + enc_varint(v.get("newest", 0))
        + enc_varint(len(commands))
    )
    cls = _input_class(ctx)
    if commands and cls is None:
        raise ValueError("no class of kind 4 is declared")
    start = _start_row(cls, 4, None) if cls else None
    for rec in commands:
        bits, values = _write_values(cls, 4, rec, start)
        out += enc_bits(bits) + values
        # the next command starts from this one
        r = _R(values)
        _, row = _read_values(r, cls, 4, bits, start, ctx)
        start = _start_row(cls, 4, row)
    return bytes(out)


def _dec_close(r, ctx, sender):
    # 5.6: a body that does not hold a well-formed reason (malformed, cut short or empty) is read as reason 1, and
    # nothing is answered.  The text is read as empty: the RFC gives none, and with no reason there is no place
    # where a text could begin.
    try:
        reason = r.varint()
    except ProtocolError:
        return {"reason": 1, "text": b""}
    text = r.rest()[:255]
    out = {"reason": reason, "text": text}
    if reason > 7:  # 5.6: a reason this document does not define is read as reason 1
        out["reads_as"] = 1
    return out


def _enc_close(v, ctx):
    text = bytes(v.get("text", b""))
    if len(text) > 255:
        raise ValueError("a CLOSE text is at most 255 bytes")
    return enc_varint(v["reason"]) + text


def _dec_stream(r, ctx, sender):
    out = {}
    out["stream"] = r.varint()
    out["offset"] = r.varint()
    out["data"] = r.rest()
    allowed = (0, 1) if sender == "server" else (0,) if sender == "client" else (0, 1)
    if out["stream"] not in allowed:
        raise ProtocolError("a STREAM message for a stream that does not exist")
    # 6.4: offset plus the number of bytes greater than 2^64 - 1 is a protocol error, so that D is always a 64-bit
    # number; a message with no byte is accepted at any offset.
    if out["offset"] + len(out["data"]) > MASK64:
        raise ProtocolError("a STREAM message that reaches past offset 2^64 - 1")
    c = ctx or {}
    if c.get("delivered") is not None and c.get("window") is not None and out["data"]:
        if out["offset"] + len(out["data"]) > c["delivered"] + c["window"]:
            raise ProtocolError("a stream byte at offset D + W or beyond")
    return out


def _enc_stream(v, ctx):
    return enc_varint(v.get("stream", 0)) + enc_varint(v["offset"]) + bytes(v.get("data", b""))


def _dec_serial(key):
    def dec(r, ctx, sender):
        out = {key: r.varint()}
        _same_level(out[key], ctx)
        return out

    return dec


def _dec_command(r, ctx, sender):
    out = {"after": r.varint(), "text": r.rest()}
    if len(out["text"]) > 1023:
        raise ProtocolError("a COMMAND text longer than 1023 bytes")
    if b"\x00" in out["text"]:
        raise ProtocolError("zero byte in a text")
    return out


def _enc_command(v, ctx):
    text = bytes(v.get("text", b""))
    if len(text) > 1023:
        raise ValueError("a COMMAND text is at most 1023 bytes")
    return enc_varint(v.get("after", 0)) + text


def _dec_userinfo(r, ctx, sender):
    out = {"userinfo": r.rest()}
    if len(out["userinfo"]) > 511:
        raise ProtocolError("a user information string longer than 511 bytes")
    if b"\x00" in out["userinfo"]:
        raise ProtocolError("zero byte in a string")
    return out


def _enc_userinfo(v, ctx):
    s = bytes(v["userinfo"] if isinstance(v, dict) else v)
    if len(s) > 511:
        raise ValueError("a user information string is at most 511 bytes")
    return s


def _dec_manifest(r, ctx, sender):
    c = ctx or {}
    before = c.get("manifest_bytes") or 0
    if before + len(r.buf) > _limit(ctx, "max_manifest"):
        raise ProtocolError("MANIFEST bodies pass max_manifest")
    out = {"count": r.varint()}
    entries = []
    seen = {bytes(e["path"]).lower() for e in (c.get("manifest") or [])}
    for _ in range(out["count"]):
        e = {}
        e["path"] = r.string()
        if len(e["path"]) > 127:
            raise ProtocolError("a path longer than 127 bytes")
        e["size"] = r.varint()
        e["hash"] = r.take(32)
        e["flags"] = r.varint()
        low = e["path"].lower()
        if low in seen:
            raise ProtocolError("two entries whose paths are equal")
        seen.add(low)
        entries.append(e)
    out["entries"] = entries
    return out


def _enc_manifest(v, ctx):
    entries = v.get("entries", [])
    if "count" in v and v["count"] != len(entries):
        raise ValueError("count disagrees with the entries")
    out = bytearray(enc_varint(len(entries)))
    for e in entries:
        h = bytes(e["hash"])
        if len(h) != 32:
            raise ValueError("a hash is 32 bytes")
        if len(e["path"]) > 127:
            raise ValueError("a path is at most 127 bytes")
        out += enc_string(e["path"]) + enc_varint(e["size"]) + h + enc_varint(e.get("flags", 0))
    return bytes(out)


def _dec_filereq(r, ctx, sender):
    out = {"serial": r.varint()}
    _same_level(out["serial"], ctx)
    out["entry"] = r.varint()
    out["offset"] = r.varint()
    manifest = (ctx or {}).get("manifest")
    if manifest is not None:
        if out["entry"] >= len(manifest):
            raise ProtocolError("an entry number that is not in the manifest")
        if out["offset"] > manifest[out["entry"]]["size"]:
            raise ProtocolError("an offset beyond the entry's size")
    return out


def _enc_filereq(v, ctx):
    return enc_varint(v["serial"]) + enc_varint(v["entry"]) + enc_varint(v.get("offset", 0))


def _dec_filedata(r, ctx, sender):
    out = {}
    out["serial"] = r.varint()
    out["entry"] = r.varint()
    out["offset"] = r.varint()
    out["status"] = r.varint()
    out["data"] = r.rest()
    if len(out["data"]) > 16384:
        raise ProtocolError("FILEDATA data longer than 16384 bytes")
    return out


def _enc_filedata(v, ctx):
    data = bytes(v.get("data", b""))
    if len(data) > 16384:
        raise ValueError("FILEDATA data is at most 16384 bytes")
    return (
        enc_varint(v["serial"])
        + enc_varint(v["entry"])
        + enc_varint(v["offset"])
        + enc_varint(v.get("status", 0))
        + data
    )


def _dec_legacy(r, ctx, sender):
    out = {"level": r.varint()}
    _same_level(out["level"], ctx)
    out["data"] = r.rest()
    # The layouts of protocol 32 are not in the text, so the
    # messages cannot be told apart; only the first number is tested.
    if out["data"] and out["data"][0] not in LEGACY_NUMBERS:
        raise ProtocolError("a message LEGACY does not hold")
    return out


def _enc_legacy(v, ctx):
    return enc_varint(v["level"]) + bytes(v.get("data", b""))


def legacy_messages(data):
    """Cutting a LEGACY body into protocol 32 messages needs the
    layouts of [P32], which the RFC does not hold (B.28)."""
    raise NotImplementedError("protocol 32 message layouts are not in KP-RFC 0003 (B.28)")


def gamedata_messages(items):
    """Matching GAMEDATA items to the layouts of [P32] (9.3)."""
    raise NotImplementedError("protocol 32 message layouts are not in KP-RFC 0003 (B.28)")


def _dec_gamedata(r, ctx, sender):
    out = {"level": r.varint()}
    _same_level(out["level"], ctx)
    out["items"] = decode_gamedata_items(r.rest())
    if out["items"]:
        first = out["items"][0]
        if first["kind"] not in (1, 2, 3) or (first["value"] & 0xFF) not in LEGACY_NUMBERS:
            raise ProtocolError("a message GAMEDATA does not hold")
    return out


def _enc_gamedata(v, ctx):
    return enc_varint(v["level"]) + encode_gamedata_items(v.get("items", []))


def _dec_pad(r, ctx, sender):
    return {}


def _enc_pad(v, ctx):
    if isinstance(v, int):
        return bytes(v)
    if isinstance(v, (bytes, bytearray)):
        return bytes(v)
    return bytes((v or {}).get("size", 0))


def _enc_serial(key):
    def enc(v, ctx):
        return enc_varint(v[key] if isinstance(v, dict) else v)

    return enc


_DECODERS = {
    "PAD": _dec_pad,
    "STREAM": _dec_stream,
    "EVENT": _dec_event,
    "SNAP": _dec_snap,
    "INPUT": _dec_input,
    "CLOSE": _dec_close,
    "LEVEL": _dec_level,
    "CLASSDEF": _dec_classdef,
    "TABLEDEF": _dec_tabledef,
    "TABLESET": _dec_tableset,
    "BASELINE": _dec_baseline,
    "MANIFEST": _dec_manifest,
    "READY": _dec_serial("serial"),
    "ENTER": _dec_serial("serial"),
    "LEGACY": _dec_legacy,
    "COMMAND": _dec_command,
    "USERINFO": _dec_userinfo,
    "FILEREQ": _dec_filereq,
    "FILEDATA": _dec_filedata,
    "GAMEDATA": _dec_gamedata,
    "CEVENT": _dec_cevent,
}
_ENCODERS = {
    "PAD": _enc_pad,
    "STREAM": _enc_stream,
    "EVENT": _enc_event,
    "SNAP": _enc_snap,
    "INPUT": _enc_input,
    "CLOSE": _enc_close,
    "LEVEL": _enc_level,
    "CLASSDEF": _enc_classdef,
    "TABLEDEF": _enc_tabledef,
    "TABLESET": _enc_tableset,
    "BASELINE": _enc_baseline,
    "MANIFEST": _enc_manifest,
    "READY": _enc_serial("serial"),
    "ENTER": _enc_serial("serial"),
    "LEGACY": _enc_legacy,
    "COMMAND": _enc_command,
    "USERINFO": _enc_userinfo,
    "FILEREQ": _enc_filereq,
    "FILEDATA": _enc_filedata,
    "GAMEDATA": _enc_gamedata,
    "CEVENT": _enc_cevent,
    "HELLO": lambda v, ctx: _enc_params(v, None),
    "PARAM": lambda v, ctx: _enc_params(v, ("rate", "snap_usec")),
}


def _core_name(name):
    if isinstance(name, int) and not isinstance(name, bool):
        if name in MESSAGE_NAMES:
            return MESSAGE_NAMES[name]
        if name & 1:
            raise ProtocolError("type %d is not implemented and cannot be skipped" % name)
        raise Skip("type %d is not implemented" % name)
    key = str(name).upper()
    if key not in _CORE:
        raise ValueError("no such core message: %r" % (name,))
    return key


def decode_body(name, body, ctx=None, sender=None):
    """Decodes the body of a core message.  `name` is the name of 6.5
    (or the type number); `sender` is "client" or "server" (None: the
    side is not tested).  Raises ProtocolError, Ignore or Skip."""
    key = _core_name(name)
    frm = _CORE[key][1]
    if sender is not None and frm != "either" and sender != frm:
        raise ProtocolError("%s from the wrong side" % key)
    ctx = ctx or {}
    body = bytes(body)
    if key == "HELLO":
        return _dec_hello(body, ctx, sender)
    if key == "PARAM":
        return _dec_param(body, ctx, sender)
    return _DECODERS[key](_R(body), ctx, sender)


def encode_body(name, value, ctx=None):
    key = _core_name(name)
    return _ENCODERS[key](value, ctx or {})


def record_max_size(classdef):
    """The greatest size of a record of the class (9.1, 9.5), or None
    when it has a form 2 field of an encoding this codec does not know or
    is of a kind this codec does not know (9.1: no such bound)."""
    fixed = {
        1: 10 + 37 + 10,  # step, head, ref (8.2)
        2: 37 + 10,  # head, ref
        3: 3 + 37 + 10,  # class number, head, cmd
        4: 37,  # head (10)
        5: 3 + 37,  # class number, head: no "cmd" (9.5)
    }.get(classdef["kind"])
    if fixed is None:
        return None
    size = fixed
    for f in classdef["fields"]:
        if f["form"] == 0:
            size += 10
        elif f["form"] == 1:
            size += 4
        elif f["form"] == 2:
            if f["enc"] not in (0, 1):
                return None
            size += f["param"] + len(enc_varint(f["param"]))
        else:
            raise ValueError("a form other than 0, 1 or 2")
    return size


# -------------------------------------------------- state helpers (extra)


def ctx_apply(ctx, name, value):
    """Applies a decoded declaration to a ctx dict, in place."""
    key = _core_name(name)
    if key == "LEVEL":
        ctx["level"] = value
        ctx["game"] = value["game"]
        ctx["classes"] = {}
        ctx["tables"] = {}
        ctx["baselines"] = {}
        ctx["base"] = None
        ctx["manifest"] = []
        ctx["manifest_bytes"] = 0
    elif key == "CLASSDEF":
        ctx.setdefault("classes", {})[value["class"]] = value
    elif key == "TABLEDEF":
        t = dict(value)
        t["values"] = {}
        ctx.setdefault("tables", {})[value["table"]] = t
    elif key == "TABLESET":
        values = ctx["tables"][value["table"]].setdefault("values", {})
        if value["value"]:
            values[value["index"]] = value["value"]
        else:
            values.pop(value["index"], None)
    elif key == "BASELINE":
        ctx.setdefault("baselines", {})[value["entity"]] = (value["class"], value["row"])
    elif key == "MANIFEST":
        ctx.setdefault("manifest", []).extend(value["entries"])
    return ctx


def snapshot_state(parts, base=None):
    """The state after the decoded parts of one complete snapshot:
    {entity: (class, row)}, with the player record under key 0.  `base`
    is the state of the base snapshot.  Raises Wait when a part is
    missing and ProtocolError for the faults of 8.4."""
    parts = sorted(parts, key=lambda p: p["pf"] >> 1)
    numbers = [p["pf"] >> 1 for p in parts]
    if len(set(numbers)) != len(numbers):
        raise ProtocolError("two parts with the same part number")
    last = [p["pf"] >> 1 for p in parts if p["pf"] & 1]
    if len(last) > 1 or (last and numbers[-1] > last[0]):
        raise ProtocolError("a part numbered above the one marked last")
    first = parts[0] if parts else None
    for p in parts:
        if (p["base"], p["tick"], p["number"], p["level"]) != (
            first["base"],
            first["tick"],
            first["number"],
            first["level"],
        ):
            raise ProtocolError("parts of one snapshot that differ")
    if not last or numbers != list(range(last[0] + 1)):
        raise Wait("a part is missing")
    state = dict(base or {}) if first["base"] else {}
    for entity, (cls, row) in list(state.items()):
        # 16: an entity that has no record in a snapshot has "event" zero in it
        if entity and b"event" in row and row[b"event"] != 0:
            state[entity] = (cls, {**row, b"event": 0})
    high = 0
    for p in parts:
        if "player" in p:
            rec = p["player"]
            if rec.get("class") is not None:
                state[0] = (rec["class"], rec["row"])
        for rec in p["records"]:
            if rec["entity"] <= high:
                raise ProtocolError("entity numbers not in the order of the parts")
            high = rec["entity"]
            if 0 in rec["head"]:
                state.pop(rec["entity"], None)
            else:
                state[rec["entity"]] = (rec["class"], rec["row"])
    return state


# ------------------------------------------------------------ game bytes


def decode_gamedata_items(data):
    """The items of a GAMEDATA body after its serial:
    [{"kind", "value"}].  A position is a list of three integers
    (eighths of a unit); a float is its four bytes."""
    r = _R(data)
    out = []
    while not r.eof():
        kind = r.take(1)[0]
        if kind in (1, 2, 3):
            value = r.zigzag()
        elif kind == 4:
            value = r.take(4)
        elif kind == 5:
            end = r.buf.find(b"\x00", r.pos)
            if end < 0:
                raise ProtocolError("a string item with no zero byte")
            value = r.buf[r.pos : end]
            r.pos = end + 1
        elif kind == 6:
            value = [r.zigzag(), r.zigzag(), r.zigzag()]
        elif kind in (7, 8):
            value = r.take(1)[0]
        else:
            raise ProtocolError("an item kind the client does not know")
        out.append({"kind": kind, "value": value})
    return out


def encode_gamedata_items(items):
    out = bytearray()
    for it in items:
        kind, value = (it["kind"], it["value"]) if isinstance(it, dict) else (it[0], it[1])
        out.append(kind)
        if kind in (1, 2, 3):
            out += enc_zigzag(value)
        elif kind == 4:
            value = bytes(value)
            if len(value) != 4:
                raise ValueError("a float item is four bytes")
            out += value
        elif kind == 5:
            value = bytes(value)
            if b"\x00" in value:
                raise ValueError("a string item holds no zero byte")
            out += value + b"\x00"
        elif kind == 6:
            if len(value) != 3:
                raise ValueError("a position is three coordinates")
            for c in value:
                out += enc_zigzag(c)
        elif kind in (7, 8):
            out.append(value)
        else:
            raise ValueError("no such item kind")
    return bytes(out)


def _number_verdict(n):
    if n == 9:
        return "close-0"
    if n == 10:
        return "close-6"
    return "send" if n in LEGACY_NUMBERS else "never"


def unit_verdict(kind, unit):
    """What a server does with one unit (9.2, 9.3): "send", "close-0", "close-6", "never", or None when the
    send call handed over no byte, so that there is no unit.  `kind` is "legacy"
    (unit: the bytes of one send call) or "gamedata" (unit: the encoded
    items of one send call, or a list of items)."""
    k = str(kind).lower()
    if k == "legacy":
        unit = bytes(unit)
        if not unit:
            return "never"  # 9.2: a send call with no byte makes no unit: the server sends nothing
        return _number_verdict(unit[0])
    if k == "gamedata":
        if isinstance(unit, (bytes, bytearray)):
            if not unit:
                return "never"  # 9.2, as for LEGACY
            # 9.2: the server looks at the first item of the unit and at nothing else in it, so only that item is read
            try:
                r = _R(unit)
                kind = r.take(1)[0]
                unit = [{"kind": kind, "value": r.zigzag()}] if kind in (1, 2, 3) else [{"kind": kind, "value": 0}]
            except ProtocolError:
                return "never"  # 9.3: a unit whose first item is cut short or malformed is not sent
        if not unit:
            return "never"
        first = unit[0]
        fk, fv = (first["kind"], first["value"]) if isinstance(first, dict) else first[:2]
        if fk not in (1, 2, 3):  # 9.3: the test is made on the low eight bits of an integer first item
            return "never"
        return _number_verdict(fv & 0xFF)
    raise ValueError("kind is 'legacy' or 'gamedata'")


_PATH_RE = re.compile(rb"[A-Za-z0-9_\-./]+")
_DEVICES = {b"CON", b"PRN", b"AUX", b"NUL"} | {p + str(d).encode() for p in (b"COM", b"LPT") for d in range(10)}


def path_ok(path):
    """The first two checks of 12.5 (shape of the path, device names)."""
    path = bytes(path)
    if not _PATH_RE.fullmatch(path):
        return False
    for part in path.split(b"/"):
        if part in (b"", b".", b"..") or part.endswith(b"."):
            return False
        if part.split(b".")[0].upper() in _DEVICES:
            return False
    return True


def stuffed_sound(word):
    """The sound name that a word of "play" plays, or None when the
    name fails the path checks of 12.5."""
    name = bytes(word)
    if not name or name.endswith(b"/"):
        return None  # 16: an empty word, or one that ends with "/", is not played
    if b"." not in name:
        name += b".wav"
    if len(name) > 127:
        return None  # 16: at most 127 bytes with ".wav" added, as a path of 12.1 is
    return name if path_ok(name) else None


SIGNON_WORDS = frozenset(
    (b"new", b"configstrings", b"baselines", b"begin", b"download", b"nextdl", b"download5", b"nextdl2")
)


def is_signon_command(text):
    """True when a console command is a sign-on command of protocol 32 that a client does not send (10): its
    first word by the argument split, with every byte from 0x80 on a separator as well, is one of the named words,
    letter case included."""
    words = _split(text, _is_signon_sep)
    return bool(words) and words[0][0] in SIGNON_WORDS


def stuffed_commands(text):
    """Reads the text of one message 13 (9.4).  -> one dict for each
    command that has a word:
        {"command", "words", "action"}  with action "play" (and
        "sounds": the names to play, in order), "cmd" (and "text": the
        bytes to send as a COMMAND, or None when nothing is sent),
        "disconnect", or "discard"."""
    text = bytes(text)
    commands = []
    cur = bytearray()
    quotes = 0
    for b in text:
        if b == 0x0A or (b == 0x3B and quotes % 2 == 0):
            commands.append(bytes(cur))
            cur = bytearray()
            quotes = 0
        else:
            if b == 0x22:
                quotes += 1
            cur.append(b)
    commands.append(bytes(cur))
    out = []
    for command in commands:
        args = _split(command)
        if not args:
            continue
        words = [a for a, _, _ in args]
        entry = {"command": command, "words": words}
        first = words[0].lower()
        if first == b"play":
            entry["action"] = "play"
            entry["sounds"] = [s for s in map(stuffed_sound, words[1:]) if s is not None]
        elif first == b"cmd":
            entry["action"] = "cmd"
            if len(words) == 1:
                entry["text"] = None
            else:
                rest = command[args[0][2] :]
                i, j = 0, len(rest)
                while i < j and _is_sep(rest[i]):
                    i += 1
                while j > i and _is_sep(rest[j - 1]):
                    j -= 1
                rest = rest[i:j]
                if len(rest) > 1023 or is_signon_command(rest):  # 16, 10
                    entry["action"] = "discard"
                else:
                    entry["text"] = rest
        elif first == b"disconnect":
            entry["action"] = "disconnect"
        else:
            entry["action"] = "discard"
        out.append(entry)
    return out


# ----------------------------------------------------------------- demos

DEMO_MAGIC = bytes.fromhex("4B504E500D0A1A0A")
_DEMO_KINDS = (1, 2, 3, 4, 5)


def read_demo(data):
    """-> (records, end).  Each record is {"kind", "time", "body"}.  A
    record of a kind this codec does not know is returned with its time and
    body, never dropped: its time still counts (Section 13, "time ...
    microseconds since the record before"), and the caller skips its body
    ("A reader MUST skip a record of a kind it does not know").  `end` is
    "end" when the recording ended in order (a record of kind 5, whatever
    its body; what follows it is ignored), "cut" when the bytes end inside
    a record or between two, and "broken" when a record header holds a
    malformed varint: the file is played up to its last whole record in
    both of the last two cases, which a reader can report apart (13).
    The time of the first record is ignored.  Raises ValueError for a file
    without the signature, and ProtocolError for a file whose first two
    records, tested when whole, are not one of kind 1 and then one of
    kind 2 (13; B.46)."""
    data = bytes(data)
    if not data.startswith(DEMO_MAGIC):
        raise ValueError("not a KPNP demo")
    pos = len(DEMO_MAGIC)
    records = []
    index = 0
    while pos < len(data):
        try:
            kind, p = dec_varint(data, pos)
            time, p = dec_varint(data, p)
        except Truncated:
            return records, "cut"  # played up to its last whole record
        except ProtocolError:
            return records, "broken"
        try:
            body, p = dec_run(data, p)
        except Truncated:
            return records, "cut"
        except ProtocolError:
            return records, "broken"
        # 13 (B.46): the order is tested on whole records only, and the time of the first record is ignored
        if (index == 0 and kind != 1) or (index == 1 and kind != 2):
            raise ProtocolError("the first two records of a demo are not kind 1 and then kind 2")
        pos = p
        index += 1
        records.append({"kind": kind, "time": time, "body": body})
        if kind == 5:
            return records, "end"
    return records, "cut"


def write_demo(records):
    out = bytearray(DEMO_MAGIC)
    for rec in records:
        if isinstance(rec, dict):
            kind, time, body = rec["kind"], rec.get("time", 0), rec.get("body", b"")
        else:
            kind, time, body = rec
        out += enc_varint(kind) + enc_varint(time) + enc_run(body)
    return bytes(out)
