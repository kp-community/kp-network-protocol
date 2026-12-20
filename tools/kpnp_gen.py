# SPDX-License-Identifier: GPL-2.0-or-later
"""Seeded generators of valid protocol values, for differential fuzzing of two codecs.

    python tools/kpnp_gen.py list
    python tools/kpnp_gen.py show KIND[/TYPE] [--seed N]

The differential driver (tools/kpnp_diff.py --gen) is the self-test of these generators: it encodes every tree with
both testees, compares the bytes, decodes them and checks that each answer is what the tree says. The interface it
calls:

    kinds() -> [(kind, type)]               every kind the generators cover; type is None for a kind without one
    generate(kind, type, rng, setup=None)   one value tree, valid by the RFC, drawn from the random.Random rng
    make_setup(rng) -> Setup                 a context of declarations for the record kinds
    NEEDS_SETUP                              the (kind, type) pairs whose trees are valid only in a setup
    start_params(base) -> [(path, Lit)]      the parameters of the `start` request for a snapshot base

A tree is the value tree of vectors/README.md: dicts and lists whose leaves are kpnp_vecfmt.Lit literals, holding
the INPUT paths of the kind (an encoder reads only these), or, for a kind that is only decoded, the one path `bytes`.
It is a Tree, a dict with attributes the driver needs besides the paths:

    kind, type   what was generated
    outcome      None (the bytes are read and the answer is `ok`) or "skip": a message of a type the receiver skips,
                 which a decoder answers `reject skip` (vectors/README.md, outcomes)
    mode         "both" (encode the tree, decode the bytes, compare), "decode" (the tree is {"bytes": ...}: decode
                 it with each testee and compare the answers) or "encode" (connect/refusal: encode with each testee
                 and compare the bytes)
    side, place  the `from=` and `in=` words of the requests ("client"/"server", "D"/"S0"/"S1"; None for none)
    conn         the `conn` parameter of a datagram decode (a Lit), else None
    start        the `start` block of a record vector as a tree (prev, start_class, start/<field>), else None
    base         the base snapshot of a SNAP as {"player": (class, row) or None, "entities": {n: (class, row)}}:
                 the driver sends start_params(base) in a `start` request before the SNAP is encoded or decoded
    setup        the Setup the tree is valid in; the driver resets the testees and replays setup.replay() first

A Setup holds limits (name -> number), the level serial, tables, classes, baselines and `declarations`, the ordered
(type, tree) pairs of TABLEDEF, TABLESET, CLASSDEF and BASELINE bodies: the driver encodes each with a testee
and sends the bytes as `declare <TYPE>` to every testee. The trees that generate() returns for the record, SNAP,
EVENT, INPUT, CEVENT, BASELINE, CLASSDEF, TABLEDEF and TABLESET kinds are valid in the setup they carry; a tree
generated with setup None carries a setup of its own. The generators are written from the RFC (Draft -09) and
vectors/README.md alone. Classes mix fields of the party's own names (an upper-case prefix, unknown to the
registry) with fields that carry registered names, declared as their registry type allows, with the registry's
defaults and ranges for the sound event; the values obey every range and limit the text states. A class can also
declare a field of an encoding or a class of a kind that this document does not define: no record carries such a
field, since nothing says what its value means.

A seed makes a run reproducible: the same seed, kind and call order give the same trees.
"""

import argparse
import os
import random
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import kpnp_vecfmt as vf  # the literals and the tree insert of the vector format
import kpnp_vectors as kv  # the walk of a tree and the start request of a snapshot

Lit = vf.Lit
U64 = (1 << 64) - 1
KINDS = (
    [("value", t) for t in ("varint", "zigzag", "bits", "run", "string", "name")]
    + [("datagram", None), ("message", None)]
    + [
        ("body", t)
        for t in [
            "HELLO",
            "PARAM",
            "CLOSE",
            "STREAM",
            "LEVEL",
            "MANIFEST",
            "TABLEDEF",
            "TABLESET",
            "CLASSDEF",
            "BASELINE",
            "READY",
            "ENTER",
            "LEGACY",
            "GAMEDATA",
            "COMMAND",
            "USERINFO",
            "FILEREQ",
            "FILEDATA",
            "SNAP",
            "EVENT",
            "INPUT",
            "CEVENT",
        ]
    ]
    + [("record", t) for t in ("entity", "player", "event", "cevent", "command", "baseline")]
    + [("connect", t) for t in ("request", "split", "answer", "refusal")]
    + [("stuffed", None), ("unit", "legacy"), ("unit", "gamedata"), ("demo", None)]
)
NAME_FIRST = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"
NAME_CHARS = NAME_FIRST + "0123456789_."
UPPER = "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
UPPER_DIGIT = UPPER + "0123456789"
GAME_CHARS = NAME_FIRST + "0123456789_-"
PATH_CHARS = NAME_FIRST + "0123456789_-"


# ---- literals ------------------------------------------------------------------------------------------------------


def u(n):
    return Lit("u", n)


def s(n):
    return Lit("s", n)


def hx(data):
    return Lit("hex", bytes(data))


def st(data):
    return Lit("str", bytes(data))


def f32(bits):
    return Lit("f32", bits)


def bitset(members):
    return Lit("set", tuple(sorted(members)))


class Tree(dict):
    """A value tree and what the driver needs besides it (the module docstring)."""

    kind = type = side = place = conn = start = base = setup = outcome = None
    mode = "both"

    def __deepcopy__(self, memo):
        """A copy of the paths (the literals are immutable and shared); the setup, base and start block are shared
        too, as no shrink changes them. copy.deepcopy of a 255-field class made a driver's shrink take an hour."""
        other = Tree(copy_nodes(self))
        other.__dict__.update(self.__dict__)
        return other


def copy_nodes(node):
    """A copy of the dicts and lists of a tree, sharing its literals."""
    if isinstance(node, dict):
        return {key: copy_nodes(value) for key, value in node.items()}
    if isinstance(node, list):
        return [copy_nodes(value) for value in node]
    return node


def build(pairs):
    tree = Tree()
    for path, lit in pairs:
        vf.insert(tree, path, lit, 0)
    return tree


# ---- the wire, for the bytes a tree cannot hold (messages, demos, units, connect text) -----------------------------


def varint(n):
    out = bytearray()
    while n >= 0x80:
        out.append((n & 0x7F) | 0x80)
        n >>= 7
    out.append(n)
    return bytes(out)


def zigzag(n):
    return varint(((n << 1) ^ (n >> 63)) & U64)


def string(data):
    return varint(len(data)) + bytes(data)


def message(mtype, body):
    return varint(mtype) + varint(len(body)) + bytes(body)


# ---- random values -------------------------------------------------------------------------------------------------


def rand_uint(rng, maxbits=64):
    """An unsigned number, with every magnitude from zero to maxbits bits likely, and the edges."""
    r = rng.random()
    if r < 0.08:
        return 0
    if r < 0.12:
        return (1 << maxbits) - 1
    return rng.getrandbits(rng.randint(1, maxbits))


def rand_sint(rng, maxbits=63):
    magnitude = rand_uint(rng, maxbits)
    return -magnitude if magnitude and rng.random() < 0.5 else magnitude


def rand_bytes(rng, low, high, nonzero=False):
    n = rng.choice((low, high, rng.randint(low, high), rng.randint(low, min(high, low + 12))))
    data = bytearray(rng.randbytes(n))
    if nonzero:
        for i, b in enumerate(data):
            if b == 0:
                data[i] = rng.randint(1, 255)
    return bytes(data)


def rand_text(rng, low, high):
    """Text for people: mostly printable ASCII, sometimes UTF-8 or any byte but zero (a string is never zero)."""
    r = rng.random()
    if r < 0.6:
        return bytes(rng.choice(range(0x20, 0x7F)) for _ in range(rng.randint(low, high)))
    if r < 0.8:
        text = "".join(rng.choice("aé€zß語 -") for _ in range(rng.randint(low, high)))
        return text.encode("utf-8")[:high] if text.encode("utf-8")[:high] else b"x" * low
    return rand_bytes(rng, low, high, nonzero=True)


def rand_name(rng, upper_prefix=True, high=20):
    """A name of Section 6.1 (1 to 63 bytes, a letter first, then A-Z a-z 0-9 _ .); a prefix of the party's own
    (Section 7.4) when upper_prefix, so that the registry knows nothing of it."""
    body = "".join(rng.choice(NAME_CHARS) for _ in range(rng.randint(0, high)))
    return ("TST_" + body if upper_prefix else rng.choice(NAME_FIRST) + body)[:63].encode("ascii")


