# SPDX-License-Identifier: GPL-2.0-or-later
"""A scripted testee for the tests of kpnp_vectors.py: it answers the pipe protocol from a file, not from a codec.

The environment says what it does: FAKE_MODE is script (the default), noflush (answers decode and encode without
flushing), nohello (never answers hello), crlf (ends every line with CR LF) or unsupported (answers unsupported to
declare and start too). FAKE_HELLO_DELAY is a number of seconds the testee sleeps before it answers hello.
FAKE_SCRIPT (or the first argument) names a JSON file that maps "<the op line>|<the bytes as upper-case hex, or
nothing>" to
{"status": "ok", "lines": ["path = literal", ...]}; a request that is not in it is answered unsupported. FAKE_LOG
names a file that every request is appended to, as it was sent.
"""

import json
import os
import sys
import time

MODE = os.environ.get("FAKE_MODE", "script")
SCRIPT = {}
SCRIPT_FILE = sys.argv[1] if len(sys.argv) > 1 else os.environ.get("FAKE_SCRIPT")
if SCRIPT_FILE:
    with open(SCRIPT_FILE, encoding="utf-8") as handle:
        SCRIPT = json.load(handle)
LOG = open(os.environ["FAKE_LOG"], "a", encoding="utf-8", newline="\n") if "FAKE_LOG" in os.environ else None  # noqa: SIM115
NL = "\r\n" if MODE == "crlf" else "\n"


def answer(status, lines=(), flush=True):
    text = status + NL + "".join(line + NL for line in lines) + "end" + NL
    sys.stdout.buffer.write(text.encode("latin-1"))
    if flush:
        sys.stdout.buffer.flush()


def request_bytes(params):
    for line in params:
        if line.startswith('bytes = x"'):
            return line[len('bytes = x"') : -1].replace(" ", "")
    return ""


def serve():
    stdin = sys.stdin.buffer
    while True:
        first = stdin.readline()
        if not first:
            return
        head = first.decode("latin-1").rstrip("\r\n")
        params = []
        while True:
            line = stdin.readline().decode("latin-1").rstrip("\r\n")
            if line == "end":
                break
            params.append(line)
        if LOG is not None:
            LOG.write(head + "\n" + "".join(p + "\n" for p in params) + "end\n")
            LOG.flush()
        op = head.split(" ")[1]
        if op == "hello":
            if MODE == "nohello":
                time.sleep(3600)
            time.sleep(float(os.environ.get("FAKE_HELLO_DELAY", "0")))
            answer("ok", ['testee = "fake"', 'draft = "-09"'])
        elif op in ("reset", "limits", "level"):
            answer("ok")
        elif op in ("declare", "start"):
            answer("unsupported" if MODE == "unsupported" else "ok")
        elif op in ("decode", "encode"):
            hit = SCRIPT.get(f"{head}|{request_bytes(params)}")
            flush = MODE != "noflush"
            if hit is None or MODE == "unsupported":
                answer("unsupported", flush=flush)
            else:
                answer(hit["status"], hit.get("lines", ()), flush=flush)
        else:
            answer("error unknown op")


if __name__ == "__main__":
    serve()
