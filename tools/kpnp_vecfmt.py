# SPDX-License-Identifier: GPL-2.0-or-later
"""The reference parser of the KPNP test vector format (vectors/README.md): parse, check, write the JSON mirror.

    python tools/kpnp_vecfmt.py --check vectors [--requirements FILE]
    python tools/kpnp_vecfmt.py --write vectors [--requirements FILE]

DIR (vectors) holds core/<area>.txt, the source, and json/core/<area>.json, the mirror generated from it; and, for the
exchange vectors of the delivery layer, delivery/<area>.txt with json/delivery/<area>.json and the pair scripts of
delivery/pairs/<name>.txt (vectors/README.md, "Exchange vectors"); and, for the session vectors of the endpoints,
session/<area>.txt with json/session/<area>.json (vectors/README.md, "Session vectors"). --check
parses every source file, applies the rules of the format (the grammar of one line, the fields each kind needs, the
names, setups, bases and layouts that must agree, the requirement ids that must be active in the requirements file,
tests/data/rfc-requirements.json by default) and then compares each mirror with what the source gives, byte for byte.
--write parses and checks the same way and then writes the mirror. The exit status is 0 when nothing was found, 1
when something was; each finding is printed to standard error as "file:line: what".

The module is also the parser for the other tools of tools/: parse_file gives the items of one file and
check_items the rules across files. Standard library only.
"""

import argparse
import itertools
import json
import os
import re
import sys
from typing import NamedTuple

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REQUIREMENTS = os.path.join(ROOT, "tests", "data", "rfc-requirements.json")
MAX_RUN = 1 << 20  # the most bytes a hexrun may expand to
MAX_UINT = (1 << 64) - 1
MAX_SET_MEMBER = (1 << 53) - 1  # a set's numbers are plain JSON numbers in the mirror

VECTOR_KEYS = [
    "section",
    "req",
    "kind",
    "type",
    "from",
    "in",
    "conn",
    "uses",
    "base",
    "bytes",
    "encode",
    "outcome",
    "policy",
    "why",
    "origin",
]
SETUP_KEYS = ["section", "limits", "level", "apply"]
CONT_KEYS = ("bytes", "why", "apply")  # the fields a two-space line may continue
BLOCKS = ("value", "start", "layout")
KINDS = ["value", "datagram", "message", "body", "record", "connect", "stuffed", "unit", "demo"]
MESSAGES = [
    "PAD",
    "STREAM",
    "EVENT",
    "SNAP",
    "INPUT",
    "CLOSE",
    "HELLO",
    "LEVEL",
    "CLASSDEF",
    "TABLEDEF",
    "TABLESET",
    "BASELINE",
    "MANIFEST",
    "READY",
    "ENTER",
    "LEGACY",
    "COMMAND",
    "USERINFO",
    "FILEREQ",
    "FILEDATA",
    "PARAM",
    "GAMEDATA",
    "CEVENT",
]
TYPES = {
    "value": ["varint", "zigzag", "bits", "run", "string", "name"],
    "message": MESSAGES,
    "body": MESSAGES,
    "record": ["entity", "player", "event", "cevent", "command", "baseline"],
    "connect": ["request", "split", "answer", "refusal"],
    "unit": ["legacy", "gamedata"],
    "datagram": [],
    "stuffed": [],
    "demo": [],
}
APPLIED = ("CLASSDEF", "TABLEDEF", "TABLESET", "BASELINE")
ORIGINS = ("a2", "hand", "agreed")
POLICIES = tuple(f"B.{n}" for n in range(32, 50))

NAME = re.compile(r"[a-z][a-z0-9-]*")
NAME_SEG = r"[0-9]*[A-Za-z_.][A-Za-z0-9_.]*"  # a name has a character that is not a digit
INDEX_SEG = r"0|[1-9][0-9]*"
PATH = re.compile(rf"{NAME_SEG}(?:/(?:{INDEX_SEG}|{NAME_SEG}))*")
SECTION = re.compile(r"(?:[A-C]|[0-9]+)(?:\.[0-9]+)*")
REQ_ID = re.compile(r"REQ-[A-Z0-9]+-[0-9]{3}")
HEXBYTE = r"[0-9A-F]{2}(?:\*(?:[2-9]|[1-9][0-9]+))?"  # a repeat count is at least 2
HEXRUN = re.compile(rf"{HEXBYTE}(?: {HEXBYTE})*")
UINT = re.compile(r"0|[1-9][0-9]*")
SINT = re.compile(r"[+-](?:0|[1-9][0-9]*)")
F32 = re.compile(r"f32:[0-9A-F]{8}")
SYM = re.compile(r"[a-z][a-z0-9-]*")
SET = re.compile(r"\{(?:(?:0|[1-9][0-9]*)(?:,(?:0|[1-9][0-9]*))*)?\}")
OUTCOME = re.compile(r"accept|discard|wait|skip|ignore|close (?:0|[1-9][0-9]*)")
LIMIT = re.compile(r"[a-z][a-z0-9_]*=(?:0|[1-9][0-9]*)")
CONN = re.compile(r"[0-9a-f]{8}")
FIELD_LINE = re.compile(r"([a-z]+):(?: +([\x21-\x7e][\x20-\x7e]*))?")
HEADER_LINE = re.compile(r"(vector|setup): +(\S+)")
ASSIGN_LINE = re.compile(r"  (\S+) += +(.+)")
LAYOUT_LINE = re.compile(rf"  ({HEXBYTE}(?: {HEXBYTE})*)  +(.*)")
STR_BODY = re.compile(r'"((?:[\x20\x21\x23-\x5b\x5d-\x7e]|\\["\\]|\\x(?:[01][0-9A-F]|7F|[89A-F][0-9A-F]))*)"')


class FormatError(Exception):
    """A fault in a vector file or in a mirror; line is 0 when it belongs to no line."""

    def __init__(self, line, message):
        super().__init__(message)
        self.line = line
        self.message = message


class Lit(NamedTuple):
    """One literal: tag is u, s, hex, str, f32, set, sym, none or x32 (a 32-bit number written in hex, which only the
    exchange vectors and the delivery pipe use); val is an int, bytes, a tuple or a str."""

    tag: str
    val: object


class Item:
    """A vector or a setup as written: its fields (text), its blocks and where each came from."""

    def __init__(self, kind, name, line):
        self.kind = kind  # "vector" or "setup"
        self.name = name
        self.line = line
        self.fields = {}
        self.field_lines = {}
        self.blocks = {}  # name -> tree (value, start) or list of (bytes, note) (layout)
        self.block_lines = {}
        self.file = ""

    def get(self, key):
        return self.fields.get(key)


# ---- literals ----------------------------------------------------------------------------------------------------


def parse_hexrun(text, line):
    """The bytes of a hexrun ("80*36 40": the byte 80 thirty-six times, then 40)."""
    if not HEXRUN.fullmatch(text):
        raise FormatError(line, f"not a run of upper-case hex bytes: {text!r}")
    out = bytearray()
    for word in text.split(" "):
        value = bytes.fromhex(word[:2])
        count = int(word[3:]) if len(word) > 2 else 1
        if len(out) + count > MAX_RUN:
            raise FormatError(line, "a run of more than 1048576 bytes")
        out += value * count
    return bytes(out)


def parse_str(text, line):
    """The bytes of a quoted string; every escape of the format is \\\", \\\\ or \\xHH."""
    match = STR_BODY.fullmatch(text)
    if not match:
        raise FormatError(line, f'not a string (printable ASCII, escapes \\", \\\\ and \\xHH): {text!r}')
    out = bytearray()
    body = match.group(1)
    pos = 0
    while pos < len(body):
        if body[pos] != "\\":
            out.append(ord(body[pos]))
            pos += 1
        elif body[pos + 1] == "x":
            out.append(int(body[pos + 2 : pos + 4], 16))
            pos += 4
        else:
            out.append(ord(body[pos + 1]))
            pos += 2
    return bytes(out)


def parse_uint(text, line):
    if not UINT.fullmatch(text) or int(text) > MAX_UINT:
        raise FormatError(line, f"not an unsigned number from 0 to 2^64 - 1: {text!r}")
    return int(text)


def parse_literal(text, line=0):
    """One literal of the format, as a Lit."""
    if text == "none":
        return Lit("none", None)
    if text.startswith('x"') and text.endswith('"') and len(text) >= 3:
        inner = text[2:-1]
        return Lit("hex", parse_hexrun(inner, line) if inner else b"")
    if text.startswith('"'):
        return Lit("str", parse_str(text, line))
    if F32.fullmatch(text):
        return Lit("f32", int(text[4:], 16))
    if text.startswith("{"):
        if not SET.fullmatch(text):
            raise FormatError(line, f"not a set of bit numbers, written {{1,2}} with no spaces: {text!r}")
        members = tuple(int(n) for n in text[1:-1].split(",")) if len(text) > 2 else ()
        if any(a >= b for a, b in itertools.pairwise(members)):
            raise FormatError(line, f"the numbers of a set must rise strictly: {text!r}")
        if members and members[-1] > MAX_SET_MEMBER:
            raise FormatError(line, f"a set member over 2^53 - 1: {text!r}")
        return Lit("set", members)
    if text[:1] in ("+", "-"):
        if not SINT.fullmatch(text):
            raise FormatError(line, f"not a signed number: {text!r}")
        value = int(text)
        if text == "-0":
            raise FormatError(line, "a signed zero is written +0")
        if not -(1 << 63) <= value < (1 << 63):
            raise FormatError(line, f"a signed number outside -2^63 to 2^63 - 1: {text!r}")
        return Lit("s", value)
    if text[:1].isdigit():
        return Lit("u", parse_uint(text, line))
    if SYM.fullmatch(text):
        return Lit("sym", text)
    raise FormatError(line, f"not a literal: {text!r}")