def distinct_name(rng, used, prefix="TST_", high=12):
    while True:
        name = (prefix + "".join(rng.choice(NAME_CHARS) for _ in range(rng.randint(1, high))))[:63].encode("ascii")
        if name.lower() not in used:
            used.add(name.lower())
            return name


def finite_f32(rng):
    """The bits of a finite binary32 that is not negative zero."""
    r = rng.random()
    if r < 0.1:
        return 0
    if r < 0.4:
        value = rng.randint(-1000, 1000) / rng.choice((1, 2, 4, 8))
        return struct.unpack("<I", struct.pack("<f", value))[0]
    while True:
        bits = rng.getrandbits(32)
        if (bits >> 23) & 0xFF != 0xFF and bits != 0x80000000:
            return bits


def any_f32(rng, nonfinite):
    """The bits of a binary32: now and then negative zero, and (when asked) infinity or a not-a-number."""
    r = rng.random()
    if nonfinite and r < 0.15:
        return (rng.getrandbits(1) << 31) | (0xFF << 23) | rng.choice((0, 1, 1 << 22, rng.getrandbits(23)))
    if r < 0.25:
        return 0x80000000
    return finite_f32(rng)


def eighths_f32(rng, low, high):
    """The bits of a multiple of 1/64 from low to high (so that adding a default of 1 loses nothing)."""
    return struct.unpack("<I", struct.pack("<f", rng.randint(int(low * 64), int(high * 64)) / 64))[0]


# ---- the setup: tables, classes and baselines ----------------------------------------------------------------------


KNOWN_ENCODINGS = {(0, 0), (0, 1), (0, 2), (0, 3), (0, 4), (0, 5), (1, 0), (2, 0), (2, 1)}
ONE_BITS = 0x3F800000  # 1.0 as binary32


class Field:
    """One declared field. default: the registry's default (an event class); bounds: the range the generator draws a
    registered field's value from (the registry's own range for volume and channel)."""

    def __init__(self, name, form, enc, param, flags, default=None, bounds=None, registered=False):
        self.name, self.form, self.enc, self.param, self.flags = name, form, enc, param, flags
        self.default, self.bounds, self.registered = default, bounds, registered
        self.exact = False  # set by the class: a field of an input class, or one with flags bit 0

    @property
    def known(self):
        return (self.form, self.enc) in KNOWN_ENCODINGS

    def zero(self):
        if self.form == 1:
            return f32(0)
        if self.form == 2:
            return hx(b"")
        return s(0) if self.enc in (1, 2, 3) else u(0)

    def start(self):
        """The start value in an event record: the registry's default added to zero (Section 7.4)."""
        if self.default is None:
            return self.zero()
        if self.form == 1:
            return f32(ONE_BITS)
        value = self.default * (self.param or 1)
        return s(value) if self.enc in (1, 2) else u(value)


class Class:
    def __init__(self, number, kind, name, rate, fields):
        self.number, self.kind, self.name, self.rate, self.fields = number, kind, name, rate, fields
        for f in fields:
            f.exact = kind == 4 or bool(f.flags & 1)

    def full_row(self, row):
        return {f.name: row.get(f.name, f.zero()) for f in self.fields}

    def start_row(self):
        """What an event record of this class starts from: zero, and the registered defaults."""
        return {f.name: f.start() for f in self.fields}


class Table:
    def __init__(self, number, name, entries, length):
        self.number, self.name, self.entries, self.length = number, name, entries, length


def limit_of(setup, name, default):
    return setup.limits.get(name, default)


class Setup:
    """The context a record is read in: limits, the level, tables, classes and baselines, and the declarations that
    make it (module docstring)."""

    def __init__(self):
        self.limits = {}
        self.level = 1
        self.tables = {}
        self.classes = {}
        self.baselines = {}  # entity -> (class number, row)
        self.declarations = []  # (TYPE, Tree) in the order they are declared

    @property
    def max_entities(self):
        return limit_of(self, "max_entities", 2048)

    def of_kind(self, kind):
        return [c for c in self.classes.values() if c.kind == kind]

    def replay(self):
        """The requests that bring a testee to this setup, as (op, params) pairs before the declarations."""
        ops = [("reset", []), ("level", [("serial", u(self.level))])]
        if self.limits:
            ops.insert(1, ("limits", [(n, u(v)) for n, v in sorted(self.limits.items())]))
        return ops

    def used_names(self):
        names = {c.name.lower() for c in self.classes.values()} | {t.name.lower() for t in self.tables.values()}
        return names


# ---- values of fields ----------------------------------------------------------------------------------------------


def registered_value(rng, f):
    """A value in the range of a registered field with a default or bounds, as the row holds it (the default
    already added)."""
    low, high = f.bounds
    if f.form == 1:
        return f32(eighths_f32(rng, low, high))
    d = f.param or 1
    value = rng.choice((low * d, high * d, rng.randint(low * d, high * d)))
    return s(value) if f.enc in (1, 2) else u(value)


def field_value(rng, setup, f):
    """A value valid for the field, as the literal a row holds (Section 7.3)."""
    form, enc = f.form, f.enc
    if f.bounds is not None:
        return registered_value(rng, f)
    if form == 1:
        return f32(any_f32(rng, nonfinite=f.exact and not f.registered))
    if form == 2:
        length = rng.choice((0, f.param, rng.randint(0, f.param), rng.randint(0, min(f.param, 8))))
        return hx(rand_bytes(rng, length, length, nonzero=enc == 1))
    if enc == 0:
        return u(rand_uint(rng))
    if enc in (1, 2):
        return s(rand_sint(rng))
    if enc == 3:
        return s(rng.choice((0, (1 << f.param) - 1, 1 << (f.param - 1), rng.getrandbits(f.param))))
    if enc == 4:
        entries = setup.tables[f.param].entries
        return u(rng.choice((0, entries - 1, rng.randint(0, entries - 1))))
    return u(rng.choice((0, setup.max_entities - 1, rng.randint(0, setup.max_entities - 1))))


def pick_head(rng, fields):
    """The field numbers whose head bit is set: of the fields whose encoding is known."""
    mode = rng.choice((0, 0.15, 0.4, 0.7, 1.0))
    return [i for i, f in enumerate(fields) if f.known and rng.random() < mode]


def change_row(rng, setup, cls, start):
    """Chooses the fields a record carries: returns (head field numbers, listed row, full new row). `start` is a
    full row; a carried value differs from the start, or (now and then) equals it and is then not listed."""
    head = pick_head(rng, cls.fields)
    new = dict(start)
    listed = {}
    for i in head:
        f = cls.fields[i]
        value = field_value(rng, setup, f)
        if rng.random() < 0.15:
            value = start[f.name]
        new[f.name] = value
        if value != start[f.name]:
            listed[f.name] = value
    return head, listed, new


def random_row(rng, setup, cls):
    """A row of valid values (a base or a baseline): the fields of an encoding that is known, the others left out."""
    p = rng.choice((0.3, 0.6, 1.0))
    return {f.name: (field_value(rng, setup, f) if rng.random() < p else f.zero()) for f in cls.fields if f.known}


def head_set(head, extra=()):
    return bitset([2 + i for i in head] + list(extra))


def row_pairs(prefix, listed):
    return [(f"{prefix}row/{name.decode('ascii')}", lit) for name, lit in listed.items()]


# ---- classes and tables --------------------------------------------------------------------------------------------

FORM_ENCS = ((0, 0, 4), (0, 1, 3), (0, 2, 3), (0, 3, 2), (0, 4, 2), (0, 5, 1), (1, 0, 2), (2, 0, 2), (2, 1, 2))
# The registered names, by the kind of class, with the type each is declared as (Section 16). The field "event" of
# an entity class is left out: its start value is special.
REGISTRY = {
    1: [
        *[(n, "real") for n in ("origin.x", "origin.y", "origin.z", "scale")],
        *[(n, "angle") for n in ("angles.x", "angles.y")],
        *[(n, "integer") for n in ("frame", "skinnum", "solid")],
        ("modelindex", "index:kp.models"),
        ("sound", "index:kp.sounds"),
    ],
    2: [
        *[(n, "real") for n in ("pm.origin.x", "pm.origin.y", "fov", "viewoffset.x")],
        *[(n, "angle") for n in ("viewangles.y", "pm.delta_angles.x")],
        *[(n, "integer") for n in ("gunframe", "stats.0", "pm.type")],
        ("gunindex", "index:kp.models"),
    ],
    3: [
        ("index", "index:kp.sounds"),
        ("entity", "entity"),
        ("channel", "channel"),
        ("flags", "integer"),
        *[(n, "real") for n in ("origin.x", "origin.y", "origin.z", "offset")],
        ("volume", "volume"),
        ("attenuation", "attenuation"),
    ],
    4: [
        *[(n, "integer") for n in ("msec", "forwardmove", "sidemove", "buttons", "impulse")],
        ("angles.y", "angle"),
    ],
}


