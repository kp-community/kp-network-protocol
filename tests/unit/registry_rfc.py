# SPDX-License-Identifier: GPL-2.0-or-later
"""py.registry_rfc: the tables file agrees with the specification's own text.

    python registry_rfc.py <kp-rfc-0003 text> <rfc-tables.json>
    python registry_rfc.py --self-test     the forms of a parameter's bounds, read from sample texts

The library's registry tables are generated from tests/data/rfc-tables.json (tools/gen_registry.py). This test is
the second reading of that data: it parses the tables of KP-RFC 0003 directly from the text and compares, field by
field, what it finds with the tables file:

  messages      6.5: type, name, sender, places, body kind, section; the level-prefixed set of 6.5's prose; 6.3's
                reserved types
  hello_params  4.5: id, name, sender, value kind, unit, default (the table); min, max, read floor, length limit
                (the definition of each parameter); the one repeatable identifier; 4.6: who may send it in a PARAM;
                the retired and reserved identifiers and the pre-HELLO limits of 4.5
  value spaces  close reasons (5.6), forms and encodings with the kind and range of their param (7.3), class kinds
                and field flags (7.2, 16), demo record kinds (13), GAMEDATA items (9.3), protocol versions and the
                bits of "buttons" (16)
  declarations  the table of 7.4: which form, encoding and param each field type accepts
  names         16: class names and kinds, table names, the movement name, the stuffed-text words with what each
                takes, and the 110 field names with kind, class, type, flags, table, default and range (the event
                class's names are registered for every class of kind 3)
  orders        16: the five recommended field orders, in sequence; one given as another's ("as kp.entity") is
                that class's order

Where the specification states a value only in prose, the prose is parsed, and the sentence that gives the rule is
asserted. The tables file also carries each entry's meaning, and a unit for each field name (stated by Section 16
for the entity class, and inferred where 16 says "likewise" for the player and input classes); those are text for
people, which the library does not hold, and are not compared here.

Every difference is printed; the exit status is 1 when there is any.
"""

import json
import re
import sys

HEADING = re.compile(r"^(\d+(?:\.\d+)*)\.\s{2}\S|^Appendix [A-Z]\.")
SENDER = {"both": "either", "either": "either", "client": "client", "server": "server"}
FIELD_TYPES = ("integer", "real", "angle", "index", "entity", "bytes")
# the words of 7.3's Param column, and what the tables file calls them
PARAM_WORDS = {
    "divisor, or 0": "divisor",
    "bits, 8 to 32": "bits",
    "table number": "table",
    "0": "zero",
    "greatest length": "length",
}
# (kind, the sentence that heads the list in 16, the sentence that registers the names for every class of the kind)
FIELD_HEADS = (
    (1, "Field names of an entity class", None),
    (2, "Field names of a player class", None),
    (4, "Field names of an input class", None),
    (
        3,
        "Field names of an event class (kind 3)",
        "These names are registered for every class of kind 3, with the same type, range and default in each",
    ),
)
# the body kinds of 6.2, as 6.5's Body column writes them
BODY_KINDS = ("fixed", "counted", "rest", "params", "run", "none")
# a class whose order 16 gives as another's ("as kp.entity") follows that class here
ORDER_CLASSES = ("kp.entity", "kp.beam", "kp.player", "kp.sound", "kp.usercmd")


class Text:
    """The specification, read by section."""

    def __init__(self, path):
        with open(path, encoding="utf-8") as f:
            self.lines = f.read().splitlines()
        self.problems = []

    def section(self, number):
        """The lines of a numbered section, from its heading (not the table of contents) to the next heading."""
        start = next(i for i, ln in enumerate(self.lines) if ln.startswith(number + ".  "))
        end = next((i for i in range(start + 1, len(self.lines)) if HEADING.match(self.lines[i])), len(self.lines))
        return self.lines[start + 1 : end]

    def prose(self, number):
        return " ".join(" ".join(ln.split()) for ln in self.section(number) if ln.strip())

    def says(self, number, sentence):
        """Record a problem unless the section holds the sentence (spaces folded)."""
        if " ".join(sentence.split()) not in self.prose(number):
            self.problems.append(f"Section {number} no longer says: {sentence}")

    def find(self, number, pattern):
        m = re.search(pattern, self.prose(number))
        if m is None:
            raise SystemExit(f"registry_rfc: Section {number}: no text matches {pattern!r}")
        return m


