# SPDX-License-Identifier: GPL-2.0-or-later
"""fuzz.seeds.tool: kpnp_fuzzseeds.py, the fuzz seeds that the test vectors give.

The mapping of each kind of vector to its target and first bytes, the block that holds the generated seeds (the
hand-written lines stay, a seed that a hand-written line has is left out, a long one is counted), the drift check
on a small tree made here, and the same check on this repository: the committed seed files hold exactly what the
vectors give, and every vector's bytes are in a seed of the target that reads them. Scratch folders are made under
KPNP_TEST_TMP (the system temp folder when it is not set).
"""

import contextlib
import io
import os
import re
import shutil
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
sys.path.insert(0, TOOLS)
import kpnp_fuzzseeds as fs  # noqa: E402  (the module under test)
import kpnp_vecfmt as vf  # noqa: E402

REQUIREMENTS = os.path.join(HERE, "fixtures", "vectors", "requirements.json")
SEED_LINE = re.compile(r"(?:-|[0-9a-f]{2}(?: (?:\| )?[0-9a-f]{2})*)  # .+")


def vector(name, kind, typ, data, sender="server", **more):
    """The text of one accepted vector."""
    fields = {"section": "6.1", "kind": kind, "type": typ, "from": sender, "bytes": data, "outcome": "accept"}
    fields.update(more)
    fields["origin"] = "hand"
    lines = [f"vector: {name}"] + [f"{k}: {v}" for k, v in fields.items() if v is not None]
    return "\n".join(lines) + "\nvalue:\n  value = 1\n"


def items_of(text):
    return vf.parse_file(text.encode("ascii"), "t.txt")


def made(text):
    """[(target, Seed, tail)] for the vectors of text."""
    out = []
    for item in items_of(text):
        if item.kind == "vector":
            out += fs.seeds_of(item)
    return out


def seeds(text):
    """[(target, hex of the whole seed, hex of the reader's tail)] of the vectors of text, less the foreign ones."""
    return [(t, s.raw().hex(" "), tail.hex(" ")) for t, s, tail in made(text) if not s.foreign]


def foreign(text):
    """The targets whose seeds are left out because the vector is read in a setup other than A.2's."""
    return sorted(t for t, s, _ in made(text) if s.foreign)


def dictionary(path):
    """{name: bytes} of a libFuzzer dictionary file: name="value" lines with \\xHH, \\\\ and \\" escapes."""
    out = {}
    with open(path, encoding="ascii") as handle:
        for line in handle.read().split("\n"):
            if line and not line.startswith("#"):
                name, quoted = line.split("=", 1)
                out[name] = re.sub(
                    r"\\(x[0-9A-Fa-f]{2}|.)",
                    lambda m: (
                        bytes([int(m.group(1)[1:], 16)]).decode("latin-1") if len(m.group(1)) == 3 else m.group(1)
                    ),
                    quoted[1:-1],
                ).encode("latin-1")
    return out