def table_numbered(setup, name):
    return next(t.number for t in setup.tables.values() if t.name == name)


def gen_registered(rng, setup, name, kind):
    """A field with a registered name, declared in a way its type allows (Section 7.4)."""
    typ = dict(REGISTRY[kind])[name.decode("ascii")]
    flags = rng.choice((0, 1, 2)) | (1 if name.startswith(b"pm.") else 0)  # a server sets bit 0 on every pm. field
    if typ.startswith("index:"):
        return Field(name, 0, 4, table_numbered(setup, typ[6:].encode("ascii")), flags, registered=True)
    if typ == "entity":
        return Field(name, 0, 5, 0, flags, registered=True)
    if typ == "angle" and rng.random() < 0.7:
        return Field(name, 0, 3, rng.choice((8, 16, 32, rng.randint(8, 32))), flags, registered=True)
    divisor = rng.choice((0, 0, 1, 8, 100, 255))
    if typ in ("integer", "channel"):
        divisor = 0  # an integer field with a divisor is a protocol error
    use_float = typ in ("real", "angle", "volume", "attenuation") and rng.random() < 0.4
    if use_float:
        form, enc, param = 1, 0, 0
    else:
        form, enc, param = (
            0,
            rng.choice((0, 1, 2) if typ in ("real", "angle", "integer", "channel") else (0, 1)),
            divisor,
        )
    if typ == "volume":
        return Field(name, form, enc, param, flags, default=1, bounds=(0, 1), registered=True)
    if typ == "attenuation":
        return Field(name, form, enc, param, flags, default=1, bounds=(0, 4), registered=True)
    if typ == "channel":
        return Field(name, form, enc, param, flags, bounds=(0, 7), registered=True)
    return Field(name, form, enc, param, flags, registered=True)


def gen_field(rng, setup, used):
    if rng.random() < 0.06:  # an encoding this document does not define: a receiver steps over its value by its form
        form = rng.choice((0, 0, 1, 2))
        enc = {0: rng.randint(6, 40), 1: rng.randint(1, 9), 2: rng.randint(2, 9)}[form]
        param = rng.choice((0, 1, 255, rng.getrandbits(32)))
        return Field(distinct_name(rng, used, high=10), form, enc, param, rng.randint(0, 255))
    choices = [(f, e, w) for f, e, w in FORM_ENCS if not (e == 4 and f == 0 and not setup.tables)]
    form, enc, _ = rng.choices(choices, weights=[w for _, _, w in choices])[0]
    param = 0
    if form == 0 and enc in (0, 1, 2):
        param = rng.choice((0, 0, 1, 8, 255, rng.randint(1, 1000), rng.getrandbits(32)))
    elif enc == 3 and form == 0:
        param = rng.choice((8, 16, 32, rng.randint(8, 32)))
    elif form == 0 and enc == 4:
        param = rng.choice(sorted(setup.tables))
    elif form == 2:
        param = rng.choice((0, 1, 8, 16, 63, 255, rng.randint(0, 300)))
    return Field(distinct_name(rng, used, high=10), form, enc, param, rng.choice((0, 0, 1, 1, rng.randint(0, 255))))


def gen_class(rng, setup, number, kind, name):
    count = rng.choice((0, 1, 2, 3, 5, 8, rng.randint(0, 32), rng.randint(1, 32), 32))
    if rng.random() < 0.04:
        count = rng.choice((33, 64, 100, 255))
    used = set()
    fields = []
    if kind in REGISTRY and rng.random() < 0.7:
        names = REGISTRY[kind]
        fields = [
            gen_registered(rng, setup, n.encode("ascii"), kind)
            for n, _ in rng.sample(names, rng.randint(1, len(names)))
        ]
    fields += [gen_field(rng, setup, used) for _ in range(max(0, count - len(fields)))]
    rate = rng.randint(1, 1000) if kind == 5 else (rng.randint(1, 1000) if rng.random() < 0.1 else 0)
    return Class(number, kind, name, rate, fields[:255])


def classdef_tree(cls):
    pairs = [
        ("class", u(cls.number)),
        ("kind", u(cls.kind)),
        ("name", st(cls.name)),
        ("rate", u(cls.rate)),
    ]
    for i, f in enumerate(cls.fields):
        pairs += [
            (f"fields/{i}/name", st(f.name)),
            (f"fields/{i}/form", u(f.form)),
            (f"fields/{i}/enc", u(f.enc)),
            (f"fields/{i}/param", u(f.param)),
            (f"fields/{i}/flags", u(f.flags)),
        ]
    return build(pairs)


def tabledef_tree(t):
    return build([("table", u(t.number)), ("name", st(t.name)), ("entries", u(t.entries)), ("length", u(t.length))])


def tableset_value(rng, t):
    return rand_bytes(rng, 0, min(t.length, 40), nonzero=True)[: t.length]


def tableset_tree(t, index, value):
    return build([("table", u(t.number)), ("index", u(index)), ("value", st(value))])


def new_number(rng, used, high=65535):
    while True:
        n = rng.choice((rng.randint(1, 20), rng.randint(1, high)))
        if n not in used:
            return n


def baseline_tree(entity, cls, head, listed):
    pairs = [("entity", u(entity)), ("class", u(cls.number)), ("head", head_set(head))]
    return build(pairs + row_pairs("", listed))


def gen_tables(rng, setup):
    used = set()
    for name in (b"kp.models", b"kp.sounds"):  # the tables the registered index fields name
        table = Table(new_number(rng, setup.tables), name, rng.choice((2, 8, 20, 64)), rng.choice((15, 63, 255)))
        setup.tables[table.number] = table
        setup.declarations.append(("TABLEDEF", tabledef_tree(table)))
    for _ in range(rng.choice((0, 0, 1, 2, 3))):
        table = Table(
            new_number(rng, setup.tables),
            distinct_name(rng, used),
            rng.choice((1, 2, 8, rng.randint(1, 64), rng.randint(1, 300))),
            rng.choice((0, 1, 15, 63, 255, rng.randint(0, 100))),
        )
        setup.tables[table.number] = table
        setup.declarations.append(("TABLEDEF", tabledef_tree(table)))
    for table in setup.tables.values():
        for _ in range(rng.randint(0, 3)):
            index = rng.randint(0, table.entries - 1)
            setup.declarations.append(("TABLESET", tableset_tree(table, index, tableset_value(rng, table))))


def gen_classes(rng, setup):
    used = setup.used_names()
    plan = [4] + [2] * rng.randint(1, 2) + [1] * rng.randint(1, 3) + [3] * rng.randint(1, 3) + [5] * rng.randint(1, 2)
    plan += [rng.randint(6, 40) for _ in range(rng.choice((0, 0, 1, 2)))]  # a kind this document does not define
    for kind in plan:
        number = new_number(rng, setup.classes)
        name = distinct_name(rng, used, prefix="TST_C")
        cls = gen_class(rng, setup, number, kind, name)
        setup.classes[number] = cls
        setup.declarations.append(("CLASSDEF", classdef_tree(cls)))


def gen_baselines(rng, setup):
    entity_classes = setup.of_kind(1)
    for _ in range(rng.randint(0, 4)):
        entity = rng.choice((rng.randint(1, 30), rng.randint(1, setup.max_entities - 1)))
        if entity in setup.baselines:
            continue
        cls = rng.choice(entity_classes)
        row = random_row(rng, setup, cls)
        head = [i for i, f in enumerate(cls.fields) if row.get(f.name, f.zero()) != f.zero()]
        listed = {f.name: row[f.name] for f in cls.fields if row.get(f.name, f.zero()) != f.zero()}
        setup.baselines[entity] = (cls.number, row)
        setup.declarations.append(("BASELINE", baseline_tree(entity, cls, head, listed)))


def make_setup(rng):
    """A random setup: tables, classes of every kind (one input class), and baselines for some entities."""
    setup = Setup()
    if rng.random() < 0.3:
        setup.limits["max_entities"] = rng.choice((64, 256, 2048, 4096, rng.randint(40, 5000)))
    setup.level = rng.choice((1, 1, 1, 2, rng.randint(1, 9)))
    gen_tables(rng, setup)
    gen_classes(rng, setup)
    gen_baselines(rng, setup)
    return setup


# ---- records ---------------------------------------------------------------------------------------------------


def start_block(prev=None, start_class=None, row=None):
    pairs = []
    if prev is not None:
        pairs.append(("prev", u(prev)))
    if start_class is not None:
        pairs.append(("start_class", u(start_class)))
    for name, lit in (row or {}).items():
        pairs.append((f"start/{name.decode('ascii')}", lit))
    return build(pairs) if pairs else None


