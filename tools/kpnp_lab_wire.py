# SPDX-License-Identifier: GPL-2.0-or-later
"""The wire accountant of the performance lab: bytes by message, by record part and by field, from a capture.

    python tools/kpnp_lab_wire.py CAPTURE [--json FILE] [--whatif NAME[,NAME...]] [--delay-us N] [--source lib|engine]
                                          [--strict]

CAPTURE is the file `kpnp-esim lab --capture` writes, or an engine's in the same form, one datagram a line in the
order the datagrams entered a link (tests/perf/lab/results-schema.md, "Capture format"):

    <time_us> <dir> <peer> <len> <hex>        dir is c>s or s>c; "#" begins a comment; at most 65535 bytes a line

The first line of the lab's capture is "# kpnp-lab-capture/1" and its last "# end <n>", n the datagram lines written;
a capture whose end line is missing, or counts other than the lines read, is not known to be whole ("complete" 0).

The accountant reads each peer's datagrams with the second codec (tests/xcodec/kpnp_x09.py, written from the RFC alone),
reassembles each side's stream 0 by offset, bounded by the receiving side's "window" (the stream's bytes are
never held past it), applies the declarations it delivers (LEVEL, CLASSDEF, TABLEDEF, TABLESET, BASELINE) and decodes
every SNAP and INPUT against them, snapshot by snapshot, keeping the state of each complete snapshot as the base of
the next. A capture holds datagrams as they were sent, lost ones included, so a stream is whole unless the capture
was cut; a hole that is left is counted.

What it never does is trust the capture: every count and length is bounded by the line or the message it came
from, a line that does not fit is a finding and is skipped, a datagram the codec discards is counted as malformed
and as "other", a message that does not decode is a finding, and none of them stops the reading. A finding names
its line; the first 100 are listed, the rest only counted. The exit status is 0 when the capture was read (findings
or not), 1 with --strict and a finding, 2 when it could not be read at all.

The result (--json FILE, else standard output) is one JSON object, schema "kpnp-lab-wire/1":

    capture    source (lib or engine, from --source), complete (1 when the end line is there and counts the
               lines read), peers, datagrams, malformed (discarded by the codec), connectionless, connections,
               unknown_types (a message type with no name in the RFC: its count and bytes, never an error), ignored
               (SNAP or INPUT the receiver drops unread: another level, a base it does not hold), streams
               ("<peer>.<dir>.<stream>": bytes delivered and gaps left), snapshots (complete, incomplete,
               undecodable), findings and findings_total
    datagrams  per direction (c2s, s2c): count, bytes, header bytes, by_type (count and bytes of each message type in a
               datagram: type, length and body; "other" is what the codec refuses and what has no name) and by_cause
               (as the lab's C counters give them, so that the two can be compared)
    snap       the head fields of part 0 and of the later parts apart (head.part0, head.later: what a later part
               says again is read from the second); the player record (head, ref, fields); the entity records (step,
               head, ref, removals, where each started); fields (for each entity field: records that set it, bytes,
               and from where those records started; the reader divides for a mean); parts per snapshot and base age
               (the base field itself), as summaries
    level      the messages of server stream 0 by type, TABLESET by table, BASELINE, the STREAM framing around them,
               and the client's stream 0 messages apart
    input      head fields, commands per INPUT, bytes per command, repeated commands, fields
    whatifs    for each what-if asked, the bytes of the capture's datagrams before and after, saved, and the same for
               each direction; its basis ("structure": datagram counts and declarations, which the lab models;
               "traffic": values that only real play gives), its bound ("upper", "lower" or "as_computed": which way
               the figure errs, below) and, for a traffic what-if on a capture of --source lib, "trial": 1 (a trial of
               the tool on a synthetic scene, never a finding)

A what-if is computed from decoded values only; it does not re-pack datagrams, so the datagram count stays and a
saving in a stream counts once, for the bytes as first delivered. What-ifs are not additive: hdr-compact and
hdr-ack-omit save out of the same seven bytes, and no two may be summed. --whatif takes names, "all" (every one that
needs no argument, the default) or a name with its argument. Each with its basis and bound:

    hdr-compact       structure, as computed. Acknowledgement bits as a bit string of the missing datagrams: ack, the
                      bit string, delay
    hdr-s2c-noid      structure, as computed. A server datagram without the connection identifier (4 bytes)
    hdr-ack-omit[=K]  structure, as computed. The three acknowledgement fields left out of a datagram when the side has
                      sent the same ack and ack bits in each of its last K datagrams (default 3): 7 bytes
    last-nolen        structure, as computed. The last message of a datagram without its length
    part-nohead       structure, as computed. A later part of a snapshot without the base and tick part 0 gave (its
                      level, number and part field stay, so that it can be placed)
    snap-rel          traffic, as computed. SNAP's tick, and input, as zigzag differences from the base's (the base is
                      held by the client, so the form decodes)
    input-rel         traffic, upper bound. INPUT's snap and newest as zigzag differences from the connection's
                      previous INPUT's; INPUT is not delivered reliably, so the server may not hold that INPUT and no
                      decodable form reaches the figure under loss
    tableset-batch    structure, lower bound. Runs of TABLESET messages of one table as one message (a body at most
                      1024 bytes); the datagrams, their headers and the resends a shorter stream saves are not counted
    baseline-batch    structure, lower bound. Runs of BASELINE messages as one message (a body at most 1024 bytes); as
                      tableset-batch
    classdef-profile  structure, upper bound. A CLASSDEF of the registered "kp." names as the class number and the
                      name; its fields are never compared with a registered profile, so every such class is taken
    level-keep        structure, lower bound. From a connection's second level on, the declarations the level before
                      had (the same class, table or table entry with the same bytes) left out; as tableset-batch
    repeats-acked     traffic, upper bound with --delay-us 0 (the default), else as computed. The oldest commands of
                      an INPUT left out while the datagrams that carried them are known acknowledged (the server's
                      acknowledgements count once --delay-us microseconds have passed since they were sent)
    order=FILE        traffic, as computed. Field names, one a line, taken first in that order (the others keep their
                      order): the bytes of the head bit strings of every record (SNAP, BASELINE, INPUT) when each class
                      is so ordered
    enc=FIELD:FORM/ENC/PARAM
                      traffic, as computed for the records that send the field today. FIELD, in every class that has
                      it, declared another way: a form 0 integer as another encoding or as form 1 (a float), a form 1
                      float only as form 1. The bytes of its values, record by record; the set of records that send it
                      is held fixed, though a coarser encoding would send it less often
    (A traffic what-if depends on real play: it is confirmed or dropped on engine captures only, and on the lab's
    synthetic scenes it is a trial run of the tool, marked "trial".)

Standard library only; the second codec is imported by its path, as tests/xcodec/xcodec_repl.py does.
"""

