# SPDX-License-Identifier: GPL-2.0-or-later
"""Fuzz seeds from the test vectors: every public vector's bytes are a seed of the fuzz target that reads them.

    python tools/kpnp_fuzzseeds.py --write       rewrite the generated block of each fuzz/corpus/<target>/seeds.txt
    python tools/kpnp_fuzzseeds.py --check        fail when a block differs from what the vectors give

The vectors are read with kpnp_vecfmt.py (vectors/README.md). Each target's seed file keeps its hand-written seeds
untouched; the seeds this tool makes are one block at the end of the file, between two marker lines, and nothing
inside the block is edited by hand. A vector makes a seed for a target when its kind and type map to one (SEED_RULES
below): the seed is the selector bytes the target's input format asks for, then the vector's bytes. A seed whose data
equals a hand-written seed's is left out, and one over the smoke driver's size limit is left out and counted.
Targets with no vector of their shape (the field value and the bindings, which take a class description and a value
the vectors do not carry as bytes) are not touched. Only the Python standard library is needed.
"""

import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import kpnp_vecfmt as vf  # noqa: E402

BEGIN = "# ---- generated from vectors/ by tools/kpnp_fuzzseeds.py: do not edit by hand; run it with --write ----"
END = "# ---- end of the generated seeds ----"
# The smoke driver's limits (fuzz/fuzz_smoke_main.c): the bytes of one seed, the characters of one line, the seeds of
# one file. SEED_CAP is also libFuzzer's -max_len (tools/check.py).
SEED_CAP = 4096
LINE_CAP = 3 * SEED_CAP + 256
MAX_SEEDS = 256
LEVEL_LIMIT_2048 = 4  # fuzz_decl.c: the index of 2048 among the client's max_entities that a LEVEL seed can choose
# The setups whose declarations are A.2's: the targets that read a record, a snapshot or a declaration over A.2's
# classes and tables (record, bind_rec, payload, and decl's CLASSDEF, TABLESET and BASELINE) take a vector only when
# it is read in one of these. A vector with no setup is read in an empty context, which those targets also supply.
A2_SETUPS = ("a2", "a2-entity7", "a2-classes", "a2-tables")

# The targets with generated seeds, in the order of the report.
TARGETS = (
    "reader",
    "datagram",
    "stream",
    "control",
    "connect",
    "decl",
    "payload",
    "payload_misc",
    "record",
    "bind_rec",
    "gamebytes",
    "demo",
)

# fuzz_control.c: the first byte of the body kinds, by (message, side)
CONTROL = {
    ("HELLO", "client"): 0,
    ("HELLO", "server"): 1,
    ("PARAM", "client"): 2,
    ("PARAM", "server"): 3,
    ("CLOSE", "client"): 4,
    ("CLOSE", "server"): 4,
    ("STREAM", "client"): 5,
    ("STREAM", "server"): 6,
    ("COMMAND", "client"): 7,
    ("COMMAND", "server"): 7,
    ("USERINFO", "client"): 8,
    ("USERINFO", "server"): 8,
}
# fuzz_decl.c: k modulo 6
DECL = {"LEVEL": 0, "MANIFEST": 1, "CLASSDEF": 2, "TABLEDEF": 3, "TABLESET": 4, "BASELINE": 5}
# the declarations that fuzz_decl.c reads over A.2's classes and tables
A2_DECLS = ("CLASSDEF", "TABLESET", "BASELINE")
# fuzz_payload.c: the low two bits of the first byte
PAYLOAD = {"SNAP": 0, "EVENT": 1, "INPUT": 2, "CEVENT": 3}
# fuzz_payload_misc.c: the low two bits of the first byte
PAYLOAD_MISC = {"LEGACY": 0, "GAMEDATA": 0, "FILEREQ": 1, "FILEDATA": 2}
# fuzz_reader.c: the operation (low nibble) that reads each primitive
READER_OP = {"varint": 3, "zigzag": 4, "bits": 5, "run": 6, "string": 8, "name": 8}
# fuzz_record_input.h: the shapes
STREAM_NO_LIMIT = 0x0F  # fuzz_stream.c: the first byte, low nibble 15: max_message none
GAMEBYTES_STUFFED, GAMEBYTES_ITEMS, GAMEBYTES_LEGACY, GAMEBYTES_SOUND = 0, 1, 2, 3
SHAPE_ENTITY, SHAPE_PLAYER, SHAPE_EVENT, SHAPE_CEVENT = 0, 1, 3, 4
SHAPE_COMMAND_FIRST, SHAPE_COMMAND_NEXT, SHAPE_BASELINE = 5, 6, 7
SHAPE_PLAYER_NO_BASE, SHAPE_ENTITY_NO_BASE = 2, 8