def nonzero_row(cls, row):
    return {f.name: row[f.name] for f in cls.fields if row.get(f.name, f.zero()) != f.zero()}


class EntityRecord:
    """One entity record of a part and what it needs of its context."""

    def __init__(self, pairs, number, start_class=None, start_row=None):
        self.pairs, self.number = pairs, number
        self.start_class, self.start_row = start_class, start_row  # the base's entry, when the record has no ref


def gen_entity_record(rng, setup, base_entities, number, step):
    """An entity record for `number` after `step`; base_entities is the base's {n: (class, row)} (empty: no base)."""
    pairs = [("step", u(step))]
    held = base_entities.get(number)
    baseline = setup.baselines.get(number)
    options = ["zero"] + (["baseline"] if baseline else []) + (["base", "base", "remove"] if held else [])
    choice = rng.choice(options)
    if choice == "remove":
        return EntityRecord([*pairs, ("head", bitset([0]))], number, held[0], None)
    if choice == "base":
        cls = setup.classes[held[0]]
        start = cls.full_row(held[1])
        head, listed, _ = change_row(rng, setup, cls, start)
        return EntityRecord([*pairs, ("head", head_set(head)), *row_pairs("", listed)], number, held[0], start)
    if choice == "baseline":
        cls = setup.classes[baseline[0]]
        ref, start = 2 * cls.number + 1, cls.full_row(baseline[1])
    else:
        cls = rng.choice(setup.of_kind(1))
        ref, start = 2 * cls.number, {f.name: f.zero() for f in cls.fields}
    head, listed, _ = change_row(rng, setup, cls, start)
    pairs += [("head", head_set(head, [1])), ("ref", u(ref)), ("class", u(cls.number))]
    return EntityRecord(pairs + row_pairs("", listed), number, None, None)


def pick_numbers(rng, setup, base_entities, count):
    """Rising entity numbers: some the base holds, some with a baseline, some new."""
    top = setup.max_entities - 1
    pool = set()
    for _ in range(count):
        r = rng.random()
        if r < 0.6 and base_entities:
            pool.add(rng.choice(sorted(base_entities)))
        elif r < 0.75 and setup.baselines:
            pool.add(rng.choice(sorted(setup.baselines)))
        else:
            pool.add(rng.choice((rng.randint(1, min(top, 40)), rng.randint(1, top), top)))
    return sorted(pool)


def gen_entities(rng, setup, base_entities, count, prev=0):
    records, last = [], prev
    for number in pick_numbers(rng, setup, base_entities, count):
        records.append(gen_entity_record(rng, setup, base_entities, number, number - last))
        last = number
    return records


def gen_base(rng, setup, with_player=True):
    """A random base snapshot: {"player": (class, row), "entities": {n: (class, row)}}."""
    entities = {}
    for _ in range(rng.randint(0, 8)):
        number = rng.choice((rng.randint(1, 40), rng.randint(1, setup.max_entities - 1)))
        cls = rng.choice(setup.of_kind(1))
        entities[number] = (cls.number, random_row(rng, setup, cls))
    player = None
    if with_player:
        cls = rng.choice(setup.of_kind(2))
        player = (cls.number, random_row(rng, setup, cls))
    return {"player": player, "entities": entities}


def start_params(base):
    """The parameters of the `start` request for a snapshot base (the driver's own function, over text field names)."""
    if base is None:
        return []
    named = {"player": None, "entities": {}}
    if base["player"]:
        named["player"] = (base["player"][0], {n.decode("ascii"): v for n, v in base["player"][1].items()})
    for number, (cls, row) in base["entities"].items():
        named["entities"][number] = (cls, {n.decode("ascii"): v for n, v in row.items()})
    return kv.start_params(named)


def gen_player_record(rng, setup, base):
    """The pairs of a player record (prefix applied by the caller) and its start (class, row) when it has no ref."""
    held = base["player"] if base else None
    if held and rng.random() < 0.5:
        cls = setup.classes[held[0]]
        start = cls.full_row(held[1])
        head, listed, _ = change_row(rng, setup, cls, start)
        return [("head", head_set(head)), *row_pairs("", listed)], held[0], start
    cls = rng.choice(setup.of_kind(2))
    start = {f.name: f.zero() for f in cls.fields}
    head, listed, _ = change_row(rng, setup, cls, start)
    pairs = [("head", head_set(head, [1])), ("ref", u(2 * cls.number)), ("class", u(cls.number))]
    return pairs + row_pairs("", listed), None, None


def ensure_setup(rng, setup):
    return setup if setup is not None else make_setup(rng)


def new_tree(kind, mtype, side=None, place=None, mode="both", setup=None):
    tree = Tree()
    tree.kind, tree.type, tree.side, tree.place, tree.mode, tree.setup = kind, mtype, side, place, mode, setup
    return tree


def finish(tree, pairs):
    for path, lit in pairs:
        vf.insert(tree, path, lit, 0)
    return tree


def gen_rec_entity(rng, setup):
    base = gen_base(rng, setup, with_player=False)["entities"] if rng.random() < 0.7 else {}
    top = setup.max_entities - 1
    prev = rng.choice((0, 0, rng.randint(0, min(60, top - 1))))
    number = rng.choice([n for n in pick_numbers(rng, setup, base, 3) if n > prev] or [prev + 1])
    rec = gen_entity_record(rng, setup, base, number, number - prev)
    tree = finish(new_tree("record", "entity", "server", setup=setup), rec.pairs)
    row = rec.start_row and nonzero_row(setup.classes[rec.start_class], rec.start_row)
    tree.start = start_block(prev, rec.start_class, row)
    return tree


def gen_rec_player(rng, setup):
    base = gen_base(rng, setup)
    pairs, start_class, start_row = gen_player_record(rng, setup, base)
    tree = finish(new_tree("record", "player", "server", setup=setup), pairs)
    if start_class is not None:
        tree.start = start_block(None, start_class, nonzero_row(setup.classes[start_class], start_row))
    return tree


def gen_event_records(rng, setup, prefix, with_cmd, count, kind):
    pairs = []
    classes = setup.of_kind(kind)
    for i in range(count):
        cls = rng.choice(classes)
        start = cls.start_row() if kind == 3 else {f.name: f.zero() for f in cls.fields}
        head, listed, _ = change_row(rng, setup, cls, start)
        extra = [1] if with_cmd and rng.random() < 0.5 else []
        rec = [("class", u(cls.number)), ("head", head_set(head, extra))]
        if extra:
            rec.append(("cmd", u(rand_uint(rng, 32))))
        pairs += [(f"{prefix}{i}/{p}", lit) for p, lit in rec + row_pairs("", listed)]
    return pairs


def gen_rec_event(rng, setup):
    pairs = gen_event_records(rng, setup, "", True, 1, 3)
    return finish(new_tree("record", "event", "server", setup=setup), [(p[2:], lit) for p, lit in pairs])


def gen_rec_cevent(rng, setup):
    pairs = gen_event_records(rng, setup, "", False, 1, 5)
    return finish(new_tree("record", "cevent", "client", setup=setup), [(p[2:], lit) for p, lit in pairs])


def gen_commands(rng, setup, prefix, count):
    """The pairs of `count` commands, each starting from the one before, and the last full row."""
    cls = setup.of_kind(4)[0]
    row = {f.name: f.zero() for f in cls.fields}
    pairs = []
    for i in range(count):
        head, listed, row = change_row(rng, setup, cls, row)
        pairs += [(f"{prefix}{i}/head", head_set(head))] + [
            (f"{prefix}{i}/{p}", lit) for p, lit in row_pairs("", listed)
        ]
    return pairs, row


def gen_rec_command(rng, setup):
    cls = setup.of_kind(4)[0]
    start = {f.name: f.zero() for f in cls.fields}
    previous = rng.random() < 0.5
    if previous:
        start = cls.full_row(random_row(rng, setup, cls))
    head, listed, _ = change_row(rng, setup, cls, start)
    tree = finish(
        new_tree("record", "command", "client", setup=setup), [("head", head_set(head)), *row_pairs("", listed)]
    )
    if previous:
        tree.start = start_block(None, None, nonzero_row(cls, start))
    return tree


def gen_rec_baseline(rng, setup):
    entity = rng.choice((rng.randint(1, 30), rng.randint(1, setup.max_entities - 1)))
    while entity in setup.baselines:
        entity = rng.randint(1, setup.max_entities - 1)
    cls = rng.choice(setup.of_kind(1))
    start = {f.name: f.zero() for f in cls.fields}
    head, listed, _ = change_row(rng, setup, cls, start)
    tree = baseline_tree(entity, cls, head, listed)
    tree.kind, tree.type, tree.side, tree.setup = "record", "baseline", "server", setup
    return tree


