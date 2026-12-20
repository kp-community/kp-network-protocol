# SPDX-License-Identifier: GPL-2.0-or-later
"""tools.kpnp_gen: the value generators of tools/kpnp_gen.py.

A generated tree must be valid by the RFC (Draft -09), so every rule below is checked here from the text of the RFC
and vectors/README.md, with no use of the generator's own model: the declarations a setup carries are read back
from their trees and each record is judged against the classes those trees declare. Also: the same seed gives the
same trees, every kind of the vector format is generated, every path is one the kind's table lists, and the places
the two codecs disagree on (AVOID) are kept clear of, and reached when the set is cleared.
"""

import copy
import os
import random
import re
import struct
import subprocess
import sys
import unittest
from typing import ClassVar

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
sys.path.insert(0, TOOLS)
import kpnp_gen as g  # noqa: E402
import kpnp_vecfmt as vf  # noqa: E402
import kpnp_vectors as kv  # noqa: E402

NAME = re.compile(rb"[A-Za-z][A-Za-z0-9_.]{0,62}")
EXT_NAME = re.compile(
    rb"[A-Z][A-Z0-9]{1,7}_(?:[A-Z](?:_?[A-Z0-9])*_V[1-9][0-9]*|DRAFT_[A-Z](?:_?[A-Z0-9])*_[1-9][0-9]*)"
)
GAME = re.compile(rb"[A-Za-z0-9_-]{1,63}")
SEEDS = range(40)
LEGACY_NUMBERS = (1, 2, 3, 4, 5, 6, 7, 12, 13, 17)


KNOWN_ENC = {(0, 0), (0, 1), (0, 2), (0, 3), (0, 4), (0, 5), (1, 0), (2, 0), (2, 1)}
REAL = ["origin.x", "origin.y", "origin.z", "old_origin.x", "old_origin.y", "old_origin.z", "scale"]
REGISTERED = {  # Section 16: the field names of each kind of class, with their types
    1: {
        **dict.fromkeys(REAL, "real"),
        **dict.fromkeys(("angles.x", "angles.y", "angles.z"), "angle"),
        **dict.fromkeys(("frame", "skinnum", "solid", "event", "effects", "renderfx", "renderfx2"), "integer"),
        "modelindex": "index:kp.models",
        "sound": "index:kp.sounds",
    },
    2: {
        **dict.fromkeys(("pm.origin.x", "pm.origin.y", "pm.origin.z", "fov", "viewoffset.x", "blend.a"), "real"),
        **dict.fromkeys(("viewangles.x", "viewangles.y", "viewangles.z", "pm.delta_angles.x"), "angle"),
        **dict.fromkeys(("pm.type", "pm.time", "pm.gravity", "gunframe", "stats.0", "pm.flags", "rdflags"), "integer"),
        "gunindex": "index:kp.models",
    },
    3: {
        "index": "index:kp.sounds",
        "entity": "entity",
        **dict.fromkeys(("channel", "flags"), "integer"),
        **dict.fromkeys(("origin.x", "origin.y", "origin.z", "volume", "attenuation", "offset"), "real"),
    },
    4: {
        **dict.fromkeys(("angles.x", "angles.y", "angles.z"), "angle"),
        **dict.fromkeys(("msec", "forwardmove", "sidemove", "upmove", "impulse", "lightlevel", "buttons"), "integer"),
    },
}


def declaration_allowed(typ, form, enc, param, table_names):
    """Section 7.4's table: the declarations a client must accept for a registered type."""
    real = (form == 0 and enc in (0, 1, 2)) or (form, enc) == (1, 0)
    if typ == "integer":
        return form == 0 and enc in (0, 1, 2) and param == 0
    if typ == "real":
        return real
    if typ == "angle":
        return ((form, enc) == (0, 3) and 8 <= param <= 32) or real
    if typ == "entity":
        return (form, enc) == (0, 5)
    if typ.startswith("index:"):
        return (form, enc) == (0, 4) and table_names.get(param) == typ[6:].encode("ascii")
    return False


def unpack_f32(bits):
    return struct.unpack("<f", struct.pack("<I", bits))[0]


def paths_of(tree):
    return dict(kv.flatten(tree))


def make(kind, mtype, seed, setup=None):
    return g.generate(kind, mtype, random.Random(seed), setup)


def all_trees(kind, mtype, seeds=SEEDS):
    for seed in seeds:
        yield make(kind, mtype, seed)


def setups(count=25):
    return [g.make_setup(random.Random(1000 + n)) for n in range(count)]


def read_varints(data):
    """Splits bytes of consecutive varints; fails on a varint that is not in its shortest form."""
    out, pos = [], 0
    while pos < len(data):
        value, shift = 0, 0
        while True:
            byte = data[pos]
            pos += 1
            value |= (byte & 0x7F) << shift
            shift += 7
            if not byte & 0x80:
                break
        if shift > 7 and data[pos - 1] == 0:
            raise AssertionError("a varint that is not in its shortest form")
        out.append(value)
    return out


class Declared:
    """The classes and tables a setup's declaration trees declare, read back as the RFC's body tables give them."""

    def __init__(self, setup):
        self.tables, self.classes, self.baselines = {}, {}, {}
        for decl_type, tree in setup.declarations:
            p = paths_of(tree)
            if decl_type == "TABLEDEF":
                self.tables[p["table"].val] = (p["name"].val, p["entries"].val, p["length"].val)
            elif decl_type == "CLASSDEF":
                n = len({k.split("/")[1] for k in p if k.startswith("fields/")})
                fields = [
                    tuple(p[f"fields/{i}/{k}"].val for k in ("name", "form", "enc", "param", "flags")) for i in range(n)
                ]
                self.classes[p["class"].val] = (p["kind"].val, p["name"].val, p["rate"].val, fields)
            elif decl_type == "BASELINE":
                self.baselines[p["entity"].val] = p["class"].val


