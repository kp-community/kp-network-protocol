# SPDX-License-Identifier: GPL-2.0-or-later
"""py.conv_cross: the float conversions of codec/kpnp_conv.h against exact rational arithmetic.

    python conv_cross.py <conv_cli>

Seeded random cases go through conv_cli: a wire value to a float member, and a float member (given as binary32 bits)
to a wire value, for form 0 fields of encodings 0 to 3 (and a few that are not convertible). The expected result is
worked out here from the rule of kpnp/kpnp.h, "Float members", with fractions.Fraction and Python integers only:
  to a float:   the exact quotient rounded to binary64 (the library's rule: by binary64 and then binary32; the true
                division of two Python integers is correctly rounded), then to the nearest binary32, ties to even,
                by code of its own (no struct rounding);
  from a float: the exact value of the bits times the divisor (an angle: times 2^bits, which must fit 64 bits, then
                over 360), cut toward zero; the integer must lie in the signed 64 bits (encodings 1 and 2) or in the
                unsigned ones (encoding 0, where a negative integer is out of range); an angle is taken modulo 2^bits.
"""

import math
import random
import struct
import subprocess
import sys
from fractions import Fraction

SEED = 20261221
CASES = 20000
M64 = 1 << 64

# The results and the C types of kpnp/types.h: KPNP_OK, KPNP_E_INVALID, KPNP_E_RANGE; KPNP_CT_F32, KPNP_CT_F32_DEG;
# and, for a ctype that is no float member, KPNP_CT_I8 and KPNP_CT_BYTES.
OK = 0
INVALID = -1
RANGE = -8
CT_I8 = 1
CT_F32 = 9
CT_F32_DEG = 10
CT_BYTES = 11

EDGES = [
    0,
    1,
    2,
    3,
    127,
    128,
    255,
    256,
    65535,
    (1 << 24) - 1,
    1 << 24,
    (1 << 24) + 1,
    (1 << 31) - 1,
    1 << 31,
    (1 << 32) - 1,
    1 << 32,
    (1 << 53) - 1,
    1 << 53,
    M64 - (1 << 63) - 1,
]
DIVISORS = [0, 1, 2, 4, 8, 64, 255, 1000, 8192, 1 << 32, M64 - 1]
BITS = [0, 7, 8, 9, 16, 24, 32, 33, 64]
FLOAT_EDGES = [
    0x00000000,
    0x80000000,
    0x00000001,
    0x80000001,
    0x3F800000,
    0xBF800000,
    0x3FC00000,
    0xBFC00000,
    0x7F7FFFFF,
    0xFF7FFFFF,
    0x5F000000,
    0xDF000000,
    0x5F800000,
    0xDF800000,
    0x43B40000,
    0x43B3FFFF,
    0x7F800000,
    0xFF800000,
    0x7FC00000,
    0xFFC00000,
    0x7F800001,
]


def round_to_f32(q):
    """The bits of the binary32 nearest to the rational q, ties to even (no overflow is reached here)."""
    if q == 0:
        return 0
    sign = 0x80000000 if q < 0 else 0
    q = abs(q)
    e = q.numerator.bit_length() - q.denominator.bit_length()
    if Fraction(2) ** e > q:
        e -= 1
    u = max(e, -126) - 23  # the exponent of one unit in the last place
    n = q / Fraction(2) ** u
    k = math.floor(n)
    rest = n - k
    if rest > Fraction(1, 2) or (rest == Fraction(1, 2) and k % 2 == 1):
        k += 1
    if k == 1 << 24:
        k = 1 << 23
        u += 1
    if k < 1 << 23:
        return sign | k  # subnormal
    return sign | ((u + 23 + 127) << 23) | (k - (1 << 23))


def value_of(bits):
    """The exact value of binary32 bits that are a number."""
    exp = (bits >> 23) & 0xFF
    frac = bits & 0x7FFFFF
    v = Fraction(frac, 1 << 149) if exp == 0 else Fraction(frac | 8388608) * Fraction(2) ** (exp - 150)
    return -v if bits >> 31 else v


def signed(x):
    return x - M64 if x >= 1 << 63 else x


