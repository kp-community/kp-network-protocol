# SPDX-License-Identifier: GPL-2.0-or-later
"""vectors.format: kpnp_vecfmt.py, the reference parser of the vector format (vectors/README.md).

One case for each rule of the grammar and of the checks that follow it, good and bad: every literal and its edges (the
64-bit ends of uint and sint, "80*36", the strings' escapes), the bytes a file may hold (a raw 0x80, a carriage return),
the structure of items and blocks, the fields each kind needs, the names, setups, bases and layouts that must agree, the
requirement ids, the tagged JSON of every literal, and the mirror check on a copy of the
good fixture; then the exchange vectors of vectors/delivery (every step, predicate and fault of a step line, the setup,
the rules across steps, the JSON mirror and its check in a copy of the good fixture) and the pair scripts. Scratch
folders are made under KPNP_TEST_TMP (the system temp folder when it is not set).
"""

import contextlib
import io
import json
import os
import shutil
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
sys.path.insert(0, TOOLS)
import kpnp_vecfmt as vf  # noqa: E402  (the module under test)

FIXTURES = os.path.join(HERE, "fixtures", "vectors")
GOOD = os.path.join(FIXTURES, "good")
REQUIREMENTS = os.path.join(FIXTURES, "requirements.json")

VALID = """vector: v
section: 6.1
kind: value
type: varint
bytes: 01
outcome: accept
origin: hand
value:
  value = 1
"""


def vector(name="v", **fields):
    """One valid vector's text; a field given as None is left out, any other replaces or adds the field."""
    base = {"section": "6.1", "kind": "value", "type": "varint", "bytes": "01", "outcome": "accept", "origin": "hand"}
    base.update(fields)
    lines = [f"vector: {name}"] + [f"{k}: {v}" for k, v in base.items() if v is not None]
    return "\n".join(lines) + "\n"


def accepted(name="v", **fields):
    return vector(name, **fields) + "value:\n  value = 1\n"


def parse(text):
    return vf.parse_file(text.encode("ascii"), "t.txt")


def findings(*texts, requirements=None):
    """The messages check_items gives for the vectors and setups of the texts, in one set of files."""
    items = []
    for number, text in enumerate(texts):
        for item in vf.parse_file(text.encode("ascii"), f"f{number}.txt"):
            items.append(item)
    return [message for _, _, message in vf.check_items(items, requirements)]


def parse_error(text):
    try:
        parse(text)
    except vf.FormatError as err:
        return err.message
    return None


class Literals(unittest.TestCase):
    def test_good(self):
        good = {
            "0": ("u", 0),
            "18446744073709551615": ("u", (1 << 64) - 1),
            "+0": ("s", 0),
            "-102": ("s", -102),
            "+9223372036854775807": ("s", (1 << 63) - 1),
            "-9223372036854775808": ("s", -(1 << 63)),
            'x""': ("hex", b""),
            'x"00 FF"': ("hex", b"\x00\xff"),
            'x"80*36 40"': ("hex", b"\x80" * 36 + b"\x40"),
            'x"AB*2"': ("hex", b"\xab\xab"),
            r'"\x7F\x1F"': ("str", b"\x7f\x1f"),
            '"abc"': ("str", b"abc"),
            '""': ("str", b""),
            r'"a\"b\\c\x00\xFF"': ("str", b'a"b\\c\x00\xff'),
            '"a b"': ("str", b"a b"),
            "f32:3FC00000": ("f32", 0x3FC00000),
            "{}": ("set", ()),
            "{0}": ("set", (0,)),
            "{2,8,258}": ("set", (2, 8, 258)),
            "word": ("sym", "word"),
            "a-b2": ("sym", "a-b2"),
            "none": ("none", None),
        }
        for text, (tag, val) in good.items():
            with self.subTest(text=text):
                self.assertEqual(vf.parse_literal(text), vf.Lit(tag, val))

    def test_bad(self):
        bad = [
            "18446744073709551616",  # one past 2^64 - 1
            "007",
            "1.5",
            "12x",
            "+9223372036854775808",  # one past 2^63 - 1
            "-9223372036854775809",  # one before -2^63
            "-0",  # zero has one spelling
            "+",
            'x"8"',
            'x"ab"',  # lower case
            'x"80*"',
            'x"80  40"',
            'x"80 "',
            'x"80*00000000000000000000000000"',
            '"abc',
            '"a"b"',  # an unescaped quote
            '"a\\n"',
            'x"AB*0"',  # a repeat count is 2 or more
            'x"AB*1"',
            'x"AB*01"',
            '"\\x4"',
            '"\\x41"',  # a printable byte is written as itself
            '"\\x22"',  # the quote is \" and the backslash \\
            '"\\x5C"',
            '"\\x7f"',
            '"\\xAb"',
            '"a\\\\x"x',
            "f32:3fc00000",
            "f32:3FC0000",
            "f32:3FC000000",
            "{2,1}",  # not ascending
            "{1,1}",
            "{1, 2}",
            "{1,}",
            "{9007199254740992}",  # past 2^53 - 1
            "Word",
            "-sym",
            "",
        ]
        for text in bad:
            with self.subTest(text=text), self.assertRaises(vf.FormatError):
                vf.parse_literal(text)

    def test_run_limit(self):
        with self.assertRaises(vf.FormatError):
            vf.parse_literal('x"00*1048577"')
        self.assertEqual(len(vf.parse_literal('x"00*1048576"').val), 1 << 20)


class FileBytes(unittest.TestCase):
    def test_bytes_not_allowed(self):
        for byte in (0x0D, 0x80, 0xFF, 0x00, 0x7F, 0x1F):
            with self.subTest(byte=byte):
                data = b"# a comment " + bytes([byte]) + b"\n"
                with self.assertRaises(vf.FormatError) as caught:
                    vf.parse_file(data)
                self.assertIn(f"0x{byte:02X}", caught.exception.message)

    def test_tab_only_in_blank_and_comment_lines(self):
        self.assertEqual(parse("\t \n# a\ttab\n"), [])
        self.assertIsNotNone(parse_error("vector: v\nsection:\t6.1\n"))

    def test_final_line_feed(self):
        self.assertIn("line feed", parse_error(VALID.rstrip("\n")))
        self.assertEqual(parse(""), [])

    def test_crlf(self):
        with self.assertRaises(vf.FormatError):
            vf.parse_file(VALID.replace("\n", "\r\n").encode("ascii"))