class GeneratorTest(unittest.TestCase):
    def test_every_kind_of_the_format_is_generated(self):
        listed = set(g.kinds())
        self.assertEqual({t for k, t in listed if k == "body"}, set(kv.BODY_RULES))
        self.assertEqual(
            {t for k, t in listed if k == "record"}, {"entity", "player", "event", "cevent", "command", "baseline"}
        )
        self.assertEqual({t for k, t in listed if k == "connect"}, {"request", "split", "answer", "refusal"})
        self.assertEqual({t for k, t in listed if k == "value"}, {"varint", "zigzag", "bits", "run", "string", "name"})
        self.assertEqual({k for k, _ in listed}, set(vf.KINDS))
        for kind, mtype in g.kinds():
            for tree in all_trees(kind, mtype, range(5)):
                self.assertEqual((tree.kind, tree.type), (kind, mtype))
                self.assertTrue(
                    len(tree) > 0 or (kind, mtype) == ("body", "MANIFEST"), (kind, mtype)
                )  # a manifest can be empty

    def test_a_seed_gives_the_same_trees(self):
        for kind, mtype in g.kinds():
            for seed in (1, 2, 3):
                a, b = make(kind, mtype, seed), make(kind, mtype, seed)
                self.assertEqual(list(kv.flatten(a)), list(kv.flatten(b)), (kind, mtype, seed))
                self.assertEqual(
                    (a.side, a.place, a.mode, a.conn, a.outcome), (b.side, b.place, b.mode, b.conn, b.outcome)
                )
                self.assertEqual(
                    list(kv.flatten(a.start)) if a.start else None, list(kv.flatten(b.start)) if b.start else None
                )
                self.assertEqual(g.start_params(a.base), g.start_params(b.base))
        s1, s2 = g.make_setup(random.Random(5)), g.make_setup(random.Random(5))
        self.assertEqual(
            [(t, list(kv.flatten(x))) for t, x in s1.declarations],
            [(t, list(kv.flatten(x))) for t, x in s2.declarations],
        )

    def test_a_copy_of_a_tree_shares_its_setup(self):
        """A driver's shrink copies a tree for every variant: the paths are copied, the setup and base are not."""
        tree = make("body", "SNAP", 3)
        other = copy.deepcopy(tree)
        self.assertEqual(other, tree)
        self.assertIsNot(other, tree)
        self.assertIs(other.setup, tree.setup)
        self.assertEqual(
            (other.kind, other.type, other.side, other.place), (tree.kind, tree.type, tree.side, tree.place)
        )
        del other["level"]
        self.assertIn("level", tree)

    def test_seeds_differ(self):
        for kind, mtype in g.kinds():
            seen = {tuple(kv.flatten(make(kind, mtype, seed))) for seed in range(12)}
            self.assertGreater(len(seen), 1, (kind, mtype))

    def test_every_path_is_one_the_kind_lists(self):
        """An encoder reads input paths only: a tree to encode holds no derived path, and the start block's paths are
        the ones of a record vector."""
        for kind, mtype in g.kinds():
            for tree in all_trees(kind, mtype, range(15)):
                if tree.mode == "decode":
                    self.assertEqual(
                        set(tree), {"bytes", "sent"} if (kind, mtype) == ("connect", "answer") else {"bytes"}
                    )
                    continue
                item = vf.Item("vector", "t", 0)
                item.fields = {"kind": kind, **({"type": mtype} if mtype else {})}
                item.blocks = {"value": tree}
                roles = kv.roles_of(item)
                self.assertIsInstance(roles, dict, (kind, mtype, roles))
                self.assertTrue(set(roles.values()) <= {kv.IN}, (kind, mtype, roles))
                if tree.start:
                    item.blocks = {"value": tree, "start": tree.start}
                    self.assertIsInstance(kv.roles_of(item, "start"), dict)

    def test_the_trees_survive_the_vector_format(self):
        """Each value block written and read again by the reference parser gives the same literals."""
        for kind, mtype in g.kinds():
            for tree in all_trees(kind, mtype, range(8)):
                for path, lit in kv.flatten(tree):
                    self.assertEqual(vf.parse_literal(vf.format_literal(lit)), lit, (kind, mtype, path))

    def test_declarations_do_not_change_when_a_tree_is_generated(self):
        setup = g.make_setup(random.Random(7))
        before = len(setup.declarations), dict(setup.baselines), sorted(setup.classes)
        for kind, mtype in g.kinds():
            make(kind, mtype, 3, setup)
        self.assertEqual((len(setup.declarations), dict(setup.baselines), sorted(setup.classes)), before)

    def test_the_trees_depend_on_the_rng_alone(self):
        """No global random state, call order or hash seed leaks in: a tree is the same after the global generator
        is reseeded and other trees were made in between, and in a process with another PYTHONHASHSEED."""
        want = {}
        for kind, mtype in g.kinds():
            random.seed(1)
            want[(kind, mtype)] = list(kv.flatten(make(kind, mtype, 11)))
        for kind, mtype in reversed(g.kinds()):
            random.seed(99)
            make(kind, mtype, 12)
            self.assertEqual(list(kv.flatten(make(kind, mtype, 11))), want[(kind, mtype)], (kind, mtype))
        outputs = set()
        for hash_seed in ("0", "7", "31337"):
            text = ""
            for name in ("body/SNAP", "body/CLASSDEF", "record/entity", "body/HELLO", "demo"):
                run = subprocess.run(
                    [sys.executable, os.path.join(TOOLS, "kpnp_gen.py"), "show", name, "--seed", "5"],
                    env={**os.environ, "PYTHONHASHSEED": hash_seed},
                    capture_output=True,
                    check=True,
                )
                text += run.stdout.decode("utf-8")
            outputs.add(text)
        self.assertEqual(len(outputs), 1)

    def test_the_hard_cases_are_reached(self):
        """What the review asked the generators to reach: each of these must turn up within a few hundred trees."""
        seen = set()
        for n in range(150):
            setup = g.make_setup(random.Random(n))
            d = Declared(setup)
            for kind, _name, _rate, fields in d.classes.values():
                if kind > 5:
                    seen.add("class kind above 5")
                for fname, form, enc, _param, _flags in fields:
                    if (form, enc) not in KNOWN_ENC:
                        seen.add(f"unknown encoding form {form}")
                    if fname[:1].islower():
                        seen.add("registered name")
                        if fname in (b"volume", b"attenuation"):
                            seen.add(f"default field form {form}")
            for mtype in ("event", "entity", "command"):
                for _, lit in kv.flatten(make("record", mtype, n, setup)):
                    if lit.tag == "f32" and lit.val == 0x80000000:
                        seen.add("negative zero")
                    if lit.tag == "f32" and (lit.val >> 23) & 0xFF == 0xFF:
                        seen.add("non-finite float")
            snap = make("body", "SNAP", n, setup)
            heads = [lit.val for k, lit in kv.flatten(snap) if k.endswith("/ref")]
            seen.add("ref odd" if any(h % 2 for h in heads) else "no ref odd")
        wanted = {
            "class kind above 5",
            "unknown encoding form 0",
            "unknown encoding form 1",
            "unknown encoding form 2",
            "registered name",
            "default field form 0",
            "default field form 1",
            "negative zero",
            "non-finite float",
            "ref odd",
        }
        self.assertTrue(wanted <= seen, wanted - seen)


