# SPDX-License-Identifier: GPL-2.0-or-later
"""A small reliable delivery layer behind the delivery pipe, for the tests of `kpnp_vectors.py xpair`.

It acknowledges every datagram it receives, sends stream bytes in pieces of at most 400, sends again every
unacknowledged piece 300 ms after it went out, and keeps to the peer's mtu and window. It is not a model of the RFC: it
only has to make a pair of its own kind work over a lossy link. FAKE_BUG makes it wrong in one way: `drop` loses the
second byte it delivers on stream 0, `oversize` sends a datagram of 700 bytes before the peer's HELLO, `unsupported`
answers unsupported to every op but hello.
"""

import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(os.path.dirname(HERE)))
import kpnp_xvec as xvec  # noqa: E402

BUG = os.environ.get("FAKE_BUG", "")
CHUNK = 400
RESEND_US = 300_000
HOUR = 3_600_000_000
S = {}


def reset(params):
    S.clear()
    S.update(
        conn=params["conn"],
        window=None,  # the peer's window, once its HELLO is read
        mtu=576,
        seq=0,
        sent={0: b"", 1: b""},  # the bytes queued on each stream, from offset 0
        next={0: 0, 1: 0},  # the first offset never sent
        acked={0: 0, 1: 0},  # U
        pieces=[],  # [stream, offset, end, sent_at, seq] still unacknowledged
        got={0: 0, 1: 0},  # D
        held={0: {}, 1: {}},  # offset -> bytes above D
        seen=set(),
        high=None,
        owe=0,
        empties=0,
        received=0,
        closes=[],
        close=None,
        ended=None,
        outbox=[],
    )


def parse_literal(text):
    text = text.strip()
    if text.startswith('x"'):
        return bytes.fromhex(text[2:-1].replace(" ", ""))
    if text.startswith('"'):
        return text[1:-1].encode()
    return int(text, 16) if text.startswith("0x") else (text if text[:1].isalpha() else int(text))


def limit(stream):
    return 4096 if S["window"] is None else S["acked"][stream] + S["window"]


def piece(stream, offset, end):
    data = S["sent"][stream][offset:end]
    body = xvec_varint(stream) + xvec_varint(offset) + data
    return b"\x01" + xvec_varint(len(body)) + body


def xvec_varint(value):
    out = bytearray()
    while True:
        low = value & 0x7F
        value >>= 7
        out.append(low | (0x80 if value else 0))
        if not value:
            return bytes(out)


def header(ack_now):
    flags = 0x41 if S["high"] is not None else 0x40
    out = bytes([flags]) + struct.pack("<IH", S["conn"], S["seq"] & 0xFFFF)
    if S["high"] is not None:
        bits = 0
        for n in range(32):
            if ((S["high"] - 1 - n) & 0xFFFF) in S["seen"]:
                bits |= 1 << n
        out += struct.pack("<HIB", S["high"], bits, 0)
    return out


def build(now):
    """The next datagram at now, or None."""
    mtu = S["mtu"]
    body = b""
    sent = []
    if S["ended"] is not None and S["ended"][0] == "peer":
        return None
    if S["close"] is not None:
        if S["closes"]:
            S["closes"].pop()
            data = header(False) + S["close"]
            S["seq"] += 1
            return data
        return None
    for stream in (0, 1):
        for offset, end in due(stream, now):
            msg = piece(stream, offset, end)
            if 14 + len(body) + len(msg) <= mtu:
                body += msg
                sent.append((stream, offset, end))
    if not body and not (S["owe"] and S["empties"] < S["received"]):
        return None
    if not body:
        S["empties"] += 1
    S["owe"] = 0
    data = header(True) + body
    for stream, offset, end in sent:
        S["pieces"] = [p for p in S["pieces"] if (p[0], p[1], p[2]) != (stream, offset, end)]
        S["pieces"].append([stream, offset, end, now, S["seq"]])
        S["next"][stream] = max(S["next"][stream], end)
    S["seq"] += 1
    if BUG == "oversize" and S["window"] is None and S["seq"] == 1:
        data += bytes(700 - len(data))
    return data


def due(stream, now):
    """The (offset, end) runs to send at now: pieces unacknowledged for 300 ms, then new bytes."""
    runs = [(p[1], p[2]) for p in S["pieces"] if p[0] == stream and now - p[3] >= RESEND_US]
    start = S["next"][stream]
    top = min(len(S["sent"][stream]), limit(stream))
    while start < top:
        runs.append((start, min(start + CHUNK, top)))
        start += CHUNK
    return runs[:2]