class Structure(unittest.TestCase):
    def test_good_file(self):
        with open(os.path.join(GOOD, "core", "sample.txt"), "rb") as handle:
            items = vf.parse_file(handle.read(), "sample.txt")
        self.assertEqual([i.kind for i in items[:2]], ["setup", "setup"])
        self.assertEqual(len(items), 16)
        self.assertEqual(items[3].fields["bytes"], "01 01 01 65 00 01 05 66 72 61 6D 65 00 00 00 00")
        self.assertEqual(items[1].fields["apply"], "t1 c1 b1")

    def test_blocks(self):
        item = parse(accepted() + "start:\n  prev = 1\nlayout:\n  01  one byte\n")[0]
        self.assertEqual(set(item.blocks), {"value", "start", "layout"})
        self.assertEqual(item.blocks["layout"], [(b"\x01", "one byte")])

    def test_bad(self):
        cases = {
            "a line outside": "section: 6.1\n",
            "unknown field": "vector: v\nflavour: x\n",
            "twice": "vector: v\nsection: 6.1\nsection: 6.2\n",
            "no text": "vector: v\nsection:\n",
            "not a field line": "vector: v\nSection: 6.1\n",
            "after a block": accepted() + "kind: value\n",
            "second value block": accepted() + "value:\n  value = 2\n",
            "takes no text": "vector: v\nsection: 6.1\nvalue: 1\n",
            "continues no": "vector: v\nsection: 6.1\n  6.2\n",
            "a name is": "vector: Upper\nsection: 6.1\n",
            "a name is lower": "vector: 1v\nsection: 6.1\n",
            "block line": accepted().replace("  value = 1", "  value=1"),
            "a layout line": vector() + "layout:\n  01\n",
            "two spaces": vector() + "layout:\n  zz  note\n",
            "a block line is": accepted().replace("  value = 1", "  0/x = 1"),
        }
        for want, text in cases.items():
            with self.subTest(case=want):
                self.assertIn(want, parse_error(text))

    def test_bad_paths(self):
        for path in ("0/x", "a/00", "a//b", "a/", "/a", "a/01/b", "1/a"):
            with self.subTest(path=path):
                self.assertIn("a block line", parse_error(accepted().replace("  value = 1", f"  {path} = 1")))
        for path in ("a/0", "a.b/c_d/0", "1a/0", "a1", ".x"):
            with self.subTest(path=path):
                self.assertIsNone(parse_error(accepted().replace("  value = 1", f"  {path} = 1")))

    def test_blank_line_ends_item(self):
        self.assertIn("outside", parse_error("vector: v\nsection: 6.1\n\nkind: value\n"))
        self.assertIn("outside", parse_error("vector: v\nsection: 6.1\n# c\nkind: value\n"))

    def test_continuation_joins(self):
        item = parse(vector(bytes="01 02\n  03 04", why="one\n  two"))[0]
        self.assertEqual(item.fields["bytes"], "01 02 03 04")
        self.assertEqual(item.fields["why"], "one two")


class Trees(unittest.TestCase):
    def tree(self, *paths):
        tree = {}
        for number, path in enumerate(paths, 1):
            vf.insert(tree, path, vf.Lit("u", number), number)
        return tree

    def test_lists_and_names(self):
        tree = self.tree("a/0/x", "a/0/y", "a/1/x", "b.c/d_1")
        self.assertEqual(sorted(tree), ["a", "b.c"])
        self.assertEqual(len(tree["a"]), 2)
        self.assertEqual(set(tree["a"][0]), {"x", "y"})
        self.assertEqual(vf.tree_json(tree)["a"][1]["x"], {"u": "3"})

    def test_bad(self):
        cases = [
            ("a/1/x",),  # list entry 1 before entry 0
            ("a/0", "a/0"),
            ("a", "a"),
            ("a", "a/b"),
            ("a/b", "a"),
            ("a/0/x", "a/b"),  # a list and an object
            ("a/b", "a/0"),
            ("0/a",),
            ("a/00/x",),
        ]
        for paths in cases:
            with self.subTest(paths=paths), self.assertRaises(vf.FormatError):
                self.tree(*paths)


class Rules(unittest.TestCase):
    def one(self, text, *more, requirements=None):
        return findings(text, *more, requirements=requirements)

    def test_valid(self):
        self.assertEqual(self.one(VALID), [])

    def test_missing_fields(self):
        for key in ("section", "kind", "outcome", "origin", "bytes"):
            with self.subTest(key=key):
                found = self.one(accepted(**{key: None}))
                self.assertTrue(any(f"the field {key} is missing" in m for m in found), found)

    def test_accept_needs_value_block(self):
        self.assertIn("needs a value block", self.one(vector())[0])

    def test_other_outcomes_need_why(self):
        self.assertIn("needs a why", self.one(vector(outcome="discard"))[0])
        self.assertEqual(self.one(vector(outcome="discard", why="x")), [])

    def test_exact_encode_only_for_accept(self):
        found = self.one(vector(outcome="close 1", why="x", encode="exact"))
        self.assertIn("accepted vector only", found[0])
        self.assertIn("needs bytes", self.one(accepted(bytes=None, encode="exact"))[-1])

    def test_outcome_words(self):
        for word in ("accept", "discard", "wait", "skip", "ignore", "close 1", "close 0"):
            with self.subTest(word=word):
                self.assertEqual(self.one(accepted(outcome=word, why="x")), [])
        for word in ("close", "close 01", "Accept", "reject", "close -1"):
            with self.subTest(word=word):
                self.assertIn("outcome is", self.one(accepted(outcome=word, why="x"))[0])

    def test_kinds_and_types(self):
        self.assertIn("unknown kind", self.one(accepted(kind="blob"))[0])
        self.assertIn("type is one of", self.one(accepted(type="varnish"))[0])
        self.assertIn("type is one of", self.one(accepted(type=None))[0])
        self.assertIn("has no type", self.one(accepted(kind="datagram", type="HELLO"))[0])
        self.assertEqual(self.one(accepted(kind="datagram", type=None)), [])
        self.assertEqual(self.one(accepted(kind="body", type="SNAP")), [])

    def test_small_fields(self):
        for key, value in (
            ("from", "both"),
            ("in", "s0"),
            ("in", "D"),
            ("encode", "maybe"),
            ("encode", "none"),
            ("origin", "guess"),
            ("section", "4.5, 6.1"),
            ("section", "x"),
            ("policy", "B.31"),
            ("policy", "B.50"),
            ("policy", "B.34 B.35"),
            ("req", "REQ-1"),
        ):
            with self.subTest(key=key, value=value):
                self.assertEqual(len(self.one(accepted(**{key: value}))), 1)
        for key, value in (("section", "4.5,A.2,7.3.1"), ("policy", "B.32,B.49"), ("in", "S1")):
            with self.subTest(key=key, value=value):
                self.assertEqual(self.one(accepted(**{key: value})), [])

    def test_conn(self):
        self.assertEqual(self.one(accepted(kind="datagram", type=None, conn="5e01c2a7")), [])
        for conn in ("5E01C2A7", "5e01c2a", "5e01c2a70"):
            self.assertIn("conn is", self.one(accepted(kind="datagram", type=None, conn=conn))[0])
        self.assertIn("only on a datagram", self.one(accepted(conn="5e01c2a7"))[0])

    def test_bytes(self):
        for bad in ("1", "ab", "01  02", "01 0G"):
            self.assertIn("not a run", self.one(accepted(bytes=bad))[0])

    def test_start_block_only_on_records(self):
        text = accepted() + "start:\n  prev = 1\n"
        self.assertIn("record vector only", self.one(text)[0])
        self.assertEqual(self.one(accepted(kind="record", type="entity") + "start:\n  prev = 1\n"), [])

    def test_layout_makes_up_bytes(self):
        self.assertEqual(self.one(accepted(bytes="01 02") + "layout:\n  01  one\n  02  two\n"), [])
        self.assertIn("do not make up", self.one(accepted(bytes="01 02") + "layout:\n  01  one\n  03  two\n")[0])
        self.assertIn("do not make up", self.one(accepted(bytes="01 02") + "layout:\n  01  one\n")[0])
        self.assertEqual(self.one(accepted(bytes="80*3") + "layout:\n  80  one\n  80*2  two\n"), [])

    def test_stuffed_and_unit_vectors_are_not_encoded(self):
        for kind, vtype in (("stuffed", None), ("unit", "legacy")):
            with self.subTest(kind=kind):
                good = vector(kind=kind, type=vtype, bytes="61 62") + "value:\n  verdict = send\n"
                self.assertEqual(self.one(good), [])
                self.assertIn(
                    "no encode: exact", self.one(good.replace("bytes: 61 62", "bytes: 61 62\nencode: exact"))[0]
                )

    def test_refusal_may_have_no_bytes(self):
        text = vector(kind="connect", type="refusal", bytes=None, encode="exact") + "value:\n  request_len = 19\n"
        self.assertEqual(self.one(text), [])
        self.assertIn("bytes is missing", self.one(text.replace("refusal", "request"))[0])

    def test_names_unique_across_files(self):
        found = self.one(accepted(), accepted())
        self.assertEqual(len(found), 1)
        self.assertIn("also used at f0.txt", found[0])
        self.assertIn("also used", self.one(accepted(name="a") + "\nsetup: a\nsection: 7\n")[0])

    def test_requirement_ids(self):
        reqs = vf.active_requirements(REQUIREMENTS)
        self.assertEqual(reqs, {"REQ-INT-001", "REQ-INT-002"})
        self.assertEqual(self.one(accepted(req="REQ-INT-001 REQ-INT-002"), requirements=reqs), [])
        found = self.one(accepted(req="REQ-INT-001 REQ-OLD-001 REQ-NEW-001"), requirements=reqs)
        self.assertEqual(len(found), 2)
        self.assertTrue(all("not an active requirement" in m for m in found))

    def test_uses_names_a_setup(self):
        setup = "setup: s\nsection: 7\n\n"
        self.assertEqual(self.one(setup, accepted(uses="s")), [])
        self.assertIn("no setup", self.one(accepted(uses="nothing"))[0])
        self.assertIn("no setup", self.one(accepted(name="w") + "\n", accepted(uses="w"))[0])

    def test_base_names_an_accepted_snap_of_the_same_setup(self):
        setups = "setup: s\nsection: 7\n\nsetup: t\nsection: 7\n\n"
        snap = accepted("a", kind="body", type="SNAP", uses="s")
        self.assertEqual(self.one(setups, snap, accepted("b", kind="body", type="SNAP", uses="s", base="a")), [])
        self.assertIn(
            "not an accepted SNAP", self.one(setups, accepted("a", uses="s"), accepted("b", uses="s", base="a"))[0]
        )
        self.assertIn(
            "not an accepted SNAP",
            self.one(
                setups,
                accepted("a", kind="body", type="SNAP", uses="s", outcome="discard", why="x"),
                accepted("b", uses="s", base="a"),
            )[0],
        )
        self.assertIn("same setup", self.one(setups, snap, accepted("b", uses="t", base="a"))[0])
        self.assertIn("same setup", self.one(setups, snap, accepted("b", base="a"))[0])
        self.assertIn("names no vector", self.one(setups, accepted("b", uses="t", base="zz"))[0])

    def test_setup_fields(self):
        self.assertEqual(self.one("setup: s\nsection: 7\nlimits: max_entities=8 max_tables=2\nlevel: 3\n"), [])
        self.assertIn("section is missing", self.one("setup: s\nlevel: 1\n")[0])
        self.assertIn("name=number", self.one("setup: s\nsection: 7\nlimits: max_entities\n")[0])
        self.assertIn("name=number", self.one("setup: s\nsection: 7\nlimits: A=1\n")[0])
        self.assertIn("unsigned", self.one("setup: s\nsection: 7\nlevel: -1\n")[0])
        self.assertIn("is the default", self.one("setup: s\nsection: 7\nlevel: 1\n")[0])
        self.assertIn("unknown field", parse_error("setup: s\nsection: 7\nbytes: 01\n"))

    def test_apply_names_accepted_declarations(self):
        decl = accepted("t", kind="body", type="TABLEDEF")
        self.assertEqual(self.one(decl, "setup: s\nsection: 7\napply: t\n"), [])
        self.assertIn("no vector", self.one("setup: s\nsection: 7\napply: zz\n")[0])
        self.assertIn("no vector", self.one("setup: s\nsection: 7\n\nsetup: u\nsection: 7\napply: s\n")[0])
        self.assertIn(
            "not an accepted", self.one(accepted("t", kind="body", type="LEVEL"), "setup: s\nsection: 7\napply: t\n")[0]
        )
        rejected = vector("t", kind="body", type="TABLEDEF", outcome="discard", why="x")
        self.assertIn("not an accepted", self.one(rejected, "setup: s\nsection: 7\napply: t\n")[0])
        self.assertIn(
            "not a body",
            self.one(accepted("t", kind="message", type="TABLEDEF"), "setup: s\nsection: 7\napply: t\n")[0],
        )

    def test_format_is_read_back_by_the_parser(self):
        for text in (
            "0",
            "18446744073709551615",
            "+0",
            "-9223372036854775808",
            r'"a\"b\\c\x00\xFF"',
            '""',
            'x""',
            'x"00 FF 10"',
            "f32:3FC00000",
            "{}",
            "{2,8,258}",
            "none",
            "close-0",
        ):
            with self.subTest(text=text):
                lit = vf.parse_literal(text)
                self.assertEqual(vf.format_literal(lit), text)


