# SPDX-License-Identifier: GPL-2.0-or-later
"""Writes the layout proof of the public structs: tests/api/layout_asserts.h.

    python tools/gen_layout_asserts.py [ROOT]            write the file
    python tools/gen_layout_asserts.py --check [ROOT]    exit 1 when the committed file is not what this writes

Every struct with a body under ROOT/include/kpnp (nested structs of unions too) gets a _Static_assert for each
member after its first: the member starts where the one before it ends, on whatever target compiles the file. A
struct that is not a value type of tools/model.json also gets one that its first member is a 32-bit size at offset
zero. A struct whose last member is a pad is refused: kpnp/kpnp.h allows no pad at the end of a struct. The file
also lists the server and client event kinds (KPNP_SEV_*, KPNP_CEV_*, without the _LAST markers), so that a test
of the kinds cannot miss one. The headers are read with the scanner of tools/check_model.py.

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


def check_tail(record, members, path):
    if members and members[-1].nested is None and members[-1].name.startswith("pad"):
        where = f"{record.header}:{record.line}"
        raise LayoutError(f"{where}: {record.type}{path}: a pad at the end of a struct")


def asserts_for(record, members, path, kind):
    """The asserts for one struct body (path: the designator of the body inside the record, '' at the top)."""
    lines = []
    if kind == "struct":
        check_tail(record, members, path)
        for before, member in itertools.pairwise(members):
            a, b = path + before.name, path + member.name
            lines.append(
                f"_Static_assert(offsetof({record.type}, {b}) == offsetof({record.type}, {a}) + "
                f'KPNP_LAYOUT_SIZE({record.type}, {a}), "{record.type}: {b} follows {a}");'
            )
    for member in members:
        if member.nested:
            nested_kind, nested = member.nested
            lines += asserts_for(record, nested, f"{path}{member.name}.", nested_kind)
    return lines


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
    return [k for k in KIND_RE.findall(text) if k.startswith(prefix) and not k.endswith("_LAST")]


def generate(root, value_types):
    includes, body, kinds_text = [], [], ""
    count = 0
    for rel in headers(root):
        text = read_text(os.path.join(root, "include", rel))
        includes.append(f'#include "{rel}"')
        kinds_text += "\n".join(split_views(text).parse) + "\n"
        for record in records_of(text, "include/" + rel):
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
        "   what the script writes). Each member of a public struct starts where the one before it ends. */",
        "",
        "#ifndef KPNP_TEST_LAYOUT_ASSERTS_H",
        "#define KPNP_TEST_LAYOUT_ASSERTS_H",
        "",
        *includes,
        "",
        "#define KPNP_LAYOUT_SIZE(T, m) sizeof(((T *)0)->m)",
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
