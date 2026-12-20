# SPDX-License-Identifier: GPL-2.0-or-later
"""Writes the layout proof of the public structs: tests/api/layout_asserts.h.

    python tools/gen_layout_asserts.py [ROOT]            write the file
    python tools/gen_layout_asserts.py --check [ROOT]    exit 1 when the committed file is not what this writes

Every struct with a body under ROOT/include/kpnp (nested structs of unions too) gets a _Static_assert for each
member after its first: the member starts where the one before it ends, on whatever target compiles the file; and
one that the struct ends where its last member ends (KPNP_LAYOUT_ENDS_AT for a struct of its own, the same sum taken
from the nested struct's offset for one inside another), so that no struct has padding the caller cannot see. A
union inside a struct gets one that its size is the size of one of its members. A struct that is not a value type
of tools/model.json also gets one that its first member is a 32-bit size at offset zero. A pad has one of two names
(kpnp/kpnp.h, Layout): pad for the first pad of a struct body and pad_end for a second; any other member whose name
holds "pad" is refused, as is a pad_end without a pad before it or a third pad. The file also lists the
server and client event kinds (KPNP_SEV_*, KPNP_CEV_*), so that a test of the kinds cannot miss one. The headers
are read with the scanner of tools/check_model.py.

Exit status: 0 written (or current), 1 stale or a struct the rules refuse, 2 when the inputs cannot be read.
"""

import argparse
import itertools
import os
import re
import sys
from collections import namedtuple

from check_model import load_model, read_text, skip_braces, split_views, tokenize

HERE = os.path.dirname(os.path.abspath(__file__))
OUTPUT = os.path.join("tests", "api", "layout_asserts.h")
KIND_RE = re.compile(r"\b(KPNP_(?:SEV|CEV)_[A-Z0-9_]+)\s*=")

Member = namedtuple("Member", "name nested")  # nested: (kind, [Member]) of an inline struct or union, else None
Record = namedtuple("Record", "type kind members header line")


class LayoutError(Exception):
    pass


def declarator_name(texts):
    """The name a member declaration declares: the word before an array bound, the name inside (*name) of a
    function pointer, or the last word."""
    if "(" in texts and texts[texts.index("(") + 1 : texts.index("(") + 2] == ["*"]:
        return texts[texts.index("(") + 2]
    if "[" in texts:
        return texts[texts.index("[") - 1]
    return texts[-1]


def members_of(toks):
    """The members of a struct or union body, in order."""
    out, cur, nested, i = [], [], None, 0
    while i < len(toks):
        text = toks[i].text
        if text == "{":
            end = skip_braces(toks, i)
            nested = ("union" if "union" in [t.text for t in cur] else "struct", members_of(toks[i + 1 : end - 1]))
            cur = []  # the member's name follows the closing brace
            i = end
            continue
        if text == ";":
            texts = [t.text for t in cur]
            if "," in texts and "(" not in texts:
                raise LayoutError(f"line {toks[i].line}: one member per declaration")
            out.append(Member(texts[-1] if nested else declarator_name(texts), nested))
            cur, nested = [], None
        else:
            cur.append(toks[i])
        i += 1
    return out


def records_of(text, header):
    """The structs with a body that one header defines (typedef struct x {...} x; or struct x {...};)."""
    toks = tokenize(split_views(text).parse)
    found, i = [], 0
    while i < len(toks):
        if toks[i].text == "struct" and i + 2 < len(toks) and toks[i + 2].text == "{":
            end = skip_braces(toks, i + 2)
            tag = toks[i + 1].text
            typedef = i > 0 and toks[i - 1].text == "typedef"
            name = toks[end].text if typedef and end < len(toks) else "struct " + tag
            found.append(Record(name, "struct", members_of(toks[i + 3 : end - 1]), header, toks[i].line))
            i = end
            continue
        i += 1
    return found


def end_assert(record, members, path):
    """The struct, or the nested struct at path ('u.level.'), ends where its last member ends."""
    t, last = record.type, path + members[-1].name
    if not path:
        return f"KPNP_LAYOUT_ENDS_AT({t}, {last});"
    whole = path[:-1]
    return (
        f"_Static_assert(KPNP_LAYOUT_SIZE({t}, {whole}) == offsetof({t}, {last}) + KPNP_LAYOUT_SIZE({t}, {last}) - "
        f'offsetof({t}, {whole}), "{t}: {whole} ends where {last} ends");'
    )


def union_assert(record, members, path):
    """The union at path ('u.') is as large as one of its members: nothing follows the largest."""
    t, whole = record.type, path[:-1]
    sizes = " || ".join(f"KPNP_LAYOUT_SIZE({t}, {whole}) == KPNP_LAYOUT_SIZE({t}, {path}{m.name})" for m in members)
    return f'_Static_assert({sizes}, "{t}: {whole} is as large as one of its members");'


def asserts_for(record, members, path, kind):
    """The asserts for one struct body (path: the designator of the body inside the record, '' at the top)."""
    lines = []
    if kind == "union" and members:
        lines.append(union_assert(record, members, path))
    if kind == "struct":
        for before, member in itertools.pairwise(members):
            a, b = path + before.name, path + member.name
            lines.append(
                f"_Static_assert(offsetof({record.type}, {b}) == offsetof({record.type}, {a}) + "
                f'KPNP_LAYOUT_SIZE({record.type}, {a}), "{record.type}: {b} follows {a}");'
            )
        if members:
            lines.append(end_assert(record, members, path))
    for member in members:
        if member.nested:
            nested_kind, nested = member.nested
            lines += asserts_for(record, nested, f"{path}{member.name}.", nested_kind)
    return lines


