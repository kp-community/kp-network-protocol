# SPDX-License-Identifier: GPL-2.0-or-later
"""Write the registry's C tables from the tables file.

    python tools/gen_registry.py [--tables FILE] [--types FILE] [--out FILE]

Reads tests/data/rfc-tables.json (the tables of KP-RFC 0003 as data) and writes src/base/kpnp_registry_tables.h,
the read-only arrays that src/base/kpnp_registry.c includes and reads. The output is committed, so building the
library never needs Python; the test py.registry_generated runs this script into a temporary folder and fails when
its output differs from the committed file.

Numbers that include/kpnp/types.h already names are written as that name, not as a second copy of the number (the
ranges of the HELLO parameters, the close reasons, the class kinds): the generator reads the constant from types.h
(--types) and stops when the tables file gives another value, or a close reason types.h does not name. It also
stops when a number of a space whose numbers below KPNP_CORE_SPACE belong to the specification (4.7, 16) is not
below it, and when a row names something the C side has no name for.

Standard library only. The exit status is 0 when the file was written, 1 when the tables file is not as expected.
"""

import argparse
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TABLES = os.path.join("tests", "data", "rfc-tables.json")
TYPES = os.path.join("include", "kpnp", "types.h")
OUT = os.path.join("src", "base", "kpnp_registry_tables.h")

FROM = {
    "none": "KPNP_FROM_NONE",
    "client": "KPNP_FROM_CLIENT",
    "server": "KPNP_FROM_SERVER",
    "either": "KPNP_FROM_EITHER",
}
PLACES = {"D": "KPNP_PLACE_D", "S0": "KPNP_PLACE_S0", "S1": "KPNP_PLACE_S1"}
PVALUE = {"varint": "KPNP_PV_VARINT", "varints": "KPNP_PV_VARINTS", "text": "KPNP_PV_TEXT", "ext": "KPNP_PV_EXT"}
EPARAM = {
    "divisor": "KPNP_EP_DIVISOR",
    "bits": "KPNP_EP_BITS",
    "table": "KPNP_EP_TABLE",
    "zero": "KPNP_EP_ZERO",
    "length": "KPNP_EP_LENGTH",
}
FTYPE = {
    "integer": "KPNP_FT_INTEGER",
    "real": "KPNP_FT_REAL",
    "angle": "KPNP_FT_ANGLE",
    "index": "KPNP_FT_INDEX",
    "entity": "KPNP_FT_ENTITY",
    "bytes": "KPNP_FT_BYTES",
}
# the class kinds by the name 7.2 gives them
KIND = {
    "entity": "KPNP_KIND_ENTITY",
    "player": "KPNP_KIND_PLAYER",
    "event": "KPNP_KIND_EVENT",
    "input": "KPNP_KIND_INPUT",
    "client event": "KPNP_KIND_CLIENT_EVENT",
}
# the body kinds of 6.2, by the word of 6.5's Body column
BODY = {
    "fixed": "KPNP_BODY_FIXED",
    "counted": "KPNP_BODY_COUNTED",
    "rest": "KPNP_BODY_REST",
    "params": "KPNP_BODY_PARAMS",
    "run": "KPNP_BODY_RUN",
    "none": "KPNP_BODY_NONE",
}
# what each stuffed-text word takes, by the words of its entry in 16
TAKES = {
    "any number of further words, each a sound name": "KPNP_TAKES_SOUND_NAMES",
    "a text": "KPNP_TAKES_TEXT",
    "any further words, which the client ignores": "KPNP_TAKES_IGNORED",
}
INT32_MIN, INT32_MAX = -(1 << 31), (1 << 31) - 1
DECL = {"zero": "DECL_ZERO", "any": "DECL_ANY", "range": "DECL_RANGE", "table": "DECL_TABLE"}