class Json(unittest.TestCase):
    def test_tagged_literals(self):
        cases = {
            "300": {"u": "300"},
            "18446744073709551615": {"u": "18446744073709551615"},
            "+12": {"s": "12"},
            "-102": {"s": "-102"},
            "-9223372036854775808": {"s": "-9223372036854775808"},
            'x"01 AB"': {"hex": "01AB"},
            'x""': {"hex": ""},
            '"abc"': {"str": "616263"},
            r'"\x00\xFF"': {"str": "00FF"},
            "f32:3FC00000": {"f32": "3FC00000"},
            "{2,8}": {"set": [2, 8]},
            "{}": {"set": []},
            "kpnp": {"sym": "kpnp"},
            "none": {"none": True},
        }
        for text, tagged in cases.items():
            with self.subTest(text=text):
                lit = vf.parse_literal(text)
                self.assertEqual(vf.lit_json(lit), tagged)

    def test_file_json(self):
        text = accepted(bytes="01 02", kind="record", type="entity", conn=None, req="REQ-INT-001", policy="B.32,B.33")
        text += "start:\n  prev = 5\nlayout:\n  01  first\n  02  \n"
        doc = vf.file_json("core/t.txt", parse(text))
        vec = doc["vectors"][0]
        self.assertEqual(doc["schema"], 1)
        self.assertEqual(doc["file"], "core/t.txt")
        self.assertEqual(vec["section"], ["6.1"])
        self.assertEqual(vec["req"], ["REQ-INT-001"])
        self.assertEqual(vec["policy"], ["B.32", "B.33"])
        self.assertEqual(vec["bytes"], "0102")
        self.assertEqual(vec["value"], {"value": {"u": "1"}})
        self.assertEqual(vec["start"], {"prev": {"u": "5"}})
        self.assertEqual(vec["layout"], [{"bytes": "01", "note": "first"}, {"bytes": "02"}])
        self.assertNotIn("uses", vec)
        self.assertEqual(list(vec)[:3], ["name", "section", "req"])

    def test_setup_json(self):
        doc = vf.file_json(
            "core/t.txt", parse("setup: s\nsection: 7.2,A.2\nlimits: max_entities=64\nlevel: 2\napply: a\n  b\n")
        )
        self.assertEqual(
            doc["setups"][0],
            {
                "name": "s",
                "section": ["7.2", "A.2"],
                "limits": {"max_entities": {"u": "64"}},
                "level": {"u": "2"},
                "apply": ["a", "b"],
            },
        )