def format_literal(lit):
    """A literal as it is written in a source file (and on the pipe of kpnp_vectors.py): one spelling for each value."""
    tag, val = lit
    if tag == "u":
        return str(val)
    if tag == "s":
        return f"{val:+d}"
    if tag == "hex":
        return 'x"' + " ".join(f"{b:02X}" for b in val) + '"'
    if tag == "str":
        out = []
        for b in val:
            if b in (0x22, 0x5C):
                out.append("\\" + chr(b))
            elif 0x20 <= b <= 0x7E:
                out.append(chr(b))
            else:
                out.append(f"\\x{b:02X}")
        return '"' + "".join(out) + '"'
    if tag == "f32":
        return f"f32:{val:08X}"
    if tag == "set":
        return "{" + ",".join(str(n) for n in val) + "}"
    if tag == "x32":  # a 32-bit number as the exchange vectors and the delivery pipe write it: 0x5E01C2A7
        return f"0x{val:08X}"
    return val if tag == "sym" else "none"


def lit_json(lit):
    """The tagged JSON object of a literal (vectors/README.md, the JSON mirror)."""
    tag, val = lit
    if tag in ("u", "s"):
        return {tag: str(val)}
    if tag == "x32":
        return {"u": str(val)}
    if tag == "hex":
        return {"hex": val.hex().upper()}
    if tag == "str":
        return {"str": val.hex().upper()}
    if tag == "f32":
        return {"f32": f"{val:08X}"}
    if tag == "set":
        return {"set": list(val)}
    if tag == "sym":
        return {"sym": val}
    return {"none": True}


# ---- trees -------------------------------------------------------------------------------------------------------


def insert(tree, path, lit, line):
    """Puts lit at path ("entities/0/row/frame") in the tree of dicts, lists and literals."""
    segs = path.split("/")
    if segs[0].isdigit():
        raise FormatError(line, f"a path starts with a name, not a number: {path!r}")
    node = tree
    for pos, seg in enumerate(segs):
        last = pos == len(segs) - 1
        if isinstance(node, list):
            if not seg.isdigit() or str(int(seg)) != seg:
                raise FormatError(line, f"{path!r}: a list is indexed by a number written without leading zeros")
            key = int(seg)
            if key > len(node):
                raise FormatError(line, f"{path!r}: list entry {key} before entry {len(node)}")
            exists = key < len(node)
        else:
            if seg.isdigit():
                raise FormatError(line, f"{path!r}: a number where an object has names")
            key = seg
            exists = seg in node
        if last:
            if exists:
                raise FormatError(line, f"{path!r} is given twice, or is both a value and a parent")
            if isinstance(node, list):
                node.append(lit)
            else:
                node[key] = lit
            return
        want_list = segs[pos + 1].isdigit()
        if not exists:
            child = [] if want_list else {}
            if isinstance(node, list):
                node.append(child)
            else:
                node[key] = child
        else:
            child = node[key]
            if isinstance(child, Lit) or isinstance(child, list) != want_list:
                raise FormatError(line, f"{path!r} is both a value and a parent, or both a list and an object")
        node = child


def tree_json(node):
    if isinstance(node, Lit):
        return lit_json(node)
    if isinstance(node, list):
        return [tree_json(n) for n in node]
    return {k: tree_json(v) for k, v in node.items()}


# ---- one file ----------------------------------------------------------------------------------------------------


def check_bytes(data):
    """A file is bytes 0x09, 0x0A and 0x20 to 0x7E only, and every line ends with a line feed."""
    line = 1
    for byte in data:
        if byte == 0x0A:
            line += 1
        elif byte != 0x09 and not 0x20 <= byte <= 0x7E:
            raise FormatError(line, f"byte 0x{byte:02X} is not allowed in a vector file (only 0x09, 0x0A, 0x20-0x7E)")
    if data and not data.endswith(b"\n"):
        raise FormatError(line, "the last line does not end with a line feed")


def read_block_line(item, block, text, lineno):
    if block == "layout":
        match = LAYOUT_LINE.fullmatch(text)
        if not match:
            raise FormatError(lineno, "a layout line is two spaces, bytes, two spaces and an optional note")
        item.blocks["layout"].append((parse_hexrun(match.group(1), lineno), match.group(2).strip()))
        return
    match = ASSIGN_LINE.fullmatch(text)
    if not match or not PATH.fullmatch(match.group(1)):
        raise FormatError(lineno, "a block line is two spaces, a path, =, a literal")
    insert(item.blocks[block], match.group(1), parse_literal(match.group(2), lineno), lineno)


def parse_file(data, path=""):
    """The items (setups and vectors) of one file's bytes, in order; FormatError on the first fault."""
    check_bytes(data)
    items = []
    item = None  # the item whose lines may still follow
    field = None  # the key a continuation line extends
    block = None
    for lineno, text in enumerate(data.decode("ascii").split("\n")[:-1], 1):
        if re.fullmatch(r"[ \t]*", text) or text.startswith("#"):
            item = field = block = None
            continue
        header = HEADER_LINE.fullmatch(text)
        if header:
            if not NAME.fullmatch(header.group(2)):
                raise FormatError(
                    lineno, f"a name is lower case letters, digits and -, starting with a letter: {text!r}"
                )
            item = Item(header.group(1), header.group(2), lineno)
            item.file = path
            items.append(item)
            field = block = None
            continue
        if item is None:
            raise FormatError(lineno, "a line outside a vector or setup")
        if text.startswith("  "):
            if block:
                read_block_line(item, block, text, lineno)
            elif field in CONT_KEYS:
                item.fields[field] += " " + text[2:].strip()
            else:
                raise FormatError(lineno, "an indented line that continues no bytes, why or apply field")
            continue
        match = FIELD_LINE.fullmatch(text)
        if not match:
            raise FormatError(lineno, f"not a field line: {text!r}")
        key, value = match.groups()
        if key in BLOCKS and item.kind == "vector":
            if value is not None or text != key + ":":
                raise FormatError(lineno, f"{key}: takes no text on its line")
            if key in item.blocks:
                raise FormatError(lineno, f"a second {key} block")
            item.blocks[key] = [] if key == "layout" else {}
            item.block_lines[key] = lineno
            block, field = key, None
            continue
        if block:
            raise FormatError(lineno, f"the field {key} after a block")
        if key not in (VECTOR_KEYS if item.kind == "vector" else SETUP_KEYS) or value is None:
            raise FormatError(lineno, f"unknown field, or one with no text, in a {item.kind}: {key}:")
        if key in item.fields:
            raise FormatError(lineno, f"the field {key} twice")
        item.fields[key] = value.rstrip()
        item.field_lines[key] = lineno
        field = key
    return items


# ---- the rules of one item, and across items ---------------------------------------------------------------------


def words(text):
    return text.split(" ") if text else []