# (parameter, member of its row, constant of types.h): numbers that types.h names, the ranges of 4.5 among them.
# The default "rate" and the pre-HELLO pace are both 25000, the pace a side assumes until it has the peer's.
# "max_entities" to "max_manifest" are 1 to KPNP_CLIENT_LIMIT_MAX, but for "max_parts".
CLIENT_LIMITS = ("max_entities", "max_classes", "max_table_bytes", "max_table_entries", "max_tables", "max_manifest")
PARAM_CONSTANTS = (
    ("mtu", "min", "KPNP_MTU_MIN"),
    ("mtu", "max", "KPNP_MTU_MAX"),
    ("window", "min", "KPNP_WINDOW_MIN"),
    ("max_message", "min", "KPNP_MAX_MESSAGE_MIN"),
    ("rate", "default", "KPNP_PRE_HELLO_RATE"),
    ("snap_usec", "max", "KPNP_SNAP_USEC_MAX"),
    ("software", "max_bytes", "KPNP_SOFTWARE_MAX"),
    ("history", "min", "KPNP_HISTORY_MIN"),
    ("history", "max", "KPNP_HISTORY_MAX"),
    ("max_parts", "max", "KPNP_MAX_PARTS_MAX"),
    ("ack_delay", "max", "KPNP_ACK_DELAY_PARAM_MAX"),
    *((name, "max", "KPNP_CLIENT_LIMIT_MAX") for name in CLIENT_LIMITS),
)
# 4.5: the pre-HELLO limits are the smallest "mtu" and "window" a peer can declare, and "max_message" is at least
# the longest HELLO body "so that a HELLO always fits"
SAME_CONSTANTS = (
    ("KPNP_PRE_HELLO_MTU", "KPNP_MTU_MIN"),
    ("KPNP_PRE_HELLO_STREAM_OFFSET", "KPNP_WINDOW_MIN"),
    ("KPNP_HELLO_BODY_MAX", "KPNP_MAX_MESSAGE_MIN"),
)
# the close reasons of types.h are KPNP_CLOSE_<word>; these KPNP_CLOSE_ names are not reasons
CLOSE_NOT_REASONS = ("KPNP_CLOSE_TEXT_MAX",)
PRE_HELLO_CONSTANTS = (
    ("mtu", "KPNP_PRE_HELLO_MTU"),
    ("stream_offset", "KPNP_PRE_HELLO_STREAM_OFFSET"),
    ("rate", "KPNP_PRE_HELLO_RATE"),
)
# the value spaces: (key of the tables file, kpnp_reg_space, array name, whether the specification owns only the
# numbers below KPNP_CORE_SPACE in it: 4.7 for close reasons and demo record kinds, 16 for GAMEDATA item kinds)
SPACES = (
    ("close_reasons", "KPNP_SPACE_CLOSE", "close_reasons", True),
    ("demo_kinds", "KPNP_SPACE_DEMO_KIND", "demo_kinds", True),
    ("gamedata_items", "KPNP_SPACE_GAMEDATA_ITEM", "gamedata_items", True),
    ("class_kinds", "KPNP_SPACE_CLASS_KIND", "class_kinds", False),
    ("field_flags", "KPNP_SPACE_FIELD_FLAG", "field_flags", False),
    ("buttons", "KPNP_SPACE_BUTTON_BIT", "button_bits", False),
    ("protocol_versions", "KPNP_SPACE_PROTO_VERSION", "proto_versions", False),
    ("forms", "KPNP_SPACE_FORM", "forms", False),
)
ANY_ORDER = "*"


class TablesError(Exception):
    pass


def constants_of(types_path):
    """{name: value} of the "#define KPNP_X 123u" lines of types.h, and of the members of its enums written
    "KPNP_X = 123"."""
    with open(types_path, encoding="utf-8") as f:
        text = f.read()
    out = {m.group(1): int(m.group(2)) for m in re.finditer(r"^#define (KPNP_\w+) (\d+)u\b", text, re.M)}
    out.update({m.group(1): int(m.group(2)) for m in re.finditer(r"^\s+(KPNP_\w+) = (\d+),?\s", text, re.M)})
    return out


def close_names(t, consts):
    """{reason: KPNP_CLOSE_ name}; stops unless types.h names each reason of 5.6 once and no other."""
    named = {v: k for k, v in consts.items() if k.startswith("KPNP_CLOSE_") and k not in CLOSE_NOT_REASONS}
    given = {r["value"] for r in t["close_reasons"]}
    if len(named) != len([k for k in consts if k.startswith("KPNP_CLOSE_") and k not in CLOSE_NOT_REASONS]):
        raise TablesError("types.h gives two close reasons the same number")
    if set(named) != given:
        raise TablesError(f"close reasons: the tables give {sorted(given)}, types.h {sorted(named)}")
    return named


def kind_value(name, consts):
    """The number types.h gives a KPNP_KIND_ name."""
    if name not in consts:
        raise TablesError(f"types.h gives no {name}")
    return consts[name]


def lookup(table, key, what):
    if key not in table:
        raise TablesError(f"{what}: {key!r} has no C name")
    return table[key]


def c_str(s):
    if s is None:
        return "NULL"
    if any(ord(ch) < 0x20 or ord(ch) > 0x7E for ch in s):
        raise TablesError(f"text {s!r} is not printable ASCII")
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def c_uint(n):
    if not isinstance(n, int) or isinstance(n, bool) or n < 0 or n >= 1 << 64:
        raise TablesError(f"{n!r} is not a 64-bit unsigned number")
    return f"{n}u" if n <= 0xFFFFFFFF else f"UINT64_C({n})"