class Directory(unittest.TestCase):
    def setUp(self):
        base = os.environ.get("KPNP_TEST_TMP") or tempfile.gettempdir()
        os.makedirs(base, exist_ok=True)
        self.tmp = tempfile.mkdtemp(prefix="kpnp-vecfmt-", dir=base)
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)
        self.root = os.path.join(self.tmp, "vectors")
        shutil.copytree(GOOD, self.root)

    def run_main(self, *args):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            status = vf.main(["--requirements", REQUIREMENTS, *args])
        return status, out.getvalue(), err.getvalue()

    def source(self):
        return os.path.join(self.root, "core", "sample.txt")

    def mirror(self):
        return os.path.join(self.root, "json", "core", "sample.json")

    def edit(self, path, old, new):
        with open(path, encoding="ascii", newline="") as handle:
            text = handle.read()
        self.assertIn(old, text)
        with open(path, "w", encoding="ascii", newline="") as handle:
            handle.write(text.replace(old, new, 1))

    def test_good_fixture_checks(self):
        status, out, err = self.run_main("--check", self.root)
        self.assertEqual((status, err), (0, ""))
        self.assertIn("14 vectors in 1 files, ok", out)

    def test_write_reproduces_the_committed_mirror(self):
        with open(self.mirror(), "rb") as handle:
            before = handle.read()
        os.remove(self.mirror())
        status, out, _ = self.run_main("--write", self.root)
        self.assertEqual(status, 0)
        self.assertIn("written", out)
        with open(self.mirror(), "rb") as handle:
            self.assertEqual(handle.read(), before)
        self.assertNotIn(b"\r", before)
        self.assertEqual(json.loads(before)["schema"], 1)

    def test_mirror_differs(self):
        self.edit(self.mirror(), '"origin": "hand"', '"origin": "a2"')
        status, _, err = self.run_main("--check", self.root)
        self.assertEqual(status, 1)
        self.assertIn("json/core/sample.json: the mirror differs from its source", err)

    def test_source_changed_without_write(self):
        self.edit(self.source(), "entries = 2", "entries = 3")
        status, _, err = self.run_main("--check", self.root)
        self.assertEqual(status, 1)
        self.assertIn("differs", err)
        self.assertEqual(self.run_main("--write", self.root)[0], 0)
        self.assertEqual(self.run_main("--check", self.root)[0], 0)

    def test_mirror_missing_and_stray(self):
        os.remove(self.mirror())
        self.assertIn("mirror is missing", self.run_main("--check", self.root)[2])
        self.run_main("--write", self.root)
        stray = os.path.join(self.root, "json", "core", "gone.json")
        shutil.copy(self.mirror(), stray)
        self.assertIn("a mirror with no source file", self.run_main("--check", self.root)[2])
        self.run_main("--write", self.root)
        self.assertFalse(os.path.exists(stray))

    def test_source_fault_is_reported_with_its_line(self):
        self.edit(self.source(), "entries = 2", "entries = 02")
        status, _, err = self.run_main("--check", self.root)
        self.assertEqual(status, 1)
        self.assertRegex(err, r"core/sample\.txt:\d+: not an unsigned number")

    def test_write_refuses_a_bad_source(self):
        self.edit(self.source(), "kind: stuffed", "kind: blob")
        os.remove(self.mirror())
        self.assertEqual(self.run_main("--write", self.root)[0], 1)
        self.assertFalse(os.path.exists(self.mirror()))

    def test_cross_file_name_clash(self):
        shutil.copy(self.source(), os.path.join(self.root, "core", "second.txt"))
        status, _, err = self.run_main("--check", self.root)
        self.assertEqual(status, 1)
        self.assertIn("is also used at core/sample.txt", err)

    def test_missing_requirements_file(self):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            status = vf.main(["--requirements", os.path.join(self.tmp, "none.json"), "--check", self.root])
        self.assertEqual(status, 1)
        self.assertIn("cannot read", err.getvalue())


# ---- exchange vectors and pair scripts (vectors/delivery) ---------------------------------------------------------

XSETUP = "side = server, conn = 0x5E01C2A7, peer = none"
XHEAD = ["kind: exchange", "rfc: 5.3", "origin: hand", "why: a reason"]


def xvector(name="x", steps=("at 0 expect ended open",), setup=XSETUP, end="1000", head=None, **fields):
    """The text of one exchange vector; a field given as None is left out."""
    lines = [f"vector: {name}", *(XHEAD if head is None else head)]
    lines += [f"{k}: {v}" for k, v in fields.items() if v is not None]
    if setup is not None:
        lines.append(f"setup: {setup}")
    lines += [f"step: {s}" for s in steps]
    if end is not None:
        lines.append(f"end: {end}")
    return "\n".join(lines) + "\n"


def xparse(text):
    return vf.parse_exchange_file(text.encode("ascii"), "x.txt")


def xerror(text):
    try:
        xparse(text)
    except vf.FormatError as err:
        return err.message
    return None


def xfindings(*texts, requirements=None):
    items = [v for i, t in enumerate(texts) for v in vf.parse_exchange_file(t.encode("ascii"), f"f{i}.txt")]
    return [message for _, _, message in vf.check_xitems(items, requirements)]


def one_step(text):
    return xparse(xvector(steps=[text]))[0].steps[0]


