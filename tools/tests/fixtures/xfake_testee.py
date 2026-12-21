# SPDX-License-Identifier: GPL-2.0-or-later
"""A scripted testee of the delivery pipe for the tests of `kpnp_vectors.py xcheck`: it answers from a JSON file, not
from a delivery layer.

FAKE_SCRIPT (or the first argument) names the file: {"datagrams": [[time, "HEX"], ...]} are returned by poll, in order,
the first time the poll's time is not earlier than theirs; {"wakes": [t, ...]} are the wake times a poll reports (the
first later than the poll's now; an hour after now when none is); {"stuck": true} makes every poll report a wake equal
to its now; {"recv": {"HEX": {"status": "ok", "lines": [...]}}} answers a recv by its bytes (ok otherwise);
{"ends": [[time, "cause", reason or null], ...]} makes `ended` answer the last one whose time has come (open before the
first);
{"unsupported": ["rate", ...]} the ops that answer unsupported; {"draft": "-13"} the draft; {"spaced": false} writes hex
bytes without spaces, as some testees do. FAKE_LOG names a file that every request is appended to, as it was sent.
"""

import json
import os
import sys

SCRIPT = {}
SCRIPT_FILE = sys.argv[1] if len(sys.argv) > 1 else os.environ.get("FAKE_SCRIPT")
if SCRIPT_FILE:
    with open(SCRIPT_FILE, encoding="utf-8") as handle:
        SCRIPT = json.load(handle)
LOG = open(os.environ["FAKE_LOG"], "a", encoding="utf-8", newline="\n") if "FAKE_LOG" in os.environ else None  # noqa: SIM115
HOUR = 3_600_000_000
state = {"given": 0}


def hexed(text):
    pairs = [text[i : i + 2] for i in range(0, len(text), 2)]
    return 'x"' + (" " if SCRIPT.get("spaced", True) else "").join(pairs) + '"'


def request_now(params):
    for line in params:
        if line.startswith("now = "):
            return int(line[6:])
    return 0


def poll(now):
    datagrams = SCRIPT.get("datagrams", [])
    if state["given"] < len(datagrams) and datagrams[state["given"]][0] <= now:
        state["given"] += 1
        return datagrams[state["given"] - 1][1], now + 1
    later = [w for w in SCRIPT.get("wakes", []) if w > now]
    pending = [d[0] for d in datagrams[state["given"] :]]
    wake = now if SCRIPT.get("stuck") else min(later + pending) if later or pending else now + HOUR
    return None, wake


def answer_poll(now):
    data, wake = poll(now)
    return "ok", ["bytes = " + (hexed(data) if data else "none"), f"wake = {wake}"]


def answer_ended(now):
    done = [e for e in SCRIPT.get("ends", []) if e[0] <= now]
    if not done:
        return "open", []
    _, cause, reason = done[-1]
    return "ok", [f'cause = "{cause}"', f"reason = {'none' if reason is None else reason}", 'text = ""']


def answer(op, params):
    if op in SCRIPT.get("unsupported", []):
        return "unsupported", []
    now = request_now(params)
    if op == "hello":
        return "ok", ['testee = "xfake"', f'draft = "{SCRIPT.get("draft", "-13")}"']
    if op == "poll":
        return answer_poll(now)
    if op == "ended":
        return answer_ended(now)
    if op == "recv":
        hexbytes = next((p[len('bytes = x"') : -1].replace(" ", "") for p in params if p.startswith("bytes = ")), "")
        got = SCRIPT.get("recv", {}).get(hexbytes, {"status": "ok", "lines": []})
        return got["status"], got["lines"]
    return "ok", []


def serve():
    stdin, stdout = sys.stdin.buffer, sys.stdout.buffer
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
        status, lines = answer(head.split(" ")[1], params)
        stdout.write((status + "\n" + "".join(x + "\n" for x in lines) + "end\n").encode("latin-1"))
        stdout.flush()


if __name__ == "__main__":
    serve()