def rows(lines, header, start_re):
    """The rows of the table under the line that starts with header: each line that start_re matches begins a row
    (its groups); a following line that it does not match continues the last group of the row before. The table
    ends at the first blank line after its dashed line."""
    h = next(i for i, ln in enumerate(lines) if ln.strip().startswith(header))
    out = []
    for ln in lines[h + 2 :]:
        if not ln.strip():
            break
        m = re.match(start_re, ln)
        if m:
            out.append([g.strip() if g is not None else None for g in m.groups()])
        elif out:
            out[-1][-1] += " " + ln.strip()
    return out


def paragraphs(lines):
    """(indent of first line, text with spaces folded) of each blank-line separated block."""
    out, block = [], []
    for ln in [*lines, ""]:
        if ln.strip():
            block.append(ln)
        elif block:
            out.append((len(block[0]) - len(block[0].lstrip()), " ".join(" ".join(b.split()) for b in block)))
            block = []
    return out


# ---------------------------------------------------------------------------------------------------------------
# Readings of the text


def read_messages(rfc):
    sec = rfc.section("6.5")
    body = "|".join(BODY_KINDS)
    table = rows(sec, "Type  Name", rf"^\s+(\d+)\s+([A-Z]+)\s+(\w+)\s+(.+?)\s+({body})\s+(\d+(?:\.\d+)?)\s*$")
    rfc.says("6.5", '"Body" gives the kind of body (Section 6.2).')
    m = rfc.find("6.5", r"The server messages that depend on the level (.*?) begin with the serial of the level")
    named = set(re.findall(r"\b[A-Z][A-Z0-9]+\b", m.group(1)))
    return [
        {
            "type": int(t),
            "name": name,
            "from": SENDER[frm],
            "in": [p.strip() for p in places.split(",")],
            "body": body,
            "section": section,
            "level_prefixed": name in named,
        }
        for t, name, frm, places, body, section in table
    ]


def read_reserved_types(rfc):
    m = rfc.find("6.3", r"Types (\d+) to (\d+) with the lowest bit (zero|one) are reserved and never defined")
    return {"from": int(m.group(1)), "to": int(m.group(2)), "lowest_bit": 0 if m.group(3) == "zero" else 1}


def definitions(lines):
    """{name: text} of the definition paragraphs at indent 3 ("name:  text", or "a, b, c:  text")."""
    out = {}
    for indent, text in paragraphs(lines):
        m = re.match(r"^([a-z_]+(?:, [a-z_]+)*): (.*)$", text)
        if indent == 3 and m:
            for name in m.group(1).split(", "):
                out[name] = m.group(2)
    return out


def number(pattern, text):
    m = re.search(pattern, text)
    return [int(g) for g in m.groups()] if m else None


def param_bounds(text):
    """min, max, read floor and length limit of a parameter, from its definition.  A range is "From X to Y.",
    "From X, <a clause>, to Y." or, for each value of a list, "each <value> is from X to Y, <a clause>"; a bound
    alone is "At least X" or "At most Y"."""
    rng = number(r"\b[Ff]rom (\d+)(?:, [^.]*?,)? to (\d+)\.", text) or number(
        r"\beach [a-z]+ is from (\d+) to (\d+),", text
    )
    least = number(r"\bAt least (\d+)\b", text)
    most = number(r"\bAt most (\d+)\b", text)
    floor = number(r"\breads a value below (\d+) as (\d+)\.", text)
    longest = number(r"\bA value longer than (\d+) bytes is a protocol error\.", text)
    if floor and floor[0] != floor[1]:
        floor = None
    return {
        "min": rng[0] if rng else least[0] if least else None,
        "max": rng[1] if rng else most[0] if most else None,
        "read_floor": floor[0] if floor else None,
        "max_bytes": longest[0] if longest else None,
    }


