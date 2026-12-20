# SPDX-License-Identifier: GPL-2.0-or-later
"""py.names_cross: the names component against regular expressions written from the RFC's grammars.

    python names_cross.py <names_cli>

Names (6.1), extension names (the ABNF of 4.7), game directories (7.1) and manifest paths with the checks of
12.5 bullets 1 and 2: seeded random strings built from tokens that sit near the edges of each grammar, plus the
lengths at each limit, go through names_cli; each result is compared with what the expressions say. Python's re
is an implementation separate from the C parsers.

12.5, REQ-CHECK-002 reads "COM or LPT followed by a digit". A stem that is COM or LPT, a digit and more (COM10,
com1x) is a question the RFC leaves open, so a path whose only reason to be refused could be such a stem is not
asserted either way.
"""

import random
import re
import subprocess
import sys

OK = 0
MALFORMED = -7
RANGE = -8

NAME = re.compile(rb"[A-Za-z][A-Za-z0-9_.]*")
PREFIX = rb"[A-Z][A-Z0-9]{1,7}"
BODY = rb"[A-Z](?:_?[A-Z0-9])*"
EXTVER = rb"[1-9][0-9]*"
FINAL_NAME = re.compile(PREFIX + rb"_" + BODY + rb"_V" + EXTVER)
DRAFT_NAME = re.compile(PREFIX + rb"_DRAFT_" + BODY + rb"_" + EXTVER)
GAMEDIR = re.compile(rb"[A-Za-z0-9_-]+")
PATH_BYTES = re.compile(rb"[A-Za-z0-9_./-]+")
DEVICE = re.compile(rb"(?i:con|prn|aux|nul|com[0-9]|lpt[0-9])")
OPEN_QUESTION = re.compile(rb"(?i:com|lpt)[0-9].+")

NAME_TOKENS = [b"a", b"Z", b"k", b"0", b"9", b"_", b".", b"-", b" ", b"\x00", b"\xc3\xa9", b"kp.", b"x1"]
EXT_TOKENS = [
    b"KP",
    b"MYMOD",
    b"A",
    b"AB1",
    b"_",
    b"_V",
    b"_DRAFT_",
    b"DRAFT",
    b"V1",
    b"V0",
    b"1",
    b"0",
    b"12",
    b"X",
    b"_V2",
    b"__",
    b"SEAL",
    b"9",
    b"a",
    b"ABCDEFGH",
    b"ABCDEFGHI",
    b"\x00",
]
DIR_TOKENS = [b"main", b"-", b"_", b"2", b"/", b".", b" ", b"M", b"\x00"]
PATH_TOKENS = [
    b"a",
    b"/",
    b".",
    b"..",
    b"con",
    b"COM1",
    b"com10",
    b"lpt",
    b"LPT9",
    b"nul",
    b"x.",
    b"-",
    b"_",
    b"maps",
    b"b.bsp",
    b"aux",
    b"Prn",
    b"\\",
    b":",
    b" ",
    b"com",
    b"1",
    b"com0",
    b"Lpt1x",
    b"\x00",
    b"\xc3\xa9",
    b".hidden",
    b"cfg",
]


def frame(s, low, high):
    """The checks every parser makes first: a zero byte, then the length."""
    if b"\x00" in s:
        return MALFORMED
    if not low <= len(s) <= high:
        return RANGE
    return None


def expect_name(s):
    r = frame(s, 1, 63)
    if r is not None:
        return str(r)
    return str(OK if NAME.fullmatch(s) else MALFORMED)


def expect_ext(s):
    r = frame(s, 1, 63)
    if r is not None:
        return str(r)
    draft = DRAFT_NAME.fullmatch(s) is not None
    if not draft and FINAL_NAME.fullmatch(s) is None:
        return str(MALFORMED)
    return f"{OK} {int(draft)} {s.index(b'_')}"


def expect_gamedir(s):
    r = frame(s, 1, 63)
    if r is not None:
        return str(r)
    return str(OK if GAMEDIR.fullmatch(s) else MALFORMED)


def expect_path(s):
    """The expected line, or None when the case is not asserted."""
    r = frame(s, 0, 127)
    if r is not None:
        return f"{r} -"
    if s == b"":
        return f"{RANGE} -"
    if not PATH_BYTES.fullmatch(s):
        return f"{MALFORMED} -"
    open_question = False
    for part in s.split(b"/"):
        stem = part.split(b".")[0]
        if part == b"" or part.endswith(b".") or DEVICE.fullmatch(stem):
            return f"{MALFORMED} -"
        open_question = open_question or OPEN_QUESTION.fullmatch(stem) is not None
    if open_question:
        return None
    last = s.split(b"/")[-1]
    file_type = last.rsplit(b".", 1)[1] if b"." in last else b""
    return f"{OK} {file_type.hex()}"


EXPECT = {"N": expect_name, "E": expect_ext, "G": expect_gamedir, "P": expect_path}


def joined(rnd, tokens, most):
    return b"".join(rnd.choice(tokens) for _ in range(rnd.randint(0, most)))


def cases(rnd):
    """(kind, bytes) pairs: random ones, then the lengths at each limit."""
    out = []
    out += [("N", joined(rnd, NAME_TOKENS, 8)) for _ in range(10000)]
    out += [("E", joined(rnd, EXT_TOKENS, 7)) for _ in range(30000)]
    out += [("G", joined(rnd, DIR_TOKENS, 6)) for _ in range(5000)]
    out += [("P", joined(rnd, PATH_TOKENS, 8)) for _ in range(30000)]
    for n in (62, 63, 64):
        out += [("N", b"a" * n), ("G", b"m" * n), ("E", b"KP_" + b"A" * (n - 6) + b"_V1")]
    for n in (126, 127, 128):
        out += [("P", b"p" * n), ("P", b"a/" * (n // 2) + b"b" * (n % 2))]
    return out


def main():
    if len(sys.argv) != 2:
        print("usage: names_cross.py <names_cli>", file=sys.stderr)
        return 2
    todo = cases(random.Random(0x4E414D45))
    text = "".join(f"{kind} {s.hex()}\n" for kind, s in todo)
    run = subprocess.run([sys.argv[1]], input=text.encode("ascii"), capture_output=True, check=False)
    if run.returncode != 0:
        print(run.stderr.decode("ascii", "replace"), file=sys.stderr)
        return 1
    lines = run.stdout.decode("ascii").splitlines()
    if len(lines) != len(todo):
        print(f"{len(lines)} lines for {len(todo)} cases", file=sys.stderr)
        return 1
    bad = 0
    asserted = 0
    for (kind, s), got in zip(todo, lines, strict=False):
        want = EXPECT[kind](s)
        if want is None:
            continue
        asserted += 1
        if got.strip() != want.strip():
            bad += 1
            if bad <= 20:
                print(f"{kind} {s!r}: got {got.strip()!r}, the grammar says {want!r}", file=sys.stderr)
    print(f"{asserted} cases asserted, {len(todo) - asserted} not asserted, {bad} differ")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