def hello_params(body):
    """[(id, value bytes)] of a HELLO body."""
    out, pos = [], 0
    while pos < len(body):
        pid, pos = take_varint(body, pos)
        length, pos = take_varint(body, pos)
        out.append((pid, body[pos : pos + length]))
        pos += length
    return out


def client_offered(body):
    value = next(v for pid, v in hello_params(body) if pid == 1)
    return read_varints(value)


server_offered = client_offered


def client_extensions(body):
    """[(10, name)] of the "ext" parameters of a HELLO body: a base varint, then the name as a string."""
    out = []
    for pid, value in hello_params(body):
        if pid == 10:
            _, pos = take_varint(value, 0)
            length, pos = take_varint(value, pos)
            out.append((pid, value[pos : pos + length]))
    return out


def read_varints_of_params(body):
    """The ids of a HELLO or PARAM body (Section 4.5: identifier, length, value)."""
    ids, pos = [], 0
    while pos < len(body):
        pid, pos = take_varint(body, pos)
        length, pos = take_varint(body, pos)
        ids.append(pid)
        pos += length
    return ids


def take_varint(data, pos):
    value, shift = 0, 0
    while True:
        byte = data[pos]
        pos += 1
        value |= (byte & 0x7F) << shift
        shift += 7
        if not byte & 0x80:
            return value, pos


class PrimitiveTest(unittest.TestCase):
    def test_varint_zigzag_bits_run_string_name(self):
        for tree in all_trees("value", "varint"):
            self.assertTrue(0 <= tree["value"].val < 1 << 64)
        for tree in all_trees("value", "zigzag"):
            self.assertTrue(-(1 << 63) <= tree["value"].val < 1 << 63)
            self.assertEqual(tree["value"].tag, "s")
        for tree in all_trees("value", "bits"):
            members = tree["value"].val
            self.assertEqual(list(members), sorted(set(members)))
            self.assertTrue(all(0 <= m <= 37 * 7 - 1 for m in members))  # 6.1: at most 37 bytes
        for tree in all_trees("value", "run"):
            self.assertEqual(tree["value"].tag, "hex")
        for tree in all_trees("value", "string"):
            self.assertNotIn(0, tree["value"].val)  # 6.1: a string holds no zero byte
        for tree in all_trees("value", "name"):
            self.assertRegex(tree["value"].val, NAME)  # 6.1: 1 to 63 bytes, a letter first

    def test_the_varint_writer_is_minimal(self):
        for n in (0, 1, 127, 128, 300, 2**32, 2**63, 2**64 - 1):
            self.assertEqual(read_varints(g.varint(n)), [n])
            self.assertLessEqual(len(g.varint(n)), 10)
        self.assertEqual(g.zigzag(-1), b"\x01")
        self.assertEqual(g.zigzag(1), b"\x02")
        self.assertEqual(read_varints(g.zigzag(-(1 << 63))), [(1 << 64) - 1])


class DatagramAndMessageTest(unittest.TestCase):
    def test_datagram_header_and_messages(self):
        for tree in all_trees("datagram", None, range(80)):
            p = paths_of(tree)
            flags = p["header/flags"].val
            self.assertEqual(flags & 0xC0, 0x40)  # 5.1: bit 6 one, bit 7 zero
            self.assertEqual(flags & 0x3E, 0)  # bits 1 to 5 sent as zero
            self.assertTrue(0 < p["header/conn"].val < 1 << 32)
            self.assertEqual(p["header/conn"], tree.conn)
            self.assertTrue(0 <= p["header/seq"].val <= 65535)
            self.assertEqual("header/ack" in p, bool(flags & 1))  # the acknowledgement fields only with bit 0
            if flags & 1:
                self.assertTrue(0 <= p["header/ack"].val <= 65535)
                self.assertTrue(0 <= p["header/ack_bits"].val < 1 << 32)
                self.assertTrue(0 <= p["header/ack_delay"].val <= 255)
            allowed = {"client": (0, 1, 5, 7, 41), "server": (0, 1, 2, 3, 7, 27, 39)}[tree.side]  # 6.5: D, by sender
            for k, lit in p.items():
                if re.fullmatch(r"messages/\d+/type", k):
                    t = lit.val
                    self.assertTrue(t in allowed or (t % 2 == 0 and t >= 4), (tree.side, t))  # 6.3: odd unknown refused
            total = 7 + 6 + sum(len(v.val) + 4 for k, v in p.items() if k.endswith("/body"))
            self.assertLessEqual(total, 1392)  # 4.5: mtu at most 1392

    def test_messages_are_whole_and_read_or_skipped(self):
        types = set()
        for tree in all_trees("message", None, range(200)):
            t, body = tree["type"].val, tree["body"].val
            types.add(t)
            if tree.outcome == "skip":
                self.assertTrue(t % 2 == 0 and t >= 4)
                continue
            self.assertIsNone(tree.outcome)
            if t == 1:  # STREAM: stream, offset, data
                stream, pos = take_varint(body, 0)
                self.assertIn(stream, (0, 1) if tree.side == "server" else (0,))  # 6.4
                take_varint(body, pos)
            if t in (9, 37):
                self.assertIn(tree.place, ("S0",))
                ids = [i for i in read_varints_of_params(body) if i != 10]
                self.assertEqual(len(ids), len(set(ids)))
        self.assertTrue({0, 1, 7, 9, 23, 25, 29, 31, 33, 37} <= types, types)


