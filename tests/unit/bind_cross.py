# SPDX-License-Identifier: GPL-2.0-or-later
"""py.bind_cross: the integer bindings against Python integers.

    python bind_cross.py <bind_cli>

20000 seeded (field, member, scale, value) cases go through bind_cli, which compiles a one-field class, judges it
against one member (kpnp_bind_compile), puts a wire value into the member and reads the member back
(kpnp_bind_to_row, kpnp_bind_from_row). Each result is compared with what this script works out from the rules of
kpnp/kpnp.h with Python's integers, which have no width to overflow: the verdict of the compile ("cannot hold"
for an exact field at another scale, an angle the member cannot hold, a narrow member, a pairing), the member's
value (v * scale / divisor rounded toward zero, an angle moved between its bits and held as the member holds it,
a binary32 times its scale), and the wire value read back (the member times the divisor over the scale, RANGE past
64 bits, for an index at or beyond its table's entries, and for a value outside its registered range), both for
the member the value was put in and for a member that holds the value's low bits. The model is written from the
header's text, not from the C: the integer over the scale as a binary32 is rounded from the exact quotient
(Fractions), and not asserted where the C code's binary64 division rounds an operand first (above 2^53). Float
members and form 2 fields are checked by the verdict only: the values of a float member are the conversions' own
tests.
"""

import math
import random
import struct
import subprocess
import sys
from fractions import Fraction

OK = 0
RANGE = -8
CANNOT_HOLD = -15

KIND_ENTITY, KIND_PLAYER, KIND_EVENT, KIND_INPUT = 1, 2, 3, 4
(
    CT_I8,
    CT_U8,
    CT_I16,
    CT_U16,
    CT_I32,
    CT_U32,
    CT_I64,
    CT_U64,
    CT_F32,
    CT_F32_DEG,
    CT_BYTES,
) = range(1, 12)
INT_CTS = {
    CT_I8: (8, True),
    CT_U8: (8, False),
    CT_I16: (16, True),
    CT_U16: (16, False),
    CT_I32: (32, True),
    CT_U32: (32, False),
    CT_I64: (64, True),
    CT_U64: (64, False),
}
# the registered ranges of the fields the cases name (RFC 7.4, 16)
RANGES = {"channel": (0, 7), "volume": (0, 1)}
TWO64 = 1 << 64
UNCHECKED = object()  # a wire value the model does not assert

PARAMS = [
    0,
    1,
    2,
    3,
    7,
    8,
    16,
    255,
    256,
    4096,
    65535,
    1 << 32,
    1 << 40,
    1 << 63,
    TWO64 - 1,
]
SCALES = [0, 1, 2, 3, 8, 16, 255, 256, 1 << 16, 1 << 32, 1 << 40, 1 << 63, TWO64 - 1]
ENTRIES = [
    0,
    1,
    2,
    127,
    128,
    129,
    255,
    256,
    257,
    1 << 15,
    1 << 16,
    (1 << 16) + 1,
    1 << 31,
    (1 << 31) + 1,
    (1 << 32) - 1,
    1 << 32,
]
MAX_ENTITIES = [
    0,
    1,
    128,
    129,
    256,
    257,
    1 << 16,
    (1 << 16) + 1,
    1 << 31,
    (1 << 31) + 1,
    (1 << 32) - 1,
]


class Case:
    def __init__(self, **kw):
        self.kind = KIND_ENTITY
        self.name = "xval"
        self.form = 0
        self.enc = 0
        self.param = 0
        self.flags = 0
        self.ctype = CT_I32
        self.scale = 0
        self.capacity = 0
        self.client = 1
        self.max_entities = 1000
        self.entries = 8
        self.value = 0
        self.__dict__.update(kw)

    def line(self):
        return (
            f"{self.kind} {self.name} {self.form} {self.enc} {self.param} {self.flags} {self.ctype} {self.scale} "
            f"{self.capacity} {self.client} {self.max_entities} {self.entries} {self.value:016x}"
        )

    def exact(self):
        return self.kind == KIND_INPUT or (self.kind == KIND_PLAYER and self.flags & 1 == 1)


def member_range(ct):
    bits, signed = INT_CTS[ct]
    if signed:
        return -(1 << (bits - 1)), (1 << (bits - 1)) - 1
    return 0, (1 << bits) - 1


def fits(ct, n):
    lo, hi = member_range(ct)
    return lo <= n <= hi


def tdiv(n, num, den):
    """n * num / den, rounded toward zero."""
    mag = abs(n) * num // den
    return -mag if n < 0 else mag