def param_senders(rfc):
    """{(id, name): sender} of the parameters 4.6 allows in a PARAM."""
    out = {}
    for indent, text in paragraphs(rfc.section("4.6")):
        m = re.match(r"^([a-z_]+) \((\d+)\): (.*)$", text)
        if indent != 3 or not m:
            continue
        either = "From either side" in m.group(3)
        client = either or "From the client" in m.group(3)
        server = either or "From the server" in m.group(3)
        out[(int(m.group(2)), m.group(1))] = "either" if client and server else "client" if client else "server"
    rfc.says("4.6", "A receiver MUST ignore any other parameter in a PARAM.")
    return out


def read_params(rfc):
    sec = rfc.section("4.5")
    table = rows(sec, "Id  Name", r"^\s+(\d+)\s+([a-z_]+)\s+(both|client|server)\s+(.+?)\s{2,}(\S+)\s*$")
    defs = definitions(sec)
    again = rfc.find("4.5", r"A second parameter with the same identifier, other than identifier (\d+), is a")
    senders = param_senders(rfc)
    rfc.says(
        "4.5", "A value outside the range given below is a protocol error, except where the text says how it is read."
    )
    out = []
    for ident, name, frm, value, default in table:
        kind, _, unit = value.partition(", ")
        if name not in defs:
            rfc.problems.append(f"4.5: parameter {name} has no definition")
        out.append(
            {
                "id": int(ident),
                "name": name,
                "from": SENDER[frm],
                "value": "ext" if kind == "see below" else kind,
                "unit": unit or None,
                "default": None if default == "none" else int(default),
                **param_bounds(defs.get(name, "")),
                "repeatable": int(ident) == int(again.group(1)),
                "param_from": senders.pop((int(ident), name), "none"),
            }
        )
    for ident, name in senders:
        rfc.problems.append(f"4.6: PARAM names {name} ({ident}), which the table of 4.5 does not hold")
    return out


def read_param_rules(rfc):
    retired = rfc.find("4.5", r"Identifier (\d+) was used by an earlier draft and is not reused")
    reserved = rfc.find("4.5", r"Identifiers of the form (\d+) \* N \+ (\d+), for N = 0, 1, 2")
    early = rfc.find(
        "4.5",
        r"MUST NOT send a datagram longer than (\d+) bytes, nor a stream byte at an offset of (\d+) or more, nor"
        r" inside a stream a message whose body is longer than (\d+) bytes, and it paces what it sends to (\d+)"
        r" bytes per second",
    )
    return (
        [int(retired.group(1))],
        {"multiplier": int(reserved.group(1)), "offset": int(reserved.group(2))},
        {
            "mtu": int(early.group(1)),
            "stream_offset": int(early.group(2)),
            "message_body": int(early.group(3)),
            "rate": int(early.group(4)),
        },
    )


def read_value_table(rfc, number, header, start_re):
    return [(int(v), text) for v, text in rows(rfc.section(number), header, start_re)]


def read_encodings(rfc):
    table = rows(rfc.section("7.3"), "Form  Enc  Meaning", r"^\s+(\d)\s+(\d)\s+(.+?)\s{2,}(\S.*?)\s*$")
    out = []
    for form, enc, meaning, param in table:
        # a continuation line belongs to the meaning, which the reader appended to the param column
        param_text = next((w for w in PARAM_WORDS if param == w or param.startswith((w + " ", w + ","))), None)
        if param_text is None:
            rfc.problems.append(f"7.3: encoding {form}/{enc}: param {param!r} not read")
            continue
        rng = number(r"^\D*(\d+) to (\d+)$", param_text)
        if rng:
            rfc.says(
                "7.3",
                f"The following are protocol errors: a form other than 0, 1 or 2, because the rest of "
                f'the record could not be read; a "{PARAM_WORDS[param_text]}" outside {rng[0]} to {rng[1]}',
            )
        rest = param[len(param_text) :].lstrip(", ").strip()
        if PARAM_WORDS[param_text] == "length" and form == "2" and enc in ("0", "1"):
            rng, rest = length_range(rest, rfc.prose("7.3"))
        out.append(
            {
                "form": int(form),
                "enc": int(enc),
                "meaning": " ".join(f"{meaning} {rest}".split()),
                "param": PARAM_WORDS[param_text],
                "param_min": rng[0] if rng else None,
                "param_max": rng[1] if rng else None,
            }
        )
    return out