# ---- messages with records ---------------------------------------------------------------------------------------


def gen_snap(rng, setup):
    top = setup.max_entities
    number = rng.choice((1, 2, rng.randint(1, 1000), rng.randint(1, 1 << 32)))
    base_gap = 0 if number == 1 or rng.random() < 0.3 else rng.randint(1, min(number - 1, 16))
    base = gen_base(rng, setup) if base_gap else None
    part = rng.choice((0, 0, 0, 1, 2, rng.randint(0, 31)))
    last = rng.random() < 0.7
    pairs = [
        ("level", u(setup.level)),
        ("number", u(number)),
        ("base", u(base_gap)),
        ("tick", u(rand_uint(rng, 40))),
        ("pf", u(2 * part + (1 if last else 0))),
    ]
    tree = new_tree("body", "SNAP", "server", "D", setup=setup)
    if part == 0:
        pairs.append(("input", u(rand_uint(rng, 40))))
        player, _, _ = gen_player_record(rng, setup, base)
        pairs += [(f"player/{p}", lit) for p, lit in player]
        pairs.append(("vis", hx(rand_bytes(rng, 0, 24))))
    entity_base = base["entities"] if base else {}
    records = gen_entities(rng, setup, entity_base, rng.choice((0, 1, 2, 3, 6, 10)))
    for i, rec in enumerate(records):
        pairs += [(f"entities/{i}/{p}", lit) for p, lit in rec.pairs]
    assert max([r.number for r in records] or [0]) < top
    tree.base = base
    return finish(tree, pairs)


def gen_event(rng, setup):
    pairs = [("level", u(setup.level)), ("tick", u(rand_uint(rng, 40)))]
    pairs += gen_event_records(rng, setup, "records/", True, rng.choice((0, 1, 2, 5)), 3)
    return finish(new_tree("body", "EVENT", "server", rng.choice(("D", "S0")), setup=setup), pairs)


def gen_cevent(rng, setup):
    pairs = [("level", u(setup.level)), ("after", u(rand_uint(rng, 40)))]
    pairs += gen_event_records(rng, setup, "records/", False, rng.choice((0, 1, 2, 5)), 5)
    return finish(new_tree("body", "CEVENT", "client", rng.choice(("D", "S0")), setup=setup), pairs)


def gen_input(rng, setup):
    count = rng.choice((0, 1, 1, 2, 3, 5, 32, rng.randint(0, 32)))
    newest = count + rng.choice((0, 0, rng.randint(0, 100), rand_uint(rng, 40)))
    pairs = [("level", u(setup.level)), ("snap", u(rand_uint(rng, 32))), ("newest", u(newest))]
    commands, _ = gen_commands(rng, setup, "commands/", count)
    return finish(new_tree("body", "INPUT", "client", "D", setup=setup), pairs + commands)


def gen_baseline_body(rng, setup):
    tree = gen_rec_baseline(rng, setup)
    tree.kind, tree.type, tree.place = "body", "BASELINE", "S0"
    return tree


def gen_classdef(rng, setup):
    kinds = [1, 2, 3, 5, rng.randint(6, 40)] + ([] if setup.of_kind(4) else [4])
    used = setup.used_names()
    cls = gen_class(rng, setup, new_number(rng, setup.classes), rng.choice(kinds), distinct_name(rng, used, "TST_C"))
    tree = classdef_tree(cls)
    tree.kind, tree.type, tree.side, tree.place, tree.setup = "body", "CLASSDEF", "server", "S0", setup
    return tree


def gen_tabledef(rng, setup):
    table = Table(
        new_number(rng, setup.tables),
        distinct_name(rng, setup.used_names()),
        rng.choice((1, 2, 8, rng.randint(1, 300))),
        rng.choice((0, 1, 63, 255, rng.randint(0, 100))),
    )
    tree = tabledef_tree(table)
    tree.kind, tree.type, tree.side, tree.place, tree.setup = "body", "TABLEDEF", "server", "S0", setup
    return tree


def gen_tableset(rng, setup):
    table = rng.choice(sorted(setup.tables.values(), key=lambda t: t.number))
    tree = tableset_tree(table, rng.randint(0, table.entries - 1), tableset_value(rng, table))
    tree.kind, tree.type, tree.side, tree.place, tree.setup = "body", "TABLESET", "server", "S0", setup
    return tree


# ---- parameters: HELLO and PARAM ---------------------------------------------------------------------------------

CLIENT_ONLY = (6, 7, 8, 9, 12, 14, 15, 16, 17)
RESERVED_IDS = [31 * n + 27 for n in range(0, 40)]


def ext_name(rng):
    while True:
        prefix = rng.choice(UPPER) + "".join(rng.choice(UPPER_DIGIT) for _ in range(rng.randint(1, 7)))
        body = rng.choice(UPPER) + "".join(
            rng.choice(("", "_")) + rng.choice(UPPER_DIGIT) for _ in range(rng.randint(0, 12))
        )
        version = str(rng.randint(1, 9)) + "".join(rng.choice("0123456789") for _ in range(rng.randint(0, 2)))
        name = f"{prefix}_{body}_V{version}" if rng.random() < 0.6 else f"{prefix}_DRAFT_{body}_{version}"
        if len(name) <= 63:
            return name.encode("ascii")


RANGES = {
    2: (576, 1392),
    4: (4096, 1 << 32),
    5: (4096, 1 << 32),
    6: (1, 4294967295),
    7: (1, 4294967295),
    8: (1, 4294967295),
    9: (1, 4294967295),
    12: (0, 1000000),
    14: (1, 4294967295),
    15: (16, 1024),
    16: (1, 255),
    17: (1, 4294967295),
    18: (0, 100),
}


def param_value(rng, pid):
    low, high = RANGES[pid]
    return rng.choice(
        (low, high if high < 1 << 32 else low + rng.getrandbits(32), rng.randint(low, min(high, low + 5000)))
    )


def gen_params(rng, who, in_param=False, raw=True, shuffle=None):
    """The parameter dicts of a HELLO or PARAM body, in body order. raw: also parameters of an id the receiver does
    not know (they can be decoded, not encoded); shuffle: any order, not the order of the ids."""
    params = []
    if in_param:
        ids = rng.sample((3, 12), rng.randint(0, 2))
    else:
        ids = [i for i in (2, 3, 4, 5, 13, 18) if rng.random() < 0.5]
        if who == "client":
            ids += [i for i in CLIENT_ONLY if rng.random() < 0.4]
        ids.append(1)
    for pid in ids:
        if pid == 1:
            count = rng.choice((1, 1, 2, 8)) if who == "client" else 1
            params.append({"id": 1, "values": rng.sample(range(1, 1000), count)})
        elif pid == 3:
            params.append({"id": 3, "value": rng.choice((rand_uint(rng, 32), rng.randint(0, 2499), 25000))})
        elif pid == 12:
            low = 1 if who == "server" else 0
            high = (
                1000000 if who == "client" else rng.choice((1000000, 5000000, 1 << 32))
            )  # 4.6: a server's has no bound
            params.append({"id": 12, "value": rng.choice((low, high, rng.randint(low, high)))})
        elif pid == 13:
            params.append({"id": 13, "text": rand_text(rng, 0, 64)})
        else:
            params.append({"id": pid, "value": param_value(rng, pid)})
    if not in_param:
        names, bases = set(), set()
        for _ in range(rng.choice((0, 0, 1, 2, 3))):
            name = ext_name(rng)
            if name in names:
                continue
            names.add(name)
            base = 0
            if who == "server" and rng.random() < 0.5:
                base = rng.choice([b for b in range(64, 2048, 32) if b not in bases])
                bases.add(base)
            params.append({"id": 10, "base": base, "name": name, "data": rand_bytes(rng, 0, 30)})
    for _ in range(rng.choice((0, 0, 1, 2)) if raw else 0):
        pid = rng.choice([i for i in RESERVED_IDS + list(range(19, 27)) if i not in [p["id"] for p in params]])
        params.append({"id": pid, "raw": rand_bytes(rng, 0, 20)})
    if shuffle is None:
        shuffle = True
    if shuffle:
        rng.shuffle(params)
    else:
        params.sort(key=lambda p: p["id"])
    return params


def params_pairs(params):
    pairs = []
    for i, p in enumerate(params):
        pairs.append((f"params/{i}/id", u(p["id"])))
        if "values" in p:
            pairs += [(f"params/{i}/values/{j}", u(v)) for j, v in enumerate(p["values"])]
        for key in ("value", "base"):
            if key in p:
                pairs.append((f"params/{i}/{key}", u(p[key])))
        if "text" in p:
            pairs.append((f"params/{i}/text", st(p["text"])))
        if "name" in p:
            pairs += [(f"params/{i}/name", st(p["name"])), (f"params/{i}/data", hx(p["data"]))]
        if "raw" in p:
            pairs.append((f"params/{i}/raw", hx(p["raw"])))
    return pairs