def scale_of(c):
    return c.scale if c.scale else 1


def divisor_of(c):
    return c.param if c.param else 1


# ---- the verdict of the compile (kpnp/kpnp.h: Scale, Angles in integer members, Float members, Other pairings,
# Narrow members) ----


def verdict_scaled(c):
    if c.ctype == CT_BYTES:
        return CANNOT_HOLD
    if c.ctype in (CT_F32, CT_F32_DEG):
        return CANNOT_HOLD if c.exact() else OK
    s, d = scale_of(c), divisor_of(c)
    if s != d and c.exact():
        return CANNOT_HOLD
    if c.name in RANGES:
        lo, hi = RANGES[c.name]
        if not (fits(c.ctype, lo * s) and fits(c.ctype, hi * s)):
            return CANNOT_HOLD
    return OK


def verdict_angle(c):
    if c.ctype in (CT_BYTES, CT_F32):
        return CANNOT_HOLD
    if c.ctype == CT_F32_DEG:
        return CANNOT_HOLD if c.exact() else OK
    width = INT_CTS[c.ctype][0]
    if not 1 <= c.scale <= width:
        return CANNOT_HOLD
    return CANNOT_HOLD if c.exact() and c.scale != c.param else OK


def verdict_plain(c, greatest):
    if c.ctype not in INT_CTS or c.scale != 0:
        return CANNOT_HOLD
    return OK if greatest is None or fits(c.ctype, greatest) else CANNOT_HOLD


def verdict(c):
    if c.form == 2:
        return OK if c.ctype == CT_BYTES and c.param <= c.capacity else CANNOT_HOLD
    if c.ctype == CT_BYTES:
        return CANNOT_HOLD
    if c.form == 1:
        if c.ctype in (CT_F32, CT_F32_DEG):
            return OK
        return CANNOT_HOLD if c.exact() else OK
    if c.enc in (0, 1, 2):
        return verdict_scaled(c)
    if c.enc == 3:
        return verdict_angle(c)
    if c.enc == 4:
        return verdict_plain(c, c.entries - 1 if c.entries else None)
    return verdict_plain(c, c.max_entities - 1 if c.client and c.max_entities else None)


# ---- the value into the member, and back ----


def wire_signed(v):
    return v - TWO64 if v >= 1 << 63 else v


def f32_value(bits):
    """The binary32 of the bits as an exact number; a value that is not finite is read as zero (7.3)."""
    f = struct.unpack("<f", struct.pack("<I", bits))[0]
    return Fraction(f) if math.isfinite(f) else Fraction(0)


def to_member(c):
    """(result, member value) of the wire value in the member."""
    v = c.value
    if c.form == 1:
        x = f32_value(v & 0xFFFFFFFF) * scale_of(c)
        n = int(x)  # int() truncates toward zero
    elif c.enc == 3:
        bits, scale = c.param, c.scale
        m = v % (1 << bits)
        r = m << (scale - bits) if scale >= bits else m >> (bits - scale)
        if INT_CTS[c.ctype][1] and r >= 1 << (scale - 1):
            r -= 1 << scale
        return OK, r
    elif c.enc in (4, 5):
        n = v
    else:
        n = v if c.enc == 0 else wire_signed(v)
        if scale_of(c) != divisor_of(c):
            n = tdiv(n, scale_of(c), divisor_of(c))
    return (OK, n) if fits(c.ctype, n) else (CANNOT_HOLD, None)


def from_member(c, x):
    """(result, wire value) of the member's value x."""
    if c.form == 1:
        # the integer over the scale as a binary32: the C code divides in binary64, so an operand that binary64
        # does not hold (above 2^53) is rounded there first, and the model does not say what comes of that
        if abs(x) > 1 << 53 or scale_of(c) > 1 << 53:
            return OK, UNCHECKED
        return OK, f32_bits(Fraction(x, scale_of(c)))
    if c.enc == 3:
        bits, scale = c.param, c.scale
        r = x % (1 << scale)
        return OK, (r << (bits - scale) if bits >= scale else r >> (scale - bits))
    if c.enc in (4, 5):
        # an index other than 0 ("none") at or beyond its table's entries reaches no client
        if x < 0 or (c.enc == 4 and x != 0 and x >= c.entries):
            return RANGE, None
        return OK, x
    n = x if scale_of(c) == divisor_of(c) else tdiv(x, divisor_of(c), scale_of(c))
    if c.enc == 0:
        res = (OK, n) if 0 <= n < TWO64 else (RANGE, None)
    else:
        res = (OK, n % TWO64) if -(1 << 63) <= n < 1 << 63 else (RANGE, None)
    if res[0] == OK and c.name in RANGES:
        # a value outside the registered range, min * d to max * d (RFC 7.4), reaches no client either
        lo, hi = RANGES[c.name]
        if not lo * divisor_of(c) <= n <= hi * divisor_of(c):
            return RANGE, None
    return res


