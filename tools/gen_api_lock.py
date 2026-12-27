# SPDX-License-Identifier: GPL-2.0-or-later
"""Writes and checks the lock of libkpnp's API v1: tests/api/api_v1.lock.txt.

    python tools/gen_api_lock.py [ROOT]            write the lock, or add what the headers added to it
    python tools/gen_api_lock.py --check [ROOT]    exit 1 when the headers broke the lock

API v1 is the headers engine code includes (SCOPE below; kpnp/kpnp.h, "API v1", states the promise). The lock holds
one line for each thing they declare, read with the scanner of tools/check_model.py:
  - every function's signature (parameter types and return type). A function the library exports carries KPNP_API
    (else the headers are refused); a function a header defines is static inline, and its line holds a digest of its
    body's tokens, since that body is compiled into the caller;
  - every typedef, and every member of every struct and union in order with its type (a nested body by its path,
    "kpnp_server_event.u.closed");
  - every enum constant with its value and its enum (named by its first constant), and every object-like #define of
    a KPNP_ name defined once, with its value;
  - every other preprocessor line of each header, in order (the guard, #include, #if and the rest, #pragma, #undef,
    the names export.h defines for each linkage), so that no declaration is hidden by a conditional or repacked.
Left out: the library's version (KPNP_VERSION_MAJOR, _MINOR, _PATCH) and KPNP_API_REVISION, which the check reads
instead. Refused outright: a #define of a name that is not KPNP_ (it could retype what the lock holds), a
function-like macro, an attribute or alignment word (__attribute__, __declspec, _Alignas and the like), anything but
the name after a body's closing brace, and a parameter without a name. The lock starts with the heading
"KPNP_API_VERSION N" and holds sections headed "KPNP_API_REVISION N", in rising order from 0: each records what that
revision added. A line of a part marked provisional (PROVISIONAL below) starts with "provisional": a later revision
may record it again with another text, or drop it ("drop KEY"), and the last word stands; the members of a body
whose locked lines are all provisional may also be reordered. Lines starting with "#" are comments.

--check fails when a locked line is missing from the headers or differs from them (an incompatible change: a
removal, a rename, a retype, a value given another value, an inline body changed, a preprocessor line added, moved
or changed); when a body's locked members or constants are no longer its first, in their locked order (a member
moved, or one added before them); when a member is added to a body that may not grow (the growth rule of
kpnp/kpnp.h: only a top-level struct whose first member is uint32_t size grows, at its end, and the events' unions,
by a new kind); when an enum constant takes a number another constant of its enum has; when the headers declare
something the lock does not record (an addition must be recorded in a section of its revision); when
KPNP_API_REVISION is not the highest revision recorded; and when KPNP_API_VERSION is not the lock's version. Without
--check, a lock that does not exist is written whole under the revision KPNP_API_REVISION names, and to one that
exists the additions are appended in a new section for KPNP_API_REVISION, which must be above every section there
(raise KPNP_API_REVISION first); an incompatible change is never written. Exit status: 0 current or written, 1 the
lock is broken or a change cannot be recorded, 2 when the inputs cannot be read. Standard library only.
"""

import argparse
import hashlib
import os
import re
import sys
from collections import namedtuple

from check_model import find_function, read_text, splice_lines, split_views, strip_comments, tokenize