class ParamTest(unittest.TestCase):
    RANGES: ClassVar[dict] = {2: (576, 1392), 12: (0, 1000000), 15: (16, 1024), 16: (1, 255), 18: (0, 100)}

    def body_params(self, tree):
        """[(id, kind, value)] of a HELLO or PARAM tree, or None for a bytes tree."""
        if tree.mode == "decode":
            return None
        p = paths_of(tree)
        n = len({k.split("/")[1] for k in p if k.startswith("params/")})
        return [{k.split("/", 2)[2]: v for k, v in p.items() if k.startswith(f"params/{i}/")} for i in range(n)]

    def test_hello_parameters(self):
        seen, rates, modes, unordered = set(), [], set(), False
        for seed in range(200):
            tree = make("body", "HELLO", seed)
            modes.add(tree.mode)
            params = self.body_params(tree)
            if params is None:
                ids = read_varints_of_params(tree["bytes"].val)
                unordered |= ids != sorted(ids)
                self.assertEqual(sum(1 for i in ids if i != 10), len({i for i in ids if i != 10}))  # 4.5
                self.assertIn(1, ids)  # "offered": each side MUST send it
                self.assertNotIn(11, ids)  # identifier 11 is not reused
                continue
            ids = [q["id"].val for q in params]
            seen |= set(ids)
            self.assertIn(1, ids)
            self.assertEqual(len([i for i in ids if i != 10]), len({i for i in ids if i != 10}))
            exts = [q["name"].val for q in params if q["id"].val == 10]
            self.assertEqual(len(exts), len(set(exts)))  # the same name twice is a protocol error
            bases = [q["base"].val for q in params if q["id"].val == 10 and q["base"].val]
            self.assertEqual(len(bases), len(set(bases)))
            for q in params:
                pid = q["id"].val
                if pid == 1:
                    values = [v.val for k, v in q.items() if k.startswith("values/")]
                    self.assertTrue(1 <= len(values) <= (8 if tree.side == "client" else 1))  # 4.1, 4.5
                    self.assertEqual(len(values), len(set(values)))
                    self.assertTrue(all(1 <= v <= 999 for v in values))
                elif pid == 10:
                    self.assertRegex(q["name"].val, EXT_NAME)
                    self.assertLessEqual(len(q["name"].val), 63)
                    base = q["base"].val
                    if tree.side == "client":
                        self.assertEqual(base, 0)  # 4.7: the client lists each with a base of zero
                    else:
                        self.assertTrue(base == 0 or (base % 32 == 0 and base >= 64))
                elif pid == 13:
                    self.assertLessEqual(len(q["text"].val), 64)
                    self.assertNotIn(0, q["text"].val)
                elif pid in self.RANGES:
                    low, high = self.RANGES[pid]
                    self.assertTrue(low <= q["value"].val <= high, (pid, q["value"].val))
                elif pid in (4, 5):
                    self.assertGreaterEqual(q["value"].val, 4096)
                elif pid in (6, 7, 8, 9, 14, 17):
                    self.assertTrue(1 <= q["value"].val <= 4294967295)
                    self.assertEqual(tree.side, "client")  # a server's HELLO does not send the client's limits
                elif pid == 3:
                    rates.append(q["value"].val)
                else:
                    self.fail(f"id {pid} is not one a HELLO tree carries")
        self.assertTrue({1, 2, 3, 4, 5, 10, 13, 18} <= seen, seen)
        self.assertEqual(modes, {"both", "decode"})
        self.assertTrue(unordered, "a decoded body whose ids are not in order")
        self.assertTrue(min(rates) < 2500 < max(rates), "rates on both sides of the floor of 2500")

    def test_param_carries_rate_and_snap_usec_only(self):
        values = []
        for seed in range(300):
            tree = make("body", "PARAM", seed)
            params = self.body_params(tree)
            if params is None:
                continue
            for q in params:
                self.assertIn(q["id"].val, (3, 12))
            ids = [q["id"].val for q in params]
            self.assertEqual(len(ids), len(set(ids)))  # two with one id in a PARAM are an error (4.6)
            for q in params:
                if q["id"].val == 12:
                    if tree.side == "client":
                        self.assertTrue(0 <= q["value"].val <= 1000000)
                    else:
                        self.assertGreaterEqual(q["value"].val, 1)  # 4.6: never zero, and no upper bound
                        values.append(q["value"].val)
        if values:
            self.assertGreater(max(values), 1000000, "a server's snap_usec above the client's range")