def check_vector(item, requirements):
    """The rules of vectors/README.md for one vector; yields (line, message)."""
    f = item.fields

    def at(key):
        return item.field_lines.get(key, item.line)

    def need(key):
        if key not in f:
            yield item.line, f"vector {item.name}: the field {key} is missing"

    for key in ("section", "kind", "outcome", "origin"):
        yield from need(key)
    kind = f.get("kind")
    if kind is not None and kind not in KINDS:
        yield at("kind"), f"unknown kind {kind!r}"
    if kind in TYPES:
        vtype = f.get("type")
        if TYPES[kind] and vtype not in TYPES[kind]:
            yield (at("type"), f"a {kind} vector's type is one of {' '.join(TYPES[kind])}")
        if not TYPES[kind] and vtype is not None:
            yield at("type"), f"a {kind} vector has no type"
    if "section" in f:
        for sec in f["section"].split(","):
            if not SECTION.fullmatch(sec):
                yield (at("section"), f"section {sec!r} is not a section number (a comma list, no spaces)")
    for rid in words(f.get("req", "")):
        if not REQ_ID.fullmatch(rid):
            yield at("req"), f"{rid!r} is not a requirement id"
        elif requirements is not None and rid not in requirements:
            yield (at("req"), f"{rid} is not an active requirement of tests/data/rfc-requirements.json")
    for key, allowed, note in (
        ("from", ("client", "server"), ""),
        ("in", ("S0", "S1"), "; D is the default and is not written"),
        ("encode", ("exact",), "; none is the default and is not written"),
    ):
        if key in f and f[key] not in allowed:
            yield at(key), f"{key} is {' or '.join(allowed)}{note}"
    if "origin" in f and f["origin"] not in ORIGINS:
        yield at("origin"), f"origin is one of {' '.join(ORIGINS)}"
    if "conn" in f and (kind != "datagram" or not CONN.fullmatch(f["conn"])):
        yield at("conn"), "conn is eight lower-case hex digits, and only on a datagram"
    for tag in f.get("policy", "").split(",") if "policy" in f else []:
        if tag not in POLICIES:
            yield (at("policy"), f"policy {tag!r} is not one of B.32 to B.49 (a comma list)")
    no_answer_ok = kind == "connect" and f.get("type") == "refusal"  # a refusal that is not sent has no bytes
    data = None
    if "bytes" in f:
        try:
            data = parse_hexrun(f["bytes"], at("bytes"))
        except FormatError as err:
            yield err.line, err.message
    elif not no_answer_ok:
        yield item.line, f"vector {item.name}: the field bytes is missing"
    outcome = f.get("outcome")
    if outcome is not None and not OUTCOME.fullmatch(outcome):
        yield at("outcome"), "outcome is accept, discard, close N, wait, skip or ignore"
    elif outcome == "accept":
        if "value" not in item.blocks:
            yield item.line, f"vector {item.name}: outcome accept needs a value block"
    elif outcome is not None:
        if "why" not in f:
            yield item.line, f"vector {item.name}: outcome {outcome} needs a why"
        if f.get("encode") == "exact":
            yield at("encode"), "encode: exact is for an accepted vector only"
    if f.get("encode") == "exact" and data is None and not no_answer_ok:
        yield at("encode"), "encode: exact needs bytes"
    if "start" in item.blocks and kind != "record":
        yield item.block_lines["start"], "a start block is for a record vector only"
    if "layout" in item.blocks and data is not None:
        joined = b"".join(chunk for chunk, _ in item.blocks["layout"])
        if joined != data:
            yield (item.block_lines["layout"], "the layout's bytes do not make up the vector's bytes")
    if kind in ("stuffed", "unit") and f.get("encode") == "exact":
        yield (at("encode"), f"a {kind} vector's bytes are all there is to write: it has no encode: exact")


def check_setup(item):
    f = item.fields
    if "section" not in f:
        yield item.line, f"setup {item.name}: the field section is missing"
    for pair in words(f.get("limits", "")):
        if not LIMIT.fullmatch(pair) or int(pair.split("=")[1]) > MAX_UINT:
            yield (item.field_lines["limits"], f"limits holds name=number pairs, not {pair!r}")
    if "level" in f and (not UINT.fullmatch(f["level"]) or int(f["level"]) > MAX_UINT):
        yield item.field_lines["level"], "level is an unsigned number"
    elif f.get("level") == "1":
        yield item.field_lines["level"], "level 1 is the default and is not written"


def check_items(items, requirements=None):
    """Every finding for the items of all files, as (file, line, message), in file order."""
    found = []

    def report(item, line, message):
        found.append((item.file, line, message))

    by_name = {}
    for item in items:
        if item.name in by_name:
            report(
                item,
                item.line,
                f"the name {item.name} is also used at {by_name[item.name].file}:{by_name[item.name].line}",
            )
        else:
            by_name[item.name] = item
        checker = check_vector(item, requirements) if item.kind == "vector" else check_setup(item)
        for line, message in checker:
            report(item, line, message)
    for item in items:
        for key in ("uses", "base"):
            if key in item.fields:
                target = by_name.get(item.fields[key])
                line = item.field_lines[key]
                if key == "uses" and (target is None or target.kind != "setup"):
                    report(item, line, f"uses names no setup: {item.fields[key]!r}")
                if key == "base":
                    check_base(item, target, line, report)
        for name in words(item.fields.get("apply", "")):
            target = by_name.get(name)
            if target is None or target.kind != "vector":
                report(item, item.field_lines["apply"], f"apply names no vector: {name!r}")
            elif target.fields.get("outcome") != "accept" or target.fields.get("type") not in APPLIED:
                report(
                    item,
                    item.field_lines["apply"],
                    f"{name} is not an accepted CLASSDEF, TABLEDEF, TABLESET or BASELINE body",
                )
            elif target.fields.get("kind") != "body":
                report(item, item.field_lines["apply"], f"{name} is not a body vector")
    return found


def check_base(item, target, line, report):
    if target is None or target.kind != "vector":
        report(item, line, f"base names no vector: {item.fields['base']!r}")
        return
    if (target.fields.get("kind"), target.fields.get("type")) != ("body", "SNAP") or target.fields.get(
        "outcome"
    ) != "accept":
        report(item, line, f"base {target.name} is not an accepted SNAP body")
    elif target.fields.get("uses") != item.fields.get("uses"):
        report(item, line, f"base {target.name} does not use the same setup")


# ---- the mirror --------------------------------------------------------------------------------------------------


def listing(text):
    return [w for w in text.split(",") if w]


def item_json(item):
    f = item.fields
    out = {"name": item.name}
    if item.kind == "setup":
        out["section"] = listing(f.get("section", ""))
        if "limits" in f:
            out["limits"] = {p.split("=")[0]: {"u": p.split("=")[1]} for p in f["limits"].split(" ")}
        if "level" in f:
            out["level"] = {"u": f["level"]}
        if "apply" in f:
            out["apply"] = words(f["apply"])
        return out
    for key in VECTOR_KEYS:
        if key not in f:
            continue
        text = f[key]
        if key in ("section", "policy"):
            out[key] = listing(text)
        elif key == "req":
            out[key] = words(text)
        elif key == "bytes":
            out[key] = parse_hexrun(text, 0).hex().upper()
        else:
            out[key] = text
    for key in ("value", "start"):
        if key in item.blocks:
            out[key] = tree_json(item.blocks[key])
    if "layout" in item.blocks:
        out["layout"] = [
            {"bytes": chunk.hex().upper(), **({"note": note} if note else {})} for chunk, note in item.blocks["layout"]
        ]
    return out


def file_json(rel, items):
    return {
        "schema": 1,
        "file": rel,
        "setups": [item_json(i) for i in items if i.kind == "setup"],
        "vectors": [item_json(i) for i in items if i.kind == "vector"],
    }


def dumps(obj):
    return json.dumps(obj, indent=1, ensure_ascii=True) + "\n"


# ---- the directory -----------------------------------------------------------------------------------------------


def active_requirements(path):
    with open(path, encoding="utf-8") as handle:
        data = json.load(handle)
    return {r["id"] for r in data["requirements"] if r.get("status") == "active"}


def load(root, requirements):
    """(areas, findings): areas maps an area name to its items; findings as (file, line, message)."""
    areas, found = {}, []
    core = os.path.join(root, "core")
    names = sorted(n for n in os.listdir(core) if n.endswith(".txt")) if os.path.isdir(core) else []
    for name in names:
        rel = f"core/{name}"
        with open(os.path.join(core, name), "rb") as handle:
            data = handle.read()
        try:
            areas[name[:-4]] = parse_file(data, rel)
        except FormatError as err:
            found.append((rel, err.line, err.message))
    items = [i for area in areas.values() for i in area]
    found += check_items(items, requirements)
    return areas, found


def mirror_dir(root):
    return os.path.join(root, "json", "core")


def mirror_path(root, area):
    return os.path.join(mirror_dir(root), f"{area}.json")


def check_mirrors(root, areas):
    found = []
    folder = mirror_dir(root)
    for area, items in areas.items():
        rel = f"json/core/{area}.json"
        want = dumps(file_json(f"core/{area}.txt", items))
        try:
            with open(mirror_path(root, area), "rb") as handle:
                have = handle.read().decode("utf-8")
        except OSError:
            found.append((rel, 0, "the mirror is missing; run kpnp_vecfmt.py --write"))
            continue
        if have != want:
            found.append((rel, 0, "the mirror differs from its source; run kpnp_vecfmt.py --write"))
    for name in sorted(os.listdir(folder)) if os.path.isdir(folder) else []:
        if name.endswith(".json") and name[:-5] not in areas:
            found.append((f"json/core/{name}", 0, "a mirror with no source file"))
    return found


def write_mirrors(root, areas):
    folder = mirror_dir(root)
    os.makedirs(folder, exist_ok=True)
    for name in os.listdir(folder):
        if name.endswith(".json") and name[:-5] not in areas:
            os.remove(os.path.join(folder, name))
    for area, items in areas.items():
        with open(mirror_path(root, area), "wb") as handle:
            handle.write(dumps(file_json(f"core/{area}.txt", items)).encode("ascii"))


# ---- exchange vectors and pair scripts (vectors/delivery) -----------------------------------------------------------