class Mapping(unittest.TestCase):
    def test_value_vectors_are_reader_seeds(self):
        for typ, op in (("varint", "03"), ("zigzag", "04"), ("bits", "05"), ("string", "08")):
            with self.subTest(typ=typ):
                self.assertEqual(
                    seeds(vector("v", "value", typ, "ac 02".upper(), None)), [("reader", "ac 02", op + " 01")]
                )

    def test_datagram_message_and_demo(self):
        self.assertEqual(seeds(vector("d", "datagram", None, "40 A7", "client")), [("datagram", "40 a7", "")])
        self.assertEqual(seeds(vector("m", "message", "READY", "17 00", "server")), [("stream", "0f 17 00", "")])
        self.assertEqual(seeds(vector("o", "demo", None, "4B 50", None)), [("demo", "4b 50", "")])

    def test_control_bodies_by_message_and_side(self):
        want = {
            ("HELLO", "client"): "00",
            ("HELLO", "server"): "01",
            ("PARAM", "client"): "02",
            ("PARAM", "server"): "03",
            ("CLOSE", "server"): "04",
            ("STREAM", "client"): "05",
            ("STREAM", "server"): "06",
            ("COMMAND", "client"): "07",
            ("USERINFO", "client"): "08",
        }
        for (typ, side), selector in want.items():
            with self.subTest(typ=typ, side=side):
                self.assertEqual(seeds(vector("b", "body", typ, "01 02", side)), [("control", f"{selector} 01 02", "")])

    def test_decl_bodies(self):
        want = {
            "LEVEL": "00 04",
            "MANIFEST": "01",
            "CLASSDEF": "02",
            "TABLEDEF": "03",
            "TABLESET": "04",
            "BASELINE": "05",
        }
        for typ, prefix in want.items():
            with self.subTest(typ=typ):
                self.assertEqual(seeds(vector("b", "body", typ, "07")), [("decl", f"{prefix} 07", "")])

    def test_payload_bodies(self):
        want = {"SNAP": "00", "EVENT": "01", "INPUT": "02", "CEVENT": "03"}
        for typ, prefix in want.items():
            with self.subTest(typ=typ):
                self.assertEqual(seeds(vector("b", "body", typ, "07")), [("payload", f"{prefix} 07", "")])

    def test_a_vector_read_in_another_setup_is_no_seed_of_the_targets_that_load_a2(self):
        for setup in fs.A2_SETUPS:
            self.assertEqual(foreign(vector("b", "body", "SNAP", "07", uses=setup)), [], setup)
        cases = (("SNAP", ["payload"]), ("CLASSDEF", ["decl"]), ("TABLESET", ["decl"]), ("BASELINE", ["decl"]))
        for typ, targets in cases:
            with self.subTest(typ=typ):
                self.assertEqual(foreign(vector("b", "body", typ, "07", uses="by-hand")), targets)
        for typ in ("LEVEL", "MANIFEST", "TABLEDEF"):  # these read no declarations
            self.assertEqual(foreign(vector("b", "body", typ, "07", uses="by-hand")), [], typ)
        self.assertEqual(foreign(vector("r", "record", "event", "07", uses="by-hand")), ["bind_rec", "record"])
        self.assertEqual(foreign(vector("d", "datagram", None, "07", "client", uses="by-hand")), [])

    def test_payload_misc_bodies(self):
        want = {"LEGACY": "00", "FILEREQ": "01", "FILEDATA": "02"}
        for typ, prefix in want.items():
            with self.subTest(typ=typ):
                self.assertEqual(seeds(vector("b", "body", typ, "07")), [("payload_misc", f"{prefix} 07", "")])

    def test_gamedata_body_is_payload_misc_and_its_items_are_gamebytes(self):
        got = seeds(vector("g", "body", "GAMEDATA", "AC 02 01 14"))
        self.assertEqual(got, [("payload_misc", "00 ac 02 01 14", ""), ("gamebytes", "01 01 14", "")])

    def test_records_by_type_and_start(self):
        def start(**rows):
            return "start:\n" + "".join(f"  {k} = {v}\n" for k, v in rows.items())

        def record(typ, *rows):
            return vector("r", "record", typ, "03 06", "server") + (start(**dict(rows)) if rows else "")

        got = {(t, s) for t, s, _ in seeds(record("entity", ("prev", 21), ("start_class", "none")))}
        self.assertEqual(got, {("record", "08 05 03 06"), ("bind_rec", "08 05 03 06")})
        got = {(t, s) for t, s, _ in seeds(record("entity", ("prev", 5), ("start_class", 6)))}
        self.assertEqual(got, {("record", "00 05 03 06"), ("bind_rec", "00 05 03 06")})
        got = {s for t, s, _ in seeds(record("entity")) if t == "record"}
        self.assertEqual(got, {"00 00 03 06", "08 00 03 06"})
        got = {s for t, s, _ in seeds(record("player")) if t == "record"}
        self.assertEqual(got, {"01 00 03 06", "02 00 03 06"})
        got = {s for t, s, _ in seeds(record("command")) if t == "record"}
        self.assertEqual(got, {"05 00 03 06", "06 00 03 06"})
        for typ, shape in (("event", "03"), ("cevent", "04"), ("baseline", "07")):
            with self.subTest(typ=typ):
                self.assertEqual({s for t, s, _ in seeds(record(typ)) if t == "record"}, {f"{shape} 00 03 06"})

    def test_connect_stuffed_and_unit(self):
        text = vector("c", "connect", "request", "41 " * 29 + "41", "client")
        self.assertEqual(seeds(text), [("connect", "0a " + "41 " * 29 + "41", "")])
        self.assertEqual(seeds(vector("s", "stuffed", None, "63 6D 64"))[0], ("gamebytes", "00 63 6d 64", ""))
        self.assertEqual(seeds(vector("u", "unit", "legacy", "0C 00")), [("gamebytes", "02 0c 00", "")])
        self.assertEqual(seeds(vector("u", "unit", "gamedata", "01 00")), [])

    def test_stuffed_sounds_are_sound_name_seeds(self):
        text = vector("s", "stuffed", None, "70 6C 61 79").replace(
            "value:\n  value = 1\n", 'value:\n  commands/0/sounds/0 = "a.wav"\n  commands/0/sounds/1 = "b.wav"\n'
        )
        self.assertEqual(
            seeds(text),
            [
                ("gamebytes", "00 70 6c 61 79", ""),
                ("gamebytes", "03 61 2e 77 61 76", ""),
                ("gamebytes", "03 62 2e 77 61 76", ""),
            ],
        )

    def test_a_vector_with_no_bytes_makes_no_seed(self):
        self.assertEqual(seeds(vector("n", "connect", "refusal", None, "server")), [])


