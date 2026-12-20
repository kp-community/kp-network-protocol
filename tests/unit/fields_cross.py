# SPDX-License-Identifier: GPL-2.0-or-later
"""py.fields_cross: the integer fields of codec/kpnp_fields.h against Python's big integers.

    python fields_cross.py <fields_cli>

Seeded random cases of form 0, every encoding 0 to 5, go through fields_cli: a value read from bytes against a start,
and a value written against a start. Each result is worked out here from RFC 7.3 and 7.4 with Python integers, which
never wrap: the zigzag, the sums modulo 2^64 and 2^bits, the default added as default * d, and the range compared as
min * d <= I <= max * d on whole numbers.
"""

import random
import subprocess
import sys

SEED = 20261220
CASES = 20000
M64 = 1 << 64

OK = 0
INVALID = -1
SHORT = -6
MALFORMED = -7
RANGE = -8

EDGES = [
    0,
    1,
    2,
    3,
    127,
    128,
    255,
    256,
    16383,
    16384,
    (1 << 31) - 1,
    1 << 31,
    (1 << 32) - 1,
    1 << 32,
    (1 << 63) - 1,
    1 << 63,
    (1 << 63) + 1,
    M64 - 2,
    M64 - 1,
]
ENCODINGS = [0, 1, 2, 3, 4, 5]
DIVISORS = [0, 1, 2, 8, 64, 255, 1000, 1 << 32, M64 - 1]
INT32 = [0, 1, 2, 7, 255, 1000, -1, -2, -7, -255, (1 << 31) - 1, -(1 << 31)]


def signed(x):
    x %= M64
    return x - M64 if x >= 1 << 63 else x


def zigzag(n):
    return (n << 1) if n >= 0 else ((-n) << 1) - 1


def unzigzag(v):
    return (v >> 1) if v % 2 == 0 else -((v + 1) >> 1)


def varint(v):
    out = bytearray()
    while v >= 0x80:
        out.append((v & 0x7F) | 0x80)
        v >>= 7
    out.append(v)
    return bytes(out)


def decode_varint(data):
    """(value, None), or (None, error): 6.1."""
    value = 0
    for i in range(10):
        if i >= len(data):
            return None, SHORT
        b = data[i]
        if i == 9 and b > 1:
            return None, MALFORMED
        value |= (b & 0x7F) << (7 * i)
        if not b & 0x80:
            if i > 0 and b == 0:
                return None, MALFORMED
            return value, None
    return None, MALFORMED


def divisor(enc, param):
    return param if enc <= 2 and param != 0 else 1


def sums_with_start(enc, has_default):
    """7.3: encodings 2 and 3 send a difference from the start; 7.4: a field with a registered default is its default
    plus the value sent. Every other encoding sends the value itself."""
    return enc in (2, 3) or (has_default and enc <= 1)


def start_of(kind_event, base, dflt, enc, param):
    """7.4: the start of a field in an event class is its default as default * d, modulo 2^64 (the product formed
    in whole numbers); in any other class it is whatever the record is based on (here, a random number)."""
    if kind_event and dflt is not None:
        return (dflt * divisor(enc, param)) % M64
    return base


def in_range(enc, d, value, lo, hi):
    """7.4 and B.37: a value outside a registered range is a protocol error (a reader refuses it, a writer will not
    send it); a range includes both ends and is compared as min * d <= I <= max * d on whole numbers."""
    n = signed(value) if enc in (1, 2, 3) else value
    return (lo is None or n >= lo * d) and (hi is None or n <= hi * d)


def opt(x):
    return "-" if x is None else str(x)


def expect_read(c):
    enc, param, entries, max_entities, dflt, lo, hi, start, data = c
    v, err = decode_varint(data)
    if err is not None:
        return f"{err} -"
    sent = (unzigzag(v) if enc in (1, 2, 3) else v) % M64
    if enc == 4 and sent != 0 and sent >= entries:
        return f"{RANGE} -"
    if enc == 5 and sent != 0 and sent >= max_entities:
        return f"{RANGE} -"
    value = (start + sent) % M64 if sums_with_start(enc, dflt is not None) else sent
    if enc == 3:
        value %= 1 << param
    if not in_range(enc, divisor(enc, param), value, lo, hi):
        return f"{RANGE} -"
    return f"{OK} {value}"


