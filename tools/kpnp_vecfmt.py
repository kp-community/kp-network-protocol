# SPDX-License-Identifier: GPL-2.0-or-later
"""The reference parser of the KPNP test vector format (vectors/README.md): parse, check, write the JSON mirror.

    python tools/kpnp_vecfmt.py --check vectors [--requirements FILE]
    python tools/kpnp_vecfmt.py --write vectors [--requirements FILE]

DIR (vectors) holds core/<area>.txt, the source, and json/core/<area>.json, the mirror generated from it. --check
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
    """One literal: tag is u, s, hex, str, f32, set, sym or none; val is an int, bytes, a tuple or a str."""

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
    return val if tag == "sym" else "none"


def lit_json(lit):
    """The tagged JSON object of a literal (vectors/README.md, the JSON mirror)."""
    tag, val = lit
    if tag in ("u", "s"):
        return {tag: str(val)}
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
            yield at("type"), f"a {kind} vector's type is one of {' '.join(TYPES[kind])}"
        if not TYPES[kind] and vtype is not None:
            yield at("type"), f"a {kind} vector has no type"
    if "section" in f:
        for sec in f["section"].split(","):
            if not SECTION.fullmatch(sec):
                yield at("section"), f"section {sec!r} is not a section number (a comma list, no spaces)"
    for rid in words(f.get("req", "")):
        if not REQ_ID.fullmatch(rid):
            yield at("req"), f"{rid!r} is not a requirement id"
        elif requirements is not None and rid not in requirements:
            yield at("req"), f"{rid} is not an active requirement of tests/data/rfc-requirements.json"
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
            yield at("policy"), f"policy {tag!r} is not one of B.32 to B.49 (a comma list)"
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
            yield item.block_lines["layout"], "the layout's bytes do not make up the vector's bytes"
    if kind in ("stuffed", "unit") and f.get("encode") == "exact":
        yield at("encode"), f"a {kind} vector's bytes are all there is to write: it has no encode: exact"


def check_setup(item):
    f = item.fields
    if "section" not in f:
        yield item.line, f"setup {item.name}: the field section is missing"
    for pair in words(f.get("limits", "")):
        if not LIMIT.fullmatch(pair) or int(pair.split("=")[1]) > MAX_UINT:
            yield item.field_lines["limits"], f"limits holds name=number pairs, not {pair!r}"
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
    if not found and args.write:
        write_mirrors(root, areas)
    elif not found:
        found = check_mirrors(root, areas)
    for rel, line, message in found:
        print(f"{rel}:{line}: {message}" if line else f"{rel}: {message}", file=sys.stderr)
    if found:
        return 1
    count = sum(1 for items in areas.values() for i in items if i.kind == "vector")
    print(f"vectors: {count} vectors in {len(areas)} files, {'written' if args.write else 'ok'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