PAD_NAMES = ("pad", "pad_end")


def check_pads(record, members, path):
    """The pads of one struct body (path: its designator, '' at the top) are pad and then pad_end."""
    pads = [m.name for m in members if "pad" in m.name.lower()]
    where = f"{record.header}:{record.line}: {record.type} {path}".rstrip()
    for name in pads:
        if name not in PAD_NAMES:
            raise LayoutError(f"{where}: pad member {name!r}: a pad is named pad, or pad_end for a second")
    if pads not in ([], ["pad"], ["pad", "pad_end"]):
        raise LayoutError(f"{where}: pads {pads}: pad comes first, pad_end second, and there are at most two")
    for member in members:
        if member.nested:
            check_pads(record, member.nested[1], f"{path}{member.name}.")


def size_first(record):
    t = record.type
    return [
        f'_Static_assert(offsetof({t}, size) == 0u, "{t}: size is the first member");',
        f'_Static_assert(KPNP_LAYOUT_SIZE({t}, size) == 4u, "{t}: size is 32 bits");',
    ]


def headers(root):
    base = os.path.join(root, "include", "kpnp")
    out = []
    for folder, dirs, files in os.walk(base):
        dirs.sort()
        for name in sorted(files):
            if name.endswith(".h"):
                out.append(os.path.relpath(os.path.join(folder, name), os.path.join(root, "include")))
    return sorted(p.replace(os.sep, "/") for p in out)


def event_kinds(text, prefix):
    return [k for k in KIND_RE.findall(text) if k.startswith(prefix)]


def generate(root, value_types):
    includes, body, kinds_text = [], [], ""
    count = 0
    for rel in headers(root):
        text = read_text(os.path.join(root, "include", rel))
        includes.append(f'#include "{rel}"')
        kinds_text += "\n".join(split_views(text).parse) + "\n"
        for record in records_of(text, "include/" + rel):
            check_pads(record, record.members, "")
            lines = [] if record.type in value_types else size_first(record)
            lines += asserts_for(record, record.members, "", "struct")
            if lines:
                body.append(f"/* {record.type} ({record.header}) */")
                body += lines
                count += 1
    sev, cev = event_kinds(kinds_text, "KPNP_SEV_"), event_kinds(kinds_text, "KPNP_CEV_")
    head = [
        "/* SPDX-License-Identifier: GPL-2.0-or-later */",
        "/* Written by tools/gen_layout_asserts.py from the public headers; do not edit (a test fails when it is not",
        "   what the script writes). Each member of a public struct starts where the one before it ends, and each",
        "   struct ends where its last member ends. */",
        "",
        "#ifndef KPNP_TEST_LAYOUT_ASSERTS_H",
        "#define KPNP_TEST_LAYOUT_ASSERTS_H",
        "",
        *includes,
        "",
        "#define KPNP_LAYOUT_SIZE(T, m) sizeof(((T *)0)->m)",
        "/* T has no padding after its last member m; nocompile.tail_padding shows it fails on a struct that has. */",
        "#define KPNP_LAYOUT_ENDS_AT(T, m) \\",
        '\t_Static_assert(sizeof(T) == offsetof(T, m) + KPNP_LAYOUT_SIZE(T, m), #T ": ends where " #m " ends")',
        f"#define KPNP_LAYOUT_STRUCTS {count}u",
        "#define KPNP_LAYOUT_SEV_KINDS {" + ", ".join(sev) + "}",
        "#define KPNP_LAYOUT_CEV_KINDS {" + ", ".join(cev) + "}",
        "",
        "/* The size of a pointer member is what each assert measures. */",
        "/* NOLINTBEGIN(bugprone-sizeof-expression) */",
    ]
    tail = ["/* NOLINTEND(bugprone-sizeof-expression) */", "", "#endif /* KPNP_TEST_LAYOUT_ASSERTS_H */"]
    return "\n".join([*head, *body, *tail]) + "\n"


def main(argv=None):
    parser = argparse.ArgumentParser(description="write or check tests/api/layout_asserts.h")
    parser.add_argument("root", nargs="?", default=os.path.dirname(HERE), help="the repository root")
    parser.add_argument("--check", action="store_true", help="exit 1 when the committed file is stale")
    args = parser.parse_args(argv)
    root = os.path.abspath(args.root)
    out = os.path.join(root, OUTPUT)
    try:
        model = load_model(os.path.join(HERE, "model.json"))
        if not os.path.isdir(os.path.join(root, "include", "kpnp")):
            raise OSError(f"{root} has no include/kpnp folder")
        text = generate(root, set(model.data["value_types"]))
    except LayoutError as err:
        print(f"gen_layout_asserts: {err}")
        return 1
    except (OSError, ValueError) as err:
        print(f"gen_layout_asserts: {err}")
        return 2
    if args.check:
        try:
            current = read_text(out)
        except OSError as err:
            print(f"gen_layout_asserts: {err}")
            return 2
        if current.replace("\r\n", "\n") != text:
            print(f"gen_layout_asserts: {OUTPUT} is stale: run python tools/gen_layout_asserts.py")
            return 1
        print(f"gen_layout_asserts: {OUTPUT} is current")
        return 0
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    print(f"gen_layout_asserts: wrote {OUTPUT}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