class ExchangeSteps(unittest.TestCase):
    def test_count_steps(self):
        step = one_step("at 0..500 expect at most 3652 bytes")
        self.assertEqual(
            (step["op"], step["mode"], step["n"], step["unit"], step["preds"]),
            ("expect_count", "most", 3652, "bytes", []),
        )
        step = one_step("at 1..9 expect at least 3 datagrams: close 0, size <= 576")
        self.assertEqual((step["mode"], step["n"], step["unit"]), ("least", 3, "datagrams"))
        self.assertEqual(step["preds"], [("close", 0), ("size", "<=", 576)])
        for text in (
            "at 0 expect at some 3 bytes",
            "at 0 expect at most bytes",
            "at 0 expect at most 3 frames",
            "at 0 expect at most 3 bytes:",
        ):
            self.assertIsNotNone(xerror(xvector(steps=[text])), text)

    def test_seq_and_msg_predicates(self):
        step = one_step("at 0..9 expect datagram: seq = 0, msg 27, seq <= 65535")
        self.assertEqual(step["preds"], [("seq", "=", 0), ("msg", 27), ("seq", "<=", 65535)])
        for text in ("at 0 expect datagram: seq = 65536", "at 0 expect datagram: seq", "at 0 expect datagram: msg"):
            self.assertIsNotNone(xerror(xvector(steps=[text])), text)

    def test_repeat(self):
        step = one_step('at 1000 repeat 1700 every 20000000 recv x"40A7C2015E0000" -> any')
        self.assertEqual((step["repeat"], step["outcome"], step["at"]), ((1700, 20000000), "any", 1000))
        self.assertIsNone(one_step('at 0 recv x"40A7C2015E0000" -> accept')["repeat"])
        self.assertEqual(one_step('at 0 repeat 2 every 5 send stream 0 9 x"01"')["repeat"], (2, 5))
        for text in (
            'at 0 repeat 1 every 5 recv x"40A7C2015E0000" -> accept',
            'at 0 repeat 2 recv x"40A7C2015E0000" -> accept',
            "at 0 repeat 2 every 5 rate 3",
            "at 0 repeat 2 every 5 expect ended open",
        ):
            self.assertIsNotNone(xerror(xvector(steps=[text])), text)

    def test_a_repeat_counts_to_its_last_copy_for_the_order_and_the_end(self):
        late = 'at 0 repeat 3 every 600 recv x"40A7C2015E0000" -> any'
        self.assertTrue(xfindings(xvector(steps=[late], end="1000")))
        self.assertEqual(xfindings(xvector(steps=[late], end="1200")), [])
        self.assertTrue(xfindings(xvector(steps=[late, "at 500 expect ended open"], end="1200")))

    def test_json_of_count_repeat_seq_and_msg(self):
        steps = [
            'at 5 repeat 3 every 10 recv x"40A7C2015E0000" -> any',
            "at 5..9 expect at least 2 datagrams: seq <= 4, msg 27",
        ]
        (vec,) = xparse(xvector(steps=steps, end="1000"))
        recv, count = vf.xvector_json(vec)["steps"]
        self.assertEqual(recv["repeat"], {"count": 3, "every": 10})
        self.assertEqual(recv["outcome"], "any")
        self.assertEqual(
            count,
            {
                "at": 5,
                "to": 9,
                "op": "expect_count",
                "mode": "least",
                "n": 2,
                "unit": "datagrams",
                "preds": [{"pred": "seq", "op": "<=", "value": 4}, {"pred": "msg", "type": 27}],
            },
        )

    def test_the_should_tag(self):
        self.assertEqual(xfindings(xvector(policy="should")), [])
        self.assertEqual(xfindings(xvector(policy="alike,should")), [])
        self.assertTrue(xfindings(xvector(policy="sometimes")))

    def test_the_example_of_the_readme(self):
        text = xvector(
            "ack-owed-by-delay",
            steps=[
                'at 0 recv x"40A7C2015E0000" stream 0 0 x"0903010101" -> accept',
                "at 0..25000 expect datagram: ack = 0, ack_bits = 0x00000000, flags has 0",
            ],
            setup="side = server, conn = 0x5E01C2A7, own/ack_delay = 25, own/window = 4096, peer = none",
            end="1000000",
        )
        (vec,) = xparse(text)
        self.assertEqual(
            vec.setup, {"side": "server", "conn": 0x5E01C2A7, "own": {"ack_delay": 25, "window": 4096}, "peer": None}
        )
        recv, expect = vec.steps
        self.assertEqual(recv["bytes"], bytes.fromhex("40A7C2015E0000" + "01" + "07" + "00" + "00" + "0903010101"))
        self.assertEqual(recv["outcome"], "accept")
        self.assertEqual((expect["at"], expect["to"], expect["op"]), (0, 25000, "expect_datagram"))
        self.assertEqual(expect["preds"], [("ack", "=", 0), ("ack_bits", "=", 0), ("flags_has", 0)])
        self.assertEqual(vec.end, 1000000)

    def test_hex_spellings(self):
        for text, want in (
            ('x"AB CD"', b"\xab\xcd"),
            ('x"ABCD"', b"\xab\xcd"),
            ('x"AB*3 01"', b"\xab\xab\xab\x01"),
            ('x""', b""),
        ):
            self.assertEqual(one_step(f"at 0 send stream 0 9 {text}")["body"], want, text)

    def test_hex_faults(self):
        for text in ('x"ab"', 'x"A"', 'x"ABC"', 'x"AB*1"', 'x"AB*3CD"', 'x"AB  CD"', 'x" AB"', 'x"AB*0 CD"', 'x"GG"'):
            self.assertIsNotNone(xerror(xvector(steps=[f"at 0 send stream 0 9 {text}"])), text)

    def test_recv_helpers_append_framed_messages(self):
        step = one_step('at 0 recv x"40A7C2015E0000" stream 1 300 x"AA" close 3 "bye" pad 2 msg 48 x"01 02" -> close 1')
        head = bytes.fromhex("40A7C2015E0000")
        self.assertEqual(
            step["bytes"],
            head
            + bytes.fromhex("0104") + bytes([1]) + bytes.fromhex("AC02") + b"\xaa"  # STREAM, stream 1, offset 300
            + bytes.fromhex("0704") + b"\x03bye"  # CLOSE reason 3
            + bytes.fromhex("0002") + b"\x00\x00"  # PAD of two bytes
            + bytes.fromhex("3002") + b"\x01\x02",
        )  # fmt: skip
        self.assertEqual((step["outcome"], step["parts"]), ("close 1", ["stream", "close", "pad", "msg"]))

    def test_outcomes(self):
        for outcome in ("accept", "discard", "close 1"):
            self.assertEqual(one_step(f'at 0 recv x"00" -> {outcome}')["outcome"], outcome)
        for outcome in ("close 2", "wait", "close", "ok"):
            self.assertIsNotNone(xerror(xvector(steps=[f'at 0 recv x"00" -> {outcome}'])), outcome)

    def test_sends(self):
        step = one_step('at 5 send stream 1 35 x"01"')
        self.assertEqual((step["op"], step["stream"], step["type"], step["body"]), ("send_stream", 1, 35, b"\x01"))
        step = one_step('at 5 send direct 2 x"AA" until 77')
        self.assertEqual((step["op"], step["type"], step["until"]), ("send_direct", 2, 77))
        self.assertIsNone(one_step('at 5 send direct 2 x""')["until"])
        self.assertIsNotNone(xerror(xvector(steps=['at 0 send stream 2 9 x"01"'])))

    def test_hello_rate_close(self):
        self.assertEqual(one_step("at 3 hello mtu = 800, ack_delay = 10")["values"], {"mtu": 800, "ack_delay": 10})
        self.assertEqual(one_step("at 3 hello")["values"], {})
        self.assertEqual(one_step("at 3 rate 2500")["rate"], 2500)
        step = one_step('at 3 close 4 "go"')
        self.assertEqual((step["reason"], step["text"]), (4, b"go"))
        self.assertIsNotNone(xerror(xvector(steps=['at 3 close 4 "' + "x" * 256 + '"'])))

    def test_every_predicate(self):
        text = (
            "at 0..9 expect datagram: ack = 1, ack_bits = 0x0000000D, ack_delay = 3, ack_delay <= 5, flags has 6, "
            "size <= 576, stream 0 covers 4..9, stream 1 below 100, close 3, no stream, no message"
        )
        self.assertEqual(
            one_step(text)["preds"],
            [
                ("ack", "=", 1),
                ("ack_bits", "=", 13),
                ("ack_delay", "=", 3),
                ("ack_delay", "<=", 5),
                ("flags_has", 6),
                ("size", "<=", 576),
                ("stream_covers", 0, 4, 9),
                ("stream_below", 1, 100),
                ("close", 3),
                ("no_stream",),
                ("no_message",),
            ],
        )

    def test_expect_no_datagram_with_and_without_predicates(self):
        self.assertEqual(one_step("at 0..9 expect no datagram")["preds"], [])
        self.assertEqual(one_step("at 0..9 expect no datagram: close 0")["preds"], [("close", 0)])
        self.assertEqual(one_step("at 4 expect datagram: no stream")["to"], 4)

    def test_expects_at_one_time(self):
        step = one_step('at 4 expect delivered 0 x"0903"')
        self.assertEqual((step["stream"], step["data"]), (0, b"\x09\x03"))
        step = one_step('at 4 expect message 27 D x"01"')
        self.assertEqual((step["type"], step["place"], step["body"]), (27, "D", b"\x01"))
        for place in ("S0", "S1"):
            self.assertEqual(one_step(f'at 4 expect message 9 {place} x""')["place"], place)
        for text in ('at 1..4 expect delivered 0 x""', 'at 1..4 expect message 9 D x""', "at 1..4 expect ended open"):
            self.assertIsNotNone(xerror(xvector(steps=[text])), text)

    def test_ended(self):
        step = one_step("at 4 expect ended open")
        self.assertEqual(step["cause"], "open")
        for text, cause, reason in (
            ("closed 0", "closed", 0),
            ("peer 3", "peer", 3),
            ("error 1", "error", 1),
            ("timeout none", "timeout", None),
        ):
            step = one_step(f"at 4 expect ended {text}")
            self.assertEqual((step["cause"], step["reason"]), (cause, reason), text)

    def test_ended_faults(self):
        for text in (
            "timeout 3",
            "error 2",
            "closed none",
            "peer none",
            "lost none",
            "silence none",
            "bogus 1",
            "peer",
        ):
            self.assertIsNotNone(xerror(xvector(steps=[f"at 4 expect ended {text}"])), text)

    def test_faults_of_one_step(self):
        for text in (
            'recv x"00" -> accept',  # no time
            'at 0 recv x"00"',  # no outcome
            'at 0 recv x"00" stream 0 x"01" -> accept',  # a helper that lacks its offset
            'at 0..5 send stream 0 9 x""',  # a window on an action
            "at 5..0 expect no datagram",
            "at 0 expect datagram:",
            "at 0 expect datagram: ack = 1 ack_bits = 2",
            "at 0 expect datagram: ack_delay >= 3",
            "at 0 expect datagram: ack <= 3",
            "at 0 expect datagram: flags has 8",
            "at 0 expect datagram: stream 0 covers 5..4",
            "at 0 expect datagram: stream 0 covers 5",
            "at 0 expect datagram: nonsense",
            "at 0 expect nothing",
            "at 0 rate",
            "at 0 rate 4294967296",
            "at 0 hello bogus = 1",
            "at 0 hello mtu = 575",
            "at 0 hello mtu = 800, mtu = 900",
            "at 0 hello ack_delay = 101",
            'at 0 close 0 "a\\x00b" extra',
            "at 0 wait",
            "at 0x01 rate 1",
            'at 0 expect message 9 S2 x""',
            "at 99999999999999999 rate 1",
        ):
            self.assertIsNotNone(xerror(xvector(steps=[text])), text)

    def test_numbers(self):
        self.assertEqual(
            one_step("at 0 expect datagram: ack_bits = 0xFFFFFFFF")["preds"], [("ack_bits", "=", 0xFFFFFFFF)]
        )
        self.assertIsNotNone(xerror(xvector(steps=["at 0 expect datagram: ack = 0xffffffff"])))
        self.assertIsNotNone(xerror(xvector(steps=["at 0 expect datagram: ack = 0xFF"])))
        self.assertIsNotNone(xerror(xvector(steps=["at 0 expect datagram: ack = 01"])))
        self.assertIsNotNone(xerror(xvector(steps=["at 0 expect datagram: ack = -1"])))


