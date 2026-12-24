# SPDX-License-Identifier: GPL-2.0-or-later
# ruff: noqa: SIM108, UP031
# The rules above are excused for this file: an independent model kept as written.
"""A pipe adapter for the delivery model of kpnp_xd11.

It reads requests on standard input and answers on standard output, one
request at a time, and flushes after every response:

    request  = "op" SP op LF *(param LF) "end" LF
    param    = path SP "=" SP literal
    response = status LF *(param LF) "end" LF
    status   = "ok" / "discard" / "close" SP reason / "open" /
               "unsupported" / "error" SP text
    literal  = number / x"<hex bytes>" / "<string>" / none

It holds one Delivery per "open".  Times are microseconds.  The values of
"own/<name>" and "peer/<name>" carry the HELLO parameter names of
KP-RFC 0003, Section 4.5.
"""

import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import kpnp_xd11 as kpnp  # noqa: E402

TESTEE = "xd11"
DRAFT = "-15"  # the draft that the first lines of KP-RFC 0003 name


class BadRequest(Exception):
    """The request cannot be read or lacks something."""


def parse_literal(text):
    text = text.strip()
    if text == "none":
        return None
    if text.startswith('x"') and text.endswith('"') and len(text) >= 3:
        try:
            return bytes.fromhex(text[2:-1])
        except ValueError:
            raise BadRequest("bad hex bytes") from None
    if text.startswith('"') and text.endswith('"') and len(text) >= 2:
        return text[1:-1]
    try:
        if text[:2] in ("0x", "0X"):
            return int(text[2:], 16)
        return int(text, 10)
    except ValueError:
        # A bare word is read as a string, so that "side = server" works
        # as well as side = "server".
        return text


def format_literal(value):
    if value is None:
        return "none"
    if isinstance(value, (bytes, bytearray)):
        return 'x"%s"' % bytes(value).hex().upper()
    if isinstance(value, str):
        return '"%s"' % value
    return "%d" % value


def show_text(raw):
    """A text for a string literal: KP-RFC 0003, Section 6.1, "a receiver
    that shows a text replaces what it cannot decode".  The literal has no
    escapes, so a double quote and any control character become "?"."""
    if isinstance(raw, str):
        text = raw
    else:
        text = bytes(raw).decode("utf-8", "replace")
    return "".join("?" if ch == '"' or ord(ch) < 0x20 or ord(ch) == 0x7F else ch for ch in text)


def hello_values(params, prefix):
    """The "own/..." or "peer/..." values of a request, by name.

    "ack_delay" is milliseconds in a HELLO, from 0 to 100 (Section 4.5).
    A value above 100 cannot be that, and is read as microseconds, the
    unit of every time on this pipe (guesses.md, U8).
    """
    values = {}
    for path, value in params.items():
        if path.startswith(prefix + "/") and value is not None:
            if not isinstance(value, int):
                raise BadRequest("%s is not a number" % path)
            name = path[len(prefix) + 1 :]
            if name == "ack_delay" and value > 100:
                value //= kpnp.USEC_PER_MSEC
            values[name] = value
    return values


def need(params, path, kind=int):
    if path not in params or not isinstance(params[path], kind):
        raise BadRequest("missing or bad parameter %s" % path)
    return params[path]


class Testee:
    def __init__(self):
        self.delivery = None

    def handle(self, op, params):
        """Answer (status, [(path, value)])."""
        if op == "hello":
            return "ok", [("testee", TESTEE), ("draft", DRAFT)]
        if op == "open":
            side = need(params, "side", str)
            conn = need(params, "conn")
            now = need(params, "now")
            own = hello_values(params, "own")
            peer = hello_values(params, "peer")
            has_peer = any(path.startswith("peer/") for path in params)
            self.delivery = kpnp.Delivery(side, conn, own, now, peer if has_peer else None)
            return "ok", []
        if op not in ("recv", "send", "hello_peer", "rate", "close", "poll", "ended"):
            # "stats" is answered so too: this testee keeps no statistics.
            return "unsupported", []
        d = self.delivery
        if d is None:
            raise BadRequest("no connection is open")
        if op == "recv":
            got = d.recv(need(params, "now"), need(params, "bytes", (bytes, bytearray)))
            out = []
            for index, (mtype, place, body) in enumerate(got.messages):
                out.append(("msg/%d/type" % index, mtype))
                out.append(("msg/%d/place" % index, place))
                out.append(("msg/%d/body" % index, body))
            for stream in sorted(got.delivered):
                out.append(("delivered/%d" % stream, got.delivered[stream]))
            if got.status == "close":
                return "close %d" % got.reason, out
            return got.status, out
        if op == "send":
            now = need(params, "now")
            mtype = need(params, "type")
            body = params.get("body") or b""
            if not isinstance(body, (bytes, bytearray)):
                raise BadRequest("body is not a byte run")
            if isinstance(params.get("stream"), int):
                d.send_stream(now, params["stream"], mtype, body)
            elif "direct" in params or params.get("place") == "direct":
                expires = params.get("expires")
                if expires is not None and not isinstance(expires, int):
                    raise BadRequest("expires is not a number")
                d.send_direct(now, mtype, body, expires)
            else:
                raise BadRequest("send needs stream or direct")
            return "ok", []
        if op == "hello_peer":
            d.hello_peer(need(params, "now"), hello_values(params, "peer"))
            return "ok", []
        if op == "rate":
            d.rate(need(params, "now"), need(params, "rate"))
            return "ok", []
        if op == "close":
            text = params.get("text") or ""
            if not isinstance(text, (str, bytes, bytearray)):
                raise BadRequest("text is not a string")
            d.close(need(params, "now"), need(params, "reason"), text)
            return "ok", []
        if op == "poll":
            data, wake = d.poll(need(params, "now"))
            return "ok", [("bytes", data), ("wake", wake)]
        end = d.ended()
        if end is None:
            return "open", []
        return "ok", [("cause", end.cause), ("reason", end.reason), ("text", show_text(end.text))]


def serve(reader, writer):
    testee = Testee()
    op = None
    params = {}
    fault = None
    while True:
        raw = reader.readline()
        if not raw:
            return
        line = raw.decode("utf-8", "replace").rstrip("\r\n")
        if not line.strip():
            continue
        if op is None:
            params = {}
            fault = None
            if line.startswith("op "):
                op = line[3:].strip()
            else:
                op = ""
                fault = "a request begins with op"
                if line.strip() != "end":
                    continue
        if line.strip() == "end":
            if fault is None:
                try:
                    status, out = testee.handle(op, params)
                except (BadRequest, ValueError) as problem:
                    status, out = "error %s" % show_text(str(problem)), []
            else:
                status, out = "error %s" % fault, []
            lines = [status]
            lines += ["%s = %s" % (path, format_literal(value)) for path, value in out]
            lines.append("end")
            writer.write(("\n".join(lines) + "\n").encode("utf-8"))
            writer.flush()
            op = None
            continue
        if line.startswith("op "):
            continue
        path, sep, value = line.partition("=")
        if not sep:
            fault = "a parameter is path = literal"
            continue
        try:
            params[path.strip()] = parse_literal(value)
        except BadRequest as problem:
            fault = str(problem)


if __name__ == "__main__":
    serve(sys.stdin.buffer, sys.stdout.buffer)