LENGTH_CELL = re.compile(r"(?<!\d)(\d+) to (\d+)(?!\d)")
LENGTH_SENTENCE = re.compile(
    r"A greatest length above (\d+), in a field of form 2 and encoding 0 or 1, is a protocol error"
)


def length_range(rest, prose):
    """The range of the greatest length of form 2, encodings 0 and 1, and the cell's text without it: the range the
    table's cell states ("0 to 4294967295"), else 0 to the number of 7.3's sentence on a greatest length above it.
    None when neither gives one."""
    m = LENGTH_CELL.search(rest)
    if m:
        return [int(m.group(1)), int(m.group(2))], (rest[: m.start()] + rest[m.end() :]).strip(", ")
    m = LENGTH_SENTENCE.search(prose)
    return ([0, int(m.group(1))] if m else None), rest


def read_declarations(rfc, encodings):
    """The table of 7.4 as rows (type, form, enc, param), param "zero", "any", "range" or "table". A form named
    without an encoding ("or form 1") stands for every encoding of that form that 7.3 defines."""
    table = rows(rfc.section("7.4"), "Type     Declarations", r"^\s{5}([a-z]+)\s{2,}(.+?)\s*$")
    by_type = {}
    for typ, text in table:
        found = []
        for alt in text.split("; or "):
            if alt.startswith("as a real"):
                found += [(typ, f, e, p) for _t, f, e, p in by_type.get("real", [])]
                continue
            m = re.match(r"^form (\d+)(?:, encoding (\d+(?:, \d+)*(?: or \d+)?))?(.*)$", alt)
            if m is None:
                rfc.problems.append(f"7.4: {typ}: {alt!r} not read")
                continue
            form = int(m.group(1))
            if m.group(2):
                encs = [int(e) for e in re.findall(r"\d+", m.group(2))]
            else:
                encs = [e["enc"] for e in encodings if e["form"] == form]
            tail = m.group(3)
            if re.search(r"\bdivisor 0\b", tail):
                param = "zero"
            elif re.search(r"\bwith \d+ to \d+ bits\b", tail):
                param = "range"
            elif "whose param is the number of a table" in tail:
                param = "table"
            else:
                param = "any"
            found += [(typ, form, e, param) for e in encs]
        by_type[typ] = found
    rfc.says("7.4", "The type decides which declarations a client accepts for the name:")
    return [r for typ in by_type for r in by_type[typ]]


def read_classdef(rfc):
    sec = rfc.section("7.2")
    i = next(k for k, ln in enumerate(sec) if ln.strip().startswith("kind ") and "varint" in ln)
    text = " ".join(sec[i].split()[2:]) + " " + sec[i + 1].strip()
    kinds = [(int(v), n.strip()) for v, n in re.findall(r"(\d+) ([a-z ]+?)(?:,|$)", text)]
    # the "flags" row and the lines under it that each give one more bit ("bit 1: ... (Section 8.2)")
    f = next(k for k, ln in enumerate(sec) if ln.strip().startswith("flags ") and "bit" in ln)
    flag_lines = [sec[f].split(None, 2)[2]]
    for ln in sec[f + 1 :]:
        if not ln.strip().startswith("bit "):
            break
        flag_lines.append(ln.strip())
    flags = [
        (int(b), m)
        for ln in flag_lines
        for b, m in re.findall(r"^bit (\d+): (.+?)(?: \(Section [\d.]+\))?;?$", ln.strip())
    ]
    return kinds, flags


def read_gamedata(rfc):
    table = rows(rfc.section("9.3"), "Kind  Write call", r"^\s+(\d)\s{3}(.+?)\s{2,}(.+?)\s*$")
    return [(int(k), call, value) for k, call, value in table]


def section16(rfc):
    return "\n".join(rfc.section("16"))