def params_bytes(params):
    out = b""
    for p in params:
        if "values" in p:
            value = b"".join(varint(v) for v in p["values"])
        elif "value" in p:
            value = varint(p["value"])
        elif "text" in p:
            value = p["text"]
        elif "name" in p:
            value = varint(p["base"]) + string(p["name"]) + p["data"]
        else:
            value = p["raw"]
        out += varint(p["id"]) + varint(len(value)) + value
    return out


def gen_params_tree(rng, name, in_param):
    """Half the trees are encoded (no unknown ids, the ids in order); half are bytes a decoder reads (any order,
    unknown ids too), since an encoder writes only the ids it knows."""
    who = rng.choice(("client", "server"))
    if rng.random() < 0.5:
        params = gen_params(rng, who, in_param, raw=False, shuffle=False)
        return finish(new_tree("body", name, who, "S0"), params_pairs(params))
    return gen_bytes_tree("body", name, who, params_bytes(gen_params(rng, who, in_param)), place="S0")


def gen_hello(rng, setup):
    return gen_params_tree(rng, "HELLO", False)


def gen_param(rng, setup):
    return gen_params_tree(rng, "PARAM", True)


# ---- the other bodies --------------------------------------------------------------------------------------------


def gen_close(rng, setup):
    reason = rng.choice((0, 1, 2, 3, 4, 5, 6, rng.randint(7, 100), rand_uint(rng, 32)))
    tree = new_tree("body", "CLOSE", rng.choice(("client", "server")), "D")
    return finish(tree, [("reason", u(reason)), ("text", st(rand_text(rng, 0, 255)))])


def gen_stream(rng, setup):
    side = rng.choice(("client", "server"))
    stream = 0 if side == "client" else rng.choice((0, 1))
    data = rand_bytes(rng, 0, 1300)
    offset = rand_uint(rng, 62)
    return finish(
        new_tree("body", "STREAM", side, "D"), [("stream", u(stream)), ("offset", u(offset)), ("data", hx(data))]
    )


def text_of_length(rng, high):
    return rand_text(rng, 0, high)[:high].replace(b"\x00", b"x")


def gen_command(rng, setup):
    tree = new_tree("body", "COMMAND", "client", "S0")
    return finish(tree, [("after", u(rand_uint(rng, 32))), ("text", st(text_of_length(rng, 1023)))])


def gen_userinfo(rng, setup):
    return finish(new_tree("body", "USERINFO", "client", "S0"), [("text", st(text_of_length(rng, 511)))])


def gen_level(rng, setup):
    game = "".join(rng.choice(GAME_CHARS) for _ in range(rng.choice((1, 4, 63, rng.randint(1, 63)))))
    map_name = "".join(rng.choice(PATH_CHARS + "/") for _ in range(rng.choice((1, 3, 63, rng.randint(1, 63)))))
    movement = rng.choice((b"kp.pmove", rand_name(rng)))
    max_entities = setup.max_entities if setup else 2048
    pairs = [
        ("serial", u(rng.choice((1, 2, rng.randint(1, 1000), rand_uint(rng, 32) or 1)))),
        ("flags", u(rng.choice((0, 1, 2, 3, rand_uint(rng, 16))))),
        ("tick_usec", u(rng.choice((1000, 1000000, 100000, rng.randint(1000, 1000000))))),
        ("player", u(rng.choice((0, 1, max_entities - 1, rng.randint(0, max_entities - 1))))),
        ("game", st(game.encode("ascii"))),
        ("map", st(map_name[:63].encode("ascii"))),
        ("title", st(rand_text(rng, 0, 255)[:255].replace(b"\x00", b"x"))),
        ("movement", st(movement)),
        ("move_id", hx(rand_bytes(rng, 0, 64))),
    ]
    return finish(new_tree("body", "LEVEL", "server", "S0", setup=setup), pairs)


def manifest_path(rng):
    parts = []
    for _ in range(rng.randint(1, 4)):
        part = "".join(rng.choice(PATH_CHARS) for _ in range(rng.randint(1, 12)))
        stem = part.split(".", 1)[0].upper()
        if stem in ("CON", "PRN", "AUX", "NUL") or (
            stem[:3] in ("COM", "LPT") and stem[3:].isdigit() and len(stem) == 4
        ):
            part = "x" + part
        parts.append(part)
    return ("/".join(parts) + rng.choice((".bsp", ".wav", ".md3", ".tga", ".txt")))[:127]


def gen_manifest(rng, setup):
    count = rng.choice((0, 1, 1, 2, 5, rng.randint(1, 20)))
    seen, pairs, written = set(), [], 0
    for _ in range(count):
        path = manifest_path(rng)
        if path.lower() in seen:
            continue
        seen.add(path.lower())
        pairs += [
            (f"entries/{written}/path", st(path.encode("ascii"))),
            (f"entries/{written}/size", u(rand_uint(rng, 40))),
            (f"entries/{written}/hash", hx(rng.randbytes(32))),
            (f"entries/{written}/flags", u(rng.choice((0, 1, 2, 3, rand_uint(rng, 8))))),
        ]
        written += 1
    return finish(new_tree("body", "MANIFEST", "server", "S0", setup=setup), pairs)


def gen_serial_body(name, side):
    def make(rng, setup):
        return finish(new_tree("body", name, side, "S0", setup=setup), [("serial", u(setup.level if setup else 1))])

    return make


def gen_filereq(rng, setup):
    pairs = [
        ("serial", u(setup.level if setup else 1)),
        ("entry", u(rand_uint(rng, 20))),
        ("offset", u(rand_uint(rng, 40))),
    ]
    return finish(new_tree("body", "FILEREQ", "client", "S0", setup=setup), pairs)


def gen_filedata(rng, setup):
    status = rng.choice((0, 0, 0, 1, 2, rand_uint(rng, 16)))
    data = b"" if status else rand_bytes(rng, 0, rng.choice((20, 600, 16384)))
    pairs = [
        ("serial", u(setup.level if setup else 1)),
        ("entry", u(rand_uint(rng, 20))),
        ("offset", u(rand_uint(rng, 40))),
        ("status", u(status)),
        ("data", hx(data)),
    ]
    return finish(new_tree("body", "FILEDATA", "server", "S1", setup=setup), pairs)


LEGACY_NUMBERS = (1, 2, 3, 4, 5, 6, 7, 12, 13, 17)


def gen_legacy(rng, setup):
    data = bytes([rng.choice(LEGACY_NUMBERS)]) + rand_bytes(rng, 0, 40)
    pairs = [("level", u(setup.level if setup else 1)), ("messages", hx(data))]
    return finish(new_tree("body", "LEGACY", "server", rng.choice(("D", "S0")), setup=setup), pairs)


def gen_items(rng, first, first_kind=None):
    """GAMEDATA items: (kind, value) pairs, every value valid for its kind. The first is of first_kind (1, 2 or 3
    when None) and its low eight bits are `first`, the number of the message (Section 9.3: the server's test is
    made on those bits, and a body holds the numbers of Section 9.2)."""
    items = []
    for i in range(rng.choice((1, 1, 2, 4, 8))):
        kind = (first_kind or rng.choice((1, 1, 2, 3))) if i == 0 else rng.randint(1, 8)
        if kind in (1, 2, 3):
            value = s(rand_sint(rng, 31))
        elif kind == 4:
            value = f32(finite_f32(rng))
        elif kind == 5:
            value = st(rand_bytes(rng, 0, 30, nonzero=True))
        elif kind == 6:
            value = [s(rand_sint(rng, 28)) for _ in range(3)]
        else:
            value = u(rng.randint(0, 255))
        if i == 0 and kind in (1, 2, 3):
            value = s(first + 256 * rng.randint(-100, 100))
        items.append((kind, value))
    return items


def item_bytes(kind, value):
    out = bytes([kind])
    if kind in (1, 2, 3):
        return out + zigzag(value.val)
    if kind == 4:
        return out + struct.pack("<I", value.val)
    if kind == 5:
        return out + value.val + b"\x00"
    if kind == 6:
        return out + b"".join(zigzag(v.val) for v in value)
    return out + bytes([value.val])


def gen_gamedata(rng, setup):
    pairs = [("level", u(setup.level if setup else 1))]
    for i, (kind, value) in enumerate(gen_items(rng, rng.choice(LEGACY_NUMBERS))):
        pairs.append((f"items/{i}/kind", u(kind)))
        if kind == 6:
            pairs += [(f"items/{i}/pos/{j}", v) for j, v in enumerate(value)]
        else:
            pairs.append((f"items/{i}/value", value))
    return finish(new_tree("body", "GAMEDATA", "server", rng.choice(("D", "S0")), setup=setup), pairs)