def expect(c):
    r = verdict(c)
    out = f"C {r}"
    if r != OK or c.ctype not in INT_CTS or c.form == 2:
        return out
    res, x = to_member(c)
    out += f" T {res}"
    if res == OK:
        out += f" {1 if x < 0 else 0} {abs(x):x}"
        out += tail("F", *from_member(c, x))
    return out + tail("G", *from_member(c, member_of_bits(c.ctype, c.value)))


def tail(tag, res, wire):
    if res != OK:
        return f" {tag} {res}"
    return f" {tag} {res} " + ("*" if wire is UNCHECKED else f"{wire:x}")


def f32_bits(q):
    """The bits of the binary32 nearest to the exact quotient q (a Fraction), ties to even; q is far from overflow."""
    if q == 0:
        return 0
    sign = 0x80000000 if q < 0 else 0
    q = abs(q)
    e = q.numerator.bit_length() - q.denominator.bit_length()
    if Fraction(2) ** e > q:
        e -= 1
    elif q >= Fraction(2) ** (e + 1):
        e += 1
    e = max(e, -126)
    n = round(q / Fraction(2) ** (e - 23))  # a Fraction rounds half to even
    if n == 1 << 24:
        n >>= 1
        e += 1
    if n < 1 << 23:
        return sign | n  # subnormal
    return sign | ((e + 127) << 23) | (n - (1 << 23))


def same(got, want):
    """The line the C code printed against the one the model expects, where * is a value the model leaves open."""
    g, w = got.split(), want.split()
    return len(g) == len(w) and all(b in (a, "*") for a, b in zip(g, w, strict=False))


def member_of_bits(ct, bits):
    """The value of a member of the C type that holds the low bits of `bits`."""
    width, signed = INT_CTS[ct]
    x = bits % (1 << width)
    return x - (1 << width) if signed and x >> (width - 1) else x


# ---- the cases ----


def pick_value(rnd):
    kinds = rnd.randrange(8)
    if kinds == 0:
        return rnd.choice([0, 1, 2, 127, 128, 255, 256, 32767, 32768, 65535, 65536])
    if kinds == 1:
        return TWO64 - rnd.choice([1, 2, 3, 127, 128, 129, 255, 256, 32768, 32769])
    if kinds == 2:
        k = rnd.randrange(65)
        return ((1 << k) + rnd.choice([-1, 0, 1])) % TWO64
    if kinds == 3:
        return rnd.getrandbits(rnd.randrange(1, 65))
    if kinds == 4:
        return rnd.choice(
            [
                (1 << 63) - 1,
                1 << 63,
                (1 << 63) + 1,
                TWO64 - 1,
                (1 << 31) - 1,
                1 << 31,
                (1 << 32) - 1,
            ]
        )
    return rnd.getrandbits(64) >> rnd.randrange(0, 64)


def pick_scale(rnd, param):
    r = rnd.randrange(10)
    if r < 3:
        return param if param not in (0, 1) or rnd.random() < 0.5 else rnd.choice([0, 1])
    return rnd.choice(SCALES)


def any_member(rnd):
    return rnd.choice(list(INT_CTS) * 3 + [CT_F32, CT_F32_DEG, CT_BYTES])


def scaled_case(rnd):
    param = rnd.choice(PARAMS)
    name = rnd.choice(["xval"] * 4 + ["channel", "volume"])
    kind = rnd.choice([KIND_ENTITY, KIND_PLAYER, KIND_PLAYER, KIND_EVENT, KIND_INPUT])
    enc = rnd.randrange(3)
    if name == "channel":
        kind, enc, param = KIND_EVENT, 0, 0
    elif name == "volume":
        kind, enc, param = KIND_EVENT, 1, 255
    ct = any_member(rnd)
    return Case(
        kind=kind,
        name=name,
        enc=enc,
        param=param,
        flags=rnd.randrange(2),
        ctype=ct,
        scale=pick_scale(rnd, param) if ct in INT_CTS else 0,
        capacity=8 if ct == CT_BYTES else 0,
    )