def read_registry_lists(rfc):
    s = rfc.prose("16")
    versions = [
        int(v) for v in re.findall(r"\d+", rfc.find("16", r"Protocol versions: ([\d, ]+?), this document").group(1))
    ]
    flags_text = rfc.find("16", r"Field flags: (bit \d+, \w+(?:; bit \d+, \w+)*)\.").group(1)
    flags = [(int(b), n) for b, n in re.findall(r"bit (\d+), (\w+)", flags_text)]
    buttons_text = rfc.find("16", r'Bits of "buttons": (.*?)\. The other bits').group(1)
    buttons = [(int(b), n.strip()) for b, n in re.findall(r"bit (\d+), ([^;]+)", buttons_text)]
    classes = [(n, int(k)) for n, k in re.findall(r'"(kp\.\w+)" \(kind (\d+)\)', s)]
    tables_text = rfc.find("16", r"Table names, each with the range .*? it stands for: (.*?)\. Field names").group(1)
    tables = re.findall(r'"(kp\.\w+)"', tables_text)
    movement = re.findall(r'"(kp\.\w+)"', rfc.find("16", r"Movement names: (.*?), the player movement").group(1))
    rfc.says("16", "Class kinds: 1 to 5, as Section 7.2 lists them.")
    words_at = rfc.section("16")
    start = next(i for i, ln in enumerate(words_at) if ln.strip() == "Stuffed-text words:")
    words = []
    for name, text in definitions(words_at[start + 1 :]).items():
        m = re.match(r'^"' + re.escape(name) + r'",? and (.+?)\.(?: |$)', text)
        if m is None:
            rfc.problems.append(f"16: stuffed-text word {name}: what it takes is not read")
        words.append({"name": name, "takes": m.group(1) if m else None})
    return versions, flags, buttons, classes, tables, movement, words


def field_items(text):
    """(name, is_flags, parenthesis) of each name of one type line of 16; "stats.0 to stats.31" expanded."""
    text = " ".join(text.split())
    flags_text = ""
    m = re.search(r",? ?(?:and )?the sets? of flags (.*)$", text)
    if m:
        text, flags_text = text[: m.start()], m.group(1)
    out = []
    for part, is_flags in ((text, False), (flags_text, True)):
        # split at commas outside parentheses
        for item in re.findall(r"[^,(]+(?:\([^)]*\))?", part):
            item = item.strip()
            if not item:
                continue
            nm = re.match(r"^(\S+)(?: \((.*)\))?$", item)
            span = re.match(r"^(\w+)\.(\d+) to \1\.(\d+)$", item)
            if span:
                out += [
                    (f"{span.group(1)}.{k}", is_flags, None) for k in range(int(span.group(2)), int(span.group(3)) + 1)
                ]
            elif nm:
                out.append((nm.group(1), is_flags, nm.group(2)))
    return out


def read_fields(rfc):
    s = section16(rfc)
    out = []
    for kind, head, every in FIELD_HEADS:
        if every is not None:
            rfc.says("16", every)
        at = s.index(head)
        list_start = s.index("\n\n", at) + 2
        block = s[list_start : s.index("\n\n", list_start)]
        for m in re.finditer(
            rf"^\s+({'|'.join(FIELD_TYPES)}):\s+(.*?)(?=^\s+(?:{'|'.join(FIELD_TYPES)}):|\Z)", block, re.M | re.S
        ):
            for name, is_flags, paren in field_items(m.group(2)):
                table = re.fullmatch(r'"(kp\.\w+)"', paren or "")
                default = re.search(r"\bdefault (\d+)\b", paren or "")
                rng = number(r"^(\d+) to (\d+)(?:;|$)", paren or "")
                out.append(
                    {
                        "kind": kind,
                        "class": None,
                        "name": name,
                        "type": m.group(1),
                        "flags": is_flags,
                        "table": table.group(1) if table else None,
                        "default": {"num": int(default.group(1)), "den": 1} if default else None,
                        "min": rng[0] if rng else None,
                        "max": rng[1] if rng else None,
                    }
                )
    return out