class Seed:
    """One seed: the selector bytes a target's input format asks for, the vector's bytes, a label, and whether the
    vector is read in a context other than the A.2 declarations the target reads it in (then it is no seed)."""

    def __init__(self, prefix, data, label, foreign=False):
        self.prefix = bytes(prefix)
        self.data = bytes(data)
        self.label = label
        self.foreign = foreign

    def raw(self):
        return self.prefix + self.data


def hexline(seed, tail=b""):
    """The line of a seed: the prefix, '|', the data (and, for the reader, '|' and the tail), then the label."""
    parts = [seed.prefix.hex(" "), seed.data.hex(" ")]
    if tail:
        parts.append(tail.hex(" "))
    text = " | ".join(p for p in parts if p)
    if not seed.raw() and not tail:
        text = "-"
    return f"{text}  # {seed.label}"


def varint_prefix_length(data):
    """The number of bytes of the varint at the front of data, or 0 when it is not complete."""
    for pos, byte in enumerate(data[:10]):
        if byte < 0x80:
            return pos + 1
    return 0


def walk_strings(node, key, found):
    """The bytes of every string literal that sits under a path segment called key, in tree order."""
    if isinstance(node, dict):
        for name, child in node.items():
            if name == key:
                collect_strings(child, found)
            else:
                walk_strings(child, key, found)
    elif isinstance(node, list):
        for child in node:
            walk_strings(child, key, found)


def collect_strings(node, found):
    if isinstance(node, vf.Lit):
        if node.tag == "str":
            found.append(bytes(node.val))
    elif isinstance(node, dict):
        for child in node.values():
            collect_strings(child, found)
    else:
        for child in node:
            collect_strings(child, found)


def record_shapes(item):
    """The shapes (fuzz_record_input.h) a record vector is read in, and the entity number before (low nibble)."""
    kind = item.get("type")
    start = item.blocks.get("start", {})
    prev = 0
    if "prev" in start and start["prev"].tag == "u":
        prev = start["prev"].val & 0x0F
    held = start.get("start_class")
    base_none = held is not None and held.tag == "none"
    if kind == "entity":
        if held is None:
            return (SHAPE_ENTITY, SHAPE_ENTITY_NO_BASE), prev
        return ((SHAPE_ENTITY_NO_BASE,) if base_none else (SHAPE_ENTITY,)), prev
    if kind == "player":
        if held is None:
            return (SHAPE_PLAYER, SHAPE_PLAYER_NO_BASE), prev
        return ((SHAPE_PLAYER_NO_BASE,) if base_none else (SHAPE_PLAYER,)), prev
    if kind == "command":
        return (SHAPE_COMMAND_FIRST, SHAPE_COMMAND_NEXT), prev
    shape = {"event": SHAPE_EVENT, "cevent": SHAPE_CEVENT, "baseline": SHAPE_BASELINE}[kind]
    return (shape,), prev


