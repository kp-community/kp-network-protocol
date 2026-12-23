# SPDX-License-Identifier: GPL-2.0-or-later
"""The second codec on the replication bodies the unit tests dump (xcodec.repl).

    python tests/xcodec/xcodec_repl.py <repl dir> [<input dir>]

Each file <repl dir>/snapenc-*.txt, written by unit.snapenc, holds a level's declarations and a chain of snapshots:

    level <serial>
    limits <max_entities> <max_parts>
    tabledef <hex>                                   one a TABLEDEF body
    classdef <hex>                                   one a CLASSDEF body
    baseline <hex>                                   one a BASELINE body (8.5), after the CLASSDEF bodies
    snap <number> <base number, 0: none> <hex>...    the SNAP parts' bodies
    expect <number> <entity> <class> <value>...      what the reference model made of it, entity 0 the player

The independent codec (kpnp_x09) decodes every declaration and every part, applies each snapshot over the state of
its base, and the state must equal the expected one: form 0 values as 64-bit integers (an angle modulo 2^bits),
form 1 as the 32 bits, form 2 as hex ("-" when empty). A field the codec does not keep is not compared.

Each file <repl dir>/event-*.txt and cevent-*.txt, written by unit.session_events, holds a level's classes and the
EVENT and CEVENT bodies the library wrote, each with what its records hold:

    level <serial>
    classdef <hex>
    body EVENT <hex> | body CEVENT <hex>             the whole body, its serial first
    head <tick or after>
    record <class> <cmd, -: none> <value>...         one a record, in order, every field of its class

Each file <input dir>/input-*.bin, written by unit.input, is an INPUT body over the input class of Appendix A.2
("kp.usercmd"); it must decode, and encode back to the same bytes.

Exit 1 on any difference, or when no file is found (the tier would prove nothing).
"""

import glob
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import kpnp_x09 as k  # noqa: E402

MASK64 = (1 << 64) - 1


def value_text(f, v):
    if f["form"] == 0:
        return str(v & MASK64)
    if f["form"] == 1:
        return str(int.from_bytes(v, "little"))
    return v.hex() if v else "-"


def state_lines(ctx, state):
    out = {}
    for e, (cls, row) in state.items():
        fields = ctx["classes"][cls]["fields"]
        out[e] = (cls, [value_text(f, row[f["name"]]) if f["name"] in row else None for f in fields])
    return out


def check_file(path):
    ctx = {"classes": {}, "tables": {}, "baselines": {}}
    states = {}
    expect = {}
    snaps = []
    problems = []
    with open(path, encoding="ascii") as f:
        lines = f.read().splitlines()
    for line in lines:
        word = line.split()
        if not word:
            continue
        if word[0] == "level":
            ctx["level"] = int(word[1])
        elif word[0] == "limits":
            big = 1 << 32
            ctx["limits"] = {
                "max_entities": int(word[1]),
                "max_parts": int(word[2]),
                "max_classes": big,
                "max_tables": big,
                "max_table_entries": big,
            }
        elif word[0] in ("tabledef", "classdef", "baseline"):
            name = word[0].upper()
            k.ctx_apply(ctx, name, k.decode_body(name, bytes.fromhex(word[1]), ctx, "server"))
        elif word[0] == "snap":
            snaps.append((int(word[1]), int(word[2]), [bytes.fromhex(h) if h != "-" else b"" for h in word[3:]]))
        elif word[0] == "expect":
            values = [None if v == "?" else v for v in word[4:]]
            expect.setdefault(int(word[1]), {})[int(word[2])] = (int(word[3]), values)
    for number, base, parts in snaps:
        sub = dict(ctx)
        sub["base"] = states.get(base) if base else None
        try:
            decoded = [k.decode_body("SNAP", body, sub, "server") for body in parts]
            state = k.snapshot_state(decoded, sub["base"])
        except k.KpnpError as err:
            problems.append(f"{path}: snapshot {number}: {err}")
            continue
        states[number] = state
        got = state_lines(ctx, state)
        want = expect.get(number, {})
        if sorted(got) != sorted(want):
            problems.append(f"{path}: snapshot {number}: entities {sorted(got)}, expected {sorted(want)}")
            continue
        for e, (cls, values) in want.items():
            gcls, gvalues = got[e]
            same = gcls == cls and len(gvalues) == len(values)
            same = same and all(g is None or w is None or g == w for g, w in zip(gvalues, values, strict=True))
            if not same:
                problems.append(f"{path}: snapshot {number} entity {e}: {gcls} {gvalues}, expected {cls} {values}")
    return len(snaps), problems