XPOLICIES = ("alike", "should", *POLICIES)
XORIGINS = ORIGINS
HELLO_RANGES = {  # the HELLO parameters a delivery setup holds: (lowest, highest), 4.5
    "mtu": (576, 1392),
    "rate": (0, 4294967295),
    "window": (4096, 4294967295),
    "max_message": (4096, 4294967295),
    "ack_delay": (0, 100),
}
PLACES = ("D", "S0", "S1")
CAUSES = ("closed", "peer", "error", "timeout")
OUTCOMES = ("accept", "discard", "close 1")
MAX_TIME = (1 << 53) - 1
CONN_HEX = re.compile(r"0x[0-9A-F]{8}")
XFIELD_LINE = re.compile(r"([a-z]+): +(\S.*)")
XHEX_ITEM = r"[0-9A-F]{2}(?:\*(?:[2-9]|[1-9][0-9]+))?"
XHEX = re.compile(rf"(?:{XHEX_ITEM}(?: {XHEX_ITEM})*|(?:[0-9A-F]{{2}})*)")
TOKEN = re.compile(
    r"""(?P<hex>x"[^"]*")
      | (?P<str>"(?:[^"\\]|\\.)*")
      | (?P<num>0x[0-9A-F]{8}|0|[1-9][0-9]*)
      | (?P<arrow>->) | (?P<dots>\.\.) | (?P<le><=) | (?P<punct>[:,=])
      | (?P<word>[A-Za-z_][A-Za-z0-9_./]*)""",
    re.X,
)


def parse_pipe_literal(text, line=0):
    """A literal as the delivery pipe writes it (vectors/README.md): the literals of the format, with hex bytes
    written with or without spaces and a 32-bit number written 0x and eight hex digits."""
    if text.startswith('x"') and text.endswith('"') and len(text) >= 3:
        inner = text[2:-1]
        if XHEX.fullmatch(inner) and " " not in inner and "*" not in inner:
            return Lit("hex", bytes.fromhex(inner))
    elif CONN_HEX.fullmatch(text):
        return Lit("u", int(text, 16))
    return parse_literal(text, line)


def varint_bytes(value):
    """The fewest bytes of a varint (Section 6.1); the helper forms of a recv step write messages with it."""
    out = bytearray()
    while True:
        low = value & 0x7F
        value >>= 7
        out.append(low | (0x80 if value else 0))
        if not value:
            return bytes(out)


def message_bytes(mtype, body):
    return varint_bytes(mtype) + varint_bytes(len(body)) + body


class XVector:
    """An exchange vector as written: its fields, its setup, its steps and where each came from."""

    def __init__(self, name, line):
        self.name = name
        self.line = line
        self.file = ""
        self.fields = {}
        self.field_lines = {}
        self.setup = None
        self.steps = []
        self.end = None

    def get(self, key):
        return self.fields.get(key)


class Tokens:
    """The tokens of one line of text after "step:", "setup:" or a pair script's key; a cursor with the common reads."""

    def __init__(self, text, line):
        self.line = line
        self.items = []
        pos = 0
        while pos < len(text):
            if text[pos] == " ":
                pos += 1
                continue
            match = TOKEN.match(text, pos)
            if not match:
                raise FormatError(line, f"cannot read {text[pos : pos + 12]!r} here")
            self.items.append((match.lastgroup, match.group()))
            pos = match.end()
        self.pos = 0

    def fault(self, message):
        raise FormatError(self.line, message)

    def peek(self):
        return self.items[self.pos] if self.pos < len(self.items) else (None, None)

    def done(self):
        return self.pos >= len(self.items)

    def take(self):
        if self.done():
            self.fault("the line ends too soon")
        self.pos += 1
        return self.items[self.pos - 1]

    def word(self, *allowed):
        kind, text = self.take()
        if kind != "word" or (allowed and text not in allowed):
            self.fault(f"expected {' or '.join(allowed) if allowed else 'a word'}, found {text!r}")
        return text

    def accept_word(self, text):
        if self.peek() == ("word", text):
            self.pos += 1
            return True
        return False

    def punct(self, mark):
        _kind, text = self.take()
        if text != mark:
            self.fault(f"expected {mark!r}, found {text!r}")

    def accept_punct(self, mark):
        if self.peek()[1] == mark:
            self.pos += 1
            return True
        return False

    def uint(self, high=MAX_UINT):
        kind, text = self.take()
        if kind != "num":
            self.fault(f"expected a number, found {text!r}")
        value = int(text, 16) if text.startswith("0x") else int(text)
        if value > high:
            self.fault(f"{text} is more than {high}")
        return value

    def time(self):
        return self.uint(MAX_TIME)

    def hexbytes(self):
        kind, text = self.take()
        if kind != "hex":
            self.fault(f'expected x"..." bytes, found {text!r}')
        inner = text[2:-1]
        if not XHEX.fullmatch(inner):
            self.fault("bytes are pairs of upper-case hex digits, with or without single spaces, and AB*3 repeats")
        if not inner:
            return b""
        return parse_hexrun(inner, self.line) if " " in inner or "*" in inner else bytes.fromhex(inner)

    def string(self):
        kind, text = self.take()
        if kind != "str":
            self.fault(f"expected a quoted text, found {text!r}")
        return parse_str(text, self.line)

    def end(self):
        if not self.done():
            self.fault(f"unexpected {self.items[self.pos][1]!r} at the end of the line")


# ---- the setup line -----------------------------------------------------------------------------------------------


def parse_hello_values(toks, prefix, into, names=HELLO_RANGES):
    """One "<prefix>/<name> = <n>" assignment (the caller has read the path word)."""
    name = prefix[1]
    toks.punct("=")
    value = toks.uint()
    low, high = names[name]
    if not low <= value <= high:
        toks.fault(f"{prefix[0]}/{name} is from {low} to {high}")
    if name in into:
        toks.fault(f"{prefix[0]}/{name} twice")
    into[name] = value


def parse_setup(text, line):
    """{"side", "conn", "own": {name: n}, "peer": {name: n} or None}."""
    toks = Tokens(text, line)
    out = {"own": {}, "peer": {}}
    seen_none = False
    while True:
        path = toks.word()
        if path in ("side", "conn", "peer"):
            toks.punct("=")
            if path == "side":
                if "side" in out:
                    toks.fault("side twice")
                out["side"] = toks.word("client", "server")
            elif path == "conn":
                kind, text = toks.take()
                if "conn" in out or kind != "num" or not CONN_HEX.fullmatch(text):
                    toks.fault("conn is given once, as 0x and eight upper-case hex digits")
                out["conn"] = int(text, 16)
            else:
                toks.word("none")
                seen_none = True
        elif path.split("/")[0] in ("own", "peer") and path.count("/") == 1 and path.split("/")[1] in HELLO_RANGES:
            side, name = path.split("/")
            parse_hello_values(toks, (side, name), out[side])
        else:
            toks.fault(f"setup holds side, conn, peer = none, own/<name> and peer/<name>, not {path!r}")
        if toks.done():
            break
        toks.punct(",")
    for key in ("side", "conn"):
        if key not in out:
            toks.fault(f"the setup has no {key}")
    if seen_none and out["peer"]:
        toks.fault("peer = none and peer/<name> together")
    if not seen_none and not out["peer"]:
        toks.fault("the setup says peer = none, or gives peer/<name> values")
    out["peer"] = None if seen_none else out["peer"]
    return out


# ---- the steps ----------------------------------------------------------------------------------------------------


def parse_pred(toks):
    """One predicate of an expect datagram step."""
    word = toks.word()
    if word in ("ack", "ack_bits", "ack_delay"):
        if toks.accept_punct("="):
            return (word, "=", toks.uint())
        if word == "ack_delay" and toks.peek()[0] == "le":
            toks.take()
            return (word, "<=", toks.uint())
        toks.fault(f"{word} is compared with = (ack_delay also with <=)")
    if word == "seq":
        if toks.accept_punct("="):
            return ("seq", "=", toks.uint(65535))
        if toks.peek()[0] == "le":
            toks.take()
            return ("seq", "<=", toks.uint(65535))
        toks.fault("seq is compared with = or <=")
    if word == "msg":
        return ("msg", toks.uint())
    if word == "flags":
        toks.word("has")
        bit = toks.uint()
        if bit > 7:
            toks.fault("a flag bit is 0 to 7")
        return ("flags_has", bit)
    if word == "size":
        if toks.take()[1] != "<=":
            toks.fault("size is compared with <=")
        return ("size", "<=", toks.uint())
    if word == "stream":
        number = toks.uint()
        how = toks.word("covers", "below")
        if how == "below":
            return ("stream_below", number, toks.uint())
        low = toks.uint()
        if toks.take()[0] != "dots":
            toks.fault("covers is <first>..<end>")
        high = toks.uint()
        if high < low:
            toks.fault("covers a range that ends before it begins")
        return ("stream_covers", number, low, high)
    if word == "close":
        return ("close", toks.uint())
    if word == "no":
        return ("no_" + toks.word("stream", "message"),)
    toks.fault(f"not a predicate: {word!r}")
    return None


def parse_preds(toks):
    preds = [parse_pred(toks)]
    while toks.accept_punct(","):
        preds.append(parse_pred(toks))
    return preds


def parse_helper(toks, step):
    """The helper forms of a recv step, which append framed messages to the datagram's bytes."""
    word = toks.word("stream", "close", "pad", "msg")
    if word == "stream":
        number, offset = toks.uint(), toks.uint()
        data = toks.hexbytes()
        step["bytes"] += message_bytes(1, varint_bytes(number) + varint_bytes(offset) + data)
    elif word == "close":
        reason, text = toks.uint(), toks.string()
        step["bytes"] += message_bytes(7, varint_bytes(reason) + text)
    elif word == "pad":
        step["bytes"] += message_bytes(0, bytes(toks.uint(65535)))
    else:
        mtype = toks.uint()
        step["bytes"] += message_bytes(mtype, toks.hexbytes())
    step["parts"].append(word)