class Tree(unittest.TestCase):
    """The block in a small tree: written, kept, checked, and refused when it cannot be right."""

    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="kpnp-fuzzseeds-", dir=os.environ.get("KPNP_TEST_TMP") or None)
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.root = self.tmp
        os.makedirs(os.path.join(self.root, "tests", "data"))
        shutil.copy(REQUIREMENTS, os.path.join(self.root, "tests", "data", "rfc-requirements.json"))
        os.makedirs(os.path.join(self.root, "vectors", "core"))
        for target in fs.TARGETS:
            os.makedirs(os.path.join(self.root, "fuzz", "corpus", target))
            self.put_seeds(target, f"# hand-written seeds of {target}\n00  # one\n")
        self.put_vectors(
            vector("a", "datagram", None, "40 A7", "client") + "\n" + vector("b", "demo", None, "4B 50", None)
        )

    def put_vectors(self, text):
        with open(os.path.join(self.root, "vectors", "core", "mini.txt"), "wb") as handle:
            handle.write(text.encode("ascii"))

    def put_seeds(self, target, text):
        with open(fs.seed_file(self.root, target), "wb") as handle:
            handle.write(text.encode("ascii"))

    def read_seeds(self, target):
        with open(fs.seed_file(self.root, target), "rb") as handle:
            return handle.read().decode("ascii")

    def main(self, *args):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            status = fs.main([*args, "--root", self.root])
        return status, out.getvalue(), err.getvalue()

    def test_check_fails_before_the_first_write(self):
        status, _, err = self.main("--check")
        self.assertEqual(status, 1)
        self.assertIn("fuzz/corpus/datagram/seeds.txt: the generated seeds differ", err)

    def test_write_then_check_and_write_again(self):
        self.assertEqual(self.main("--write")[0], 0)
        self.assertEqual(self.main("--check")[0], 0)
        before = self.read_seeds("datagram")
        self.assertEqual(self.main("--write")[0], 0)
        self.assertEqual(self.read_seeds("datagram"), before)
        self.assertTrue(before.startswith("# hand-written seeds of datagram\n00  # one\n"))
        self.assertIn("\n40 a7  # a\n" + fs.END + "\n", before)
        self.assertIn(f"\n{fs.BEGIN}\n", before)
        self.assertEqual(self.read_seeds("demo").count("4b 50  # b"), 1)

    def test_summary_counts_the_generated_seeds(self):
        self.main("--write")
        status, out, _ = self.main("--check")
        self.assertEqual(status, 0)
        self.assertIn("datagram: 1 generated seeds", out)
        self.assertIn("record: 0 generated seeds", out)

    def test_a_changed_vector_is_drift(self):
        self.main("--write")
        self.put_vectors(vector("a", "datagram", None, "40 A7 01", "client"))
        status, _, err = self.main("--check")
        self.assertEqual(status, 1)
        self.assertIn("datagram/seeds.txt", err)
        self.assertIn("demo/seeds.txt", err)  # the demo vector is gone
        self.assertEqual(self.main("--write")[0], 0)
        self.assertEqual(self.main("--check")[0], 0)

    def test_an_edited_block_is_drift(self):
        self.main("--write")
        self.put_seeds("datagram", self.read_seeds("datagram").replace("40 a7  # a", "40 a8  # a"))
        self.assertEqual(self.main("--check")[0], 1)
        self.main("--write")
        self.assertIn("40 a7  # a", self.read_seeds("datagram"))

    def test_hand_written_lines_survive_and_a_seed_they_have_is_left_out(self):
        self.put_seeds("datagram", "# mine\n40 a7  # the same bytes\n41 00 | 01  # another\n")
        self.main("--write")
        text = self.read_seeds("datagram")
        self.assertIn("# mine\n40 a7  # the same bytes\n41 00 | 01  # another\n", text)
        self.assertNotIn("# a\n", text)

    def test_a_long_vector_is_counted_not_written(self):
        self.put_vectors(
            vector("big", "datagram", None, "41*4097", "client")
            + "\n"
            + vector("fits", "datagram", None, "41*4096", "client")
        )
        self.assertEqual(self.main("--write")[0], 0)
        text = self.read_seeds("datagram")
        self.assertIn("# 1 vectors over 4096 bytes have no seed here", text)
        self.assertNotIn("# big", text)
        self.assertIn("# fits", text)
        self.assertLessEqual(max(len(line) for line in text.split("\n")), fs.LINE_CAP - 2)

    def test_a_vector_read_in_another_setup_is_counted_not_written(self):
        self.put_vectors("setup: other\nsection: 6.1\n\n" + vector("odd", "record", "event", "03 06", uses="other"))
        self.assertEqual(self.main("--write")[0], 0)
        text = self.read_seeds("record")
        self.assertIn("# 1 seeds read in a setup other than A.2's are not written", text)
        self.assertNotIn("# odd", text)

    def test_the_marker_twice_is_refused(self):
        self.main("--write")
        self.put_seeds("datagram", self.read_seeds("datagram") * 2)
        status, _, err = self.main("--check")
        self.assertEqual(status, 1)
        self.assertIn("marked twice", err)

    def test_too_many_seeds_are_refused(self):
        many = "".join(f"{n:02x} {m:02x} 41  # s\n" for n in range(16) for m in range(17))
        self.put_seeds("datagram", many)
        status, _, err = self.main("--write")
        self.assertEqual(status, 1)
        self.assertIn("the smoke driver reads 256", err)

    def test_a_block_with_no_end_is_refused(self):
        self.put_seeds("datagram", f"00\n{fs.BEGIN}\n40 a7  # a\n")
        status, _, err = self.main("--check")
        self.assertEqual(status, 1)
        self.assertIn("no end marker", err)

    def test_a_bad_vector_stops_the_run(self):
        self.put_vectors("vector: x\nkind: blob\n")
        status, _, err = self.main("--write")
        self.assertEqual(status, 1)
        self.assertIn("mini.txt", err)

    def test_the_empty_input_is_written_as_a_dash(self):
        self.assertEqual(fs.hexline(fs.Seed(b"", b"", "e")), "-  # e")
        self.assertEqual(fs.hexline(fs.Seed(b"\x01", b"", "e")), "01  # e")