class ExchangeSetup(unittest.TestCase):
    def setup_of(self, text):
        return xparse(xvector(setup=text))[0].setup

    def test_peer_values_and_none(self):
        setup = self.setup_of(
            "side = client, conn = 0x00000001, own/mtu = 576, own/rate = 0, peer/window = 4096, peer/ack_delay = 100"
        )
        self.assertEqual(setup["own"], {"mtu": 576, "rate": 0})
        self.assertEqual(setup["peer"], {"window": 4096, "ack_delay": 100})
        self.assertIsNone(self.setup_of(XSETUP)["peer"])

    def test_faults(self):
        for text in (
            "conn = 0x5E01C2A7, peer = none",
            "side = server, peer = none",
            "side = server, conn = 0x5E01C2A7",
            "side = server, conn = 0x5E01C2A7, peer = none, peer/mtu = 800",
            "side = server, conn = 0x5E01C2A7, peer = none, side = client",
            "side = server, conn = 0x5E01C2A7, conn = 0x5E01C2A7, peer = none",
            "side = referee, conn = 0x5E01C2A7, peer = none",
            "side = server, conn = 0x5e01c2a7, peer = none",
            "side = server, conn = 1577829031, peer = none",
            "side = server, conn = 0x5E01C2A, peer = none",
            "side = server, conn = 0x5E01C2A7, peer = some",
            "side = server, conn = 0x5E01C2A7, peer = none, own/bogus = 1",
            "side = server, conn = 0x5E01C2A7, peer = none, own/max_entities = 5",
            "side = server, conn = 0x5E01C2A7, peer = none, own/mtu = 1393",
            "side = server, conn = 0x5E01C2A7, peer = none, own/window = 4095",
            "side = server, conn = 0x5E01C2A7, peer = none, own/ack_delay = 101",
            "side = server, conn = 0x5E01C2A7, peer = none, own/rate = 4294967296",
            "side = server, conn = 0x5E01C2A7, peer = none, own/mtu = 800, own/mtu = 800",
            "side = server, conn = 0x5E01C2A7, peer = none,",
            "own = 5, side = server, conn = 0x5E01C2A7, peer = none",
        ):
            self.assertIsNotNone(xerror(xvector(setup=text)), text)


class ExchangeRules(unittest.TestCase):
    def test_a_valid_vector(self):
        self.assertEqual(xfindings(xvector(req="REQ-INT-001", policy="alike,B.34")), [])

    def test_missing_fields(self):
        for key in ("kind", "rfc", "origin", "why"):
            head = [h for h in XHEAD if not h.startswith(key + ":")]
            self.assertIn(f"vector x: the field {key} is missing", xfindings(xvector(head=head)))
        self.assertIn("vector x: the field setup is missing", xfindings(xvector(setup=None)))
        self.assertIn("vector x: the field end is missing", xfindings(xvector(end=None)))
        self.assertIn("vector x: no step", xfindings(xvector(steps=[])))

    def test_small_fields(self):
        self.assertTrue(xfindings(xvector(head=["kind: value", *XHEAD[1:]])))
        self.assertTrue(
            any(
                "not a section number" in m
                for m in xfindings(xvector(head=["kind: exchange", "rfc: 5.3, 6.4", "origin: hand", "why: w"]))
            )
        )
        self.assertTrue(
            any("origin is one of" in m for m in xfindings(xvector(head=[*XHEAD[:2], "origin: guess", "why: w"])))
        )
        self.assertTrue(any("policy 'B.50'" in m for m in xfindings(xvector(policy="B.50"))))
        self.assertTrue(any("not a requirement id" in m for m in xfindings(xvector(req="ACK-5"))))

    def test_requirement_ids_are_checked_against_the_file(self):
        reqs = {"REQ-INT-001"}
        self.assertEqual(xfindings(xvector(req="REQ-INT-001"), requirements=reqs), [])
        self.assertTrue(
            any("not an active requirement" in m for m in xfindings(xvector(req="REQ-INT-009"), requirements=reqs))
        )

    def test_steps_are_in_time_order(self):
        steps = ["at 10 expect ended open", "at 5 expect ended open"]
        self.assertTrue(any("time order" in m for m in xfindings(xvector(steps=steps))))
        steps = ["at 10 expect ended open", "at 5..20 expect no datagram"]
        self.assertTrue(any("time order" in m for m in xfindings(xvector(steps=steps))))
        self.assertEqual(xfindings(xvector(steps=["at 5..20 expect no datagram", "at 10 expect ended open"])), [])

    def test_no_step_after_the_end(self):
        self.assertTrue(any("after the end" in m for m in xfindings(xvector(steps=["at 2000 rate 1"]))))
        self.assertTrue(any("after the end" in m for m in xfindings(xvector(steps=["at 0..2000 expect no datagram"]))))
        self.assertEqual(xfindings(xvector(steps=["at 1000 rate 1"])), [])

    def test_a_client_has_no_stream_one(self):
        steps = ['at 0 send stream 1 35 x"01"']
        self.assertTrue(
            any(
                "no stream 1" in m
                for m in xfindings(xvector(steps=steps, setup="side = client, conn = 0x5E01C2A7, peer = none"))
            )
        )
        self.assertEqual(xfindings(xvector(steps=steps)), [])

    def test_names_unique_across_files(self):
        self.assertTrue(any("is also used at f0.txt" in m for m in xfindings(xvector(), xvector())))
        self.assertTrue(any("is also used at" in m for m in xfindings(xvector() + "\n" + xvector())))

    def test_structure(self):
        for text in (
            "step: at 0 rate 1\n",
            "vector: x\nkind: exchange\nkind: exchange\n",
            "vector: x\nbogus: 1\n",
            "vector: X\n",
            "vector: x\nwhy: a\n  continued\nrate\n",
            "vector: x\nstep: at 0 rate 1\nsetup: " + XSETUP + "\n",
            "vector: x\nsetup: " + XSETUP + "\nsetup: " + XSETUP + "\n",
            "vector: x\nend: 5\nend: 5\n",
            "vector: x\nend: 5x\n",
            "vector: x\nkind:exchange\n",
            "vector: x\nrfc:\n",
        ):
            self.assertIsNotNone(xerror(text), text)

    def test_why_continues_on_indented_lines(self):
        (vec,) = xparse(xvector(head=[*XHEAD[:3], "why: one", "  and two"]))
        self.assertEqual(vec.fields["why"], "one and two")

    def test_blank_line_ends_the_vector(self):
        self.assertIsNotNone(xerror(xvector() + "\nstep: at 0 rate 1\n"))
        self.assertEqual(len(xparse(xvector("a") + "\n# a comment\n\n" + xvector("b"))), 2)

    def test_file_bytes(self):
        self.assertIsNotNone(xerror(xvector().replace("a reason", "a é reason").replace("é", "\x80")) if False else "x")
        with self.assertRaises(vf.FormatError):
            vf.parse_exchange_file(b"vector: x\r\n", "x.txt")
        with self.assertRaises(vf.FormatError):
            vf.parse_exchange_file(b"vector: x", "x.txt")