def parse_recv(toks, step):
    step["bytes"] = toks.hexbytes()
    step["parts"] = []
    while toks.peek()[1] != "->":
        parse_helper(toks, step)
    toks.take()
    outcome = toks.word("accept", "discard", "close", "any")
    if outcome == "close":
        if toks.uint() != 1:
            toks.fault("the outcome is close 1: no other reason follows close")
        outcome = "close 1"
    step["outcome"] = outcome
    if len(step["bytes"]) > MAX_RUN:
        toks.fault("a datagram of more than 1048576 bytes")


def parse_send(toks, step):
    how = toks.word("stream", "direct")
    if how == "stream":
        step["stream"] = toks.uint()
        if step["stream"] > 1:
            toks.fault("a stream is 0 or 1")
    step["type"] = toks.uint()
    step["body"] = toks.hexbytes()
    step["until"] = None
    step["op"] = "send_" + how
    if how == "direct" and toks.accept_word("until"):
        step["until"] = toks.time()


def parse_hello_step(toks, step):
    step["values"] = {}
    if toks.done():
        return
    while True:
        name = toks.word()
        if name not in HELLO_RANGES:
            toks.fault(f"{name!r} is not a HELLO parameter of delivery: {' '.join(HELLO_RANGES)}")
        parse_hello_values(toks, ("peer", name), step["values"])
        if not toks.accept_punct(","):
            break


def parse_expect(toks, step):
    what = toks.word("datagram", "no", "at", "delivered", "message", "ended")
    if what == "no":
        toks.word("datagram")
        what = "no_datagram"
    if what == "at":
        parse_count(toks, step)
        return
    step["op"] = "expect_" + what
    if what in ("datagram", "no_datagram"):
        if what == "datagram" or toks.accept_punct(":"):
            if what == "datagram":
                toks.punct(":")
            step["preds"] = parse_preds(toks)
        else:
            step["preds"] = []
        return
    if step["to"] != step["at"]:
        toks.fault(f"expect {what} is at one time, not a window")
    if what == "delivered":
        step["stream"] = toks.uint()
        if step["stream"] > 1:
            toks.fault("a stream is 0 or 1")
        step["data"] = toks.hexbytes()
    elif what == "message":
        step["type"] = toks.uint()
        step["place"] = toks.word(*PLACES)
        step["body"] = toks.hexbytes()
    else:
        parse_ended(toks, step)


def parse_count(toks, step):
    """`expect at most|at least <n> datagrams|bytes[: predicates]`: the datagrams sent in the window that satisfy every
    predicate are counted (bytes: their sizes added); the count is at most or at least n."""
    step["op"] = "expect_count"
    step["mode"] = toks.word("most", "least")
    step["n"] = toks.uint()
    step["unit"] = toks.word("datagrams", "bytes")
    step["preds"] = []
    if toks.accept_punct(":"):
        step["preds"] = parse_preds(toks)


def parse_repeat(toks, step):
    """`repeat <n> every <dt>` after the time of a recv or send step: n copies, dt microseconds apart; each copy of a
    recv has the sequence of its datagram one higher (modulo 65536) than the copy before."""
    count = toks.uint(1 << 20)
    if count < 2:
        toks.fault("repeat is of 2 or more")
    toks.word("every")
    return count, toks.time()


def parse_ended(toks, step):
    word = toks.word("open", *CAUSES, "lost", "silence", "abandoned")
    if word in ("lost", "silence", "abandoned"):
        toks.fault("a vector says timeout for a give-up; only a testee may answer lost, silence or abandoned")
    step["cause"] = word
    step["reason"] = None
    if word == "open":
        return
    kind, text = toks.take()
    if text == "none":
        reason = None
    elif kind == "num" and not text.startswith("0x"):
        reason = int(text)
    else:
        toks.fault("the reason of an end is a number or none")
    if word == "timeout" and reason is not None:
        toks.fault("a give-up has no CLOSE and so the reason none")
    if word == "error" and reason != 1:
        toks.fault("the reason of an error is 1")
    if word in ("closed", "peer") and reason is None:
        toks.fault(f"the reason of {word} is a number")
    step["reason"] = reason


def parse_step(text, line):
    toks = Tokens(text, line)
    toks.word("at")
    first = toks.time()
    step = {"line": line, "at": first, "to": first}
    if toks.peek()[0] == "dots":
        toks.take()
        step["to"] = toks.time()
        if step["to"] < first:
            toks.fault("a window ends before it begins")
    step["repeat"] = None
    if toks.accept_word("repeat"):
        step["repeat"] = parse_repeat(toks, step)
    op = toks.word("recv", "send", "hello", "rate", "close", "expect")
    step["op"] = op
    if op != "expect" and step["to"] != step["at"]:
        toks.fault(f"{op} happens at one time, not in a window")
    if step["repeat"] and op not in ("recv", "send"):
        toks.fault("only a recv or a send step repeats")
    if op == "recv":
        parse_recv(toks, step)
    elif op == "send":
        parse_send(toks, step)
    elif op == "hello":
        parse_hello_step(toks, step)
    elif op == "rate":
        step["rate"] = toks.uint(4294967295)
    elif op == "close":
        step["reason"] = toks.uint()
        step["text"] = toks.string()
        if len(step["text"]) > 255:
            toks.fault("a CLOSE text is at most 255 bytes")
    else:
        parse_expect(toks, step)
    toks.end()
    return step


# ---- one exchange file --------------------------------------------------------------------------------------------


def parse_exchange_file(data, path=""):
    """The exchange vectors of one file's bytes, in order; FormatError on the first fault."""
    check_bytes(data)
    vectors = []
    item = None
    field = None
    for lineno, text in enumerate(data.decode("ascii").split("\n")[:-1], 1):
        if re.fullmatch(r"[ \t]*", text) or text.startswith("#"):
            item = field = None
            continue
        header = HEADER_LINE.fullmatch(text)
        if header and header.group(1) == "vector":
            if not NAME.fullmatch(header.group(2)):
                raise FormatError(
                    lineno, f"a name is lower case letters, digits and -, starting with a letter: {text!r}"
                )
            item = XVector(header.group(2), lineno)
            item.file = path
            vectors.append(item)
            field = None
            continue
        if item is None:
            raise FormatError(lineno, "a line outside a vector")
        if text.startswith("  "):
            if field != "why":
                raise FormatError(lineno, "an indented line that continues no why field")
            item.fields["why"] += " " + text[2:].strip()
            continue
        match = XFIELD_LINE.fullmatch(text)
        if not match:
            raise FormatError(lineno, f"not a field line: {text!r}")
        key, value = match.groups()
        read_xfield(item, key, value.rstrip(), lineno)
        field = key
    return vectors


def read_xfield(item, key, value, lineno):
    if key == "step":
        item.steps.append(parse_step(value, lineno))
        return
    if key not in ("rfc", "req", "kind", "origin", "policy", "why", "setup", "end"):
        raise FormatError(lineno, f"unknown field in an exchange vector: {key}:")
    if key in item.fields or (key == "setup" and item.setup is not None) or (key == "end" and item.end is not None):
        raise FormatError(lineno, f"the field {key} twice")
    if key == "setup":
        if item.steps:
            raise FormatError(lineno, "the setup comes before the steps")
        item.setup = parse_setup(value, lineno)
        item.field_lines["setup"] = lineno
    elif key == "end":
        toks = Tokens(value, lineno)
        item.end = toks.time()
        toks.end()
        item.field_lines["end"] = lineno
    else:
        item.fields[key] = value
        item.field_lines[key] = lineno


def check_xvector(item, requirements):
    """The rules of vectors/README.md for one exchange vector; yields (line, message)."""
    f = item.fields

    def at(key):
        return item.field_lines.get(key, item.line)

    for key in ("rfc", "kind", "origin", "why"):
        if key not in f:
            yield item.line, f"vector {item.name}: the field {key} is missing"
    if item.setup is None:
        yield item.line, f"vector {item.name}: the field setup is missing"
    if not item.steps:
        yield item.line, f"vector {item.name}: no step"
    if item.end is None:
        yield item.line, f"vector {item.name}: the field end is missing"
    if f.get("kind", "exchange") != "exchange":
        yield at("kind"), "kind is exchange in a file of vectors/delivery"
    for sec in f.get("rfc", "").split(",") if "rfc" in f else []:
        if not SECTION.fullmatch(sec):
            yield (at("rfc"), f"rfc {sec!r} is not a section number (a comma list, no spaces)")
    for rid in words(f.get("req", "")):
        if not REQ_ID.fullmatch(rid):
            yield at("req"), f"{rid!r} is not a requirement id"
        elif requirements is not None and rid not in requirements:
            yield (at("req"), f"{rid} is not an active requirement of tests/data/rfc-requirements.json")
    if "origin" in f and f["origin"] not in XORIGINS:
        yield at("origin"), f"origin is one of {' '.join(XORIGINS)}"
    for tag in f["policy"].split(",") if "policy" in f else []:
        if tag not in XPOLICIES:
            yield (at("policy"), f"policy {tag!r} is alike, should or one of B.32 to B.49 (a comma list)")
    yield from check_xsteps(item)