class Repository(unittest.TestCase):
    """The committed seed files and dictionaries of this repository."""

    def test_the_committed_seeds_are_what_the_vectors_give(self):
        self.assertEqual(fs.run(fs.ROOT, False), [])

    def test_every_generated_line_is_one_the_smoke_driver_reads(self):
        for target in fs.TARGETS:
            with open(fs.seed_file(fs.ROOT, target), "rb") as handle:
                text = handle.read().decode("ascii")
            self.assertNotIn("\r", text)
            self.assertTrue(text.endswith(fs.END + "\n"), target)
            block = text.split(fs.BEGIN + "\n", 1)[1].split(fs.END, 1)[0]
            lines = [x for x in block.split("\n") if x and not x.startswith("# ")]
            for line in lines:
                with self.subTest(target=target, line=line[:40]):
                    self.assertRegex(line, SEED_LINE)
            total = sum(1 for x in text.split("\n") if fs.line_data(x) is not None)
            self.assertLessEqual(total, fs.MAX_SEEDS, target)

    def test_every_vectors_bytes_are_a_seed_of_the_target_that_reads_them(self):
        areas, found = vf.load(os.path.join(fs.ROOT, "vectors"), vf.active_requirements(vf.REQUIREMENTS))
        self.assertEqual(found, [])
        want = {"datagram": "datagram", "demo": "demo", "connect": "connect"}
        files = {}
        for target in fs.TARGETS:
            with open(fs.seed_file(fs.ROOT, target), "rb") as handle:
                files[target] = [
                    d for d in map(fs.line_data, handle.read().decode("ascii").split("\n")) if d is not None
                ]
        for items in areas.values():
            for item in items:
                if item.kind != "vector" or "bytes" not in item.fields:
                    continue
                data = vf.parse_hexrun(item.fields["bytes"], 0)
                if len(data) > fs.SEED_CAP - 2:
                    continue
                target = want.get(item.get("kind"))
                if item.get("kind") == "body" and item.get("type") in fs.DECL:
                    target = "decl"
                if item.get("kind") == "record":
                    target = "record"
                if target is None or all(s.foreign for t, s, _ in fs.seeds_of(item) if t == target):
                    continue
                with self.subTest(vector=item.name, target=target):
                    self.assertTrue(any(line.endswith(data.hex()) for line in files[target]))

    def test_every_dictionary_entry_is_well_formed(self):
        folder = os.path.join(fs.ROOT, "fuzz", "dict")
        entry = re.compile(r'[A-Za-z0-9_]+="(?:[^"\\\x00-\x1f]|\\x[0-9A-Fa-f]{2}|\\[\\"])+"')
        for name in sorted(os.listdir(folder)):
            with open(os.path.join(folder, name), "rb") as handle:
                lines = handle.read().decode("ascii").split("\n")
            self.assertEqual(lines[-1], "", name)
            for number, line in enumerate(lines[:-1], 1):
                with self.subTest(file=name, line=number):
                    self.assertTrue(line == "" or line.startswith("#") or entry.fullmatch(line), line)

    def test_control_tokens_that_claim_a_parameter_or_versions_decode(self):
        """A HELLO or PARAM parameter is its id, the length of its value, and the value: a varint, or for "offered"
        a run of varints that fills the length."""
        claim = re.compile(r"(?:param_.*|offered.*|mtu.*|rate.*|snap_usec|ack_delay)")
        tokens = dictionary(os.path.join(fs.ROOT, "fuzz", "dict", "control.txt"))
        claimed = {name: value for name, value in tokens.items() if claim.fullmatch(name)}
        self.assertGreaterEqual(len(claimed), 20)
        for name, value in claimed.items():
            with self.subTest(token=name):
                self.assertGreaterEqual(len(value), 3)
                self.assertGreaterEqual(value[0], 1)
                self.assertEqual(value[1], len(value) - 2, "the length byte")
                rest = value[2:]
                numbers = []
                while rest:
                    size = fs.varint_prefix_length(rest)
                    self.assertGreater(size, 0, "a varint that ends")
                    numbers.append(size)
                    rest = rest[size:]
                if not name.startswith("offered"):
                    self.assertEqual(len(numbers), 1, "one varint")

    def test_message_type_tokens_are_the_types_of_the_header(self):
        """A dictionary token type_<name> that is one byte is the type KPNP_MSG_<NAME> of include/kpnp/types.h."""
        with open(os.path.join(fs.ROOT, "include", "kpnp", "types.h"), encoding="ascii") as handle:
            types = {
                m.group(1).lower(): int(m.group(2))
                for m in re.finditer(r"#define KPNP_MSG_(\w+) (\d+)u", handle.read())
            }
        self.assertEqual(types["hello"], 9)
        seen = 0
        for target in ("datagram", "stream"):
            for name, value in dictionary(os.path.join(fs.ROOT, "fuzz", "dict", target + ".txt")).items():
                kind = name[len("type_") :]
                if name.startswith("type_") and len(value) == 1 and kind in types:
                    seen += 1
                    with self.subTest(target=target, token=name):
                        self.assertEqual(value[0], types[kind])
        self.assertGreaterEqual(seen, 10)

    def test_every_target_with_a_seed_file_has_a_dictionary(self):
        corpus = os.path.join(fs.ROOT, "fuzz", "corpus")
        for target in sorted(os.listdir(corpus)):
            with self.subTest(target=target):
                self.assertTrue(os.path.isfile(os.path.join(fs.ROOT, "fuzz", "dict", target + ".txt")))


if __name__ == "__main__":
    unittest.main()