HERE = os.path.dirname(os.path.abspath(__file__))
LOCK = os.path.join("tests", "api", "api_v1.lock.txt")
SCOPE = (
    "kpnp/kpnp.h",
    "kpnp/types.h",
    "kpnp/ports.h",
    "kpnp/diag.h",
    "kpnp/version.h",
    "kpnp/export.h",
    "kpnp/codec/negotiate.h",
    "kpnp/codec/gamebytes.h",
)
# the constants that are not part of the interface's promise, or that the check reads instead of locking
UNLOCKED = frozenset(("KPNP_VERSION_MAJOR", "KPNP_VERSION_MINOR", "KPNP_VERSION_PATCH", "KPNP_API_REVISION"))
# the parts that are provisional (kpnp/kpnp.h, "API v1"): a key, or a key followed by "." and anything (the members
# of a body); each must name something the headers declare. The url members of kpnp_file_ref and kpnp_file_chunk
# and the number of KPNP_CEV_FILE_HTTP are not here: their meaning is provisional, their place and value are not.
PROVISIONAL = (
    "function kpnp_client_demo_start",
    "function kpnp_client_demo_take",
    "function kpnp_client_demo_stop",
    "function kpnp_demo_player_create",
    "function kpnp_demo_player_destroy",
    "function kpnp_demo_player_bind",
    "function kpnp_demo_player_feed",
    "function kpnp_demo_player_finish",
    "function kpnp_demo_player_next_event",
    "function kpnp_demo_player_client",
    "function kpnp_demo_player_peek_time",
    "function kpnp_client_demo_stats",
    "typedef kpnp_demo_player",
    "struct kpnp_demo_player_config",
    "member kpnp_demo_player_config",
    "struct kpnp_demo_rec_stats",
    "member kpnp_demo_rec_stats",
    "function kpnp_client_file_done",
    "member kpnp_client_event.u.file_http",
)
DEFINE_RE = re.compile(r"^\s*#\s*define\s+([A-Za-z_]\w*)(\(?)(.*)$")
DIRECTIVE_RE = re.compile(r"^\s*#")
MACRO_NAME_RE = re.compile(r"KPNP_[A-Z0-9_]+$")
NAME_RE = re.compile(r"[A-Za-z_]\w*$")
HEADING_RE = re.compile(r"^KPNP_API_(VERSION|REVISION) (\d+)$")
ENUM_RE = re.compile(r" \(enum (\w+)\)$")
MARK = "provisional "
# words that change a declaration's layout or linkage without changing its tokens' shape: refused outright
ATTRIBUTES = frozenset(("__attribute__", "__declspec", "_Alignas", "alignas", "__pragma", "_Pragma", "__packed"))
# the words a type can end with, so that a parameter ending with one has no name
TYPE_WORDS = frozenset(
    (
        "void",
        "char",
        "short",
        "int",
        "long",
        "float",
        "double",
        "signed",
        "unsigned",
        "bool",
        "_Bool",
        "const",
        "volatile",
    )
)

Item = namedtuple("Item", "key text")  # text: the whole lock line, its mark included
# a struct, union or enum body: kind, the keys of its members in order, and whether a revision may add to it
Body = namedtuple("Body", "kind order grows")


class LockError(Exception):
    """The headers or the lock cannot be read as this tool reads them: exit status 1."""


# ---------------------------------------------------------------------------------------------------------------
# The headers


def join(texts):
    """Tokens as one line of text: a space between words, none inside brackets or before a comma or a star group."""
    out = ""
    for t in texts:
        if out and not (t in (",", ")", "]") or out.endswith(("(", "[")) or (t == "*" and out.endswith("*"))):
            out += " "
        out += t
    return out


def statements(toks):
    """The top-level declarations of a header's code: each a list of tokens and brace groups (a list of the group's
    tokens, braces left out), ended by ';' or by the body of a function. extern "C" { ... } is looked through."""
    out, cur, i, n = [], [], 0, len(toks)
    while i < n:
        t = toks[i].text
        if t in ATTRIBUTES:
            raise LockError(f"line {toks[i].line}: {t} changes a declaration's layout or linkage: not in API v1")
        if t == "{":
            if [x if isinstance(x, str) else None for x in cur] == ["extern", '""']:
                cur, i = [], i + 1  # extern "C": its closing brace is passed over below
                continue
            depth, j = 0, i
            while j < n:
                depth += (toks[j].text == "{") - (toks[j].text == "}")
                if depth == 0:
                    break
                j += 1
            group = [x.text for x in toks[i + 1 : j]]
            texts = [x for x in cur if isinstance(x, str)]
            if find_function(texts) and not {"struct", "union", "enum"} & set(texts):
                out.append([*cur, group])  # a function's body ends its definition
                cur = []
            else:
                cur.append(group)
            i = j + 1
            continue
        if t == "}":
            i += 1  # the end of extern "C"
            continue
        if t == ";":
            if cur:
                out.append(cur)
            cur = []
        else:
            cur.append(t)
        i += 1
    if cur:
        raise LockError(f"a declaration does not end: {join(x for x in cur if isinstance(x, str))}")
    return out


