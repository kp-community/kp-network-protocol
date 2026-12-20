# SPDX-License-Identifier: GPL-2.0-or-later
"""vectors.format: kpnp_vecfmt.py, the reference parser of the vector format (vectors/README.md).

One case for each rule of the grammar and of the checks that follow it, good and bad: every literal and its edges (the
64-bit ends of uint and sint, "80*36", the strings' escapes), the bytes a file may hold (a raw 0x80, a carriage return),
the structure of items and blocks, the fields each kind needs, the names, setups, bases and layouts that must agree, the
requirement ids, the tagged JSON of every literal, and the mirror check on a copy of the
good fixture. Scratch folders are made under KPNP_TEST_TMP (the system temp folder when it is not set).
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
    base = {
        "section": "6.1",
        "kind": "value",
        "type": "varint",
        "bytes": "01",
        "outcome": "accept",
        "origin": "hand",
    }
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
            ("policy", "B.41"),
            ("policy", "B.34 B.35"),
            ("req", "REQ-1"),
        ):
            with self.subTest(key=key, value=value):
                self.assertEqual(len(self.one(accepted(**{key: value}))), 1)
        for key, value in (("section", "4.5,A.2,7.3.1"), ("policy", "B.32,B.40"), ("in", "S1")):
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


if __name__ == "__main__":
    unittest.main()