def acknowledge(ack, bits):
    seqs = [ack] + [(ack - 1 - n) & 0xFFFF for n in range(32) if (bits >> n) & 1]
    for p in list(S["pieces"]):
        if p[4] in seqs:
            S["pieces"].remove(p)
            span = [p[1], p[2]]
            S.setdefault("done", {0: [], 1: []})[p[0]].append(span)
    for stream in (0, 1):
        spans = sorted(S.get("done", {0: [], 1: []})[stream])
        floor = 0
        for low, high in spans:
            if low <= floor:
                floor = max(floor, high)
        S["acked"][stream] = floor


def deliver(stream, offset, data):
    """The bytes that this datagram made delivered on stream."""
    S["held"][stream][offset] = data
    out = b""
    while True:
        spans = [o for o in S["held"][stream] if o <= S["got"][stream] < o + len(S["held"][stream][o])]
        if not spans:
            return out
        o = spans[0]
        chunk = S["held"][stream][o][S["got"][stream] - o :]
        if BUG == "drop" and stream == 0 and S["got"][0] == 0 and len(chunk) > 1:
            chunk = chunk[:1] + chunk[2:]
            S["got"][0] += 1
        out += chunk
        S["got"][stream] += len(chunk)


def on_recv(data):
    try:
        dg = xvec.read_datagram(data)
    except xvec.Malformed:
        return "discard", []
    if dg.conn != S["conn"] or dg.seq in S["seen"] or S["ended"]:
        return "discard", []
    S["seen"].add(dg.seq)
    S["received"] += 1
    if S["high"] is None or ((dg.seq - S["high"]) & 0xFFFF) in range(1, 32768):
        S["high"] = dg.seq
    if dg.ack is not None:
        acknowledge(dg.ack, dg.ack_bits)
    made = {}
    for stream, offset, payload in dg.streams:
        made[stream] = made.get(stream, b"") + deliver(stream, offset, payload)
        S["owe"] = 1
    lines = [f'delivered/{stream} = x"{chunk.hex().upper()}"' for stream, chunk in sorted(made.items()) if chunk]
    if dg.closes:
        S["ended"] = ("peer", dg.closes[0][0])
    return "ok", lines


def op_poll(now):
    data = build(now)
    busy = S["pieces"] or S["owe"] or S["closes"]
    wake = now + 100_000 if busy else now + HOUR
    if data is not None:
        return "ok", [f'bytes = x"{data.hex().upper()}"', f"wake = {wake}"]
    return "ok", ["bytes = none", f"wake = {wake}"]


def handle(op, params):
    if BUG == "unsupported" and op != "hello":
        return "unsupported", []
    now = params.get("now", 0)
    if op == "hello":
        return "ok", ['testee = "xpair-fake"', 'draft = "-13"']
    if op == "open":
        reset(params)
    elif op == "recv":
        return on_recv(params["bytes"])
    elif op == "send":
        stream = params["stream"]
        body = params["body"]
        S["sent"][stream] += xvec_varint(params["type"]) + xvec_varint(len(body)) + body
    elif op == "hello_peer":
        S["window"] = params.get("peer/window", 65536)
        S["mtu"] = params.get("peer/mtu", 1200)
    elif op == "close":
        text = params.get("text", b"")
        S["close"] = b"\x07" + xvec_varint(1 + len(text)) + xvec_varint(params["reason"]) + text
        S["closes"] = [1, 2, 3]
        S["ended"] = ("closed", params["reason"])
    elif op == "poll":
        return op_poll(now)
    elif op == "ended":
        if S["ended"] is None:
            return "open", []
        return "ok", [f'cause = "{S["ended"][0]}"', f"reason = {S['ended'][1]}", 'text = ""']
    return "ok", []


def serve():
    stdin, stdout = sys.stdin.buffer, sys.stdout.buffer
    while True:
        first = stdin.readline()
        if not first:
            return
        op = first.decode("latin-1").split()[1]
        params = {}
        while True:
            line = stdin.readline().decode("latin-1").rstrip("\r\n")
            if line == "end":
                break
            path, _, text = line.partition(" = ")
            params[path] = parse_literal(text)
        status, lines = handle(op, params)
        stdout.write((status + "\n" + "".join(x + "\n" for x in lines) + "end\n").encode("latin-1"))
        stdout.flush()


if __name__ == "__main__":
    serve()