class SimpleBodyTest(unittest.TestCase):
    def test_close_stream_command_userinfo(self):
        for tree in all_trees("body", "CLOSE"):
            self.assertLessEqual(len(tree["text"].val), 255)  # 5.6
        for tree in all_trees("body", "STREAM", range(80)):
            p = paths_of(tree)
            self.assertIn(p["stream"].val, (0, 1) if tree.side == "server" else (0,))  # 6.4
            self.assertLess(p["offset"].val + len(p["data"].val), 1 << 64)
            self.assertLessEqual(len(p["data"].val), 1392)
        for tree in all_trees("body", "COMMAND"):
            self.assertLessEqual(len(tree["text"].val), 1023)  # 10
            self.assertNotIn(0, tree["text"].val)
        for tree in all_trees("body", "USERINFO"):
            self.assertLessEqual(len(tree["text"].val), 511)
            self.assertNotIn(0, tree["text"].val)

    def test_level(self):
        for tree in all_trees("body", "LEVEL", range(120)):
            p = paths_of(tree)
            self.assertGreaterEqual(p["serial"].val, 1)  # 7.1
            self.assertTrue(1000 <= p["tick_usec"].val <= 1000000)
            self.assertLess(p["player"].val, 2048)  # the default max_entities
            self.assertRegex(p["game"].val, GAME)
            self.assertLessEqual(len(p["map"].val), 63)
            self.assertNotIn(0, p["map"].val)
            self.assertLessEqual(len(p["title"].val), 255)
            self.assertNotIn(0, p["title"].val)
            self.assertRegex(p["movement"].val, NAME)
            self.assertLessEqual(len(p["move_id"].val), 64)
        for seed in range(30):
            setup = g.make_setup(random.Random(seed))
            tree = make("body", "LEVEL", seed, setup)
            self.assertLess(paths_of(tree)["player"].val, setup.max_entities)

    def test_manifest(self):
        for tree in all_trees("body", "MANIFEST", range(80)):
            p = paths_of(tree)
            n = len({k.split("/")[1] for k in p if k.startswith("entries/")})
            names = []
            for i in range(n):
                path = p[f"entries/{i}/path"].val
                names.append(path.lower())
                self.assertLessEqual(len(path), 127)  # 12.1
                self.assertRegex(path, rb"[A-Za-z0-9_./-]+")  # 12.5: the bytes a client accepts
                for part in path.split(b"/"):
                    self.assertTrue(part and part not in (b".", b"..") and not part.endswith(b"."))
                    self.assertNotRegex(part.split(b".")[0].upper(), rb"CON|PRN|AUX|NUL|(COM|LPT)[0-9]")
                self.assertEqual(len(p[f"entries/{i}/hash"].val), 32)
            self.assertEqual(len(names), len(set(names)))  # equal when case is ignored: a protocol error

    def test_serial_bodies_use_the_level_of_the_setup(self):
        for seed in range(30):
            setup = g.make_setup(random.Random(seed))
            for mtype in (
                "READY",
                "ENTER",
                "FILEREQ",
                "FILEDATA",
                "LEGACY",
                "GAMEDATA",
                "EVENT",
                "CEVENT",
                "INPUT",
                "SNAP",
            ):
                tree = make("body", mtype, seed, setup)
                p = paths_of(tree)
                self.assertEqual((p.get("serial") or p.get("level")).val, setup.level, mtype)  # 6.5: the current serial

    def test_filedata_legacy_gamedata(self):
        for tree in all_trees("body", "FILEDATA", range(60)):
            p = paths_of(tree)
            self.assertLessEqual(len(p["data"].val), 16384)  # 12.3
            if p["status"].val:
                self.assertEqual(p["data"].val, b"")
        for tree in all_trees("body", "LEGACY"):
            self.assertIn(paths_of(tree)["messages"].val[0], LEGACY_NUMBERS)  # 9.2: the table's numbers only
        for tree in all_trees("body", "GAMEDATA", range(60)):
            p = paths_of(tree)
            self.assertIn(p["items/0/kind"].val, (1, 2, 3))
            self.assertIn(p["items/0/value"].val & 0xFF, LEGACY_NUMBERS)  # 9.3: the low eight bits, a number of 9.2
            n = len({k.split("/")[1] for k in p if k.startswith("items/")})
            for i in range(n):
                kind = p[f"items/{i}/kind"].val
                if kind in (1, 2, 3):
                    self.assertEqual(p[f"items/{i}/value"].tag, "s")
                elif kind == 4:
                    self.assertEqual(p[f"items/{i}/value"].tag, "f32")
                elif kind == 5:
                    self.assertNotIn(0, p[f"items/{i}/value"].val)
                elif kind == 6:
                    self.assertEqual([f"items/{i}/pos/{j}" in p for j in range(3)], [True] * 3)
                else:
                    self.assertIn(kind, (7, 8))
                    self.assertTrue(0 <= p[f"items/{i}/value"].val <= 255)