def seeds_of(item):
    """[(target, Seed, tail)] that one vector makes; tail is the reader's operation bytes."""
    if "bytes" not in item.fields:
        return []
    data = vf.parse_hexrun(item.fields["bytes"], item.line)
    kind, typ, side = item.get("kind"), item.get("type"), item.get("from")
    label = item.name
    foreign = item.get("uses") is not None and item.get("uses") not in A2_SETUPS
    out = []

    def add(target, prefix, payload, text=label, tail=b"", a2_only=False):
        out.append((target, Seed(prefix, payload, text, foreign and a2_only), tail))

    if kind == "value" and typ in READER_OP:
        add("reader", b"", data, tail=bytes([READER_OP[typ], 1]))
    elif kind == "datagram":
        add("datagram", b"", data)
    elif kind == "message":
        add("stream", bytes([STREAM_NO_LIMIT]), data)
    elif kind == "body":
        body_seeds(item, typ, side, data, add)
    elif kind == "record":
        shapes, prev = record_shapes(item)
        for shape in shapes:
            for target in ("record", "bind_rec"):
                add(target, bytes([shape, prev]), data, f"{label} shape {shape}", a2_only=True)
    elif kind == "connect" and typ in ("request", "split", "answer", "refusal"):
        add("connect", bytes([min(len(data) // 3, 255)]), data)
    elif kind == "stuffed":
        add("gamebytes", bytes([GAMEBYTES_STUFFED]), data)
        sounds = []
        walk_strings(item.blocks.get("value", {}), "sounds", sounds)
        for number, name in enumerate(sounds):
            add("gamebytes", bytes([GAMEBYTES_SOUND]), name, f"{label} sound {number}")
    elif kind == "unit" and typ == "legacy":
        add("gamebytes", bytes([GAMEBYTES_LEGACY]), data)
    elif kind == "demo":
        add("demo", b"", data)
    return out


def body_seeds(item, typ, side, data, add):
    """The seeds of a body vector: control, decl, payload, payload_misc and, for GAMEDATA, the items."""
    if (typ, side or "client") in CONTROL:
        add("control", bytes([CONTROL[(typ, side or "client")]]), data)
    if typ == "LEVEL":
        add("decl", bytes([DECL[typ], LEVEL_LIMIT_2048]), data)
    elif typ in DECL:
        add("decl", bytes([DECL[typ]]), data, a2_only=typ in A2_DECLS)
    if typ in PAYLOAD:
        add("payload", bytes([PAYLOAD[typ]]), data, a2_only=True)
    if typ in PAYLOAD_MISC:
        add("payload_misc", bytes([PAYLOAD_MISC[typ]]), data)
    if typ == "GAMEDATA":
        serial = varint_prefix_length(data)
        if serial:
            add("gamebytes", bytes([GAMEBYTES_ITEMS]), data[serial:], f"{item.name} items")


# ---- the seed files ----------------------------------------------------------------------------------------------


def line_data(line):
    """The data of a hand-written seed line as lower-case hex with no spaces, or None for a blank or comment line."""
    text = line.split("#", 1)[0].replace("|", " ").strip()
    if not text:
        return None
    return "" if text == "-" else text.replace(" ", "").lower()


def split_block(text):
    """(before, after) the generated block of a seed file's text; the block is None when the file has none."""
    lines = text.split("\n")
    if lines.count(BEGIN) > 1 or lines.count(END) > 1:
        raise ValueError("the generated block is marked twice")
    if BEGIN in lines:
        first = lines.index(BEGIN)
        if END not in lines[first:]:
            raise ValueError("the generated block has no end marker")
        last = lines.index(END, first)
        return "\n".join(lines[:first]), "\n".join(lines[last + 1 :])
    return text.rstrip("\n") + "\n", None


def generate(root):
    """{target: [(Seed, tail)]} in vector order, and the vectors' errors as (file, line, message)."""
    requirements = vf.active_requirements(os.path.join(root, "tests", "data", "rfc-requirements.json"))
    areas, found = vf.load(os.path.join(root, "vectors"), requirements)
    result = {t: [] for t in TARGETS}
    for items in areas.values():
        for item in items:
            if item.kind == "vector":
                for target, seed, tail in seeds_of(item):
                    result[target].append((seed, tail))
    return result, found


def block_text(seeds, hand):
    """The lines of one target's block, the seeds that a hand-written line or an earlier seed already has left out."""
    lines = [BEGIN]
    seen = set(hand)
    skipped = 0
    foreign = 0
    for seed, tail in seeds:
        key = (seed.raw() + tail).hex()
        if seed.foreign:
            foreign += 1
        elif len(seed.raw()) > SEED_CAP:
            skipped += 1
        elif key not in seen:
            seen.add(key)
            line = hexline(seed, tail)
            if len(line) + 2 > LINE_CAP - 2:
                raise ValueError(f"the line of {seed.label} is longer than the smoke driver reads ({LINE_CAP - 2})")
            lines.append(line)
    if skipped:
        lines.append(f"# {skipped} vectors over {SEED_CAP} bytes have no seed here")
    if foreign:
        lines.append(f"# {foreign} seeds read in a setup other than A.2's are not written")
    lines.append(END)
    return lines


def hand_keys(before):
    """The keys of the hand-written seeds: the whole input's hex; a reader seed's data and operations are one key."""
    keys = set()
    for line in before.split("\n"):
        data = line_data(line)
        if data is not None:
            keys.add(data)
    return keys


def seed_file(root, target):
    return os.path.join(root, "fuzz", "corpus", target, "seeds.txt")


def new_text(root, target, seeds):
    """The target's seed file as it should be: its hand-written text, then the generated block."""
    path = seed_file(root, target)
    with open(path, "rb") as handle:
        text = handle.read().decode("ascii")
    before, after = split_block(text)
    keys = hand_keys(before + "\n" + (after or ""))
    block = "\n".join(block_text(seeds, keys))
    count = sum(1 for line in (before + "\n" + block + "\n" + (after or "")).split("\n") if line_data(line) is not None)
    if count > MAX_SEEDS:
        raise ValueError(f"{path}: {count} seeds, the smoke driver reads {MAX_SEEDS}")
    return before + "\n" + block + "\n" + ("\n" + after.lstrip("\n") if after else ""), text


def run(root, write):
    """Problems as strings: the vectors' faults, and for each target the drift of its block (or its rewrite)."""
    problems = []
    result, found = generate(root)
    problems += [f"{rel}:{line}: {msg}" for rel, line, msg in found]
    if found:
        return problems
    for target in TARGETS:
        try:
            want, have = new_text(root, target, result[target])
        except (OSError, ValueError) as err:
            problems.append(f"fuzz/corpus/{target}/seeds.txt: {err}")
            continue
        if want == have:
            continue
        if write:
            with open(seed_file(root, target), "wb") as handle:
                handle.write(want.encode("ascii"))
        else:
            problems.append(f"fuzz/corpus/{target}/seeds.txt: the generated seeds differ from the vectors; run --write")
    return problems


def summary(root):
    """One line for each target: how many seeds its generated block holds."""
    lines = []
    for target in TARGETS:
        with open(seed_file(root, target), "rb") as handle:
            text = handle.read().decode("ascii")
        block = text.split(BEGIN, 1)[1].split(END, 1)[0] if BEGIN in text else ""
        count = sum(1 for line in block.split("\n") if line_data(line) is not None)
        lines.append(f"{target}: {count} generated seeds" + ("" if BEGIN in text else ", no block"))
    return lines


def main(argv=None):
    parser = argparse.ArgumentParser(description="Write or check the fuzz seeds that the test vectors give.")
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--write", action="store_true", help="rewrite the generated block of each seed file")
    mode.add_argument("--check", action="store_true", help="fail when a generated block differs from the vectors")
    parser.add_argument("--root", default=ROOT, help="the repository root (default: this one)")
    args = parser.parse_args(argv)
    problems = run(args.root, args.write)
    for line in problems:
        print(f"kpnp_fuzzseeds: {line}", file=sys.stderr)
    if problems:
        return 1
    for line in summary(args.root):
        print(line)
    return 0


if __name__ == "__main__":
    sys.exit(main())