def expect_write(c):
    enc, param, dflt, lo, hi, start, value = c
    d = divisor(enc, param)
    if not in_range(enc, d, value, lo, hi):
        return f"{INVALID} -"
    if enc == 3:
        m = 1 << param
        sent = ((value - start + m // 2) % m) - m // 2
    elif sums_with_start(enc, dflt is not None):
        sent = signed(value - start) if enc != 0 else (value - start) % M64
    else:
        sent = value
    body = varint(zigzag(signed(sent))) if enc in (1, 2, 3) else varint(sent % M64)
    return f"{OK} {body.hex()}"


def number(rng):
    r = rng.random()
    if r < 0.4:
        return rng.choice(EDGES)
    if r < 0.6:
        return rng.randrange(0, 300)
    if r < 0.8:
        return M64 - rng.randrange(1, 300)
    return rng.randrange(0, M64)


def shape(rng):
    """enc, param, default, min, max of one case. A default goes only with encodings 0 to 3."""
    enc = rng.choice(ENCODINGS)
    if enc == 3:
        param = rng.choice([8, 9, 16, 31, 32])
    elif enc <= 2:
        param = rng.choice(DIVISORS)
    else:
        param = rng.choice([0, 1, 5])
    dflt = rng.choice(INT32) if enc <= 3 and rng.random() < 0.4 else None
    lo = rng.choice(INT32) if rng.random() < 0.3 else None
    hi = rng.choice(INT32) if rng.random() < 0.3 else None
    return enc, param, dflt, lo, hi


def read_case(rng):
    enc, param, dflt, lo, hi = shape(rng)
    start = start_of(True, number(rng), dflt, enc, param)
    entries = rng.choice([0, 1, 8, 1000, M64 - 1])
    max_entities = rng.choice([0, 1, 64, 1024, M64 - 1])
    v = number(rng)
    if enc in (4, 5) and rng.random() < 0.6:
        limit = entries if enc == 4 else max_entities
        v = rng.choice([0, max(limit - 1, 0), limit % M64, (limit + 1) % M64, rng.randrange(0, 4)])
    elif enc in (1, 2, 3):
        v = zigzag(signed(v))
    data = varint(v)
    r = rng.random()
    if r < 0.08:
        data = data[:-1]
    elif r < 0.12:
        data = b"\x80\x00"
    elif r < 0.15:
        data = b"\x80" * 11
    elif r < 0.17:
        data = b"\xff" * 9 + b"\x02"
    return enc, param, entries, max_entities, dflt, lo, hi, start, data


def write_case(rng):
    enc, param, dflt, lo, hi = shape(rng)
    start = start_of(True, number(rng), dflt, enc, param)
    value = number(rng)
    if enc == 3:
        start %= 1 << param
        value %= 1 << param
    return enc, param, dflt, lo, hi, start, value


def main():
    rng = random.Random(SEED)
    lines = []
    wants = []
    for n in range(CASES):
        if n % 2 == 0:
            c = read_case(rng)
            enc, param, entries, max_entities, dflt, lo, hi, start, data = c
            lines.append(
                f"R {enc} {param} {entries} {max_entities} {opt(dflt)} {opt(lo)} {opt(hi)} {start} {data.hex()}"
            )
            wants.append(expect_read(c))
        else:
            c = write_case(rng)
            enc, param, dflt, lo, hi, start, value = c
            lines.append(f"W {enc} {param} {opt(dflt)} {opt(lo)} {opt(hi)} {start} {value}")
            wants.append(expect_write(c))
    done = subprocess.run([sys.argv[1]], input="\n".join(lines) + "\n", capture_output=True, text=True, timeout=50)
    if done.returncode != 0:
        print(done.stderr)
        return 1
    got = done.stdout.splitlines()
    if len(got) != len(lines):
        print(f"fields_cross: {len(got)} answers for {len(lines)} cases")
        return 1
    bad = 0
    for line, want, have in zip(lines, wants, got, strict=False):
        if want != have:
            bad += 1
            if bad <= 20:
                print(f"{line}\n  want {want}\n  have {have}")
    print(f"fields_cross: {len(lines)} cases, {bad} differ")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
