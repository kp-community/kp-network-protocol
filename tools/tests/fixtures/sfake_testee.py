# SPDX-License-Identifier: GPL-2.0-or-later
"""A scripted testee of the session pipe for the tests of `kpnp_vectors.py xcheck` on session vectors: it answers from
a JSON file, not from an endpoint.

FAKE_SCRIPT names the file: {"datagrams": [[time, "HEX"], ...]} are returned by poll, in order, the first time the
poll's time is not earlier than theirs; {"events": [[time, {"kind": "level", "serial": 1, "game": "main"}], ...]} are
given by `events`, each once, the first time its time has come (a string value is written as a text, {"hex": "AB"}
as the bytes x"AB", a number as a number); {"ends": [[time, "cause", reason or null], ...]} makes `ended` answer the
last one whose time has come; {"recv": {"HEX": "close 1"}} answers a recv by its bytes (ok otherwise); {"errors":
["enter", ...]} the ops that answer error; {"unsupported": [...]} the ops that answer unsupported. FAKE_LOG names a
file that every request is appended to, as it was sent.
"""

import json
import os
import sys

SCRIPT = {}
SCRIPT_FILE = os.environ.get("FAKE_SCRIPT")
if SCRIPT_FILE:
    with open(SCRIPT_FILE, encoding="utf-8") as handle:
        SCRIPT = json.load(handle)
LOG = open(os.environ["FAKE_LOG"], "a", encoding="utf-8", newline="\n") if "FAKE_LOG" in os.environ else None  # noqa: SIM115
HOUR = 3_600_000_000
state = {"given": 0, "events": 0}


def request_now(params):
    for line in params:
        if line.startswith("now = "):
            return int(line[6:])
    return 0


def answer_poll(now):
    datagrams = SCRIPT.get("datagrams", [])
    if state["given"] < len(datagrams) and datagrams[state["given"]][0] <= now:
        state["given"] += 1
        return "ok", [f'bytes = x"{datagrams[state["given"] - 1][1]}"', f"wake = {now + 1}"]
    pending = [d[0] for d in datagrams[state["given"] :]]
    return "ok", ["bytes = none", f"wake = {min(pending) if pending else now + HOUR}"]


def event_value(value):
    if isinstance(value, dict):
        return f'x"{value["hex"]}"'
    return f'"{value}"' if isinstance(value, str) else str(value)


def answer_events(now):
    events = SCRIPT.get("events", [])
    lines = []
    i = 0
    while state["events"] < len(events) and events[state["events"]][0] <= now:
        for name, value in events[state["events"]][1].items():
            lines.append(f"event/{i}/{name} = {event_value(value)}")
        state["events"] += 1
        i += 1
    return "ok", lines


def answer_ended(now):
    done = [e for e in SCRIPT.get("ends", []) if e[0] <= now]
    if not done:
        return "open", []
    _, cause, reason = done[-1]
    return "ok", [f'cause = "{cause}"', f"reason = {'none' if reason is None else reason}", 'text = ""']


def answer(op, params):
    if op in SCRIPT.get("unsupported", []):
        return "unsupported", []
    if op in SCRIPT.get("errors", []):
        return "error refused", []
    now = request_now(params)
    if op == "hello":
        return "ok", ['testee = "sfake"', 'draft = "-13"']
    if op == "poll":
        return answer_poll(now)
    if op == "events":
        return answer_events(now)
    if op == "ended":
        return answer_ended(now)
    if op == "recv":
        hexbytes = next((p[len('bytes = x"') : -1].replace(" ", "") for p in params if p.startswith("bytes = ")), "")
        status = SCRIPT.get("recv", {}).get(hexbytes, "ok")
        return status, []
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