class DeclarationTest(unittest.TestCase):
    def test_classes_and_tables(self):
        for setup in setups():
            d = Declared(setup)
            self.assertTrue(d.tables)
            self.assertLessEqual(len(d.tables), 64)  # 4.5: max_tables
            self.assertLessEqual(sum(e for _, e, _ in d.tables.values()), 65536)
            self.assertEqual(len({n for n, _, _ in d.tables.values()}), len(d.tables))
            order = [t for t, _ in setup.declarations]
            self.assertLess(
                max(i for i, t in enumerate(order) if t == "TABLEDEF"),
                min(i for i, t in enumerate(order) if t == "CLASSDEF"),
            )
            self.assertEqual(order.count("CLASSDEF"), len(d.classes))
            if "BASELINE" in order:
                self.assertLess(
                    max(i for i, t in enumerate(order) if t == "CLASSDEF"),
                    min(i for i, t in enumerate(order) if t == "BASELINE"),
                )
            kinds = [c[0] for c in d.classes.values()]
            self.assertEqual(kinds.count(4), 1)  # 7.2: one class of kind 4
            self.assertGreaterEqual(kinds.count(2), 1)
            self.assertLessEqual(len(d.classes), 256)  # max_classes
            self.assertEqual(len({c[1] for c in d.classes.values()}), len(d.classes))
            for number, (kind, name, rate, fields) in d.classes.items():
                self.assertTrue(1 <= number <= 65535)
                self.assertTrue(1 <= kind <= 40)  # kinds above 5 are stored and otherwise ignored
                self.assertRegex(name, NAME)
                self.assertTrue(name[:1].isupper())  # a name of the party's own, never one of the registry's
                if kind == 5:
                    self.assertGreaterEqual(rate, 1)  # 7.2
                self.assertLessEqual(len(fields), 255)
                self.assertEqual(len({f[0] for f in fields}), len(fields))
                tables = {n: v[0] for n, v in d.tables.items()}
                for fname, form, enc, param, flags in fields:
                    self.assertRegex(fname, NAME)
                    self.assertIn(form, (0, 1, 2))  # another form could not be stepped over
                    if fname[:1].islower():  # a registered name: declared as its type allows (7.4)
                        typ = REGISTERED.get(kind, {}).get(fname.decode("ascii"))
                        self.assertIsNotNone(typ, (kind, fname))
                        self.assertTrue(declaration_allowed(typ, form, enc, param, tables), (fname, form, enc, param))
                        if fname.startswith(b"pm."):
                            self.assertTrue(flags & 1)  # 7.4: exact
                    if (form, enc) not in KNOWN_ENC:
                        continue  # stepped over by its form: nothing is asked of its param
                    if (form, enc) == (0, 3):
                        self.assertTrue(8 <= param <= 32)
                    if (form, enc) == (0, 4):
                        self.assertIn(param, d.tables)  # a table declared before the class
                    if (form, enc) in ((0, 5), (1, 0)):
                        self.assertEqual(param, 0)
            for entity, number in d.baselines.items():
                self.assertTrue(1 <= entity < setup.max_entities)
                self.assertEqual(d.classes[number][0], 1)  # 8.5: a class of kind 1
            self.assertEqual(len(d.baselines), sum(1 for t in order if t == "BASELINE"))  # one baseline for an entity

    def test_tabledef_tableset_classdef_baseline_bodies(self):
        for seed in range(60):
            setup = g.make_setup(random.Random(seed))
            d = Declared(setup)
            t = paths_of(make("body", "TABLEDEF", seed, setup))
            self.assertNotIn(t["table"].val, d.tables)
            self.assertTrue(1 <= t["table"].val <= 65535)
            self.assertRegex(t["name"].val, NAME)
            self.assertLessEqual(len(d.tables) + 1, 64)
            s = paths_of(make("body", "TABLESET", seed, setup))
            _name, entries, length = d.tables[s["table"].val]
            self.assertLess(s["index"].val, entries)  # 7.5
            self.assertLessEqual(len(s["value"].val), length)
            self.assertNotIn(0, s["value"].val)
            c = paths_of(make("body", "CLASSDEF", seed, setup))
            self.assertNotIn(c["class"].val, d.classes)
            self.assertNotIn(c["name"].val, {x[1] for x in d.classes.values()})
            if c["kind"].val == 4:
                self.assertNotIn(4, [x[0] for x in d.classes.values()])
            b = paths_of(make("body", "BASELINE", seed, setup))
            self.assertNotIn(b["entity"].val, d.baselines)
            self.assertTrue(1 <= b["entity"].val < setup.max_entities)
            self.assertEqual(d.classes[b["class"].val][0], 1)
            self.assertFalse({0, 1} & set(b["head"].val))  # 8.5: head bits 0 and 1 are zero

    def test_the_limits_of_a_setup(self):
        seen = set()
        for setup in setups(60):
            seen.add(setup.max_entities)
            self.assertGreaterEqual(setup.max_entities, 40)
            self.assertGreaterEqual(setup.level, 1)
        self.assertGreater(len(seen), 1)