def split_list(texts, sep=","):
    parts, cur, depth = [], [], 0
    for t in texts:
        if t == sep and depth == 0:
            parts.append(cur)
            cur = []
            continue
        depth += (t in "([{") - (t in ")]}")
        cur.append(t)
    if cur:
        parts.append(cur)
    return parts


def param_type(tokens):
    """A parameter's type: its tokens without its name. Every parameter but a lone void has a name, so that the
    name is never mistaken for the last word of the type."""
    if tokens == ["void"]:
        return "void"
    if "(" in tokens or "[" in tokens or "..." in tokens:
        raise LockError(f"a parameter this tool does not read: {join(tokens)}")
    words = [t for t in tokens if NAME_RE.match(t)]
    if len(words) < 2 or not NAME_RE.match(tokens[-1]) or tokens[-1] in TYPE_WORDS:
        raise LockError(f"a parameter without a name: {join(tokens)}")
    return join(tokens[:-1])


def digest(tokens):
    return hashlib.sha256(" ".join(tokens).encode("utf-8")).hexdigest()[:16]


def function_item(texts, body):
    """A function's line: KPNP_API on every function the library exports, static inline on every one a header
    defines, whose body (as a digest of its tokens) is part of the line: it is compiled into the caller."""
    name_at, open_at, close_at = find_function(texts)
    head, name = texts[:name_at], texts[name_at]
    if body is None and "KPNP_API" not in head:
        raise LockError(f"{name}: a function of API v1 is declared with KPNP_API")
    if body is not None and not {"static", "inline"} <= set(head):
        raise LockError(f"{name}: a function a header defines is static inline")
    if texts[close_at + 1 :]:
        raise LockError(f"{name}: something follows the parameter list: {join(texts[close_at + 1 :])}")
    ret = [t for t in head if t not in ("static", "inline", "extern", "KPNP_API")]
    params = [param_type(p) for p in split_list(texts[open_at + 1 : close_at])]
    sig = f"{name}({', '.join(params)}) -> {join(ret)}"
    if body is None:
        return Item(f"function {name}", f"function {sig}")
    return Item(f"function {name}", f"inline {sig} body={digest(body)}")


def pointer_to_function(texts):
    """A member that points to a function, "ret (*name)(params)": its name and its type with the parameters'
    types alone."""
    k = texts.index("(")
    name, after = texts[k + 2], texts[k + 4 :]
    if after[:1] != ["("] or after[-1:] != [")"] or texts[k + 3] != ")":
        raise LockError(f"a member this tool does not read: {join(texts)}")
    params = [param_type(p) for p in split_list(after[1:-1])]
    return name, f"{join(texts[:k])} (*)({', '.join(params)})"