def check_xsteps(item):
    last = 0
    for step in item.steps:
        if step["at"] < last:
            yield (step["line"], "steps are in time order: this one is earlier than the step before it")
        step_to = step["to"]
        if step["repeat"]:
            step_to = step["at"] + (step["repeat"][0] - 1) * step["repeat"][1]
            last = max(last, step_to)
        last = max(last, step["at"])
        if item.end is not None and step_to > item.end:
            yield step["line"], f"a step after the end of the run ({item.end})"
        if step["op"] == "send_stream" and step["stream"] == 1 and item.setup and item.setup["side"] == "client":
            yield step["line"], "a client has no stream 1 to send on"


def check_xitems(vectors, requirements=None):
    """Every finding for the exchange vectors of all files, as (file, line, message)."""
    found = []
    by_name = {}
    for item in vectors:
        if item.name in by_name:
            found.append((item.file, item.line, f"the name {item.name} is also used at {by_name[item.name]}"))
        else:
            by_name[item.name] = f"{item.file}:{item.line}"
        found += [(item.file, line, message) for line, message in check_xvector(item, requirements)]
    return found


# ---- the JSON mirror of exchange vectors --------------------------------------------------------------------------


def pred_json(pred):
    head = pred[0]
    keys = {
        "ack": ("op", "value"),
        "ack_bits": ("op", "value"),
        "ack_delay": ("op", "value"),
        "flags_has": ("bit",),
        "size": ("op", "value"),
        "stream_covers": ("stream", "first", "end"),
        "stream_below": ("stream", "end"),
        "close": ("reason",),
        "no_stream": (),
        "no_message": (),
        "seq": ("op", "value"),
        "msg": ("type",),
    }[head]
    return {"pred": head, **dict(zip(keys, pred[1:], strict=True))}


def step_json(step):
    out = {"at": step["at"]}
    if step["to"] != step["at"]:
        out["to"] = step["to"]
    op = step["op"]
    out["op"] = op
    if step["repeat"]:
        out["repeat"] = {"count": step["repeat"][0], "every": step["repeat"][1]}
    if op == "recv":
        out["bytes"] = {"hex": step["bytes"].hex().upper()}
        out["outcome"] = step["outcome"]
    elif op in ("send_stream", "send_direct"):
        if op == "send_stream":
            out["stream"] = step["stream"]
        out["type"] = step["type"]
        out["body"] = {"hex": step["body"].hex().upper()}
        if op == "send_direct":
            out["until"] = step["until"] if step["until"] is not None else {"none": True}
    elif op == "hello":
        out["values"] = dict(step["values"])
    elif op == "rate":
        out["rate"] = step["rate"]
    elif op == "close":
        out["reason"] = step["reason"]
        out["text"] = {"str": step["text"].hex().upper()}
    elif op in ("expect_datagram", "expect_no_datagram"):
        out["preds"] = [pred_json(p) for p in step["preds"]]
    elif op == "expect_count":
        out.update(mode=step["mode"], n=step["n"], unit=step["unit"], preds=[pred_json(p) for p in step["preds"]])
    elif op == "expect_delivered":
        out["stream"] = step["stream"]
        out["data"] = {"hex": step["data"].hex().upper()}
    elif op == "expect_message":
        out.update(type=step["type"], place=step["place"], body={"hex": step["body"].hex().upper()})
    elif op == "expect_ended":
        out["cause"] = step["cause"]
        if step["cause"] != "open":
            out["reason"] = step["reason"] if step["reason"] is not None else {"none": True}
    return out


def xvector_json(item):
    f = item.fields
    setup = item.setup
    out = {
        "name": item.name,
        "rfc": listing(f.get("rfc", "")),
        "req": words(f.get("req", "")),
        "kind": "exchange",
        "origin": f.get("origin"),
    }
    if "policy" in f:
        out["policy"] = listing(f["policy"])
    out["why"] = f.get("why")
    out["setup"] = {
        "side": setup["side"],
        "conn": setup["conn"],
        "own": dict(setup["own"]),
        "peer": dict(setup["peer"]) if setup["peer"] is not None else {"none": True},
    }
    out["steps"] = [step_json(s) for s in item.steps]
    out["end"] = item.end
    return out


def xfile_json(rel, vectors):
    return {"schema": 1, "file": rel, "vectors": [xvector_json(v) for v in vectors]}


# ---- pair scripts -------------------------------------------------------------------------------------------------

LINK_KEYS = ("delay", "jitter", "loss", "reorder", "dup")
PAIR_SIDES = ("client", "server")
PAIR_DIRS = ("c>s", "s>c")
FILEDATA_TYPE = 35  # the one core type of stream 1 (6.5)
FILEDATA_MAX_DATA = 16384  # the most data one FILEDATA carries (12.3)
PAIR_LINE = re.compile(r"(pair|rfc|why|conn|seed|end|own|link|send|close): *(.*)|(own|link|send|close) (\S+): *(.*)")


class Pair:
    """A pair script as written (vectors/README.md, "Pair scripts")."""

    def __init__(self, name, line):
        self.name = name
        self.line = line
        self.file = ""
        self.rfc = None
        self.why = None
        self.conn = None
        self.seed = None
        self.end = None
        self.own = {"client": {}, "server": {}}
        self.link = {"c>s": {}, "s>c": {}}
        self.sends = []  # (side, at, stream, type, length, line)
        self.closes = []  # (side, at, reason, text, line)


def parse_pair_values(toks, allowed, into, high):
    while True:
        name = toks.word()
        if name not in allowed:
            toks.fault(f"{name!r} is not one of {' '.join(allowed)}")
        toks.punct("=")
        if name in into:
            toks.fault(f"{name} twice")
        into[name] = toks.uint(high[name])
        if not toks.accept_punct(","):
            break


def parse_pair_own(pair, side, toks):
    if pair.own[side]:
        toks.fault(f"own {side} twice")
    values = {}
    while True:
        name = toks.word()
        if name not in HELLO_RANGES:
            toks.fault(f"{name!r} is not one of {' '.join(HELLO_RANGES)}")
        parse_hello_values(toks, ("own", name), values)
        if not toks.accept_punct(","):
            break
    pair.own[side] = values


def parse_pair_send(pair, side, toks, line):
    toks.word("at")
    at = toks.time()
    toks.word("stream")
    stream = toks.uint()
    if stream > 1 or (stream == 1 and side == "client"):
        toks.fault("the client sends on stream 0, the server on stream 0 or 1")
    toks.word("type")
    mtype = toks.uint()
    if stream == 0 and (mtype < 48 or mtype > 62 or mtype & 1):
        toks.fault("a scripted message on stream 0 has a reserved even type, 48 to 62: a receiver skips it (6.3)")
    if stream == 1 and mtype != FILEDATA_TYPE:
        toks.fault(f"a scripted message on stream 1 is a FILEDATA, type {FILEDATA_TYPE} (6.4, 6.5)")
    toks.word("bytes")
    length = toks.uint(FILEDATA_MAX_DATA if stream == 1 else 1 << 24)
    pair.sends.append((side, at, stream, mtype, length, line))


def parse_pair_close(pair, side, toks, line):
    toks.word("at")
    at = toks.time()
    toks.word("reason")
    reason = toks.uint()
    toks.word("text")
    text = toks.string()
    pair.closes.append((side, at, reason, text, line))


def parse_pair_line(pair, line, key, side, text):
    toks = Tokens(text, line)
    if key == "own":
        parse_pair_own(pair, side, toks)
    elif key == "link":
        if pair.link[side]:
            toks.fault(f"link {side} twice")
        high = {"delay": MAX_TIME, "jitter": MAX_TIME, "loss": 1000, "reorder": 1000, "dup": 1000}
        parse_pair_values(toks, LINK_KEYS, pair.link[side], high)
    elif key == "send":
        parse_pair_send(pair, side, toks, line)
    else:
        parse_pair_close(pair, side, toks, line)
    toks.end()


def parse_pair_file(data, path=""):
    """The pair script of one file (one script to a file); FormatError on the first fault."""
    check_bytes(data)
    pair = None
    for lineno, text in enumerate(data.decode("ascii").split("\n")[:-1], 1):
        if re.fullmatch(r"[ \t]*", text) or text.startswith("#"):
            continue
        match = PAIR_LINE.fullmatch(text)
        if not match:
            raise FormatError(lineno, f"not a line of a pair script: {text!r}")
        key, value, key2, side, value2 = match.groups()
        if key2 is None and key == "pair":
            if pair is not None:
                raise FormatError(lineno, "one pair script to a file")
            if not NAME.fullmatch(value):
                raise FormatError(lineno, "a name is lower case letters, digits and -, starting with a letter")
            pair = Pair(value, lineno)
            pair.file = path
            continue
        if pair is None:
            raise FormatError(lineno, "a pair script begins with pair:")
        if key2 is not None:
            valid = PAIR_DIRS if key2 == "link" else PAIR_SIDES
            if side not in valid:
                raise FormatError(lineno, f"{key2} names {' or '.join(valid)}, not {side!r}")
            parse_pair_line(pair, lineno, key2, side, value2)
            continue
        read_pair_field(pair, key, value, lineno)
    if pair is None:
        raise FormatError(1, "no pair script")
    return pair