# ---- values, datagrams, messages -----------------------------------------------------------------------------------


def gen_value(kind):
    def make(rng, setup):
        tree = new_tree("value", kind)
        if kind == "varint":
            lit = u(rand_uint(rng))
        elif kind == "zigzag":
            lit = s(rng.choice((rand_sint(rng), -(1 << 63), (1 << 63) - 1, 0)))
        elif kind == "bits":
            top = rng.choice((0, 6, 7, 14, 63, 64, 127, 200, 258))
            lit = bitset(
                {rng.randint(0, top) for _ in range(rng.randint(0, 12))} | ({top} if rng.random() < 0.5 else set())
            )
        elif kind == "run":
            lit = hx(rand_bytes(rng, 0, 200))
        elif kind == "string":
            lit = st(rand_bytes(rng, 0, 200, nonzero=True))
        else:
            lit = st(rand_name(rng, rng.random() < 0.5, high=62))
        return finish(tree, [("value", lit)])

    return make


DATAGRAM_TYPES = {"client": (0, 1, 5, 7, 41), "server": (0, 1, 2, 3, 7, 27, 39)}


def skip_type(rng):
    return rng.choice((rng.randrange(4, 64, 2), rng.randrange(48, 63, 2), rng.randrange(64, 5000, 2)))


def gen_datagram(rng, setup):
    side = rng.choice(("client", "server"))
    ack = rng.random() < 0.5
    conn = rng.randint(1, (1 << 32) - 1)
    pairs = [
        ("header/flags", u(0x40 | (1 if ack else 0))),
        ("header/conn", u(conn)),
        ("header/seq", u(rng.randint(0, 65535))),
    ]
    if ack:
        pairs += [
            ("header/ack", u(rng.randint(0, 65535))),
            ("header/ack_bits", u(rng.getrandbits(32))),
            ("header/ack_delay", u(rng.randint(0, 255))),
        ]
    for i in range(rng.choice((0, 1, 1, 2, 3, 5))):
        mtype = rng.choice(DATAGRAM_TYPES[side]) if rng.random() < 0.6 else skip_type(rng)
        pairs += [(f"messages/{i}/type", u(mtype)), (f"messages/{i}/body", hx(rand_bytes(rng, 0, 60)))]
    tree = finish(new_tree("datagram", None, side), pairs)
    tree.conn = u(conn)
    return tree


def message_choice(rng, setup):
    """(type, side, place, body bytes) of a message that a receiver reads or skips without fault."""
    level = setup.level if setup else 1
    pick = rng.choice(
        (
            "pad",
            "reserved",
            "unknown",
            "stream",
            "close",
            "hello",
            "param",
            "command",
            "userinfo",
            "ready",
            "enter",
            "req",
        )
    )
    side = rng.choice(("client", "server"))
    if pick == "pad":
        return 0, side, "D", rand_bytes(rng, 0, 40)
    if pick in ("reserved", "unknown"):
        mtype = rng.randrange(48, 63, 2) if pick == "reserved" else skip_type(rng)
        return mtype, side, rng.choice(("D", "S0")), rand_bytes(rng, 0, 40)
    if pick == "stream":
        stream = 0 if side == "client" else rng.choice((0, 1))
        return 1, side, "D", varint(stream) + varint(rand_uint(rng, 40)) + rand_bytes(rng, 0, 50)
    if pick == "close":
        return 7, side, "D", varint(rng.randint(0, 6)) + rand_text(rng, 0, 40).replace(b"\x00", b"x")
    if pick in ("hello", "param"):
        params = gen_params(rng, side, pick == "param")
        return (9 if pick == "hello" else 37), side, "S0", params_bytes(params)
    if pick == "command":
        return 29, "client", "S0", varint(rand_uint(rng, 20)) + text_of_length(rng, 60)
    if pick == "userinfo":
        return 31, "client", "S0", text_of_length(rng, 60)
    if pick == "ready":
        return 23, "server", "S0", varint(level)
    if pick == "enter":
        return 25, "client", "S0", varint(level)
    return 33, "client", "S0", varint(level) + varint(rand_uint(rng, 16)) + varint(rand_uint(rng, 30))


def gen_message(rng, setup):
    mtype, side, place, body = message_choice(rng, setup)
    tree = new_tree("message", None, side, place, setup=setup)
    if mtype % 2 == 0 and mtype >= 4:
        tree.outcome = "skip"  # a type that is skipped by its length (Section 6.3)
    return finish(tree, [("type", u(mtype)), ("body", hx(body))])


# ---- connect text, stuffed text, units, demos ------------------------------------------------------------------


def versions_list(rng):
    return rng.sample(range(1, 1000), rng.choice((1, 1, 2, 3, 8)))


def word_of(versions):
    return "kpnp=" + ",".join(str(v) for v in versions)


def gen_bytes_tree(kind, mtype, side, data, mode="decode", place=None):
    return finish(new_tree(kind, mtype, side, place, mode=mode), [("bytes", hx(data))])


def gen_request(rng, setup):
    info = "".join(rng.choice(NAME_CHARS + " \\/") for _ in range(rng.randint(0, 40)))
    words = ["connect", "32", str(rng.randint(1, 65535)), str(rng.randint(0, 2**31)), f'"{info}"']
    extra = [rng.choice(("", "foo", "x=y")) for _ in range(rng.choice((0, 0, 1)))]
    word = word_of(versions_list(rng))
    r = rng.random()
    if r < 0.7:
        words += [w for w in extra if w] + [word]
    elif r < 0.8:
        words += [word, word_of(versions_list(rng))]
    elif r < 0.9:
        words += ["//" + word]
    line = " ".join(words)
    data = b"\xff\xff\xff\xff" + line.encode("ascii") + rng.choice((b"", b"\n"))
    return gen_bytes_tree("connect", "request", "client", data[:544])


def split_line(rng):
    alphabet = [bytes([b]) for b in list(range(1, 0x21)) if b != 0x0A] + [
        b'"',
        b'"',
        b"/",
        b"/",
        b"a",
        b"b",
        b"x",
        b"\x80",
        b"\xfe",
    ]
    return b"".join(rng.choice(alphabet) for _ in range(rng.randint(0, 40)))


def gen_split(rng, setup):
    return gen_bytes_tree("connect", "split", "client", split_line(rng))


def gen_answer(rng, setup):
    sent = versions_list(rng)
    kind = rng.choice(("kpnp", "kpnp", "p32", "abandon", "other"))
    cid = f"{rng.randint(1, (1 << 32) - 1):08x}"
    if kind == "kpnp":
        line = f"client_connect kpnp={rng.choice(sent)} cid={cid}"
    elif kind == "p32":
        line = rng.choice(("client_connect", "client_connect extra words", 'client_connect "x" y'))
    elif kind == "abandon":
        line = rng.choice(
            (f"client_connect kpnp=1000 cid={cid}", f"client_connect kpnp={sent[0]}", "client_connect cid=" + cid)
        )
    else:
        line = rng.choice(("print", "challenge 123", "hello"))
    data = line.encode("ascii") + rng.choice((b"", b"\n"))
    tree = new_tree("connect", "answer", "server", mode="decode")
    return finish(tree, [("bytes", hx(data))] + [(f"sent/{j}", u(v)) for j, v in enumerate(sent)])


def gen_refusal(rng, setup):
    letters = [chr(c) for c in range(0x20, 0x7F)]
    text = "".join(
        rng.choice("é€語😀") if rng.random() < 0.1 else rng.choice(letters) for _ in range(rng.randint(0, 120))
    ).encode("utf-8")
    pairs = [("text", st(text)), ("request_len", u(rng.choice((19, 30, 100, rng.randint(19, 544)))))]
    pairs += [(f"versions/{j}", u(v)) for j, v in enumerate(versions_list(rng))]
    return finish(new_tree("connect", "refusal", "server", mode="encode"), pairs)


STUFF_WORDS = ("play", "cmd", "disconnect")


def sound_word(rng):
    return "".join(rng.choice(PATH_CHARS + "/") for _ in range(rng.randint(1, 12))) + rng.choice(("", ".wav", ".ogg"))


def stuffed_command(rng):
    word = rng.choice((*STUFF_WORDS, "play", "cmd", "unknown", "PLAY", "Cmd"))
    if word.lower() == "play":
        rest = " ".join(sound_word(rng) for _ in range(rng.randint(0, 3)))
    elif word.lower() == "cmd":
        rest = rng.choice(("", "say hi", 'name "A B"', "//x", '"', "a;b", rand_ascii_text(rng, 30)))
    else:
        rest = rand_ascii_text(rng, 12)
    return (word + (" " + rest if rest else "")).encode("latin-1")