def member_items(owner, kind, group, out, bodies, grows, top=True):
    """The members of a struct or union body, as lines in order (the body's own line first at the top); nested
    bodies by their path. grows: a revision may add a member at the end of this body."""
    order = []
    bodies[owner] = Body(kind, order, grows)
    if top:
        out.append(Item(f"{kind} {owner}", f"{kind} {owner}"))
    first = True
    for decl in split_member_decls(group):
        texts = [x for x in decl if isinstance(x, str)]
        nested = [x for x in decl if not isinstance(x, str)]
        if nested:
            if len(decl) != 3 or decl[0] not in ("struct", "union") or not isinstance(decl[1], list):
                raise LockError(f'{owner}: a nested body is "struct {{...}} name" or "union {{...}} name"')
            sub_kind, name = decl[0], decl[2]
            path = f"{owner}.{name}"
            order.append(f"member {path}")
            out.append(Item(f"member {path}", f"member {path} {sub_kind}"))
            # a union directly in a struct that grows is the events' union: a new member there is a new kind
            member_items(
                path, sub_kind, nested[0], out, bodies, bodies[owner].grows and top and sub_kind == "union", top=False
            )
            first = False
            continue
        if "," in texts and "(" not in texts:
            raise LockError(f"{owner}: one member per declaration: {join(texts)}")
        if "[" in texts:
            k = texts.index("[")
            name, typ = texts[k - 1], join(texts[: k - 1] + texts[k:])
        elif "(" in texts and texts[texts.index("(") + 1 : texts.index("(") + 2] == ["*"]:
            name, typ = pointer_to_function(texts)
        else:
            name, typ = texts[-1], join(texts[:-1])
        if not NAME_RE.match(name) or not typ:
            raise LockError(f"{owner}: a member this tool does not read: {join(texts)}")
        if top and first and kind == "struct":
            bodies[owner] = Body(kind, order, name == "size" and typ == "uint32_t")
        first = False
        order.append(f"member {owner}.{name}")
        out.append(Item(f"member {owner}.{name}", f"member {owner}.{name} {typ}"))


def split_member_decls(group):
    """A body's tokens as member declarations (each ends with ';'); a nested body is kept as one group."""
    decls, cur, i, n = [], [], 0, len(group)
    while i < n:
        t = group[i]
        if t == "{":
            depth, j = 0, i
            while j < n:
                depth += (group[j] == "{") - (group[j] == "}")
                if depth == 0:
                    break
                j += 1
            cur.append(group[i + 1 : j])
            i = j + 1
            continue
        if t == ";":
            decls.append(cur)
            cur = []
        else:
            cur.append(t)
        i += 1
    return decls


def enum_items(group, out, bodies):
    """An enum's constants, each line naming its enum by the enum's first constant; the enum is a body, in order."""
    parts = split_list(group)
    if not parts:
        raise LockError("an empty enum")
    enum = f"enum {parts[0][0]}"
    order = []
    bodies[enum] = Body("enum", order, True)
    for part in parts:
        if "=" not in part or part.index("=") != 1 or not NAME_RE.match(part[0]):
            raise LockError(f"an enum constant is NAME = value: {join(part)}")
        name = part[0]
        value = re.sub(r"^- ", "-", join(part[2:]))
        order.append(f"constant {name}")
        out.append(Item(f"constant {name}", f"constant {name} = {value} ({enum})"))


def body_shape(stmt, lead):
    """The parts of a declaration with one body: the words before it (which must be lead, a tag allowed after
    it), the body, and the words after it."""
    at = next(k for k, x in enumerate(stmt) if isinstance(x, list))
    before, after = stmt[:at], stmt[at + 1 :]
    if before not in (lead, [*lead, before[-1]]) or (len(before) > len(lead) and not NAME_RE.match(before[-1])):
        raise LockError(f"a declaration this tool does not read: {join(x for x in stmt if isinstance(x, str))}")
    if any(isinstance(x, list) for x in after):
        raise LockError("a declaration with two bodies")
    return stmt[at], after