import argparse
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "tests", "xcodec"))
import kpnp_x09 as k  # noqa: E402  (the second codec)

SCHEMA = "kpnp-lab-wire/1"
MAX_DATAGRAM = 65535  # the most bytes of one datagram a line may hold
MAX_LINE = 2 * MAX_DATAGRAM + 256
MAX_LISTED = 100  # findings listed in full
MAX_CONNS = 4096  # connections kept (a capture that has more is counted, not decoded)
HISTORY = 64  # snapshots kept as bases until the client's HELLO gives its history
MAX_HISTORY = 1024  # the most a HELLO may state (RFC 4.5)
MAX_DIGITS = 20  # a time, peer or length of more digits is refused (64 bits need 20)
MAX_WINDOW = 1 << 24  # the most stream bytes held out of order, whatever a HELLO says
BATCH_BODY = 1024
DIRS = ("c2s", "s2c")
SIDE = {"c2s": "client", "s2c": "server"}
S2C_CAUSES = ("close", "snap", "snap_part", "stream", "unit", "ack", "other")
C2S_CAUSES = ("close", "input_cmd", "input_ack", "stream", "ack", "cevent", "other")
UNITS = ("EVENT", "LEGACY", "GAMEDATA")
WHATIF_ALL = (
    "hdr-compact",
    "hdr-s2c-noid",
    "hdr-ack-omit",
    "last-nolen",
    "part-nohead",
    "snap-rel",
    "input-rel",
    "tableset-batch",
    "baseline-batch",
    "classdef-profile",
    "level-keep",
    "repeats-acked",
)
WHATIF_ARG = ("order", "enc")
TRAFFIC = ("snap-rel", "input-rel", "repeats-acked", "order", "enc")  # the rest: basis "structure"
BOUND = {
    "input-rel": "upper",
    "classdef-profile": "upper",
    "tableset-batch": "lower",
    "baseline-batch": "lower",
    "level-keep": "lower",
}  # the rest: "as_computed" (repeats-acked: upper with --delay-us 0)
SOURCES = ("lib", "engine")


# ---------------------------------------------------------------- small helpers


def vsize(v):
    """The bytes of v as a varint."""
    return len(k.enc_varint(v))


def zsize(v):
    """The bytes of v as a zigzag varint."""
    return len(k.enc_zigzag(v))


def bsize(bits):
    """The bytes of a set of bit numbers as a bit string."""
    return len(k.enc_bits(bits))


def summary(values):
    """The summary of a list of integers as the lab's C side gives it: nearest rank, all zero when empty."""
    v = sorted(values)
    n = len(v)
    if n == 0:
        return {"n": 0, "sum": 0, "min": 0, "median": 0, "p90": 0, "p99": 0, "max": 0}

    def rank(p):
        r = n // 100 * p + (n % 100 * p + 99) // 100
        return v[(r or 1) - 1]

    return {"n": n, "sum": sum(v), "min": v[0], "median": rank(50), "p90": rank(90), "p99": rank(99), "max": v[-1]}


class Counts:
    """Counters of {name: [count, bytes]}."""

    def __init__(self):
        self.d = {}

    def add(self, name, nbytes, count=1):
        e = self.d.setdefault(name, [0, 0])
        e[0] += count
        e[1] += nbytes

    def out(self):
        return {name: {"count": e[0], "bytes": e[1]} for name, e in self.d.items()}


def text(name):
    """A field or class name for a key: its characters."""
    return name.decode("latin-1") if isinstance(name, bytes) else str(name)


def field_size(f, sent):
    """The bytes of a field's value as the wire carried it (sent is what the decoder reports)."""
    if f["form"] == 0:
        return zsize(sent) if f["enc"] in (1, 2, 3) else vsize(sent)
    if f["form"] == 1:
        return 4
    return len(k.enc_run(sent))


def record_fields(cls, rec):
    """The (field, sent value) of a record, in the class's field order."""
    sent = rec.get("sent") or {}
    return [(f, sent[f["name"]]) for f in cls["fields"] if f["name"] in sent]


class Findings:
    """What was not right in the capture: the first MAX_LISTED with their lines, then only the count."""

    def __init__(self):
        self.listed = []
        self.total = 0

    def add(self, line, what):
        self.total += 1
        if len(self.listed) < MAX_LISTED:
            self.listed.append({"line": line, "what": what})


# ---------------------------------------------------------------- the capture


def parse_line(raw, number, findings):
    """One capture line as (time_us, dir, peer, bytes), or None for a comment, a blank line, or a line that is refused
    (said in findings)."""
    line = raw.rstrip("\r\n")
    if not line or line.startswith("#"):
        return None
    words = line.split(" ")
    if len(words) == 4 and words[3] == "0":
        words.append("")
    if len(words) != 5:
        findings.add(number, "a line is not <time> <dir> <peer> <len> <hex>")
        return None
    time, direction, peer, length, hexa = words
    if not all(w.isascii() and w.isdigit() for w in (time, peer, length)):
        findings.add(number, "the time, the peer or the length is not a number")
        return None
    if max(len(time), len(peer), len(length)) > MAX_DIGITS:
        findings.add(number, f"a time, peer or length of more than {MAX_DIGITS} digits")
        return None
    if direction not in ("c>s", "s>c"):
        findings.add(number, "the direction is not c>s or s>c")
        return None
    if int(length) > MAX_DATAGRAM:
        findings.add(number, f"a datagram of {length} bytes: more than {MAX_DATAGRAM}")
        return None
    if len(hexa) % 2 or not all(c in "0123456789abcdefABCDEF" for c in hexa):
        findings.add(number, "the hex is not whole pairs of hexadecimal digits")
        return None
    data = bytes.fromhex(hexa)
    if len(data) != int(length):
        findings.add(number, f"the line says {length} bytes and its hex holds {len(data)} (a line cut short)")
        return None
    return int(time), "c2s" if direction == "c>s" else "s2c", int(peer), data