def c_bool(b):
    return "true" if b else "false"


def row(members):
    """One initialiser of a row, a member a line."""
    inner = "".join(f"\t\t.{name} = {value},\n" for name, value in members)
    return "\t{\n" + inner + "\t},\n"


def array(ctype, name, rows):
    return f"static const {ctype} {name}[] = {{\n" + "".join(rows) + "};\n"


def check_core(number, what, core):
    if number >= core:
        raise TablesError(f"{what} {number}: not below KPNP_CORE_SPACE ({core})")


def gen_messages(t, core):
    rows = []
    for m in t["messages"]:
        check_core(m["type"], "message type", core)
        places = " | ".join(lookup(PLACES, p, f"message {m['name']}") for p in m["in"])
        rows.append(
            row(
                (
                    ("size", "(uint32_t)sizeof(kpnp_reg_msg)"),
                    ("from", lookup(FROM, m["from"], f"message {m['name']}")),
                    ("type", f"{{ .v = {c_uint(m['type'])} }}"),
                    ("name", c_str(m["name"])),
                    ("section", c_str(m["section"])),
                    ("places", places),
                    ("body", lookup(BODY, m["body"], f"message {m['name']}")),
                    ("level_prefixed", c_bool(m["level_prefixed"])),
                )
            )
        )
    return array("kpnp_reg_msg", "messages", rows)


def param_value(p, key, consts):
    """The C text of one number of a parameter: the types.h constant when the parameter's number is one."""
    for name, member, const in PARAM_CONSTANTS:
        if p["name"] == name and key == member:
            if consts.get(const) != p[key]:
                raise TablesError(f"{name}.{key} is {p[key]}, but types.h gives {const} as {consts.get(const)}")
            return const
    return c_uint(p[key])


def optional(p, key, consts):
    """(has, value) of a number that may be absent (null)."""
    if p[key] is None:
        return c_bool(False), "0u"
    return c_bool(True), param_value(p, key, consts)


def gen_params(t, consts):
    rows = []
    for p in t["hello_params"]:
        what = f"parameter {p['name']}"
        has_def, d = optional(p, "default", consts)
        has_min, mn = optional(p, "min", consts)
        has_max, mx = optional(p, "max", consts)
        has_floor, fl = optional(p, "read_floor", consts)
        has_mb, mb = optional(p, "max_bytes", consts)
        rows.append(
            row(
                (
                    ("size", "(uint32_t)sizeof(kpnp_reg_param)"),
                    ("from", lookup(FROM, p["from"], what)),
                    ("id", f"{{ .v = {c_uint(p['id'])} }}"),
                    ("def", d),
                    ("min", mn),
                    ("max", mx),
                    ("read_floor", fl),
                    ("name", c_str(p["name"])),
                    ("value_kind", lookup(PVALUE, p["value"], what)),
                    ("param_from", lookup(FROM, p["param_from"], what)),
                    ("max_bytes", mb),
                    ("has_def", has_def),
                    ("has_min", has_min),
                    ("has_max", has_max),
                    ("has_read_floor", has_floor),
                    ("has_max_bytes", has_mb),
                    ("repeatable", c_bool(p["repeatable"])),
                )
            )
        )
    return array("kpnp_reg_param", "params", rows)


def gen_rules(t):
    r = t["reserved_message_types"]
    p = t["reserved_params"]
    retired = ", ".join(c_uint(n) for n in t["retired_params"])
    return (
        "static const reg_rules rules = {\n"
        f"\t.msg_reserved_from = {c_uint(r['from'])},\n"
        f"\t.msg_reserved_to = {c_uint(r['to'])},\n"
        f"\t.msg_reserved_low_bit = {c_uint(r['lowest_bit'])},\n"
        f"\t.param_reserved_multiplier = {c_uint(p['multiplier'])},\n"
        f"\t.param_reserved_offset = {c_uint(p['offset'])},\n"
        "};\n\n"
        f"static const uint64_t retired_params[] = {{ {retired} }};\n"
    )


def check_pre_hello(t, consts):
    for a, b in SAME_CONSTANTS:
        if consts.get(a) is None or consts.get(a) != consts.get(b):
            raise TablesError(f"types.h gives {a} as {consts.get(a)} and {b} as {consts.get(b)}")
    for key, const in PRE_HELLO_CONSTANTS:
        given = t["pre_hello"][key]
        if consts.get(const) != given:
            raise TablesError(f"pre_hello.{key} is {given}, but types.h gives {const} as {consts.get(const)}")