def read_orders(rfc):
    s = section16(rfc)
    block = s[s.index("Recommended field order") : s.index("The order for the sound")]
    out = {}
    for cls in ORDER_CLASSES:
        m = re.search(re.escape(cls) + r":\s+(.+?)(?=\n\s+kp\.\w+:|\Z)", block, re.S)
        text = " ".join(m.group(1).split())
        same = re.fullmatch(r"as (kp\.\w+)", text)
        if same:
            out[cls] = list(out[same.group(1)])
            continue
        rest = text.endswith(", and then the remaining fields in any order")
        if rest:
            text = text[: -len(", and then the remaining fields in any order")]
        out[cls] = [n.strip() for n in text.split(",")] + (["*"] if rest else [])
    return out


# ---------------------------------------------------------------------------------------------------------------
# Comparison


def compare(path, from_text, from_file, out, keys=None):
    """Append a line to out for each difference between what the text gives and what the file holds."""
    if keys is not None:
        from_file = [{k: r.get(k) for k in keys} for r in from_file]
        from_text = [{k: r.get(k) for k in keys} for r in from_text]
    if len(from_text) != len(from_file):
        out.append(f"{path}: the text has {len(from_text)} rows, the file {len(from_file)}")
    for i, (t, f) in enumerate(zip(from_text, from_file, strict=False)):
        if t != f:
            out.append(f"{path}[{i}]: text {t!r}, file {f!r}")


def check_values(rfc, d, out):
    close = read_value_table(rfc, "5.6", "Reason  Meaning", r"^\s{8}(\d+)\s{4}(.+)$")
    compare(
        "close_reasons",
        [{"value": v, "name": None, "meaning": t} for v, t in close],
        d["close_reasons"],
        out,
        ("value", "name", "meaning"),
    )
    forms = read_value_table(rfc, "7.3", "Form  Value on the wire", r"^\s{7}(\d)\s{3}(.+)$")
    compare("forms", [{"value": v, "meaning": t} for v, t in forms], d["forms"], out, ("value", "meaning"))
    demo = read_value_table(rfc, "13", "Kind  Body", r"^\s{7}(\d)\s{3}(.+)$")
    compare("demo_kinds", [{"value": v, "meaning": t} for v, t in demo], d["demo_kinds"], out, ("value", "meaning"))
    gd = [{"value": v, "write_call": c, "meaning": t} for v, c, t in read_gamedata(rfc)]
    compare("gamedata_items", gd, d["gamedata_items"], out, ("value", "write_call", "meaning"))
    kinds, flags = read_classdef(rfc)
    compare("class_kinds", [{"value": v, "name": n} for v, n in kinds], d["class_kinds"], out, ("value", "name"))
    versions, reg_flags, buttons, classes, tables, movement, words = read_registry_lists(rfc)
    flag_rows = [{"value": v, "meaning": m, "name": dict(reg_flags).get(v)} for v, m in flags]
    compare("field_flags", flag_rows, d["field_flags"], out, ("value", "name", "meaning"))
    if versions != d["protocol_versions"]:
        out.append(f"protocol_versions: text {versions}, file {d['protocol_versions']}")
    compare("buttons", [{"value": v, "name": n} for v, n in buttons], d["buttons"], out, ("value", "name"))
    n = d["names"]
    compare("names.classes", [{"name": c, "kind": k} for c, k in classes], n["classes"], out, ("name", "kind"))
    if tables != n["tables"]:
        out.append(f"names.tables: text {tables}, file {n['tables']}")
    if movement != [m["name"] for m in n["movement"]]:
        out.append(f"names.movement: text {movement}, file {[m['name'] for m in n['movement']]}")
    compare("names.stuffed_words", words, n["stuffed_words"], out, ("name", "takes"))