class Tally:
    """What the reader saw of the capture's shape: the datagram lines (read or refused) and the end line's count."""

    def __init__(self):
        self.lines = 0
        self.end = None


def read_lines(stream, findings, tally=None):
    """The datagrams of an open text capture; a line longer than MAX_LINE is a finding and is skipped to its end.
    TALLY, when given, counts the datagram lines and keeps the count of a "# end <n>" line."""
    tally = tally if tally is not None else Tally()
    number = 0
    while True:
        raw = stream.readline(MAX_LINE + 1)
        if raw == "":
            return
        number += 1
        if len(raw) > MAX_LINE and not raw.endswith("\n"):
            findings.add(number, f"a line longer than {MAX_LINE} characters")
            tally.lines += 1
            while raw and not raw.endswith("\n"):
                raw = stream.readline(MAX_LINE)
            continue
        line = raw.rstrip("\r\n")
        if line.startswith("#"):
            words = line[1:].split()
            if len(words) == 2 and words[0] == "end" and words[1].isascii() and words[1].isdigit():
                tally.end = int(words[1]) if len(words[1]) <= MAX_DIGITS else -1
            continue
        if line:
            tally.lines += 1
        got = parse_line(raw, number, findings)
        if got is not None:
            yield (number, *got)


# ---------------------------------------------------------------- one stream


class Stream:
    """One direction's stream, reassembled by offset from what the capture holds (6.4). Bytes at or past D + W are not
    held (D delivered, W the receiver's window), a byte seen again changes nothing."""

    def __init__(self):
        self.delivered = 0
        self.window = 65536
        self.max_message = 65536
        self.pending = {}
        self.run = bytearray()
        self.broken = False
        self.dropped = 0

    def add(self, offset, data):
        """Takes a STREAM message's bytes; False when some lay beyond the window."""
        window = min(self.window, MAX_WINDOW)
        if not data:
            return True
        if offset < self.delivered:
            data = data[self.delivered - offset :]
            offset = self.delivered
        if not data:
            return True
        ok = True
        if offset + len(data) > self.delivered + window:
            data = data[: max(0, self.delivered + window - offset)]
            self.dropped += 1
            ok = False
        if data and len(data) > len(self.pending.get(offset, b"")):
            self.pending[offset] = bytes(data)
        if offset <= self.delivered:
            self._deliver()
        return ok

    def _deliver(self):
        """Moves every held segment that now joins the delivered bytes into the run, in one pass in offset order."""
        for off in sorted(self.pending):
            if off > self.delivered:
                break
            data = self.pending.pop(off)
            if off + len(data) > self.delivered:
                self.run += data[self.delivered - off :]
                self.delivered = off + len(data)

    def messages(self):
        """The whole messages the delivered bytes hold, as (type, body, bytes used); a message longer than the
        receiver's max_message breaks the stream (nothing further is read from it) and raises ProtocolError."""
        out = []
        pos = 0
        while not self.broken:
            try:
                t, body, used = k.stream_next(bytes(self.run[pos : pos + self.max_message + 20]), self.max_message)
            except k.Wait:
                break
            except k.ProtocolError:
                self.broken = True
                del self.run[:pos]
                raise
            out.append((t, body, used))
            pos += used
        del self.run[:pos]
        return out

    def gaps(self):
        """The holes left: a span of delivered bytes is missing before each held segment."""
        n = 0
        top = self.delivered
        for off in sorted(self.pending):
            if off > top:
                n += 1
            top = max(top, off + len(self.pending[off]))
        return n


# ---------------------------------------------------------------- one connection


class Conn:
    """What the accountant knows of one connection: its streams, declarations, snapshots and header history."""

    def __init__(self, peer, cid):
        self.peer = peer
        self.cid = cid
        self.stream = {("s2c", 0): Stream(), ("s2c", 1): Stream(), ("c2s", 0): Stream()}
        self.ctx = {"classes": {}, "tables": {}, "baselines": {}}
        self.levels = 0
        self.states = {}
        self.ticks = {}
        self.parts = {}
        self.input_class_seen = False
        self.seqs = {"c2s": 0, "s2c": 0}
        self.ack = {"c2s": None, "s2c": None}
        self.omit = {}
        self.max_cmd = None
        self.history = HISTORY
        self.prev_input = None
        self.carried = {}
        self.acked_cmds = set()
        self.acks = []
        self.level_keep = [{}, {}]
        self.batch = None


# ---------------------------------------------------------------- the what-ifs