def angle_case(rnd):
    bits = rnd.choice([8, 9, 12, 16, 24, 31, 32])
    ct = any_member(rnd)
    width = INT_CTS[ct][0] if ct in INT_CTS else 0
    scale = (
        rnd.choice(
            [
                bits,
                bits,
                1,
                7,
                8,
                16,
                32,
                63,
                64,
                0,
                width,
                width + 1,
                max(width - 1, 0),
            ]
        )
        if ct in INT_CTS
        else 0
    )
    return Case(
        kind=rnd.choice([KIND_ENTITY, KIND_PLAYER, KIND_INPUT]),
        enc=3,
        param=bits,
        flags=rnd.randrange(2),
        ctype=ct,
        scale=scale,
        capacity=8 if ct == CT_BYTES else 0,
    )


def index_case(rnd):
    ct = any_member(rnd)
    scale = rnd.choice([0, 0, 0, 0, 1, 8]) if ct in INT_CTS else 0
    return Case(
        kind=KIND_ENTITY,
        name="modelindex",
        enc=4,
        param=1,
        ctype=ct,
        scale=scale,
        entries=rnd.choice(ENTRIES),
        capacity=8 if ct == CT_BYTES else 0,
    )


def entity_case(rnd):
    ct = any_member(rnd)
    scale = rnd.choice([0, 0, 0, 0, 1, 8]) if ct in INT_CTS else 0
    return Case(
        kind=KIND_EVENT,
        name="entity",
        enc=5,
        ctype=ct,
        scale=scale,
        client=rnd.randrange(2),
        max_entities=rnd.choice(MAX_ENTITIES),
        capacity=8 if ct == CT_BYTES else 0,
    )


def float_case(rnd):
    ct = any_member(rnd)
    bits = rnd.choice(
        [
            0x3F800000,
            0x40200000,
            0xC0200000,
            0x00000001,
            0x007FFFFF,
            0x5F000000,
            0x5F800000,
            0x7F800000,
            0x7FC00000,
            0xFF800000,
            0x80000000,
            0x5F7FFFFF,
            0x7F7FFFFF,
            0xDF000000,
        ]
    )
    if rnd.randrange(3) == 0:
        bits = rnd.getrandbits(32)
    return Case(
        kind=rnd.choice([KIND_ENTITY, KIND_PLAYER, KIND_INPUT]),
        form=1,
        flags=rnd.randrange(2),
        ctype=ct,
        scale=rnd.choice(SCALES) if ct in INT_CTS else 0,
        value=bits,
        capacity=8 if ct == CT_BYTES else 0,
    )


def bytes_case(rnd):
    ct = rnd.choice([CT_BYTES, CT_BYTES, CT_U32, CT_F32])
    param = rnd.choice([0, 1, 15, 16, 17, 64])
    return Case(
        form=2,
        enc=rnd.randrange(2),
        param=param,
        ctype=ct,
        capacity=rnd.choice([1, 15, 16, 17, 64, 65]) if ct == CT_BYTES else 0,
    )


def cases(rnd):
    makers = (
        [scaled_case] * 12 + [angle_case] * 4 + [index_case] * 2 + [entity_case] * 2 + [float_case] * 2 + [bytes_case]
    )
    out = []
    for _ in range(20000):
        c = rnd.choice(makers)(rnd)
        if c.form == 0:
            c.value = pick_value(rnd)
        out.append(c)
    return out


def main():
    if len(sys.argv) != 2:
        print("usage: bind_cross.py <bind_cli>", file=sys.stderr)
        return 2
    todo = cases(random.Random(0x42494E44))
    text = "".join(c.line() + "\n" for c in todo)
    run = subprocess.run([sys.argv[1]], input=text.encode("ascii"), capture_output=True, check=False)
    if run.returncode != 0:
        print(run.stderr.decode("ascii", "replace"), file=sys.stderr)
        return 1
    lines = run.stdout.decode("ascii").splitlines()
    if len(lines) != len(todo):
        print(f"{len(lines)} lines for {len(todo)} cases", file=sys.stderr)
        return 1
    bad = 0
    held = 0
    refused = 0
    for c, got in zip(todo, lines, strict=False):
        want = expect(c)
        if got.startswith("C 0"):
            held += 1
        elif got.startswith("C -15"):
            refused += 1
        if not same(got.strip(), want):
            bad += 1
            if bad <= 20:
                print(
                    f"{c.line()}: got {got.strip()!r}, the rules say {want!r}",
                    file=sys.stderr,
                )
    print(f"{len(todo)} cases, {held} held, {refused} cannot hold, {bad} differ")
    return 1 if bad or held < 5000 or refused < 3000 else 0


if __name__ == "__main__":
    sys.exit(main())