def check(rfc, d):
    out = []
    compare(
        "messages",
        read_messages(rfc),
        d["messages"],
        out,
        ("type", "name", "from", "in", "body", "section", "level_prefixed"),
    )
    reserved = read_reserved_types(rfc)
    if reserved != {k: d["reserved_message_types"][k] for k in ("from", "to", "lowest_bit")}:
        out.append(f"reserved_message_types: text {reserved}, file {d['reserved_message_types']}")
    param_keys = (
        "id",
        "name",
        "from",
        "value",
        "unit",
        "default",
        "min",
        "max",
        "read_floor",
        "max_bytes",
        "repeatable",
        "param_from",
    )
    compare("hello_params", read_params(rfc), d["hello_params"], out, param_keys)
    retired, reserved_ids, early = read_param_rules(rfc)
    if retired != d["retired_params"]:
        out.append(f"retired_params: text {retired}, file {d['retired_params']}")
    if reserved_ids != {k: d["reserved_params"][k] for k in ("multiplier", "offset")}:
        out.append(f"reserved_params: text {reserved_ids}, file {d['reserved_params']}")
    if early != {k: d["pre_hello"][k] for k in ("mtu", "stream_offset", "message_body", "rate")}:
        out.append(f"pre_hello: text {early}, file {d['pre_hello']}")
    encodings = read_encodings(rfc)
    compare("encodings", encodings, d["encodings"], out, ("form", "enc", "meaning", "param", "param_min", "param_max"))
    decls = [{"type": t, "form": f, "enc": e, "param": p} for t, f, e, p in read_declarations(rfc, encodings)]
    compare("type_declarations", decls, d["type_declarations"], out, ("type", "form", "enc", "param"))
    check_values(rfc, d, out)
    fields = read_fields(rfc)
    if len(fields) != 110:
        out.append(f"names.fields: the text has {len(fields)} field names, not 110")
    compare(
        "names.fields",
        fields,
        d["names"]["fields"],
        out,
        ("kind", "class", "name", "type", "flags", "table", "default", "min", "max"),
    )
    for cls, order in read_orders(rfc).items():
        if order != d["recommended_order"].get(cls):
            out.append(f"recommended_order.{cls}: text {order}, file {d['recommended_order'].get(cls)}")
    if sorted(d["recommended_order"]) != sorted(ORDER_CLASSES):
        out.append(f"recommended_order: the file has orders for {sorted(d['recommended_order'])}")
    return out + rfc.problems


BOUND_CASES = (
    # (definition text, expected min, expected max): one case for each form param_bounds reads.
    ("From 576 to 1392.", 576, 1392),
    ("From 4096, so that a HELLO always fits, to 4294967295.", 4096, 4294967295),
    ("At least 4096.", 4096, None),
    ("From either side, each version is from 1 to 999, as the grammar of Section 4.1 gives it;", 1, 999),
    ("A receiver reads a value below 2500 as 2500.  At most 4294967295.", None, 4294967295),
    ("A short name of the sending program.", None, None),
)


LENGTH_CASES = (
    ("0 to 4294967295", "", [0, 4294967295], ""),
    (
        "",
        "A greatest length above 4294967295, in a field of form 2 and encoding 0 or 1, is a protocol error",
        [0, 4294967295],
        "",
    ),
    ("", "no such sentence", None, ""),
)


def self_test():
    """The forms of a parameter's bounds, each read from a sample text; returns the failures."""
    out = []
    for cell, prose, want, rest in LENGTH_CASES:
        got = length_range(cell, prose)
        if got != (want, rest):
            out.append(f"length_range({cell!r}, {prose!r}): {got}; expected {(want, rest)}")
    for text, lo, hi in BOUND_CASES:
        got = param_bounds(text)
        if (got["min"], got["max"]) != (lo, hi):
            out.append(f"param_bounds({text!r}): min {got['min']}, max {got['max']}; expected {lo}, {hi}")
    return out


def main(argv):
    if len(argv) == 2 and argv[1] == "--self-test":
        out = self_test()
        for line in out:
            print(line)
        print(f"registry_rfc --self-test: {len(BOUND_CASES) + len(LENGTH_CASES)} cases, {len(out)} failure(s)")
        return 1 if out else 0
    if len(argv) != 3:
        print(__doc__)
        return 2
    rfc = Text(argv[1])
    with open(argv[2], encoding="utf-8") as f:
        d = json.load(f)
    out = check(rfc, d)
    for line in out:
        print(line)
    print(f"registry_rfc: {len(out)} difference(s); fields read from the text: {len(read_fields(rfc))}")
    return 1 if out else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