def declaration_items(stmt, out, bodies):
    texts = [x for x in stmt if isinstance(x, str)]
    groups = [x for x in stmt if not isinstance(x, str)]
    if texts[:1] in (["_Static_assert"], ["static_assert"]):
        return
    if texts[0] == "typedef" and groups and texts[1] in ("struct", "union", "enum"):
        group, after = body_shape(stmt, ["typedef", texts[1]])
        if len(after) != 1 or not NAME_RE.match(after[0]):
            raise LockError(f"nothing but its name follows a body: {join(texts)}")
        if texts[1] == "enum":
            enum_items(group, out, bodies)
            out.append(Item(f"typedef {after[0]}", f"typedef {after[0]} = enum"))
        else:
            member_items(after[0], texts[1], group, out, bodies, grows=False)
        return
    if texts[0] == "typedef":
        if groups or "(" in texts or not NAME_RE.match(texts[-1]):
            raise LockError(f"a typedef this tool does not read: {join(texts)}")
        out.append(Item(f"typedef {texts[-1]}", f"typedef {texts[-1]} = {join(texts[1:-1])}"))
        return
    if texts[0] == "enum" and groups:
        group, after = body_shape(stmt, ["enum"])
        if after:
            raise LockError(f"an enum that declares something: {join(texts)}")
        enum_items(group, out, bodies)
        return
    if find_function(texts) and len(groups) <= 1:
        out.append(function_item(texts, groups[0] if groups else None))
        return
    raise LockError(f"a declaration this tool does not read: {join(texts)}")


def directive_items(rel, text, out, defined):
    """The preprocessor lines of one header in order: an object-like #define of a KPNP_ name defined once is a
    constant; the library's version and KPNP_API_REVISION are left out; every other line (the guard, #include, #if
    and the rest, #pragma, #undef, a name defined more than once) is locked as it is, by its place in the header."""
    n = 0
    for line in strip_comments("\n".join(splice_lines(text))).split("\n"):
        if not DIRECTIVE_RE.match(line):
            continue
        norm = re.sub(r"^\s*#\s*", "#", " ".join(line.split()))
        m = DEFINE_RE.match(line)
        if m:
            name, paren, value = m.group(1), m.group(2), " ".join(m.group(3).split())
            if not MACRO_NAME_RE.match(name):
                raise LockError(f"{rel}: #define {name}: a header of API v1 defines KPNP_ names only")
            if paren:
                raise LockError(f"{rel}: a function-like macro: {name}")
            if name in UNLOCKED:
                continue
            if defined[name] == 1 and not (not value and name.endswith("_H")):
                out.append(Item(f"constant {name}", f"constant {name} = {value}"))
                continue
        n += 1
        out.append(Item(f"directive {rel} {n}", f"directive {rel} {n} {norm}"))


def marked(key, names):
    return any(key == p or key.startswith(p + ".") for p in names)


def scan(root, names=None):
    """The lock lines of the headers of SCOPE under root (current order; the keys names gives, PROVISIONAL by
    default, marked provisional), every body by its name, and the values of KPNP_API_VERSION and
    KPNP_API_REVISION."""
    names = PROVISIONAL if names is None else names
    texts = {rel: read_text(os.path.join(root, "include", rel)) for rel in SCOPE}
    defined, numbers = {}, {}
    for text in texts.values():
        for line in strip_comments("\n".join(splice_lines(text))).split("\n"):
            m = DEFINE_RE.match(line)
            if m:
                defined[m.group(1)] = defined.get(m.group(1), 0) + 1
                if m.group(1) in ("KPNP_API_VERSION", "KPNP_API_REVISION"):
                    numbers[m.group(1)] = m.group(3).strip()
    items, bodies = [], {}
    for rel, text in texts.items():
        for stmt in statements(tokenize(split_views(text).parse)):
            declaration_items(stmt, items, bodies)
        directive_items(rel, text, items, defined)
    kept = [Item(it.key, (MARK if marked(it.key, names) else "") + it.text) for it in items]
    keys = [it.key for it in kept]
    dup = sorted({k for k in keys if keys.count(k) > 1})
    if dup:
        raise LockError(f"declared twice: {', '.join(dup)}")
    stale = [p for p in names if not any(marked(k, (p,)) for k in keys)]
    if stale:
        raise LockError(f"PROVISIONAL names what the headers do not declare: {', '.join(stale)}")
    for name in ("KPNP_API_VERSION", "KPNP_API_REVISION"):
        if defined.get(name) != 1 or not re.match(r"\d+u?$", numbers.get(name, "")):
            raise LockError(f"{name} is not a plain number defined once in kpnp/version.h")
    version, revision = (int(numbers[n].rstrip("u")) for n in ("KPNP_API_VERSION", "KPNP_API_REVISION"))
    return kept, bodies, version, revision