# Appendix A.2's "kp.usercmd": msec, buttons (encoding 0), angles.y (encoding 3, 16 bits), forwardmove (encoding 1);
# every field exact.
USERCMD = {
    "class": 4,
    "kind": 4,
    "name": b"kp.usercmd",
    "rate": 0,
    "fields": [
        {"name": b"msec", "form": 0, "enc": 0, "param": 0, "flags": 1},
        {"name": b"buttons", "form": 0, "enc": 0, "param": 0, "flags": 1},
        {"name": b"angles.y", "form": 0, "enc": 3, "param": 16, "flags": 1},
        {"name": b"forwardmove", "form": 0, "enc": 1, "param": 0, "flags": 1},
    ],
}


def big_limits():
    big = 1 << 32
    return {"max_entities": big, "max_parts": 32, "max_classes": big, "max_tables": big, "max_table_entries": big}


def record_problems(path, ctx, body, rec, want):
    """The differences between a decoded record and its expected line (class, cmd, values)."""
    cls = ctx["classes"].get(rec["class"])
    if cls is None or rec["class"] != int(want[0]):
        return [f"{path}: body {body}: class {rec['class']}, expected {want[0]}"]
    cmd = rec.get("cmd")
    if (str(cmd) if cmd is not None else "-") != want[1]:
        return [f"{path}: body {body}: cmd {cmd}, expected {want[1]}"]
    got = [value_text(f, rec["row"][f["name"]]) for f in cls["fields"]]
    if got != want[2:]:
        return [f"{path}: body {body}: values {got}, expected {want[2:]}"]
    return []


def check_events(path):
    """An event-*.txt or cevent-*.txt file: (bodies checked, problems)."""
    ctx = {"classes": {}, "tables": {}, "baselines": {}, "limits": big_limits()}
    bodies = []
    problems = []
    with open(path, encoding="ascii") as f:
        lines = f.read().splitlines()
    for line in lines:
        word = line.split()
        if not word:
            continue
        if word[0] == "level":
            ctx["level"] = int(word[1])
        elif word[0] == "classdef":
            k.ctx_apply(ctx, "CLASSDEF", k.decode_body("CLASSDEF", bytes.fromhex(word[1]), ctx, "server"))
        elif word[0] == "body":
            bodies.append({"name": word[1], "bytes": bytes.fromhex(word[2]), "head": None, "records": []})
        elif word[0] == "head":
            bodies[-1]["head"] = int(word[1])
        elif word[0] == "record":
            bodies[-1]["records"].append(word[1:])
    for i, b in enumerate(bodies):
        sender = "server" if b["name"] == "EVENT" else "client"
        try:
            got = k.decode_body(b["name"], b["bytes"], ctx, sender)
        except k.KpnpError as err:
            problems.append(f"{path}: body {i}: {err}")
            continue
        head = got["tick"] if b["name"] == "EVENT" else got["after"]
        if head != b["head"] or len(got["records"]) != len(b["records"]):
            problems.append(
                f"{path}: body {i}: head {head}, {len(got['records'])} record(s); expected {b['head']}, "
                f"{len(b['records'])}"
            )
            continue
        for rec, want in zip(got["records"], b["records"], strict=True):
            problems += record_problems(path, ctx, i, rec, want)
    return len(bodies), problems


def check_input(path):
    """An input-*.bin file: (1, problems)."""
    with open(path, "rb") as f:
        body = f.read()
    try:
        serial, _ = k.dec_varint(body, 0)
        ctx = {"classes": {4: USERCMD}, "tables": {}, "baselines": {}, "limits": big_limits(), "level": serial}
        got = k.decode_body("INPUT", body, ctx, "client")
        again = k.encode_body("INPUT", got, ctx)
    except k.KpnpError as err:
        return 1, [f"{path}: {err}"]
    return 1, [] if again == body else [f"{path}: encodes back as {again.hex()}, not {body.hex()}"]


def main(argv):
    if len(argv) not in (2, 3):
        print(__doc__)
        return 2
    checks = [(check_file, "snapenc-*.txt"), (check_events, "event-*.txt"), (check_events, "cevent-*.txt")]
    found = [(fn, path) for fn, pattern in checks for path in sorted(glob.glob(os.path.join(argv[1], pattern)))]
    if len(argv) == 3:
        found += [(check_input, path) for path in sorted(glob.glob(os.path.join(argv[2], "input-*.bin")))]
    if not found:
        print(f"xcodec_repl: no dump in {argv[1:]}")
        return 1
    # every kind of dump the tests write must be there: a test that stopped writing one fails the check
    wanted = [(argv[1], "event-*.txt"), (argv[1], "cevent-*.txt")]
    if len(argv) == 3:
        wanted.append((argv[2], "input-*.bin"))
    missing = [os.path.join(d, pattern) for d, pattern in wanted if not glob.glob(os.path.join(d, pattern))]
    for m in missing:
        print(f"xcodec_repl: no dump matches {m}")
    if missing:
        return 1
    total = 0
    problems = []
    for fn, path in found:
        n, p = fn(path)
        total += n
        problems += p
    for p in problems:
        print(p)
    print(f"xcodec_repl: {total} body or snapshot(s) in {len(found)} file(s), {len(problems)} difference(s)")
    return 1 if problems or total == 0 else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
