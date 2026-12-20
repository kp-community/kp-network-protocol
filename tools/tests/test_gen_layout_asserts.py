# SPDX-License-Identifier: GPL-2.0-or-later
"""tools.layout: gen_layout_asserts.py on header fragments: the pad names it accepts and the ones it refuses.

A pad is named pad, or pad_end for a second one in the same struct body (kpnp/kpnp.h, Layout); any other member
whose name holds "pad" is refused, as is a pad_end with no pad before it and a third pad. A struct nested in a union
is a body of its own. The fragments are read with the generator's own scanner; nothing is written.
"""

import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
sys.path.insert(0, TOOLS)
import gen_layout_asserts as gla  # noqa: E402  (the module under test)


def pads_of(text):
    """Checks the pads of every struct of a header text; the LayoutError message, or None when it passes."""
    try:
        for record in gla.records_of(text, "include/kpnp/t.h"):
            gla.check_pads(record, record.members, "")
    except gla.LayoutError as err:
        return str(err)
    return None


def struct(members):
    return "typedef struct t {\n" + "".join(f"\t{m};\n" for m in members) + "} t;\n"


class PadNames(unittest.TestCase):
    def test_accepted(self):
        self.assertIsNone(pads_of(struct(["uint32_t size", "uint32_t pad", "uint64_t a"])))
        self.assertIsNone(pads_of(struct(["uint32_t size", "uint32_t pad", "void *p", "size_t pad_end"])))
        self.assertIsNone(pads_of(struct(["uint32_t size", "uint32_t a", "uint8_t pad[4]"])))

    def test_other_names_refused(self):
        for name in ("pad_w", "pad2", "rsv_pad", "padding", "pad_size"):
            with self.subTest(name=name):
                message = pads_of(struct(["uint32_t size", f"uint32_t {name}"]))
                self.assertIsNotNone(message)
                self.assertIn(repr(name), message)

    def test_order_and_count(self):
        self.assertIn("pad comes first", pads_of(struct(["uint32_t size", "uint32_t pad_end"])))
        self.assertIn("pad comes first", pads_of(struct(["uint32_t size", "uint32_t pad_end", "uint32_t pad"])))
        three = struct(["uint32_t size", "uint32_t pad", "size_t pad_end", "uint32_t pad"])
        self.assertIn("at most two", pads_of(three))

    def test_nested_bodies(self):
        good = (
            "typedef struct e {\n\tuint32_t size;\n\tuint32_t pad;\n\tunion {\n"
            "\t\tstruct {\n\t\t\tsize_t a;\n\t\t\tsize_t pad;\n\t\t\tuint32_t b;\n\t\t\tuint32_t pad_end;\n\t\t} x;\n"
            "\t} u;\n} e;\n"
        )
        self.assertIsNone(pads_of(good))
        self.assertIn("'pad_w'", pads_of(good.replace("size_t pad;", "size_t pad_w;")))

    def test_public_headers(self):
        root = os.path.dirname(TOOLS)
        for rel in gla.headers(root):
            with self.subTest(header=rel):
                self.assertIsNone(pads_of(gla.read_text(os.path.join(root, "include", rel))))


if __name__ == "__main__":
    unittest.main()