def rand_ascii_text(rng, high):
    return "".join(rng.choice("abcdefghij XYZ 019_./\"'-") for _ in range(rng.randint(0, high)))


def gen_stuffed(rng, setup):
    seps = (b";", b"\n", b"; ", b" ; ")
    text = b""
    for i in range(rng.choice((1, 1, 2, 3))):
        text += (rng.choice(seps) if i else b"") + stuffed_command(rng)
    if rng.random() < 0.1:
        text = b"cmd " + b"a" * rng.choice((1022, 1023, 1024))
    return gen_bytes_tree("stuffed", None, "server", text)


def gen_unit_legacy(rng, setup):
    first = rng.choice((*LEGACY_NUMBERS, 9, 10, 8, 11, 0, 200))
    return gen_bytes_tree("unit", "legacy", "server", bytes([first]) + rand_bytes(rng, 0, 30))


def gen_unit_gamedata(rng, setup):
    # a first item of another kind than 1, 2 and 3 is a unit that is not sent
    items = gen_items(rng, rng.choice((*LEGACY_NUMBERS, 9, 10, 8, 11, 0)), rng.choice((1, 1, 2, 3, 4, 5, 6, 7, 8)))
    return gen_bytes_tree("unit", "gamedata", "server", b"".join(item_bytes(k, v) for k, v in items))


def demo_message_body(rng, kind):
    """Whole messages of a record of kind 3 (the server's, in stream 0) or 4 (a datagram's): reserved types, which
    a reader skips, and, in stream 0, a PARAM; nothing that needs a LEVEL before it."""
    parts = [message(rng.randrange(48, 63, 2), rand_bytes(rng, 0, 20))]
    if kind == 3 and rng.random() < 0.5:
        parts.append(message(37, params_bytes(gen_params(rng, "server", True, raw=False, shuffle=False))))
    if kind == 4 and rng.random() < 0.4:
        parts.append(message(7, varint(rng.randint(0, 6)) + rand_text(rng, 0, 20).replace(b"\x00", b"x")))
    return b"".join(parts)


def server_hello(rng, client):
    """The parameters of a server's HELLO answering the client's: one of the versions the client offered, and a
    subset of the extensions it listed (Section 4.7), each with a base of the server's choosing."""
    offered = next(p["values"] for p in client if p["id"] == 1)
    params = [{"id": 1, "values": [rng.choice(offered)]}]
    params += [{"id": i, "value": param_value(rng, i)} for i in (2, 4, 5, 18) if rng.random() < 0.5]
    bases = set()
    for ext in [p for p in client if p["id"] == 10]:
        if rng.random() < 0.6:
            base = rng.choice([0] + [b for b in range(64, 1024, 32) if b not in bases])
            bases.add(base)
            params.append({"id": 10, "base": base, "name": ext["name"], "data": rand_bytes(rng, 0, 20)})
    params.sort(key=lambda p: p["id"])
    return params


def gen_demo(rng, setup):
    client = gen_params(rng, "client", raw=False, shuffle=False)
    records = [(1, params_bytes(client)), (2, params_bytes(server_hello(rng, client)))]
    for _ in range(rng.choice((0, 1, 2, 4))):
        kind = rng.choice((3, 3, 4, rng.randint(6, 40)))
        body = demo_message_body(rng, kind) if kind in (3, 4) else rand_bytes(rng, 0, 30)
        records.append((kind, body))
    records.append((5, b""))
    pairs = []
    for i, (kind, body) in enumerate(records):
        time = 0 if i == 0 else rng.choice((0, rand_uint(rng, 32)))
        pairs += [(f"records/{i}/kind", u(kind)), (f"records/{i}/time", u(time)), (f"records/{i}/body", hx(body))]
    return finish(new_tree("demo", None, "server"), pairs)


# ---- the table of generators and the entry points --------------------------------------------------------------

NEEDS_SETUP = {("record", t) for t in ("entity", "player", "event", "cevent", "command", "baseline")} | {
    ("body", t) for t in ("SNAP", "EVENT", "INPUT", "CEVENT", "BASELINE", "CLASSDEF", "TABLEDEF", "TABLESET")
}

LEVEL_KINDS = {("message", None)} | {
    ("body", t) for t in ("READY", "ENTER", "FILEREQ", "FILEDATA", "LEGACY", "GAMEDATA")
}

GENERATORS = {
    ("datagram", None): gen_datagram,
    ("message", None): gen_message,
    ("body", "HELLO"): gen_hello,
    ("body", "PARAM"): gen_param,
    ("body", "CLOSE"): gen_close,
    ("body", "STREAM"): gen_stream,
    ("body", "LEVEL"): gen_level,
    ("body", "MANIFEST"): gen_manifest,
    ("body", "TABLEDEF"): gen_tabledef,
    ("body", "TABLESET"): gen_tableset,
    ("body", "CLASSDEF"): gen_classdef,
    ("body", "BASELINE"): gen_baseline_body,
    ("body", "READY"): gen_serial_body("READY", "server"),
    ("body", "ENTER"): gen_serial_body("ENTER", "client"),
    ("body", "LEGACY"): gen_legacy,
    ("body", "GAMEDATA"): gen_gamedata,
    ("body", "COMMAND"): gen_command,
    ("body", "USERINFO"): gen_userinfo,
    ("body", "FILEREQ"): gen_filereq,
    ("body", "FILEDATA"): gen_filedata,
    ("body", "SNAP"): gen_snap,
    ("body", "EVENT"): gen_event,
    ("body", "INPUT"): gen_input,
    ("body", "CEVENT"): gen_cevent,
    ("record", "entity"): gen_rec_entity,
    ("record", "player"): gen_rec_player,
    ("record", "event"): gen_rec_event,
    ("record", "cevent"): gen_rec_cevent,
    ("record", "command"): gen_rec_command,
    ("record", "baseline"): gen_rec_baseline,
    ("connect", "request"): gen_request,
    ("connect", "split"): gen_split,
    ("connect", "answer"): gen_answer,
    ("connect", "refusal"): gen_refusal,
    ("stuffed", None): gen_stuffed,
    ("unit", "legacy"): gen_unit_legacy,
    ("unit", "gamedata"): gen_unit_gamedata,
    ("demo", None): gen_demo,
}
for _t in ("varint", "zigzag", "bits", "run", "string", "name"):
    GENERATORS[("value", _t)] = gen_value(_t)


def kinds():
    """Every (kind, type) the generators cover; type is None for a kind without one."""
    return list(KINDS)


def generate(kind, mtype, rng, setup=None):
    """One valid value tree of the kind (the module docstring)."""
    try:
        make = GENERATORS[(kind, mtype)]
    except KeyError:
        raise ValueError(f"no generator for {kind} {mtype}") from None
    if (kind, mtype) in NEEDS_SETUP:
        setup = ensure_setup(rng, setup)
    elif setup is None and (kind, mtype) in LEVEL_KINDS:
        setup = Setup()
        setup.level = rng.choice((1, 1, 2, rng.randint(1, 9)))
    tree = make(rng, setup)
    tree.kind, tree.type = kind, mtype
    if tree.setup is None:
        tree.setup = setup
    return tree


def show(kind, mtype, seed, out=sys.stdout):
    tree = generate(kind, mtype, random.Random(seed))
    print(f"# {kind} {mtype} from={tree.side} in={tree.place} mode={tree.mode} conn={tree.conn}", file=out)
    for path, lit in kv.flatten(tree):
        print(f"  {path} = {vf.format_literal(lit)}", file=out)
    if tree.start:
        print("start:", file=out)
        for path, lit in kv.flatten(tree.start):
            print(f"  {path} = {vf.format_literal(lit)}", file=out)
    if tree.base is not None:
        print("# base:", file=out)
        for path, lit in start_params(tree.base):
            print(f"#   {path} = {vf.format_literal(lit)}", file=out)


def main(argv=None):
    parser = argparse.ArgumentParser(prog="kpnp_gen.py", description=__doc__.splitlines()[0])
    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("list")
    one = sub.add_parser("show")
    one.add_argument("kind", help="KIND or KIND/TYPE")
    one.add_argument("--seed", type=int, default=1)
    args = parser.parse_args(argv)
    if args.command == "list":
        for kind, mtype in kinds():
            print(f"{kind}/{mtype}" if mtype else kind)
        return 0
    if args.command == "show":
        kind, _, mtype = args.kind.partition("/")
        show(kind, mtype or None, args.seed)
        return 0
    return 0


if __name__ == "__main__":
    sys.exit(main())