def read_pair_field(pair, key, value, lineno):
    if key in ("own", "link", "send", "close"):
        raise FormatError(lineno, f"{key} names a side: {key} client: ... or {key} server: ...")
    if getattr(pair, key) is not None:
        raise FormatError(lineno, f"the field {key} twice")
    if key in ("rfc", "why"):
        setattr(pair, key, value)
        return
    toks = Tokens(value, lineno)
    if key == "conn":
        kind, text = toks.take()
        if kind != "num" or not CONN_HEX.fullmatch(text):
            toks.fault("conn is 0x and eight upper-case hex digits")
        pair.conn = int(text, 16)
    else:
        setattr(pair, key, toks.time() if key == "end" else toks.uint())
    toks.end()


def check_pair(pair):
    for key in ("rfc", "why", "conn", "seed", "end"):
        if getattr(pair, key) is None:
            yield pair.line, f"pair {pair.name}: the field {key} is missing"
    for sec in pair.rfc.split(",") if pair.rfc else []:
        if not SECTION.fullmatch(sec):
            yield (pair.line, f"rfc {sec!r} is not a section number (a comma list, no spaces)")
    if not pair.sends:
        yield pair.line, f"pair {pair.name}: no send line"
    if len(pair.closes) > 1:
        yield pair.closes[1][4], "at most one close line"
    for entry in pair.sends:
        if pair.end is not None and entry[1] >= pair.end:
            yield entry[5], "a send at or after the end of the run"
    for entry in pair.closes:
        if pair.end is not None and entry[1] >= pair.end:
            yield entry[4], "a close at or after the end of the run"


# ---- session vectors (vectors/session) ----------------------------------------------------------------------------

# The events a session vector may expect, each with the values it may name (vectors/README.md, "Session vectors"):
# what one side hands to its game once it has read a message.
SESSION_EVENTS = {
    "hello": (),
    "level": ("serial", "flags", "tick_usec", "player", "game", "map"),
    "class": ("class", "class_kind"),
    "ready": ("serial",),
    "enter": ("serial",),
    "param": ("rate", "snap_usec"),
}
SESSION_TEXT_VALUES = ("game", "map")  # the event values that are texts; every other value is a number


def parse_session_setup(text, line):
    """{"side", "conn", "own": {name: n}} of a session vector's setup line."""
    toks = Tokens(text, line)
    out = {"own": {}}
    while True:
        path = toks.word()
        if path in ("side", "conn"):
            toks.punct("=")
            if path in out:
                toks.fault(f"{path} twice")
            if path == "side":
                out["side"] = toks.word("client", "server")
            else:
                kind, value = toks.take()
                if kind != "num" or not CONN_HEX.fullmatch(value):
                    toks.fault("conn is given once, as 0x and eight upper-case hex digits")
                out["conn"] = int(value, 16)
        elif path.startswith("own/") and path[4:] in HELLO_RANGES:
            parse_hello_values(toks, ("own", path[4:]), out["own"])
        else:
            toks.fault(f"a session setup holds side, conn and own/<name>, not {path!r}")
        if toks.done():
            break
        toks.punct(",")
    for key in ("side", "conn"):
        if key not in out:
            toks.fault(f"the setup has no {key}")
    return out


def parse_event_values(toks, kind):
    """The `<name> = <value>, ...` after `expect event <kind>:`; a value is a number, or a quoted text for a text."""
    values = {}
    while True:
        name = toks.word()
        if name not in SESSION_EVENTS[kind]:
            allowed = ", ".join(SESSION_EVENTS[kind]) or "none"
            toks.fault(f"an event {kind} has the values {allowed}, not {name!r}")
        if name in values:
            toks.fault(f"{name} twice")
        toks.punct("=")
        values[name] = toks.string() if name in SESSION_TEXT_VALUES else toks.uint()
        if not toks.accept_punct(","):
            return values


def parse_session_expect(toks, step):
    """The expect forms of a session vector: those of an exchange vector except delivered and message, and event, no
    event, sent and not sent."""
    what = toks.peek()[1]
    if what == "no" and toks.items[toks.pos + 1 : toks.pos + 2] == [("word", "event")]:
        toks.take()
        what = "no_event"
    if what in ("event", "no_event"):
        toks.word("event")
        step["op"] = "expect_" + what
        step["kind"] = toks.word(*SESSION_EVENTS)
        step["values"] = parse_event_values(toks, step["kind"]) if toks.accept_punct(":") else {}
        return
    if what in ("sent", "not"):
        toks.take()
        if what == "not":
            toks.word("sent")
        step["op"] = "expect_sent" if what == "sent" else "expect_not_sent"
        step["type"] = toks.uint()
        step["prefix"] = None if toks.done() else toks.hexbytes()
        return
    if what in ("delivered", "message"):
        toks.fault(f"expect {what} belongs to the exchange vectors of vectors/delivery")
    parse_expect(toks, step)


def parse_session_step(text, line):
    toks = Tokens(text, line)
    toks.word("at")
    first = toks.time()
    step = {"line": line, "at": first, "to": first, "repeat": None}
    if toks.peek()[0] == "dots":
        toks.take()
        step["to"] = toks.time()
        if step["to"] < first:
            toks.fault("a window ends before it begins")
    if toks.accept_word("repeat"):
        step["repeat"] = parse_repeat(toks, step)
    op = toks.word("recv", "level", "enter", "close", "expect")
    step["op"] = op
    if op != "expect" and step["to"] != step["at"]:
        toks.fault(f"{op} happens at one time, not in a window")
    if step["repeat"] and op != "recv":
        toks.fault("only a recv step repeats in a session vector")
    if op == "recv":
        parse_recv(toks, step)
    elif op == "enter":
        step["serial"] = toks.uint()
    elif op == "close":
        step["reason"] = toks.uint()
        step["text"] = toks.string()
        if len(step["text"]) > 255:
            toks.fault("a CLOSE text is at most 255 bytes")
    elif op == "expect":
        parse_session_expect(toks, step)
    toks.end()
    return step


def parse_session_file(data, path=""):
    """The session vectors of one file's bytes, in order; FormatError on the first fault. A session file is laid out
    as an exchange file; its setup and steps are read by the session grammar."""
    check_bytes(data)
    vectors = []
    item = None
    field = None
    for lineno, text in enumerate(data.decode("ascii").split("\n")[:-1], 1):
        if re.fullmatch(r"[ \t]*", text) or text.startswith("#"):
            item = field = None
            continue
        header = HEADER_LINE.fullmatch(text)
        if header and header.group(1) == "vector":
            if not NAME.fullmatch(header.group(2)):
                raise FormatError(
                    lineno, f"a name is lower case letters, digits and -, starting with a letter: {text!r}"
                )
            item = XVector(header.group(2), lineno)
            item.file = path
            vectors.append(item)
            field = None
            continue
        if item is None:
            raise FormatError(lineno, "a line outside a vector")
        if text.startswith("  "):
            if field != "why":
                raise FormatError(lineno, "an indented line that continues no why field")
            item.fields["why"] += " " + text[2:].strip()
            continue
        match = XFIELD_LINE.fullmatch(text)
        if not match:
            raise FormatError(lineno, f"not a field line: {text!r}")
        key, value = match.groups()
        read_session_field(item, key, value.rstrip(), lineno)
        field = key
    return vectors


def read_session_field(item, key, value, lineno):
    if key == "step":
        item.steps.append(parse_session_step(value, lineno))
        return
    if key == "setup":
        if item.setup is not None:
            raise FormatError(lineno, "the field setup twice")
        if item.steps:
            raise FormatError(lineno, "the setup comes before the steps")
        item.setup = parse_session_setup(value, lineno)
        item.field_lines["setup"] = lineno
        return
    read_xfield(item, key, value, lineno)


def check_session_vector(item, requirements):
    """The rules of vectors/README.md for one session vector; yields (line, message)."""
    for line, message in check_xvector(item, requirements):
        if message != "kind is exchange in a file of vectors/delivery":
            yield line, message
    if item.fields.get("kind", "session") != "session":
        yield item.field_lines.get("kind", item.line), "kind is session in a file of vectors/session"
    side = item.setup["side"] if item.setup else None
    for step in item.steps:
        if step["op"] == "level" and side == "client":
            yield step["line"], "a level step is the server's: a client does not start a level"
        if step["op"] == "enter" and side == "server":
            yield step["line"], "an enter step is the client's: a server does not send ENTER"


def check_session_items(vectors, requirements=None):
    """Every finding for the session vectors of all files, as (file, line, message)."""
    found = []
    by_name = {}
    for item in vectors:
        if item.name in by_name:
            found.append((item.file, item.line, f"the name {item.name} is also used at {by_name[item.name]}"))
        else:
            by_name[item.name] = f"{item.file}:{item.line}"
        found += [(item.file, line, message) for line, message in check_session_vector(item, requirements)]
    return found