# ---------------------------------------------------------------------------------------------------------------
# The lock


def line_key(line):
    """The key of a lock line: its kind and name ("function kpnp_server_create", "member kpnp_addr.port",
    "directive kpnp/kpnp.h 3")."""
    words = line.removeprefix(MARK).split(" ")
    if words[0] in ("function", "inline"):
        return "function " + words[1].split("(", 1)[0]
    if words[0] == "directive":
        return " ".join(words[:3])
    return " ".join(words[:2])


Lock = namedtuple("Lock", "version revisions entries order")  # entries: key -> (text, revision); order: key list


def read_lock(text):
    version, revisions, entries, order = None, [], {}, []
    for number, raw in enumerate(text.splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        heading = HEADING_RE.match(line)
        if heading and heading.group(1) == "VERSION":
            if version is not None or revisions:
                raise LockError(f"lock line {number}: the version comes once, first")
            version = int(heading.group(2))
            continue
        if heading:
            n = int(heading.group(2))
            if version is None or (revisions and n <= revisions[-1]) or (not revisions and n != 0):
                raise LockError(f"lock line {number}: revisions run from 0 in rising order after the version")
            revisions.append(n)
            continue
        if not revisions:
            raise LockError(f"lock line {number}: a line before the first revision")
        if line.startswith("drop "):
            key = line[5:]
            if key not in entries or not entries[key][0].startswith(MARK):
                raise LockError(f"lock line {number}: only a provisional line is dropped: {key}")
            del entries[key]
            order.remove(key)
            continue
        key = line_key(line)
        if key in entries and not entries[key][0].startswith(MARK):
            raise LockError(f"lock line {number}: {key} is locked already")
        if key not in entries:
            order.append(key)
        entries[key] = (line, revisions[-1])
    if version is None or not revisions:
        raise LockError("the lock has no version or no revision")
    return Lock(version, revisions, entries, order)


def body_of(key, text):
    """The body a member or enum constant belongs to ("kpnp_server_event.u" for "member kpnp_server_event.u.closed",
    "enum KPNP_AF_LOCAL" for a constant of that enum), or None."""
    if key.startswith("member "):
        return key[len("member ") :].rsplit(".", 1)[0]
    m = ENUM_RE.search(text) if key.startswith("constant ") else None
    return f"enum {m.group(1)}" if m else None


def enum_value(text):
    return ENUM_RE.sub("", text.removeprefix(MARK)).split(" = ", 1)[1]


def growth_problems(lock, items, bodies):
    """What the growth rule refuses: a member or constant the lock does not hold, in a body it holds, where that body
    may not grow (a struct that does not start with a 32-bit size, a value type, an event's own struct); a constant
    of an enum whose value another constant of the enum has; and the locked members or constants of a body that are
    no longer its first, in order. A body whose locked lines are provisional may be reordered."""
    problems, locked = [], {}
    for key in lock.order:
        body = body_of(key, lock.entries[key][0])
        if body is not None:
            locked.setdefault(body, []).append(key)
    current = {it.key: it.text for it in items}
    for it in items:
        body = body_of(it.key, it.text)
        if it.key in lock.entries or body not in locked or body not in bodies:
            continue
        if not bodies[body].grows:
            problems.append(f"{body} may not grow: {it.text}")
        elif bodies[body].kind == "enum":
            used = [k for k in bodies[body].order if k != it.key and enum_value(current[k]) == enum_value(it.text)]
            if used:
                problems.append(f"{body}: {it.text} reuses the number of {used[0]}")
    for body, keys in locked.items():
        if all(lock.entries[k][0].startswith(MARK) for k in keys):
            continue
        now = bodies[body].order if body in bodies else []
        if now[: len(keys)] != keys:
            problems.append(f"{body}: the locked members are no longer its first members, in order")
    return problems


def compare(lock, items, bodies, version, revision):
    """The problems of the headers against the lock, and the lines to record (additions, and provisional lines
    changed or gone, the latter as drop lines)."""
    problems, record = [], []
    current = {it.key: it.text for it in items}
    if lock.version != version:
        problems.append(f"KPNP_API_VERSION is {version}; the lock is of version {lock.version}")
    if lock.revisions[-1] != revision:
        problems.append(
            f"KPNP_API_REVISION is {revision}; the highest revision the lock records is {lock.revisions[-1]}"
        )
    for key in lock.order:
        text, _ = lock.entries[key]
        if key not in current:
            if text.startswith(MARK):
                record.append(f"drop {key}")
            else:
                problems.append(f"removed: {text}")
        elif current[key] != text:
            if text.startswith(MARK):
                record.append(current[key])
            else:
                problems.append(f"changed: {text}\n    now: {current[key]}")
    for it in items:
        if it.key not in lock.entries:
            record.append(it.text)
    problems += growth_problems(lock, items, bodies)
    return problems, record


def lock_text(version, revision, items):
    head = [
        "# API v1 of libkpnp: what the interface headers declare, one line each. Written by tools/gen_api_lock.py,",
        "# checked by the test api.frozen (python tools/gen_api_lock.py --check). Each section records what one",
        "# revision added; a line marked provisional may be recorded again, or dropped, by a later revision.",
        f"KPNP_API_VERSION {version}",
        "",
        f"KPNP_API_REVISION {revision}",
    ]
    return "\n".join(head + [it.text for it in items]) + "\n"


def main(argv=None):
    parser = argparse.ArgumentParser(description="write or check tests/api/api_v1.lock.txt")
    parser.add_argument("root", nargs="?", default=os.path.dirname(HERE), help="the repository root")
    parser.add_argument("--check", action="store_true", help="exit 1 when the headers broke the lock")
    args = parser.parse_args(argv)
    root = os.path.abspath(args.root)
    path = os.path.join(root, LOCK)
    try:
        items, bodies, version, revision = scan(root)
        lock = read_lock(read_text(path)) if os.path.exists(path) else None
    except LockError as err:
        print(f"gen_api_lock: {err}")
        return 1
    except OSError as err:
        print(f"gen_api_lock: {err}")
        return 2
    if lock is None:
        if args.check:
            print(f"gen_api_lock: {LOCK} does not exist")
            return 1
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(lock_text(version, revision, items))
        print(f"gen_api_lock: wrote {LOCK}: {len(items)} lines, version {version}, revision {revision}")
        return 0
    problems, record = compare(lock, items, bodies, version, revision)
    if args.check:
        problems += [f"not recorded: {line}" for line in record]
        for p in problems:
            print(f"gen_api_lock: {p}")
        if problems:
            print(f"gen_api_lock: {LOCK} is broken ({len(problems)} problems)")
            return 1
        print(f"gen_api_lock: {LOCK} holds the headers (version {version}, revision {revision})")
        return 0
    real = [p for p in problems if not p.startswith("KPNP_API_REVISION")]
    if real:
        for p in real:
            print(f"gen_api_lock: {p}")
        print(
            "gen_api_lock: an incompatible change is not recorded: it needs a new KPNP_API_VERSION and the maintainer"
        )
        return 1
    if not record:
        print(f"gen_api_lock: {LOCK} is current")
        return 0
    if revision <= lock.revisions[-1]:
        print(
            f"gen_api_lock: {len(record)} additions need a revision above {lock.revisions[-1]}: "
            "raise KPNP_API_REVISION first"
        )
        return 1
    with open(path, "a", encoding="utf-8", newline="\n") as f:
        f.write("\n" + "\n".join([f"KPNP_API_REVISION {revision}", *record]) + "\n")
    print(f"gen_api_lock: recorded {len(record)} lines under revision {revision}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