def value_rows(t, key):
    """The rows of a value space as (value, name); the protocol versions are a list of numbers."""
    if key == "protocol_versions":
        return [(v, None) for v in t[key]]
    return [(v["value"], v["name"]) for v in t[key]]


def value_text(key, value, vname, t, consts):
    """The C text of one value of a space: the name types.h gives it, for a close reason and a class kind."""
    if key == "close_reasons":
        return close_names(t, consts)[value]
    if key == "class_kinds":
        const = lookup(KIND, vname, "class kind")
        if kind_value(const, consts) != value:
            raise TablesError(f"class kind {vname} is {value}, but types.h gives {const} as {consts[const]}")
        return const
    return c_uint(value)


def gen_spaces(t, core, consts):
    out, index = [], []
    for key, space, name, core_owned in SPACES:
        rows = []
        for value, vname in value_rows(t, key):
            if core_owned:
                check_core(value, key, core)
            rows.append(
                row(
                    (
                        ("size", "(uint32_t)sizeof(kpnp_reg_value)"),
                        ("value", value_text(key, value, vname, t, consts)),
                        ("name", c_str(vname)),
                    )
                )
            )
        out.append(array("kpnp_reg_value", name, rows))
        index.append(row((("space", space), ("rows", name), ("count", f"sizeof({name}) / sizeof({name}[0])"))))
    return "\n".join(out) + "\n" + "static const value_space spaces[] = {\n" + "".join(index) + "};\n"


def gen_encodings(t, core):
    rows = []
    for e in t["encodings"]:
        check_core(e["enc"], "encoding", core)
        ranged = e["param_min"] is not None
        rows.append(
            row(
                (
                    ("size", "(uint32_t)sizeof(kpnp_reg_encoding)"),
                    ("form", c_uint(e["form"])),
                    ("enc", c_uint(e["enc"])),
                    ("param_kind", lookup(EPARAM, e["param"], f"encoding {e['form']}/{e['enc']}")),
                    ("param_min", c_uint(e["param_min"]) if ranged else "0u"),
                    ("param_max", c_uint(e["param_max"]) if ranged else "0u"),
                    ("has_param_range", c_bool(ranged)),
                )
            )
        )
    return array("kpnp_reg_encoding", "encodings", rows)


def gen_declarations(t):
    rows = []
    for d in t["type_declarations"]:
        what = f"declaration of {d['type']}"
        rows.append(
            row(
                (
                    ("type", lookup(FTYPE, d["type"], what)),
                    ("form", c_uint(d["form"])),
                    ("enc", c_uint(d["enc"])),
                    ("param", lookup(DECL, d["param"], what)),
                )
            )
        )
    return array("type_decl", "type_decls", rows)


def c_int32(n, what):
    if not isinstance(n, int) or isinstance(n, bool) or not INT32_MIN <= n <= INT32_MAX:
        raise TablesError(f"{what}: {n!r} is not a 32-bit signed number")
    return "INT32_MIN" if n == INT32_MIN else str(n)


def name_row(what, name, **opt):
    """One kpnp_reg_name; opt: kind, ftype, takes, of_class, table, flags, default, min, max."""
    default, lo, hi = opt.get("default"), opt.get("min"), opt.get("max")
    return row(
        (
            ("size", "(uint32_t)sizeof(kpnp_reg_name)"),
            ("what", what),
            ("kind", opt.get("kind", "KPNP_KIND_NONE")),
            ("type", opt.get("ftype", "0u")),
            ("takes", opt.get("takes", "KPNP_TAKES_NONE")),
            ("default_num", c_int32(default["num"], f"{name} default") if default else "0"),
            ("default_den", c_uint(default["den"]) if default else "0u"),
            ("min", c_int32(lo, f"{name} min") if lo is not None else "0"),
            ("max", c_int32(hi, f"{name} max") if hi is not None else "0"),
            ("is_flags", c_bool(opt.get("flags", False))),
            ("has_default", c_bool(default is not None)),
            ("has_min", c_bool(lo is not None)),
            ("has_max", c_bool(hi is not None)),
            ("name", c_str(name)),
            ("of_class", c_str(opt.get("of_class"))),
            ("table", c_str(opt.get("table"))),
        )
    )