def convertible(form, enc, param, ctype):
    if form != 0 or enc > 3 or ctype not in (CT_F32, CT_F32_DEG) or (enc == 3 and ctype != CT_F32_DEG):
        return False
    return enc != 3 or 8 <= param <= 32


def expect_to(form, enc, param, ctype, wire):
    if not convertible(form, enc, param, ctype):
        return f"{INVALID} -"
    if enc == 3:
        q = Fraction((wire % (1 << param)) * 360, 1 << param)
    elif enc in (1, 2):
        q = Fraction(signed(wire), param or 1)
    else:
        q = Fraction(wire, param or 1)
    return f"{OK} {round_to_f32(Fraction(q.numerator / q.denominator)):08x}"


def expect_from(form, enc, param, ctype, bits):
    if not convertible(form, enc, param, ctype):
        return f"{INVALID} -"
    if bits & 0x7F800000 == 0x7F800000:
        return f"{RANGE} -"
    x = value_of(bits)
    if enc == 3:
        if abs(math.trunc(x * (1 << param))) >= M64:
            return f"{RANGE} -"
        return f"{OK} {math.trunc(x * (1 << param) / 360) % (1 << param)}"
    t = math.trunc(x * (param or 1))
    if abs(t) >= M64:
        return f"{RANGE} -"
    if enc == 0:
        return f"{RANGE} -" if t < 0 else f"{OK} {t}"
    if not -(1 << 63) <= t < 1 << 63:
        return f"{RANGE} -"
    return f"{OK} {t % M64}"


def shape(rng):
    r = rng.random()
    form = 1 if r < 0.05 else (2 if r < 0.07 else 0)
    enc = rng.choice([0, 0, 1, 1, 2, 2, 3, 3, 3, 4, 5])
    param = rng.choice(BITS if enc == 3 else DIVISORS)
    ctype = rng.choice([CT_F32_DEG, CT_F32_DEG, CT_F32, CT_F32, CT_F32, CT_I8, CT_BYTES])
    return form, enc, param, ctype


def wire_value(rng, enc):
    r = rng.random()
    if r < 0.3:
        return rng.choice(EDGES)
    if r < 0.5:
        return (M64 - rng.randrange(0, 70000)) % M64 if enc in (1, 2) else rng.randrange(0, 70000)
    return rng.getrandbits(rng.choice([8, 16, 24, 32, 48]))


def float_bits(rng, enc, param):
    r = rng.random()
    if r < 0.12:
        return rng.choice(FLOAT_EDGES)
    if r < 0.25:
        return rng.getrandbits(32)
    if r < 0.4:
        return struct.unpack("<I", struct.pack("<f", rng.uniform(-1.0, 1.0) * 10.0 ** rng.randrange(-3, 20)))[0]
    # Near a step: k / scale for a small k, nudged by one unit in the last place or not at all.
    scale = (1 << min(param, 32)) / 360.0 if enc == 3 else float(param or 1)
    base = rng.randrange(-100000, 100000) / scale
    bits = struct.unpack("<I", struct.pack("<f", base))[0]
    return (bits + rng.choice([-2, -1, 0, 0, 1, 2])) & 0xFFFFFFFF


def main():
    rng = random.Random(SEED)
    lines = []
    wants = []
    for n in range(CASES):
        form, enc, param, ctype = shape(rng)
        if n % 2 == 0:
            wire = wire_value(rng, enc)
            lines.append(f"T {form} {enc} {param} {ctype} {wire}")
            wants.append(expect_to(form, enc, param, ctype, wire))
        else:
            bits = float_bits(rng, enc, param)
            lines.append(f"F {form} {enc} {param} {ctype} {bits:08x}")
            wants.append(expect_from(form, enc, param, ctype, bits))
    done = subprocess.run([sys.argv[1]], input="\n".join(lines) + "\n", capture_output=True, text=True, timeout=50)
    if done.returncode != 0:
        print(done.stderr)
        return 1
    got = done.stdout.splitlines()
    if len(got) != len(lines):
        print(f"conv_cross: {len(got)} answers for {len(lines)} cases")
        return 1
    bad = 0
    for line, want, have in zip(lines, wants, got, strict=False):
        if want != have:
            bad += 1
            if bad <= 20:
                print(f"{line}\n  want {want}\n  have {have}")
    print(f"conv_cross: {len(lines)} cases, {bad} differ")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