def session_step_json(step):
    op = step["op"]
    if op not in ("level", "enter", "expect_event", "expect_no_event", "expect_sent", "expect_not_sent"):
        return step_json(step)
    out = {"at": step["at"]}
    if step["to"] != step["at"]:
        out["to"] = step["to"]
    out["op"] = op
    if op == "enter":
        out["serial"] = step["serial"]
    elif op in ("expect_event", "expect_no_event"):
        out["kind"] = step["kind"]
        out["values"] = {k: {"str": v.hex().upper()} if isinstance(v, bytes) else v for k, v in step["values"].items()}
    elif op in ("expect_sent", "expect_not_sent"):
        out["type"] = step["type"]
        if step["prefix"] is not None:
            out["prefix"] = {"hex": step["prefix"].hex().upper()}
    return out


def session_vector_json(item):
    f = item.fields
    out = {
        "name": item.name,
        "rfc": listing(f.get("rfc", "")),
        "req": words(f.get("req", "")),
        "kind": "session",
        "origin": f.get("origin"),
    }
    if "policy" in f:
        out["policy"] = listing(f["policy"])
    out["why"] = f.get("why")
    out["setup"] = {"side": item.setup["side"], "conn": item.setup["conn"], "own": dict(item.setup["own"])}
    out["steps"] = [session_step_json(s) for s in item.steps]
    out["end"] = item.end
    return out


def session_file_json(rel, vectors):
    return {"schema": 1, "file": rel, "vectors": [session_vector_json(v) for v in vectors]}


def session_dir(root):
    return os.path.join(root, "session")


def load_session(root, requirements):
    """(areas, findings): the session vectors of root/session/<area>.txt by area, and the findings as (file, line,
    message)."""
    areas, found = {}, []
    folder = session_dir(root)
    names = sorted(n for n in os.listdir(folder) if n.endswith(".txt")) if os.path.isdir(folder) else []
    for name in names:
        rel = f"session/{name}"
        with open(os.path.join(folder, name), "rb") as handle:
            data = handle.read()
        try:
            areas[name[:-4]] = parse_session_file(data, rel)
        except FormatError as err:
            found.append((rel, err.line, err.message))
    found += check_session_items([v for vectors in areas.values() for v in vectors], requirements)
    return areas, found


def check_session_mirrors(root, areas):
    found = []
    folder = os.path.join(root, "json", "session")
    for area, vectors in areas.items():
        rel = f"json/session/{area}.json"
        want = dumps(session_file_json(f"session/{area}.txt", vectors))
        try:
            with open(os.path.join(folder, f"{area}.json"), "rb") as handle:
                have = handle.read().decode("utf-8")
        except OSError:
            found.append((rel, 0, "the mirror is missing; run kpnp_vecfmt.py --write"))
            continue
        if have != want:
            found.append((rel, 0, "the mirror differs from its source; run kpnp_vecfmt.py --write"))
    for name in sorted(os.listdir(folder)) if os.path.isdir(folder) else []:
        if name.endswith(".json") and name[:-5] not in areas:
            found.append((f"json/session/{name}", 0, "a mirror with no source file"))
    return found


def write_session_mirrors(root, areas):
    folder = os.path.join(root, "json", "session")
    if areas:
        os.makedirs(folder, exist_ok=True)
    for name in os.listdir(folder) if os.path.isdir(folder) else []:
        if name.endswith(".json") and name[:-5] not in areas:
            os.remove(os.path.join(folder, name))
    for area, vectors in areas.items():
        with open(os.path.join(folder, f"{area}.json"), "wb") as handle:
            handle.write(dumps(session_file_json(f"session/{area}.txt", vectors)).encode("ascii"))


# ---- the directory of exchange vectors ----------------------------------------------------------------------------


def delivery_dir(root):
    return os.path.join(root, "delivery")


def load_delivery(root, requirements):
    """(areas, pairs, findings): the exchange vectors of root/delivery/<area>.txt by area, the pair scripts of
    root/delivery/pairs/*.txt, and the findings as (file, line, message)."""
    areas, pairs, found = {}, [], []
    folder = delivery_dir(root)
    names = sorted(n for n in os.listdir(folder) if n.endswith(".txt")) if os.path.isdir(folder) else []
    for name in names:
        rel = f"delivery/{name}"
        with open(os.path.join(folder, name), "rb") as handle:
            data = handle.read()
        try:
            areas[name[:-4]] = parse_exchange_file(data, rel)
        except FormatError as err:
            found.append((rel, err.line, err.message))
    found += check_xitems([v for vectors in areas.values() for v in vectors], requirements)
    pair_folder = os.path.join(folder, "pairs")
    for name in sorted(n for n in os.listdir(pair_folder) if n.endswith(".txt")) if os.path.isdir(pair_folder) else []:
        rel = f"delivery/pairs/{name}"
        with open(os.path.join(pair_folder, name), "rb") as handle:
            data = handle.read()
        try:
            pair = parse_pair_file(data, rel)
        except FormatError as err:
            found.append((rel, err.line, err.message))
            continue
        pairs.append(pair)
        found += [(rel, line, message) for line, message in check_pair(pair)]
    return areas, pairs, found


def delivery_mirror_dir(root):
    return os.path.join(root, "json", "delivery")


def check_delivery_mirrors(root, areas):
    found = []
    folder = delivery_mirror_dir(root)
    for area, vectors in areas.items():
        rel = f"json/delivery/{area}.json"
        want = dumps(xfile_json(f"delivery/{area}.txt", vectors))
        try:
            with open(os.path.join(folder, f"{area}.json"), "rb") as handle:
                have = handle.read().decode("utf-8")
        except OSError:
            found.append((rel, 0, "the mirror is missing; run kpnp_vecfmt.py --write"))
            continue
        if have != want:
            found.append((rel, 0, "the mirror differs from its source; run kpnp_vecfmt.py --write"))
    for name in sorted(os.listdir(folder)) if os.path.isdir(folder) else []:
        if name.endswith(".json") and name[:-5] not in areas:
            found.append((f"json/delivery/{name}", 0, "a mirror with no source file"))
    return found


def write_delivery_mirrors(root, areas):
    folder = delivery_mirror_dir(root)
    if areas:
        os.makedirs(folder, exist_ok=True)
    for name in os.listdir(folder) if os.path.isdir(folder) else []:
        if name.endswith(".json") and name[:-5] not in areas:
            os.remove(os.path.join(folder, name))
    for area, vectors in areas.items():
        with open(os.path.join(folder, f"{area}.json"), "wb") as handle:
            handle.write(dumps(xfile_json(f"delivery/{area}.txt", vectors)).encode("ascii"))


def name_clashes(areas, delivery):
    """Findings for an exchange vector whose name a vector or setup of core/ already has."""
    taken = {i.name: i for items in areas.values() for i in items}
    return [
        (v.file, v.line, f"the name {v.name} is also used at {taken[v.name].file}:{taken[v.name].line}")
        for vectors in delivery.values()
        for v in vectors
        if v.name in taken
    ]


def main(argv=None):
    parser = argparse.ArgumentParser(description="Parse and check the KPNP test vectors, and write their JSON mirror.")
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--check", metavar="DIR", help="check DIR/core/*.txt and the mirror DIR/json/core/*.json")
    mode.add_argument("--write", metavar="DIR", help="check DIR/core/*.txt, then write the mirror")
    parser.add_argument("--requirements", default=REQUIREMENTS, help="the requirements file (default: tests/data)")
    args = parser.parse_args(argv)
    root = args.check or args.write
    try:
        requirements = active_requirements(args.requirements)
    except (OSError, ValueError, KeyError) as err:
        print(f"kpnp_vecfmt: cannot read {args.requirements}: {err}", file=sys.stderr)
        return 1
    areas, found = load(root, requirements)
    delivery, pairs, more = load_delivery(root, requirements)
    session, more_session = load_session(root, requirements)
    found += more + more_session + name_clashes(areas, delivery) + name_clashes(areas, session)
    found += name_clashes(delivery, session)
    if not found and args.write:
        write_mirrors(root, areas)
        write_delivery_mirrors(root, delivery)
        write_session_mirrors(root, session)
    elif not found:
        found = check_mirrors(root, areas) + check_delivery_mirrors(root, delivery)
        found += check_session_mirrors(root, session)
    for rel, line, message in found:
        print(f"{rel}:{line}: {message}" if line else f"{rel}: {message}", file=sys.stderr)
    if found:
        return 1
    count = sum(1 for items in areas.values() for i in items if i.kind == "vector")
    extra = ""
    if delivery or pairs:
        xcount = sum(len(v) for v in delivery.values())
        extra = f", {xcount} exchange vectors in {len(delivery)} files and {len(pairs)} pair scripts"
    if session:
        scount = sum(len(v) for v in session.values())
        extra += f", {scount} session vectors in {len(session)} files"
    print(f"vectors: {count} vectors in {len(areas)} files{extra}, {'written' if args.write else 'ok'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