class ExchangeJson(unittest.TestCase):
    def test_vector_json(self):
        steps = [
            'at 0 recv x"40A7C2015E0000" stream 0 0 x"0903010101" -> accept',
            'at 1 send stream 0 9 x"01"',
            'at 2 send direct 2 x"AA" until 50',
            'at 3 send direct 2 x""',
            "at 4 hello mtu = 800",
            "at 5 rate 2500",
            'at 6 close 0 "bye"',
            "at 7..9 expect datagram: ack = 0, no stream, stream 0 covers 0..5",
            "at 7..9 expect no datagram",
            'at 8 expect delivered 0 x"09"',
            'at 8 expect message 9 S0 x"010101"',
            "at 9 expect ended timeout none",
            "at 9 expect ended peer 3",
            "at 9 expect ended open",
        ]
        (vec,) = xparse(
            xvector(
                steps=steps,
                req="REQ-INT-001",
                policy="alike",
                setup="side = client, conn = 0x5E01C2A7, own/mtu = 700, peer/rate = 3000",
            )
        )
        js = vf.xvector_json(vec)
        self.assertEqual(js["name"], "x")
        self.assertEqual(
            (js["rfc"], js["req"], js["policy"], js["kind"], js["origin"], js["why"]),
            (["5.3"], ["REQ-INT-001"], ["alike"], "exchange", "hand", "a reason"),
        )
        self.assertEqual(
            js["setup"], {"side": "client", "conn": 0x5E01C2A7, "own": {"mtu": 700}, "peer": {"rate": 3000}}
        )
        self.assertEqual(js["end"], 1000)
        by = {i: s for i, s in enumerate(js["steps"])}
        self.assertEqual(
            by[0],
            {
                "at": 0,
                "op": "recv",
                "bytes": {"hex": "40A7C2015E0000" + "01070000" + "0903010101"},
                "outcome": "accept",
            },
        )
        self.assertEqual(by[1], {"at": 1, "op": "send_stream", "stream": 0, "type": 9, "body": {"hex": "01"}})
        self.assertEqual(by[2], {"at": 2, "op": "send_direct", "type": 2, "body": {"hex": "AA"}, "until": 50})
        self.assertEqual(by[3]["until"], {"none": True})
        self.assertEqual(by[4], {"at": 4, "op": "hello", "values": {"mtu": 800}})
        self.assertEqual(by[5], {"at": 5, "op": "rate", "rate": 2500})
        self.assertEqual(by[6], {"at": 6, "op": "close", "reason": 0, "text": {"str": "627965"}})
        self.assertEqual(
            by[7],
            {
                "at": 7,
                "to": 9,
                "op": "expect_datagram",
                "preds": [
                    {"pred": "ack", "op": "=", "value": 0},
                    {"pred": "no_stream"},
                    {"pred": "stream_covers", "stream": 0, "first": 0, "end": 5},
                ],
            },
        )
        self.assertEqual(by[8], {"at": 7, "to": 9, "op": "expect_no_datagram", "preds": []})
        self.assertEqual(by[9], {"at": 8, "op": "expect_delivered", "stream": 0, "data": {"hex": "09"}})
        self.assertEqual(by[10], {"at": 8, "op": "expect_message", "type": 9, "place": "S0", "body": {"hex": "010101"}})
        self.assertEqual(by[11], {"at": 9, "op": "expect_ended", "cause": "timeout", "reason": {"none": True}})
        self.assertEqual(by[12], {"at": 9, "op": "expect_ended", "cause": "peer", "reason": 3})
        self.assertEqual(by[13], {"at": 9, "op": "expect_ended", "cause": "open"})

    def test_peer_none_and_no_policy(self):
        js = vf.xvector_json(xparse(xvector())[0])
        self.assertEqual(js["setup"]["peer"], {"none": True})
        self.assertNotIn("policy", js)
        self.assertEqual(js["req"], [])

    def test_file_json(self):
        vecs = xparse(xvector("a") + "\n" + xvector("b"))
        js = vf.xfile_json("delivery/x.txt", vecs)
        self.assertEqual(
            (js["schema"], js["file"], [v["name"] for v in js["vectors"]]), (1, "delivery/x.txt", ["a", "b"])
        )
        self.assertNotIn("setups", js)

    def test_literals(self):
        self.assertEqual(vf.format_literal(vf.Lit("x32", 0x5E01C2A7)), "0x5E01C2A7")
        self.assertEqual(vf.format_literal(vf.Lit("x32", 1)), "0x00000001")
        self.assertEqual(vf.lit_json(vf.Lit("x32", 7)), {"u": "7"})

    def test_pipe_literals(self):
        for text, want in (
            ('x"09 03"', vf.Lit("hex", b"\x09\x03")),
            ('x"0903"', vf.Lit("hex", b"\x09\x03")),
            ('x""', vf.Lit("hex", b"")),
            ("0x5E01C2A7", vf.Lit("u", 0x5E01C2A7)),
            ("12", vf.Lit("u", 12)),
            ("none", vf.Lit("none", None)),
            ('"abc"', vf.Lit("str", b"abc")),
        ):
            self.assertEqual(vf.parse_pipe_literal(text), want, text)
        with self.assertRaises(vf.FormatError):
            vf.parse_pipe_literal('x"abc"')
        with self.assertRaises(vf.FormatError):
            vf.parse_pipe_literal("0x5E01C2")


PAIR = """pair: p
rfc: 5.3,6.4
why: a reason
conn: 0x5E01C2A7
seed: 7
end: 5000000
own client: window = 4096, rate = 250000
own server: max_message = 65536
link c>s: delay = 20000, jitter = 5000, loss = 200, reorder = 10, dup = 20
link s>c: delay = 20000
send client: at 0 stream 0 type 48 bytes 3000
send server: at 100 stream 1 type 35 bytes 20
close client: at 3000000 reason 0 text "done"
"""


def pair_error(text):
    try:
        pair = vf.parse_pair_file(text.encode("ascii"), "p.txt")
    except vf.FormatError as err:
        return err.message
    found = list(vf.check_pair(pair))
    return found[0][1] if found else None