class RecordTest(unittest.TestCase):
    """The rules of Sections 7.3, 8.2, 8.5, 9.1, 9.5 and 10 for a record against the classes it names."""

    def check_values(self, d, setup, cls, prefix, p):
        """The listed row values of a record of class `cls`: each a value its field's form and encoding allow, in the
        range of a registered field, and none for a field of an encoding that is not defined."""
        kind, _, _, fields = d.classes[cls]
        names = {f[0].decode("ascii"): f for f in fields}
        for k, lit in p.items():
            if not k.startswith(prefix + "row/"):
                continue
            field = k[len(prefix) + 4 :]
            self.assertIn(field, names, k)
            _, form, enc, param, flags = names[field]
            self.assertIn((form, enc), KNOWN_ENC, k)  # no record carries a field whose encoding is unknown
            self.assertEqual(self.tag(form, enc), lit.tag, k)
            registered = field[:1].islower()
            exact = kind == 4 or bool(flags & 1)
            divisor = param or 1
            if form == 0 and enc == 3:
                self.assertTrue(0 <= lit.val < 1 << param, k)  # 7.3: an angle holds 0 to 2^bits - 1
            if form == 0 and enc == 4:
                self.assertLess(lit.val, d.tables[param][1], k)  # an index below the table's entries
            if form == 0 and enc == 5:
                self.assertLess(lit.val, setup.max_entities, k)
            if form == 1:
                finite = (lit.val >> 23) & 0xFF != 0xFF
                self.assertTrue(finite or (exact and not registered), k)  # 7.3: only an exact field is handed on
                if field in ("volume", "attenuation"):
                    self.assertNotEqual(lit.val, 0x80000000, k)
            if form == 2:
                self.assertLessEqual(len(lit.val), param, k)
                if enc == 1:
                    self.assertNotIn(0, lit.val, k)  # a text is a string
            if form == 0 and enc in (1, 2):
                self.assertTrue(-(1 << 63) <= lit.val < 1 << 63)
            if kind == 3 and field == "volume":  # 16: 0 to 1, default 1; the row holds the default added
                self.assertTrue(0 <= lit.val <= divisor if form == 0 else 0.0 <= unpack_f32(lit.val) <= 1.0, k)
            if kind == 3 and field == "channel":
                self.assertTrue(0 <= lit.val <= 7, k)
        head = p[prefix + "head"].val
        for bit in head:
            if bit >= 2:
                self.assertLess(bit - 2, len(fields), "a head bit beyond the fields")
                self.assertIn(fields[bit - 2][1:3], KNOWN_ENC, "a value of an encoding that is not defined")
        return head

    @staticmethod
    def tag(form, enc):
        return {0: "s" if enc in (1, 2, 3) else "u", 1: "f32", 2: "hex"}[form]

    def check_flags(self, head, p, prefix, kind):
        if kind in (3, 5, 4):
            self.assertNotIn(0, head)  # 9.1, 9.5, 10: head bit 0 is zero
        if kind in (5, 4):
            self.assertNotIn(1, head)

    def test_entity_records(self):
        for seed in range(150):
            setup = g.make_setup(random.Random(seed))
            d = Declared(setup)
            tree = make("record", "entity", seed, setup)
            p = paths_of(tree)
            start = paths_of(tree.start) if tree.start else {}
            head = p["head"].val
            self.assertGreaterEqual(p["step"].val, 1)  # 8.2: a step of zero is an error
            entity = start["prev"].val + p["step"].val
            self.assertTrue(1 <= entity < setup.max_entities)
            if 0 in head:
                self.assertEqual(head, (0,))  # head bit 0 with any other bit is an error
                self.assertNotIn("ref", p)
                self.assertIn("start_class", start)
                continue
            if 1 in head:
                self.assertEqual(p["class"].val, p["ref"].val // 2)
                cls = p["class"].val
                self.assertEqual(d.classes[cls][0], 1)
                if p["ref"].val % 2:  # from the baseline: one the client holds for that entity and class
                    self.assertEqual(d.baselines.get(entity), cls)
            else:
                self.assertIn("start_class", start)  # a record without bit 1 needs the base's entry
                cls = start["start_class"].val
                self.assertEqual(d.classes[cls][0], 1)
            self.check_values(d, setup, cls, "", p)

    def test_player_records(self):
        for seed in range(100):
            setup = g.make_setup(random.Random(seed))
            d = Declared(setup)
            tree = make("record", "player", seed, setup)
            p = paths_of(tree)
            start = paths_of(tree.start) if tree.start else {}
            head = p["head"].val
            self.assertNotIn(0, head)
            self.assertNotIn("step", p)
            if 1 in head:
                self.assertEqual(p["ref"].val % 2, 0)  # 8.2: a player record's ref never refers to a baseline
                cls = p["class"].val
            else:
                cls = start["start_class"].val
            self.assertEqual(d.classes[cls][0], 2)
            self.check_values(d, setup, cls, "", p)

    def test_event_cevent_command_baseline_records(self):
        for seed in range(100):
            setup = g.make_setup(random.Random(seed))
            d = Declared(setup)
            for mtype, kind in (("event", 3), ("cevent", 5), ("baseline", 1)):
                p = paths_of(make("record", mtype, seed, setup))
                cls = p["class"].val
                self.assertEqual(d.classes[cls][0], kind)
                head = self.check_values(d, setup, cls, "", p)
                self.check_flags(head, p, "", kind)
                if mtype == "baseline":
                    self.assertFalse({0, 1} & set(head))
                if mtype != "event":
                    self.assertNotIn("cmd", p)
                else:
                    self.assertEqual("cmd" in p, 1 in head)  # 9.1: cmd present when head bit 1 is set
            tree = make("record", "command", seed, setup)
            p = paths_of(tree)
            cls = next(n for n, c in d.classes.items() if c[0] == 4)
            head = self.check_values(d, setup, cls, "", p)
            self.check_flags(head, p, "", 4)
            self.assertNotIn("class", p)

    def test_snapshots(self):
        parts = set()
        for seed in range(200):
            setup = g.make_setup(random.Random(seed))
            d = Declared(setup)
            tree = make("body", "SNAP", seed, setup)
            p = paths_of(tree)
            self.assertEqual(p["level"].val, setup.level)
            self.assertGreaterEqual(p["number"].val, 1)
            self.assertLess(p["base"].val, p["number"].val)  # 8.1: number minus the base's number
            self.assertTrue(p["base"].val == 0 or tree.base is not None)
            self.assertEqual(tree.base is not None, p["base"].val > 0)
            part, last = divmod(p["pf"].val, 2)
            parts.add((part, last))
            self.assertEqual("player/head" in p, part == 0)  # input, player and vis only in part 0
            self.assertEqual("vis" in p, part == 0)
            self.assertEqual("input" in p, part == 0)
            held = dict(tree.base["entities"]) if tree.base else {}
            if tree.base:
                self.assertIsNotNone(tree.base["player"])
                for number, (cls, _row) in tree.base["entities"].items():
                    self.assertEqual(d.classes[cls][0], 1)
                    self.assertLess(number, setup.max_entities)
            if part == 0:
                head = self.check_values(
                    d, setup, p.get("player/class").val if "player/ref" in p else tree.base["player"][0], "player/", p
                )
                self.assertNotIn(0, head)
                if "player/ref" in p:
                    self.assertEqual(p["player/ref"].val % 2, 0)
                    self.assertEqual(d.classes[p["player/class"].val][0], 2)
                else:
                    self.assertIsNotNone(tree.base, "a player record without bit 1 needs a base")
            n = len({k.split("/")[1] for k in p if k.startswith("entities/")})
            entity = 0
            for i in range(n):
                pre = f"entities/{i}/"
                step = p[pre + "step"].val
                self.assertGreaterEqual(step, 1)
                entity += step
                self.assertLess(entity, setup.max_entities)
                head = p[pre + "head"].val
                if 0 in head:
                    self.assertEqual(head, (0,))
                    self.assertIn(entity, held)  # a removal for an entity the base holds
                elif 1 in head:
                    ref = p[pre + "ref"].val
                    cls = p[pre + "class"].val
                    self.assertEqual(ref // 2, cls)
                    self.assertEqual(d.classes[cls][0], 1)
                    if ref % 2:
                        self.assertEqual(d.baselines.get(entity), cls)
                    self.check_values(d, setup, cls, pre, p)
                else:
                    self.assertIn(entity, held)  # no ref: starts from the entity's record in the base
                    self.check_values(d, setup, held[entity][0], pre, p)
        self.assertTrue({(0, 1), (0, 0), (1, 1)} <= parts, parts)

    def test_event_cevent_input_bodies(self):
        for seed in range(100):
            setup = g.make_setup(random.Random(seed))
            d = Declared(setup)
            for mtype, kind in (("EVENT", 3), ("CEVENT", 5)):
                p = paths_of(make("body", mtype, seed, setup))
                n = len({k.split("/")[1] for k in p if k.startswith("records/")})
                for i in range(n):
                    cls = p[f"records/{i}/class"].val
                    self.assertEqual(d.classes[cls][0], kind)
                    head = self.check_values(d, setup, cls, f"records/{i}/", p)
                    self.check_flags(head, p, f"records/{i}/", kind)
            tree = make("body", "INPUT", seed, setup)
            p = paths_of(tree)
            n = len({k.split("/")[1] for k in p if k.startswith("commands/")})
            self.assertLessEqual(n, 32)  # 10: a count above 32 is an error
            self.assertLessEqual(n, p["newest"].val)  # and so is a count above "newest"
            cls = next(c for c, v in d.classes.items() if v[0] == 4)
            for i in range(n):
                head = self.check_values(d, setup, cls, f"commands/{i}/", p)
                self.check_flags(head, p, "", 4)


class TextKindsTest(unittest.TestCase):
    def test_connect_request_answer_refusal(self):
        for tree in all_trees("connect", "request", range(80)):
            data = tree["bytes"].val
            self.assertTrue(data.startswith(b"\xff\xff\xff\xff"))
            self.assertLessEqual(len(data), 544)  # 4.1
            self.assertFalse(any(0x80 <= b <= 0xFE for b in data[4:]))  # no byte 0x80 to 0xFE
        kinds = set()
        for tree in all_trees("connect", "answer", range(120)):
            line = tree["bytes"].val.decode("ascii").rstrip("\n")
            sent = [v.val for k, v in kv.flatten(tree) if k.startswith("sent/")]
            self.assertTrue(1 <= len(sent) <= 8 and len(set(sent)) == len(sent))
            m = re.fullmatch(r"client_connect kpnp=([1-9][0-9]{0,2}) cid=([0-9a-f]{8})", line)
            if m:
                kinds.add("kpnp")
                self.assertIn(int(m.group(1)), sent)
                self.assertNotEqual(int(m.group(2), 16), 0)
            else:
                kinds.add("other")
        self.assertEqual(kinds, {"kpnp", "other"})
        for tree in all_trees("connect", "refusal", range(80)):
            p = paths_of(tree)
            text = p["text"].val
            self.assertEqual(tree.mode, "encode")
            self.assertTrue(all(0x01 <= b <= 0xFE for b in text) and 0x0A not in text)  # 4.3: text-for-user
            text.decode("utf-8")  # a text for the user is UTF-8
            versions = [v.val for k, v in p.items() if k.startswith("versions/")]
            self.assertTrue(1 <= len(versions) <= 8 and all(1 <= v <= 999 for v in versions))
            self.assertGreaterEqual(p["request_len"].val, 19)
            self.assertLessEqual(p["request_len"].val, 544)

    def test_split_line_has_no_line_end_byte(self):
        for tree in all_trees("connect", "split", range(60)):
            data = tree["bytes"].val
            self.assertFalse({0x00, 0x0A, 0xFF} & set(data))  # 4.1: the line ends at LF, a zero byte or 0xFF

    def test_stuffed_and_units(self):
        for tree in all_trees("stuffed", None, range(80)):
            self.assertTrue(len(tree["bytes"].val) >= 1)
            self.assertNotIn(0, tree["bytes"].val)
        firsts = set()
        for tree in all_trees("unit", "legacy", range(100)):
            data = tree["bytes"].val
            self.assertTrue(len(data) >= 1)  # a unit holds at least the byte that names its message
            firsts.add(data[0])
        self.assertTrue({9, 10} & firsts and set(LEGACY_NUMBERS) & firsts)
        for tree in all_trees("unit", "gamedata", range(100)):
            data = tree["bytes"].val
            self.assertIn(data[0], range(1, 9))  # the first item names a kind; only 1 to 3 give a message number

    def test_demo(self):
        for tree in all_trees("demo", None, range(60)):
            p = paths_of(tree)
            n = len({k.split("/")[1] for k in p if k.startswith("records/")})
            kinds = [p[f"records/{i}/kind"].val for i in range(n)]
            self.assertEqual(kinds[:2], [1, 2])  # 13: one of kind 1, then one of kind 2, before any other
            self.assertEqual(kinds[-1], 5)  # the recording ended in order
            self.assertEqual(kinds.count(5), 1)
            self.assertEqual(p["records/0/time"].val, 0)  # 13: zero in the first record
            self.assertEqual(p[f"records/{n - 1}/body"].val, b"")
            for i in range(n):
                self.assertNotEqual(p[f"records/{i}/kind"].val, 0)
            client = hello_params(p["records/0/body"].val)
            server = hello_params(p["records/1/body"].val)
            offered = [v for pid, v in client if pid == 1]
            self.assertEqual(len(offered), 1)
            self.assertIn(server_offered(p["records/1/body"].val)[0], client_offered(p["records/0/body"].val))
            client_exts = {name for pid, name in client_extensions(p["records/0/body"].val)}
            server_exts = [name for pid, name in client_extensions(p["records/1/body"].val)]
            self.assertTrue(set(server_exts) <= client_exts, "the server lists only extensions the client listed")
            self.assertEqual(len(server_exts), len(set(server_exts)))
            self.assertEqual(len([1 for pid, _ in server if pid == 1]), 1)
            for i in range(2, n):
                kind, body = p[f"records/{i}/kind"].val, p[f"records/{i}/body"].val
                if kind in (3, 4):
                    pos, types = 0, []
                    while pos < len(body):
                        mtype, pos = take_varint(body, pos)
                        length, pos = take_varint(body, pos)
                        types.append(mtype)
                        pos += length
                    self.assertEqual(pos, len(body))
                    self.assertTrue(types)
                    self.assertFalse({11, 23} & set(types), "no LEVEL or READY: the level before them is missing")
                    if kind == 4:
                        self.assertFalse({0, 1} & set(types))  # no STREAM and no PAD


class StartParamsTest(unittest.TestCase):
    def test_start_params_names_every_field_of_the_base(self):
        setup = g.make_setup(random.Random(3))
        base = g.gen_base(random.Random(4), setup)
        self.assertTrue(base["entities"])
        params = dict(g.start_params(base))
        self.assertEqual(params["player/class"].val, base["player"][0])
        self.assertTrue(base["player"][1])
        for name, lit in base["player"][1].items():
            self.assertEqual(params[f"player/{name.decode('ascii')}"], lit)
        for number, (cls, row) in base["entities"].items():
            self.assertEqual(params[f"entity/{number}/class"].val, cls)
            for name, lit in row.items():
                self.assertEqual(params[f"entity/{number}/{name.decode('ascii')}"], lit)
        self.assertEqual(g.start_params(None), [])


if __name__ == "__main__":
    unittest.main()