class WhatIfs:
    """The what-ifs asked for. Each keeps what it saves in each direction; the hooks are called by the accountant."""

    def __init__(self, names, delay_us=0, order=None, encs=None):
        self.on = set(names)
        self.delay_us = delay_us
        self.order = order
        self.encs = encs or []
        self.saved = {}
        self.ack_k = {}
        for n in self.on:
            self.saved[n] = {"c2s": 0, "s2c": 0}
        self._ranks = {}

    def save(self, name, direction, nbytes):
        if name in self.saved:
            self.saved[name][direction] += nbytes

    def want(self, name):
        return name in self.on

    # -- headers
    def header(self, conn, direction, hdr, other_sent):
        flags = hdr["flags"]
        if "hdr-s2c-noid" in self.on and direction == "s2c":
            self.save("hdr-s2c-noid", direction, 4)
        if not flags & 1:
            return
        if "hdr-compact" in self.on:
            top = hdr["ack"]
            missing = {
                n for n in range(32) if not hdr["ack_bits"] >> n & 1 and (other_sent > 65535 or top - 1 - n >= 0)
            }
            self.save("hdr-compact", direction, 7 - (2 + bsize(missing) + 1))
        for name in [n for n in self.on if n.startswith("hdr-ack-omit")]:
            self._ack_omit(name, conn, direction, hdr)

    def _ack_omit(self, name, conn, direction, hdr):
        want = int(name.partition("=")[2] or 3)
        state = conn.omit.setdefault((name, direction), [None, 0])
        vals = (hdr["ack"], hdr["ack_bits"])
        if state[0] == vals:
            if state[1] >= want:
                self.save(name, direction, 7)
            else:
                state[1] += 1
        else:
            state[0], state[1] = vals, 1

    def messages(self, direction, pairs):
        if "last-nolen" in self.on and pairs:
            self.save("last-nolen", direction, vsize(len(pairs[-1][1])))

    # -- snapshots and input
    def snap_part(self, conn, dec):
        if "part-nohead" in self.on and dec["pf"] >> 1:
            self.save("part-nohead", "s2c", vsize(dec["base"]) + vsize(dec["tick"]))
        if "snap-rel" not in self.on or not dec["base"]:
            return
        base = conn.ticks.get(dec["number"] - dec["base"])
        if base is None:
            return
        gain = vsize(dec["tick"]) - zsize(dec["tick"] - base[0])
        if "input" in dec:
            gain += vsize(dec["input"]) - zsize(dec["input"] - base[1])
        self.save("snap-rel", "s2c", gain)

    def input_head(self, conn, dec):
        if "input-rel" in self.on and conn.prev_input is not None:
            ps, pn = conn.prev_input
            old = vsize(dec["snap"]) + vsize(dec["newest"])
            self.save("input-rel", "c2s", old - zsize(dec["snap"] - ps) - zsize(dec["newest"] - pn))

    def input_acked(self, conn, dec, time, seq, body_len, ctx):
        """repeats-acked: the INPUT's oldest commands that the server is known to hold, left out."""
        if "repeats-acked" not in self.on:
            return
        while conn.acks and conn.acks[0][0] + self.delay_us <= time:
            _, ack, bits = conn.acks.pop(0)
            for s in k.acked_sequences(ack, bits):
                if s in conn.carried:
                    lo, hi = conn.carried.pop(s)
                    conn.acked_cmds.update(range(lo, hi + 1))
        cmds = dec["commands"]
        if not cmds:
            return
        lo = dec["newest"] - len(cmds) + 1
        drop = 0
        while drop < len(cmds) and lo + drop in conn.acked_cmds:
            drop += 1
        conn.carried[seq] = (lo, dec["newest"])
        if len(conn.carried) > 4096:
            conn.carried.pop(next(iter(conn.carried)))
        if len(conn.acked_cmds) > 8192:
            conn.acked_cmds = {c for c in conn.acked_cmds if c > dec["newest"] - 64}
        if drop:
            whole = {"level": dec["level"], "snap": dec["snap"], "newest": dec["newest"], "commands": cmds}
            kept = dict(whole, commands=cmds[drop:])
            old = len(k.encode_body("INPUT", whole, ctx))
            new = len(k.encode_body("INPUT", kept, ctx))
            self.save("repeats-acked", "c2s", old - new + vsize(old) - vsize(new))

    # -- records
    def record(self, cls, rec, start, kind):
        """order= and enc=: a decoded record of class cls; start is the row it began from (a dict, None for zero)."""
        head = rec.get("head")
        if head is None:
            return
        if self.order is not None:
            new = self._new_head(cls, head)
            self.save_order(kind, bsize(head) - bsize(new))
        for name, form, enc, param in self.encs:
            self._enc(cls, rec, start, name, (form, enc, param), kind)

    def save_order(self, kind, nbytes):
        self.save("order", "c2s" if kind == "input" else "s2c", nbytes)

    def _new_head(self, cls, head):
        key = (cls["class"], tuple(f["name"] for f in cls["fields"]))
        rank = self._ranks.get(key)
        if rank is None:
            names = [f["name"] for f in cls["fields"]]
            first = [n for n in self.order if n in names]
            rank = {n: i for i, n in enumerate(first + [n for n in names if n not in first])}
            self._ranks[key] = rank
        names = [f["name"] for f in cls["fields"]]
        flags = {b for b in head if b < 2}
        return flags | {2 + rank[names[b - 2]] for b in head if b >= 2}

    def _enc(self, cls, rec, start, name, new, kind):
        field = next((f for f in cls["fields"] if text(f["name"]) == name), None)
        if field is None or field["name"] not in (rec.get("sent") or {}):
            return
        old = field_size(field, rec["sent"][field["name"]])
        size = self._new_size(field, rec, start, new)
        if size is not None:
            self.save(f"enc={name}:{new[0]}/{new[1]}/{new[2]}", "c2s" if kind == "input" else "s2c", old - size)

    @staticmethod
    def _new_size(field, rec, start, new):
        form, enc, param = new
        value = rec["row"].get(field["name"])
        if field["form"] == 1:
            return 4 if form == 1 else None
        if form == 1:
            return 4
        before = (start or {}).get(field["name"], 0)
        if enc == 0 or enc in (4, 5):
            return vsize(value & k.MASK64)
        if enc == 1:
            return zsize(value)
        if enc == 2:
            return zsize(value - before)
        m = 1 << param
        return zsize((value - before + m // 2) % m - m // 2)

    # -- stream messages
    def stream_message(self, conn, direction, name, body, used, decoded):
        if direction != "s2c":
            return
        self._flush_batch(conn, name, body, used, decoded)
        if name == "LEVEL":
            conn.level_keep = [conn.level_keep[1], {}]
            return
        if name in ("CLASSDEF", "TABLEDEF", "TABLESET") and "level-keep" in self.on:
            self._keep(conn, name, body, used, decoded)
        if name == "CLASSDEF" and "classdef-profile" in self.on and decoded["name"].startswith(b"kp."):
            new = vsize(decoded["class"]) + len(k.enc_name(decoded["name"]))
            self.save("classdef-profile", "s2c", used - (1 + vsize(new) + new))

    def _keep(self, conn, name, body, used, decoded):
        key = (name, decoded.get("class", decoded.get("table")), decoded.get("index"))
        if conn.levels >= 2 and conn.level_keep[0].get(key) == body:
            self.save("level-keep", "s2c", used)
        conn.level_keep[1][key] = body

    def _flush_batch(self, conn, name, body, used, decoded):
        """tableset-batch and baseline-batch: consecutive messages of one kind (and table) are one message."""
        group = None
        part = 0
        if name == "TABLESET" and "tableset-batch" in self.on:
            group = ("tableset-batch", decoded["table"])
            part = vsize(decoded["index"]) + vsize(len(decoded["value"])) + len(decoded["value"])
        elif name == "BASELINE" and "baseline-batch" in self.on:
            group = ("baseline-batch", None)
            part = len(body)
        run = conn.batch
        if run is not None and (group is None or run["group"] != group or run["body"] + part > BATCH_BODY):
            self._close_batch(run)
            conn.batch = run = None
        if group is None:
            return
        if run is None:
            body = vsize(group[1]) if group[1] is not None else 0
            run = conn.batch = {"group": group, "n": 0, "old": 0, "body": body}
        run["n"] += 1
        run["old"] += used
        run["body"] += part

    def _close_batch(self, run):
        if run["n"] > 1:
            new = 1 + vsize(run["body"]) + run["body"]
            self.save(run["group"][0], "s2c", run["old"] - new)

    def finish(self, conns):
        for c in conns:
            if c.batch is not None:
                self._close_batch(c.batch)
                c.batch = None


# ---------------------------------------------------------------- the accountant


class Account:
    """One run of the accountant over a capture."""

    def __init__(self, whatifs=None, source="lib"):
        self.source = source
        self.tally = Tally()
        self.findings = Findings()
        self.what = whatifs or WhatIfs(())
        self.peers = set()
        self.conns = {}
        self.order = []
        self.n_dg = 0
        self.malformed = 0
        self.connless = 0
        self.unknown = Counts()
        self.ignored = Counts()
        self.dg = {d: {"count": 0, "bytes": 0, "header": 0, "types": Counts(), "causes": {}} for d in DIRS}
        self.total_bytes = 0
        self.snap_head = {"part0": Counts(), "later": Counts()}
        self.snap_player = {"head": Counts(), "ref": Counts(), "fields": Counts()}
        self.snap_entity = {n: Counts() for n in ("step", "head", "ref", "removals", "starts")}
        self.snap_fields = {}
        self.parts_per = []
        self.base_age = []
        self.snaps = {"complete": 0, "incomplete": 0, "undecodable": 0}
        self.level = {"messages": Counts(), "tableset": Counts(), "baselines": Counts(), "framing": Counts()}
        self.level_client = Counts()
        self.input_head = Counts()
        self.input_fields = Counts()
        self.cmds_per = []
        self.bytes_per_cmd = []
        self.repeated = 0
        self.last_time = None
        self.line = 0
        self.time_now = 0

    # -- the findings
    def find(self, what):
        self.findings.add(self.line, what)

    # -- one datagram
    def datagram(self, line, time, direction, peer, data):
        self.line = line
        self.n_dg += 1
        self.peers.add(peer)
        if self.last_time is not None and time < self.last_time:
            self.find("the time goes back")
        self.last_time = time
        self.time_now = time
        self.total_bytes += len(data)
        stat = self.dg[direction]
        if data[:4] == b"\xff\xff\xff\xff":
            self.connless += 1
            self._other(stat, direction, len(data))
            return
        try:
            hdr = k.decode_header(data)
            hlen = 14 if hdr["flags"] & 1 else 7
            pairs = k.split_messages(data, hlen)
            kinds = self._kinds(direction, pairs)
        except (k.Discard, k.ProtocolError) as err:
            self.malformed += 1
            self.find(f"a datagram the codec discards: {err}")
            self._other(stat, direction, len(data))
            return
        self._count(stat, direction, hlen, pairs, kinds, len(data))
        conn = self._conn(peer, hdr["connection_identifier"])
        if conn is None:
            return
        self._header(conn, direction, hdr)
        self.what.messages(direction, pairs)
        self._messages(conn, direction, hdr, pairs, time)

    def _other(self, stat, direction, n):
        stat["count"] += 1
        stat["bytes"] += n
        stat["types"].add("other", n)
        stat["causes"]["other"] = stat["causes"].get("other", 0) + 1

    def _kinds(self, direction, pairs):
        """The flags of the datagram's messages (the first varints of SNAP and INPUT read, as the C counters do)."""
        kinds = {"close": False, "snap": False, "snap0": False, "stream": False, "unit": False, "input_cmd": False}
        kinds.update(input=False, cevent=False)
        for t, body in pairs:
            name = k.MESSAGE_NAMES.get(t)
            if name == "CLOSE":
                kinds["close"] = True
            elif name == "STREAM":
                kinds["stream"] = True
            elif name in UNITS:
                kinds["unit"] = True
            elif name == "CEVENT":
                kinds["cevent"] = True
            elif name == "SNAP":
                v = self._varints(body, 5)
                kinds["snap"] = True
                kinds["snap0"] = kinds["snap0"] or v[4] >> 1 == 0
            elif name == "INPUT":
                v = self._varints(body, 4)
                kinds["input"] = True
                kinds["input_cmd"] = kinds["input_cmd"] or v[3] != 0
        return kinds

    @staticmethod
    def _varints(body, n):
        out = []
        pos = 0
        for _ in range(n):
            try:
                v, pos = k.dec_varint(body, pos)
            except k.ProtocolError:
                raise k.Discard("a message whose first fields are cut short") from None
            out.append(v)
        return out

    def _count(self, stat, direction, hlen, pairs, kinds, n):
        stat["count"] += 1
        stat["bytes"] += n
        stat["header"] += hlen
        for t, body in pairs:
            name = k.MESSAGE_NAMES.get(t)
            stat["types"].add(name or "other", len(k.enc_varint(t)) + vsize(len(body)) + len(body))
        cause = self._cause(direction, kinds, len(pairs))
        stat["causes"][cause] = stat["causes"].get(cause, 0) + 1

    @staticmethod
    def _cause(direction, g, nmsg):
        if g["close"]:
            return "close"
        if direction == "s2c":
            if g["snap"]:
                return "snap" if g["snap0"] else "snap_part"
            if g["stream"] and not g["unit"]:
                return "stream"
            return "unit" if g["unit"] else ("ack" if nmsg == 0 else "other")
        if g["input_cmd"]:
            return "input_cmd"
        if g["input"] and nmsg == 1:
            return "input_ack"
        if g["stream"]:
            return "stream"
        if nmsg == 0:
            return "ack"
        return "cevent" if g["cevent"] else "other"

    def _conn(self, peer, cid):
        conn = self.conns.get((peer, cid))
        if conn is None:
            if len(self.conns) >= MAX_CONNS:
                return None
            conn = self.conns[(peer, cid)] = Conn(peer, cid)
            self.order.append(conn)
        return conn

    def _header(self, conn, direction, hdr):
        other = "c2s" if direction == "s2c" else "s2c"
        self.what.header(conn, direction, hdr, conn.seqs[other])
        conn.seqs[direction] += 1
        if hdr["flags"] & 1 and direction == "s2c" and self.what.want("repeats-acked"):
            conn.acks.append((self.time_now, hdr["ack"], hdr["ack_bits"]))

    # -- messages
    def _messages(self, conn, direction, hdr, pairs, time):
        for t, body in pairs:
            name = k.MESSAGE_NAMES.get(t)
            if name is None:
                self.unknown.add(f"T{t}", len(k.enc_varint(t)) + vsize(len(body)) + len(body))
                continue
            try:
                if name == "STREAM":
                    self._stream(conn, direction, body, t)
                elif name == "SNAP" and direction == "s2c":
                    self._snap(conn, body)
                elif name == "INPUT" and direction == "c2s":
                    self._input(conn, body, hdr["sequence"], time)
            except k.Ignore:
                self.ignored.add(name, len(body))  # a stale level or a base not held: the receiver drops it unread
            except k.KpnpError as err:
                self.snaps["undecodable"] += name == "SNAP"
                self.find(f"{name} does not decode: {err}")

    def _stream(self, conn, direction, body, t):
        dec = k.decode_body("STREAM", body, None, SIDE[direction])
        framing = vsize(t) + vsize(len(body)) + vsize(dec["stream"]) + vsize(dec["offset"])
        if direction == "s2c" and dec["stream"] == 0:
            self.level["framing"].add("STREAM", framing)
        stream = conn.stream.get((direction, dec["stream"]))
        if stream is None:
            return
        if not stream.add(dec["offset"], dec["data"]):
            self.find("stream bytes at or beyond the receiver's window: not held")
        if dec["stream"] == 1:
            stream.run.clear()  # stream 1's bytes are counted by offset only, never kept
            return
        try:
            delivered = stream.messages()
        except k.ProtocolError as err:
            self.find(f"a stream message longer than max_message: {err}")
            return
        for t2, body2, used in delivered:
            self._stream0(conn, direction, t2, body2, used)

    def _stream0(self, conn, direction, t, body, used):
        name = k.MESSAGE_NAMES.get(t)
        counts = self.level["messages"] if direction == "s2c" else self.level_client
        counts.add(name or f"T{t}", used)
        if name is None:
            return
        try:
            decoded = self._declare(conn, direction, name, body)
        except k.KpnpError as err:
            self.find(f"{name} on stream 0 does not decode: {err}")
            return
        if decoded is None:
            return
        if direction == "s2c":
            self._level_figures(conn, name, used, decoded)
            self.what.stream_message(conn, direction, name, body, used, decoded)

    def _declare(self, conn, direction, name, body):
        """Decodes a stream 0 message that matters (a declaration, a HELLO) and applies it; None for the others."""
        ctx = conn.ctx
        if name == "HELLO":
            dec = k.decode_body("HELLO", body, {}, SIDE[direction])
            self._hello(conn, direction, dec)
            return None
        if direction != "s2c" or name not in ("LEVEL", "CLASSDEF", "TABLEDEF", "TABLESET", "BASELINE", "MANIFEST"):
            return None
        dec = k.decode_body(name, body, ctx, "server")
        k.ctx_apply(ctx, name, dec)
        if name == "LEVEL":
            conn.levels += 1
            conn.states.clear()
            conn.ticks.clear()
            conn.parts.clear()
        if name == "BASELINE":
            self._records(ctx, "baseline", [dec], None)
        return dec

    def _hello(self, conn, direction, dec):
        if direction == "c2s":
            limits = {n: v for n, v in dec.items() if isinstance(v, int)}
            conn.ctx["limits"] = limits
            conn.history = min(max(dec.get("history", HISTORY), 1), MAX_HISTORY)
            conn.stream[("s2c", 0)].window = dec.get("window", 65536)
            conn.stream[("s2c", 0)].max_message = dec.get("max_message", 65536)
        else:
            conn.stream[("c2s", 0)].window = dec.get("window", 65536)
            conn.stream[("c2s", 0)].max_message = dec.get("max_message", 65536)

    def _level_figures(self, conn, name, used, dec):
        if name == "TABLESET":
            table = conn.ctx["tables"].get(dec["table"], {})
            self.level["tableset"].add(text(table.get("name", b"table %d" % dec["table"])), used)
        elif name == "BASELINE":
            self.level["baselines"].add("BASELINE", used)

    # -- SNAP
    def _snap(self, conn, body):
        ctx = conn.ctx
        level, p = k.dec_varint(body, 0)
        number, p = k.dec_varint(body, p)
        base, _ = k.dec_varint(body, p)
        ctx["base"] = conn.states.get(number - base) if base and base < number else None
        dec = k.decode_body("SNAP", body, ctx, "server")
        self._account_snap(conn, dec, len(body))
        part = dec["pf"] >> 1
        self.what.snap_part(conn, dec)
        if part == 0:
            conn.ticks[number] = (dec["tick"], dec["input"])
        held = conn.parts.setdefault((level, number), {})
        held[part] = dec
        self._complete(conn, level, number, held, ctx["base"])

    def _complete(self, conn, level, number, held, base):
        try:
            state = k.snapshot_state(list(held.values()), base)
        except k.Wait:
            self._forget_parts(conn, number)
            return
        except k.ProtocolError as err:
            self.find(f"snapshot {number}: {err}")
            del conn.parts[(level, number)]
            return
        first = held[0]
        conn.states[number] = state
        self.snaps["complete"] += 1
        self.parts_per.append(len(held))
        self.base_age.append(first["base"])
        del conn.parts[(level, number)]
        for old in [n for n in conn.states if n < number - conn.history]:
            del conn.states[old]
            conn.ticks.pop(old, None)

    def _forget_parts(self, conn, number):
        for key in [key for key in conn.parts if key[1] < number - conn.history]:
            del conn.parts[key]
            self.snaps["incomplete"] += 1

    def _account_snap(self, conn, dec, body_len):
        head = self.snap_head["part0" if dec["pf"] >> 1 == 0 else "later"]
        total = 0
        for name in ("level", "number", "base", "tick", "pf"):
            head.add(name, vsize(dec[name]))
            total += vsize(dec[name])
        if "input" in dec:
            head.add("input", vsize(dec["input"]))
            vis = vsize(len(dec["vis"])) + len(dec["vis"])
            head.add("vis", vis)
            total += vsize(dec["input"]) + vis + self._player(conn.ctx, dec["player"])
        total += self._entities(conn, dec)
        if total != body_len:
            self.find(f"the SNAP's parts add up to {total} bytes and its body holds {body_len}")

    def _player(self, ctx, rec):
        used = bsize(rec["head"])
        self.snap_player["head"].add("head", used)
        if "ref" in rec:
            self.snap_player["ref"].add("ref", vsize(rec["ref"]))
            used += vsize(rec["ref"])
        cls = ctx["classes"].get(rec["class"]) if rec.get("class") is not None else None
        if cls is not None:
            for f, sent in record_fields(cls, rec):
                n = field_size(f, sent)
                self.snap_player["fields"].add(text(f["name"]), n)
                used += n
            base = (ctx.get("base") or {}).get(0) if rec.get("start") == "base" else None
            self.what.record(cls, rec, base[1] if base else None, "player")
        return used

    def _entities(self, conn, dec):
        ctx = conn.ctx
        used = 0
        for rec in dec["records"]:
            step = vsize(rec["step"])
            head = bsize(rec["head"])
            self.snap_entity["step"].add("step", step)
            self.snap_entity["head"].add("head", head)
            used += step + head
            if 0 in rec["head"]:
                self.snap_entity["removals"].add("removals", step + head)
                continue
            if "ref" in rec:
                self.snap_entity["ref"].add("ref", vsize(rec["ref"]))
                used += vsize(rec["ref"])
            self.snap_entity["starts"].add(rec["start"], step + head)
            used += self._entity_fields(ctx, rec)
        return used

    def _entity_fields(self, ctx, rec):
        cls = ctx["classes"][rec["class"]]
        used = 0
        for f, sent in record_fields(cls, rec):
            n = field_size(f, sent)
            fresh = {"records": 0, "bytes": 0, "from_zero": 0, "from_baseline": 0, "from_base": 0}
            e = self.snap_fields.setdefault(text(f["name"]), fresh)
            e["records"] += 1
            e["bytes"] += n
            e["from_" + rec["start"]] += 1
            used += n
        self.what.record(cls, rec, self._start(ctx, rec), "entity")
        return used

    @staticmethod
    def _start(ctx, rec):
        """The row a record started from, or None for zero."""
        if rec["start"] == "zero":
            return None
        if rec["start"] == "baseline":
            return (ctx["baselines"].get(rec["entity"]) or (None, None))[1]
        held = (ctx.get("base") or {}).get(rec["entity"])
        return held[1] if held else None

    def _records(self, ctx, kind, recs, start):
        for rec in recs:
            cls = ctx["classes"].get(rec["class"])
            if cls is not None:
                self.what.record(cls, rec, start, kind)

    # -- INPUT
    def _input(self, conn, body, seq, time):
        ctx = conn.ctx
        dec = k.decode_body("INPUT", body, ctx, "client")
        head = self.input_head
        used = 0
        for name in ("level", "snap", "newest", "count"):
            head.add(name, vsize(dec[name]))
            used += vsize(dec[name])
        cls = ctx["classes"].get(dec["commands"][0]["class"]) if dec["commands"] else None
        previous = None
        sizes = []
        for rec in dec["commands"]:
            n = bsize(rec["head"])
            for f, sent in record_fields(cls, rec):
                fs = field_size(f, sent)
                self.input_fields.add(text(f["name"]), fs)
                n += fs
            self.what.record(cls, rec, previous, "input")
            previous = rec["row"]
            sizes.append(n)
            used += n
        self.cmds_per.append(len(dec["commands"]))
        self.bytes_per_cmd.extend(sizes)
        newest = dec["newest"]
        first = newest - len(dec["commands"]) + 1
        if conn.max_cmd is not None:
            self.repeated += sum(1 for i in range(len(dec["commands"])) if first + i <= conn.max_cmd)
        conn.max_cmd = newest if conn.max_cmd is None else max(conn.max_cmd, newest)
        if used != len(body):
            self.find(f"the INPUT's parts add up to {used} bytes and its body holds {len(body)}")
        self.what.input_head(conn, dec)
        self.what.input_acked(conn, dec, time, seq, len(body), ctx)
        conn.prev_input = (dec["snap"], newest)

    # -- the result
    def result(self):
        self.what.finish(self.order)
        out = {
            "schema": SCHEMA,
            "capture": self._capture(),
            "datagrams": {d: self._dg(d) for d in DIRS},
            "snap": self._snap_out(),
            "level": self._level_out(),
            "input": self._input_out(),
            "whatifs": self._whatifs(),
        }
        return out

    def _capture(self):
        streams = {}
        for conn in self.order:
            for (direction, number), s in conn.stream.items():
                if s.delivered or s.pending:
                    streams[f"{conn.peer}.{direction}.{number}"] = {"gaps": s.gaps(), "bytes": s.delivered}
        for conn in self.order:
            self.snaps["incomplete"] += len(conn.parts)
        end = self.tally.end
        complete = 1 if end is not None and end == self.tally.lines else 0
        if end is not None and not complete:
            self.findings.add(0, f"the end line counts {end} datagrams and the capture holds {self.tally.lines}")
        return {
            "source": self.source,
            "complete": complete,
            "peers": len(self.peers),
            "datagrams": self.n_dg,
            "malformed": self.malformed,
            "connectionless": self.connless,
            "connections": len(self.order),
            "unknown_types": self.unknown.out(),
            "ignored": self.ignored.out(),
            "streams": streams,
            "snapshots": self.snaps,
            "findings": self.findings.listed,
            "findings_total": self.findings.total,
        }

    def _dg(self, direction):
        s = self.dg[direction]
        names = S2C_CAUSES if direction == "s2c" else C2S_CAUSES
        return {
            "count": s["count"],
            "bytes": s["bytes"],
            "header": s["header"],
            "by_type": s["types"].out(),
            "by_cause": {c: s["causes"].get(c, 0) for c in names},
        }

    def _snap_out(self):
        fields = {name: dict(e) for name, e in self.snap_fields.items()}
        player = {n: c.out() for n, c in self.snap_player.items() if n != "fields"}
        player["fields"] = self.snap_player["fields"].out()
        entity = {n: c.out() for n, c in self.snap_entity.items()}
        return {
            "head": {name: c.out() for name, c in self.snap_head.items()},
            "player": player,
            "entity": entity,
            "fields": fields,
            "parts_per_snapshot": summary(self.parts_per),
            "base_age": summary(self.base_age),
        }

    def _level_out(self):
        return {
            "levels": sum(c.levels for c in self.order),
            "messages": self.level["messages"].out(),
            "tableset": self.level["tableset"].out(),
            "baselines": self.level["baselines"].out().get("BASELINE", {"count": 0, "bytes": 0}),
            "stream_framing": self.level["framing"].out().get("STREAM", {"count": 0, "bytes": 0}),
            "client_messages": self.level_client.out(),
        }

    def _input_out(self):
        return {
            "head": self.input_head.out(),
            "commands_per_input": summary(self.cmds_per),
            "bytes_per_command": summary(self.bytes_per_cmd),
            "repeated_commands": self.repeated,
            "fields": self.input_fields.out(),
        }

    def _whatifs(self):
        out = {}
        for name in sorted(self.what.saved):
            by = self.what.saved[name]
            saved = by["c2s"] + by["s2c"]
            out[name] = {
                "bytes_before": self.total_bytes,
                "bytes_after": self.total_bytes - saved,
                "datagrams_before": self.n_dg,
                "datagrams_after": self.n_dg,
                "saved": saved,
                "saved_c2s": by["c2s"],
                "saved_s2c": by["s2c"],
                **self._kind(name),
            }
        return out

    def _kind(self, name):
        """The basis, the bound and the trial mark of a what-if (see the module's text)."""
        stem = name.partition("=")[0]
        basis = "traffic" if stem in TRAFFIC else "structure"
        bound = BOUND.get(stem, "as_computed")
        if stem == "repeats-acked" and self.what.delay_us == 0:
            bound = "upper"
        out = {"basis": basis, "bound": bound}
        if basis == "traffic" and self.source == "lib":
            out["trial"] = 1
        return out


# ---------------------------------------------------------------- the command


def parse_enc(arg):
    """enc= FIELD:FORM/ENC/PARAM -> (field, form, enc, param); ValueError with the reason."""
    name, _, spec = arg.partition(":")
    parts = spec.split("/")
    if not name or len(parts) != 3 or not all(p.isdigit() for p in parts):
        raise ValueError("enc= takes FIELD:FORM/ENC/PARAM, for example origin.x:0/2/0")
    form, enc, param = (int(p) for p in parts)
    if form not in (0, 1) or (form == 0 and enc > 5) or (form == 1 and enc != 0):
        raise ValueError("enc= models form 0 with encodings 0 to 5 and form 1 with encoding 0")
    if form == 0 and enc == 3 and not 8 <= param <= 32:
        raise ValueError("enc= encoding 3 needs a param of 8 to 32 bits")
    return name, form, enc, param


def read_order(path):
    """The field names of an order file: one a line, blank lines and # lines ignored, a name once."""
    names = []
    with open(path, encoding="ascii") as f:
        for raw in f.read(1 << 20).splitlines():
            line = raw.strip()
            if line and not line.startswith("#") and line.encode("ascii") not in names:
                names.append(line.encode("ascii"))
    return names


def build_whatifs(spec, delay_us):
    """The WhatIfs for the --whatif text; ValueError for a name it does not know."""
    names = []
    order = None
    encs = []
    for item in [s for s in spec.split(",") if s]:
        name, _, arg = item.partition("=")
        if item == "all":
            names.extend(WHATIF_ALL)
        elif name == "order":
            order = read_order(arg)
            names.append("order")
        elif name == "enc":
            encs.append(parse_enc(arg))
            names.append("enc={}:{}/{}/{}".format(*encs[-1]))
        elif name in WHATIF_ALL:
            if name != "hdr-ack-omit" and arg:
                raise ValueError(f"{name} takes no argument")
            names.append(item)
        else:
            raise ValueError(f"no what-if named {item!r}")
    return WhatIfs(names, delay_us, order, encs)


def account_file(path, whatifs, source="lib"):
    """The Account of the capture at path."""
    acc = Account(whatifs, source)
    with open(path, encoding="ascii", errors="replace", newline="") as f:
        for line, time, direction, peer, data in read_lines(f, acc.findings, acc.tally):
            acc.datagram(line, time, direction, peer, data)
    return acc


def main(argv=None):
    ap = argparse.ArgumentParser(description="Bytes by message, record part and field from a capture of the lab.")
    ap.add_argument("capture")
    ap.add_argument("--json", metavar="FILE", help="write the result here (default: standard output)")
    ap.add_argument("--whatif", default="all", metavar="NAMES", help="the what-ifs to compute (default: all)")
    ap.add_argument("--delay-us", type=int, default=0, help="repeats-acked: the time an acknowledgement takes")
    ap.add_argument("--source", choices=SOURCES, default="lib", help="who wrote the capture (default: lib)")
    ap.add_argument("--strict", action="store_true", help="exit 1 when the capture has a finding")
    args = ap.parse_args(argv)
    try:
        whatifs = build_whatifs(args.whatif, args.delay_us)
        acc = account_file(args.capture, whatifs, args.source)
    except (OSError, ValueError) as err:
        print(f"kpnp_lab_wire: {err}", file=sys.stderr)
        return 2
    result = acc.result()
    text_out = json.dumps(result, indent=1)
    if args.json:
        with open(args.json, "w", encoding="ascii", newline="\n") as f:
            f.write(text_out + "\n")
    else:
        print(text_out)
    return 1 if args.strict and acc.findings.total else 0


if __name__ == "__main__":
    sys.exit(main())