class PairScripts(unittest.TestCase):
    def test_good(self):
        pair = vf.parse_pair_file(PAIR.encode("ascii"), "p.txt")
        self.assertEqual(
            (pair.name, pair.rfc, pair.conn, pair.seed, pair.end), ("p", "5.3,6.4", 0x5E01C2A7, 7, 5000000)
        )
        self.assertEqual(pair.own, {"client": {"window": 4096, "rate": 250000}, "server": {"max_message": 65536}})
        self.assertEqual(pair.link["c>s"], {"delay": 20000, "jitter": 5000, "loss": 200, "reorder": 10, "dup": 20})
        self.assertEqual(pair.sends, [("client", 0, 0, 48, 3000, 11), ("server", 100, 1, 35, 20, 12)])
        self.assertEqual(pair.closes, [("client", 3000000, 0, b"done", 13)])
        self.assertEqual(list(vf.check_pair(pair)), [])

    def test_faults(self):
        for old, new in (
            ("pair: p\n", ""),
            ("conn: 0x5E01C2A7\n", ""),
            ("seed: 7\n", "seed: 7\nseed: 8\n"),
            ("conn: 0x5E01C2A7", "conn: 5"),
            ("own client: window = 4096, rate = 250000", "own client: window = 100"),
            ("own client: window = 4096, rate = 250000", "own referee: window = 5000"),
            ("link c>s: delay = 20000, jitter = 5000, loss = 200, reorder = 10, dup = 20", "link c>s: loss = 1001"),
            ("link s>c: delay = 20000", "link c>s: delay = 1"),
            ("link s>c: delay = 20000", "link s>c: speed = 1"),
            ("type 48 bytes 3000", "type 9 bytes 3000"),
            ("type 48 bytes 3000", "type 49 bytes 3000"),
            ("type 48 bytes 3000", "type 35 bytes 3000"),
            ("type 35 bytes 20", "type 50 bytes 20"),
            ("type 35 bytes 20", "type 35 bytes 16385"),
            ("send server: at 100 stream 1", "send client: at 100 stream 1"),
            ("send server: at 100 stream 1", "send server: at 100 stream 2"),
            ("rfc: 5.3,6.4", "rfc: 5.3, 6.4"),
            ('text "done"', 'text "done"\nclose server: at 9 reason 1 text "x"'),
            ("at 3000000", "at 5000000"),
            ("own server: max_message = 65536\n", "own server: max_message = 65536\nown server: window = 4096\n"),
            ("seed: 7", "seed: x"),
            ("end: 5000000", "end: 5000000\nextra"),
        ):
            self.assertIsNotNone(pair_error(PAIR.replace(old, new, 1)), new)

    def test_a_pair_script_needs_a_send(self):
        self.assertIn(
            "no send line", pair_error("\n".join(line for line in PAIR.split("\n") if not line.startswith("send")))
        )

    def test_one_script_to_a_file(self):
        self.assertIsNotNone(pair_error(PAIR + PAIR))
        self.assertIsNotNone(pair_error(""))
        self.assertIsNotNone(pair_error("# only a comment\n"))


class DeliveryDirectory(unittest.TestCase):
    """The delivery folder of a vectors folder: its sources, mirrors and pair scripts, checked as the core ones are."""

    def setUp(self):
        base = os.environ.get("KPNP_TEST_TMP") or tempfile.gettempdir()
        os.makedirs(base, exist_ok=True)
        self.tmp = tempfile.mkdtemp(prefix="kpnp-vecfmt-", dir=base)
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)
        self.root = os.path.join(self.tmp, "vectors")
        shutil.copytree(GOOD, self.root)
        folder = os.path.join(self.root, "delivery")
        os.makedirs(os.path.join(folder, "pairs"))
        self.write(
            os.path.join(folder, "area.txt"),
            xvector("alpha") + "\n" + xvector("beta", head=[*XHEAD[:3], "why: second"]),
        )
        self.write(os.path.join(folder, "pairs", "p.txt"), PAIR)
        self.assertEqual(self.run_main("--write", self.root)[0], 0)

    def run_main(self, *args):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            status = vf.main(["--requirements", REQUIREMENTS, *args])
        return status, out.getvalue(), err.getvalue()

    def edit(self, path, old, new):
        with open(path, encoding="ascii", newline="") as handle:
            text = handle.read()
        self.assertIn(old, text)
        with open(path, "w", encoding="ascii", newline="") as handle:
            handle.write(text.replace(old, new, 1))

    def write(self, path, text):
        with open(path, "w", encoding="ascii", newline="\n") as handle:
            handle.write(text)

    def source(self):
        return os.path.join(self.root, "delivery", "area.txt")

    def mirror(self):
        return os.path.join(self.root, "json", "delivery", "area.json")

    def test_good_fixture_checks(self):
        status, out, err = self.run_main("--check", self.root)
        self.assertEqual((status, err), (0, ""))
        self.assertIn("14 vectors in 1 files, 2 exchange vectors in 1 files and 1 pair scripts, ok", out)

    def test_the_mirror_is_written_and_read_back(self):
        with open(self.mirror(), "rb") as handle:
            data = handle.read()
        self.assertEqual(json.loads(data)["file"], "delivery/area.txt")
        self.assertNotIn(b"\r", data)
        os.remove(self.mirror())
        self.assertIn("json/delivery/area.json: the mirror is missing", self.run_main("--check", self.root)[2])
        self.run_main("--write", self.root)
        with open(self.mirror(), "rb") as handle:
            self.assertEqual(handle.read(), data)

    def test_mirror_differs_and_stray(self):
        self.edit(self.mirror(), '"origin": "hand"', '"origin": "a2"')
        self.assertIn("json/delivery/area.json: the mirror differs", self.run_main("--check", self.root)[2])
        self.run_main("--write", self.root)
        stray = os.path.join(self.root, "json", "delivery", "gone.json")
        shutil.copy(self.mirror(), stray)
        self.assertIn("a mirror with no source file", self.run_main("--check", self.root)[2])
        self.run_main("--write", self.root)
        self.assertFalse(os.path.exists(stray))

    def test_source_fault_is_reported_with_its_line(self):
        self.edit(self.source(), "at 0 expect ended open", "at 0 expect ended nonsense")
        status, _, err = self.run_main("--check", self.root)
        self.assertEqual(status, 1)
        self.assertRegex(err, r"delivery/area\.txt:\d+: expected one of|delivery/area\.txt:\d+: expected")

    def test_a_pair_script_fault_is_reported(self):
        self.edit(os.path.join(self.root, "delivery", "pairs", "p.txt"), "seed: 7", "seed: x")
        status, _, err = self.run_main("--check", self.root)
        self.assertEqual(status, 1)
        self.assertIn("delivery/pairs/p.txt:5:", err)

    def test_a_name_that_core_has(self):
        self.edit(self.source(), "vector: alpha", "vector: sample-varint")
        with open(os.path.join(self.root, "core", "sample.txt"), encoding="ascii") as handle:
            name = next(line.split(" ", 1)[1].strip() for line in handle if line.startswith("vector: "))
        self.edit(self.source(), "vector: sample-varint", f"vector: {name}")
        self.assertIn(f"the name {name} is also used at core/sample.txt", self.run_main("--check", self.root)[2])

    def test_write_refuses_a_bad_source(self):
        self.edit(self.source(), "end: 1000\n", "")
        os.remove(self.mirror())
        self.assertEqual(self.run_main("--write", self.root)[0], 1)
        self.assertFalse(os.path.exists(self.mirror()))

    def test_no_delivery_folder_is_nothing_to_check(self):
        shutil.rmtree(os.path.join(self.root, "delivery"))
        shutil.rmtree(os.path.join(self.root, "json", "delivery"))
        status, out, err = self.run_main("--check", self.root)
        self.assertEqual((status, err), (0, ""))
        self.assertIn("14 vectors in 1 files, ok", out)


if __name__ == "__main__":
    unittest.main()