def gen_names(t, consts):
    kinds = {}
    for k in t["class_kinds"]:
        const = lookup(KIND, k["name"], "class kind")
        if kind_value(const, consts) != k["value"]:
            raise TablesError(f"class kind {k['name']} is {k['value']}, but types.h gives {const} as {consts[const]}")
        kinds[k["value"]] = const
    n = t["names"]
    rows = [name_row("KPNP_NAME_CLASS", c["name"], kind=lookup(kinds, c["kind"], "class")) for c in n["classes"]]
    rows += [name_row("KPNP_NAME_TABLE", name) for name in n["tables"]]
    for f in n["fields"]:
        what = f"field {f['name']}"
        rows.append(
            name_row(
                "KPNP_NAME_FIELD",
                f["name"],
                kind=lookup(kinds, f["kind"], what),
                ftype=lookup(FTYPE, f["type"], what),
                of_class=f["class"],
                table=f["table"],
                flags=f["flags"],
                default=f["default"],
                min=f["min"],
                max=f["max"],
            )
        )
    rows += [name_row("KPNP_NAME_MOVEMENT", m["name"]) for m in n["movement"]]
    rows += [
        name_row("KPNP_NAME_STUFF_WORD", w["name"], takes=lookup(TAKES, w["takes"], f"stuffed word {w['name']}"))
        for w in n["stuffed_words"]
    ]
    return array("kpnp_reg_name", "names", rows)


def gen_orders(t):
    out, index = [], []
    for cls, order in t["recommended_order"].items():
        rest = bool(order) and order[-1] == ANY_ORDER
        listed = order[:-1] if rest else order
        if ANY_ORDER in listed:
            raise TablesError(f"recommended_order {cls}: {ANY_ORDER!r} before the end")
        name = "order_" + re.sub(r"\W", "_", cls)
        body = "".join(f"\t{c_str(f)},\n" for f in listed)
        out.append(f"static const char *const {name}[] = {{\n{body}}};\n")
        index.append(
            row(
                (
                    ("class_name", c_str(cls)),
                    ("names", name),
                    ("count", f"sizeof({name}) / sizeof({name}[0])"),
                    ("rest_any_order", c_bool(rest)),
                )
            )
        )
    return "\n".join(out) + "\nstatic const order_entry orders[] = {\n" + "".join(index) + "};\n"


def generate(tables, consts):
    """The text of kpnp_registry_tables.h."""
    if "KPNP_CORE_SPACE" not in consts:
        raise TablesError("types.h gives no KPNP_CORE_SPACE")
    core = consts["KPNP_CORE_SPACE"]
    check_pre_hello(tables, consts)
    head = (
        "/* SPDX-License-Identifier: GPL-2.0-or-later */\n"
        "/* Generated by tools/gen_registry.py from tests/data/rfc-tables.json, the tables of "
        f"{tables['rfc']} draft {tables['draft']}\n"
        f"   (SHA-256 of the text {tables['source_sha256']}).\n"
        "   Do not edit: change the tables file and run the generator. Included by kpnp_registry.c only, which\n"
        "   declares the private row types used here. */\n\n"
        "#ifndef KPNP_REGISTRY_TABLES_H\n"
        "#define KPNP_REGISTRY_TABLES_H\n"
    )
    parts = (
        "/* ---- 6.5: core message types ---- */\n\n" + gen_messages(tables, core),
        "/* ---- 4.5, 4.6: HELLO parameters ---- */\n\n" + gen_params(tables, consts),
        "/* ---- 6.3, 4.5: reserved and retired numbers ---- */\n\n" + gen_rules(tables),
        "/* ---- 5.6, 7.2, 7.3, 9.3, 13, 16: value spaces ---- */\n\n" + gen_spaces(tables, core, consts),
        "/* ---- 7.3: encodings ---- */\n\n" + gen_encodings(tables, core),
        "/* ---- 7.4: the declarations each field type accepts ---- */\n\n" + gen_declarations(tables),
        "/* ---- 7.4, 16: names ---- */\n\n" + gen_names(tables, consts),
        "/* ---- 16: recommended field orders ---- */\n\n" + gen_orders(tables),
    )
    return head + "\n" + "\n".join(parts) + "\n#endif\n"


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--tables", default=os.path.join(ROOT, TABLES))
    ap.add_argument("--types", default=os.path.join(ROOT, TYPES))
    ap.add_argument("--out", default=os.path.join(ROOT, OUT))
    args = ap.parse_args(argv)
    with open(args.tables, encoding="utf-8") as f:
        tables = json.load(f)
    try:
        text = generate(tables, constants_of(args.types))
    except (TablesError, KeyError) as e:
        print(f"gen_registry: {e}", file=sys.stderr)
        return 1
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    with open(args.out, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    print("wrote", args.out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
