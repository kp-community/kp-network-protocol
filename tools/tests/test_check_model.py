# SPDX-License-Identifier: GPL-2.0-or-later
"""tools.model: the model check fails for the right rule on each planted breach, and passes on a clean tree.

Each case works on a copy of tools/tests/fixtures/tree made under KPNP_TEST_TMP (the system temp folder when the
variable is not set). A breach case asserts exit status 1 and that the rules reported are exactly the one named.
"""

import contextlib
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
REPO = os.path.dirname(TOOLS)
FIXTURE = os.path.join(HERE, "fixtures", "tree")
sys.path.insert(0, TOOLS)
import check_model  # noqa: E402  (the module under test, run in this process: the slow hosts start Python slowly)

CHECK = os.path.join(TOOLS, "check.py")
SPDX_GPL = "/* SPDX-License-Identifier: GPL-2.0-or-later */\n"
BOM = "\ufeff"  # a UTF-8 byte order mark, as some editors write it
SPDX_MIT = "/* SPDX-License-Identifier: MIT */\n"
RULE_LINE = re.compile(r"^(R\d|SPDX) ", re.M)


class ModelCheckCase(unittest.TestCase):
    def setUp(self):
        base = os.environ.get("KPNP_TEST_TMP") or tempfile.gettempdir()
        os.makedirs(base, exist_ok=True)
        self.tmp = tempfile.mkdtemp(prefix="model-", dir=base)
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.root = os.path.join(self.tmp, "tree")
        shutil.copytree(FIXTURE, self.root)

    # helpers -------------------------------------------------------------------------------------------------------
    def path(self, rel):
        return os.path.join(self.root, *rel.split("/"))

    def read(self, rel):
        with open(self.path(rel), encoding="utf-8") as f:
            return f.read()

    def write(self, rel, text):
        os.makedirs(os.path.dirname(self.path(rel)), exist_ok=True)
        with open(self.path(rel), "w", encoding="utf-8", newline="\n") as f:
            f.write(text)

    def append(self, rel, text):
        self.write(rel, self.read(rel) + text)

    def model_with(self, change):
        """A copy of tools/model.json changed by change(data), written under the case's folder; its path. The copy
        starts with an empty r7_reviewed: the real list names functions of the real headers, not of the fixture
        tree."""
        with open(os.path.join(TOOLS, "model.json"), encoding="utf-8") as f:
            data = json.load(f)
        data["r7_reviewed"] = []
        change(data)
        path = os.path.join(self.tmp, "model.json")
        with open(path, "w", encoding="utf-8") as f:
            json.dump(data, f, indent=2)
        return path

    def check(self, *extra):
        if "--model" not in extra:
            extra = (*extra, "--model", self.model_with(lambda data: None))
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = check_model.main([self.root, *extra])
        return code, out.getvalue()

    def assert_breach(self, rule, expect_text=None, *extra):
        code, out = self.check(*extra)
        self.assertEqual(code, 1, out)
        self.assertEqual(set(RULE_LINE.findall(out)), {rule}, out)
        if expect_text:
            self.assertIn(expect_text, out)
        return out

    def assert_clean(self, *extra):
        code, out = self.check(*extra)
        self.assertEqual(code, 0, out)
        self.assertEqual(RULE_LINE.findall(out), [], out)
        return out


def add_file(component, path):
    def change(data):
        for comp in data["components"]:
            if comp["id"] == component:
                comp["files"].append(path)

    return change


class FixtureRules(ModelCheckCase):
    def test_clean_tree_passes(self):
        out = self.assert_clean()
        self.assertIn("R5: 0 ", out)
        self.assertIn("R7: 0 ", out)

    def test_r0_unmapped_file(self):
        self.write("src/base/kpnp_extra.c", SPDX_GPL + "static const int kpnp_extra_x = 1;\n")
        self.assert_breach("R0", "src/base/kpnp_extra.c")

    def test_r1_upward_include(self):
        model = self.model_with(add_file("header", "src/codec/kpnp_header.h"))
        self.append("src/base/kpnp_bytes.c", '#include "codec/kpnp_header.h"\n')
        self.assert_breach("R1", "kpnp_bytes.c:", "--model", model)

    def test_r4_unlisted_private_header(self):
        self.append("src/base/kpnp_bytes.c", '#include "codec/kpnp_header.h"\n')
        self.assert_breach("R4", "codec/kpnp_header.h")

    def test_r1_sideways(self):
        self.append("src/base/kpnp_bytes.c", '#include "base/kpnp_names.h"\n')
        self.assert_breach("R1", "sideways")

    def test_r1_public_header_above(self):
        self.append("src/base/kpnp_bytes.c", '#include "kpnp/kpnp.h"\n')
        self.assert_breach("R1", "kpnp/kpnp.h")

    def test_r1_allowed_pair_passes(self):
        model = self.model_with(add_file("fields", "src/codec/kpnp_fields.h"))
        self.write("src/codec/kpnp_record.c", SPDX_GPL + '#include "codec/kpnp_fields.h"\n')
        self.assert_clean("--model", model)

    def test_r2_ports_below_endpoints(self):
        self.append("src/codec/kpnp_header.c", '#include "kpnp/ports.h"\n')
        self.assert_breach("R2", "ports.h")

    def test_r2_ports_in_endpoint_passes(self):
        self.assertIn('#include "kpnp/ports.h"', self.read("src/endpoint/kpnp_server.c"))
        self.assert_clean()

    def test_r2_malloc(self):
        self.append("src/base/kpnp_bytes.c", "void *kpnp_bytes_take(void)\n{\n\treturn malloc(8);\n}\n")
        self.assert_breach("R2", "call to malloc")

    def test_r2_static_state(self):
        cases = {
            "file-scope int": "static int n;\n",
            "pointer table": 'static const char *t[] = { "a", "b" };\n',
            "block-scope static": "int kpnp_bytes_count(void)\n{\n\tstatic int calls;\n\n\treturn ++calls;\n}\n",
            "plain global": "int kpnp_bytes_global = 3;\n",
            "function pointer": "static int (*hook)(int);\n",
        }
        for label, code in cases.items():
            with self.subTest(label):
                self.write("src/base/kpnp_bytes.c", SPDX_GPL + code)
                self.assert_breach("R2")

    def test_r2_static_ok(self):
        self.write(
            "src/base/kpnp_bytes.c",
            SPDX_GPL
            + "\n".join(
                [
                    'static const char *const t[] = { "a", "b" };',
                    "struct x { int a; };",
                    "static const struct x tbl[] = { { 1 }, { 2 } };",
                    "static int f(void);",
                    "static kpnp_result g(int a);",
                    "typedef struct s s;",
                    "enum { A = 1 };",
                    "typedef enum e { B } e;",
                    "static inline int h(int a) { return a + 1; }",
                    "static int (* const fp)(int) = h;",
                    "int k(void)",
                    "{",
                    "\tstatic const int table[] = { 1, 2 };",
                    "\treturn table[0];",
                    "}",
                    "",
                ]
            ),
        )
        self.assert_clean()

    def test_r2_clock(self):
        self.append("src/base/kpnp_bytes.c", "long kpnp_bytes_now(void)\n{\n\treturn time(NULL);\n}\n")
        self.assert_breach("R2", "call to time")

    def test_r2_member_named_like_a_clock_is_fine(self):
        self.append("src/base/kpnp_bytes.c", "int kpnp_bytes_m(kpnp_span *s)\n{\n\treturn s->time(1) + s.free(2);\n}\n")
        self.assert_clean()

    def test_r2_clock_header(self):
        self.append("src/base/kpnp_bytes.c", "#include <time.h>\n")
        self.assert_breach("R2", "time.h")

    def test_r3_p32_identifier(self):
        self.append("src/base/kpnp_bytes.c", "int kpnp_bytes_p32(void)\n{\n\treturn MSG_ReadByte();\n}\n")
        self.assert_breach("R3", "MSG_ReadByte")

    def test_r3_in_comment_or_string_is_fine(self):
        self.append("src/base/kpnp_bytes.c", '/* svc_nop */\nstatic const char *const q = "netchan";\n')
        self.assert_clean()

    def test_r4_foreign_include(self):
        self.append("src/base/kpnp_bytes.c", '#include "q_shared.h"\n')
        self.assert_breach("R4", "q_shared.h")

    def test_r4_foreign_system_header(self):
        self.append("src/base/kpnp_bytes.c", "#include <sys/socket.h>\n")
        self.assert_breach("R4", "sys/socket.h")

    def test_r6_no_size(self):
        self.append("include/kpnp/kpnp.h", "typedef struct kpnp_thing { uint64_t v; uint32_t size; } kpnp_thing;\n")
        self.assert_breach("R6", "kpnp_thing")

    def test_r6_value_type_and_unnamed_member_pass(self):
        self.append(
            "include/kpnp/kpnp.h",
            "typedef struct kpnp_span2 { uint32_t size; union { struct { int a; } p; } u; "
            "} kpnp_span2;\ntypedef struct kpnp_dur_us { uint64_t v; } kpnp_dur_us;\n",
        )
        self.assert_clean()

    def test_spdx_missing(self):
        self.write("src/base/kpnp_bytes.c", self.read("src/base/kpnp_bytes.c").split("\n", 1)[1])
        self.assert_breach("SPDX", "no SPDX")

    def test_spdx_wrong_licence(self):
        self.write("include/kpnp/types.h", SPDX_GPL + self.read("include/kpnp/types.h").split("\n", 1)[1])
        self.assert_breach("SPDX", "MIT")

    def test_spdx_exempt_file(self):
        self.write("tests/acutest/acutest.h", "/* The MIT licence of the upstream project. */\n")
        self.assert_clean()

    def test_r5_list(self):
        self.write(
            "src/endpoint/kpnp_server.c",
            self.read("src/endpoint/kpnp_server.c")
            + "void kpnp_server_use(kpnp_span s, kpnp_name *n)\n{\n\t(void)kpnp_name_parse(s, n);\n}\n",
        )
        code, out = self.check()
        self.assertEqual(code, 0, out)
        self.assertIn("kpnp_name_parse: src/endpoint/kpnp_server.c:", out)
        self.assertIn("R5: 1 ", out)

    def test_r5_call_in_own_component_is_not_listed(self):
        self.append(
            "src/base/kpnp_names.c",
            "void kpnp_names_self(kpnp_span s, kpnp_name *n)\n{\n\t(void)kpnp_name_parse(s, n);\n}\n",
        )
        self.assertIn("R5: 0 ", self.assert_clean())

    def test_r7_list(self):
        self.append(
            "src/base/kpnp_names.h",
            "void kpnp_names_skip(int n, size_t m, uint32_t k);\n"
            "void kpnp_names_ok(kpnp_span s, bool b, const char *c);\n",
        )
        self.append("src/base/kpnp_bytes.c", 'static const kpnp_name boot = { 4, "boot" };\n')
        code, out = self.check()
        self.assertEqual(code, 0, out)
        self.assertIn("parameter 'int n' of kpnp_names_skip", out)
        self.assertIn("parameter 'uint32_t k' of kpnp_names_skip", out)
        self.assertNotIn("size_t m", out)
        self.assertNotIn("kpnp_names_ok", out)
        self.assertIn("brace initialiser of a checked string type", out)
        self.assertIn("R7: 3 ", out)

    def test_r7_exemptions(self):
        self.append("src/base/kpnp_bytes.h", "void kpnp_write_u8(void *w, uint8_t v);\n")
        self.write("include/kpnp/codec/frame.h", SPDX_MIT + "void kpnp_frame_skip(uint32_t n);\n")
        self.write("include/kpnp/codec.h", SPDX_MIT + "void kpnp_codec_skip(int n);\n")
        self.append(
            "include/kpnp/types.h",
            "typedef struct kpnp_seq { uint64_t v; } kpnp_seq;\n"
            "kpnp_seq kpnp_seq_of(uint64_t v);\n"
            "typedef struct kpnp_time_us { uint64_t v; } kpnp_time_us;\n"
            "kpnp_time_us kpnp_time_of_ms(uint32_t ms);\n",
        )
        out = self.assert_clean()
        self.assertIn("R7: 0 ", out)

    def test_r7_constructor_of_other_names_is_listed(self):
        self.append(
            "include/kpnp/types.h",
            "typedef struct kpnp_seq { uint64_t v; } kpnp_seq;\n"
            "typedef struct kpnp_entity { uint32_t v; } kpnp_entity;\n"
            "typedef struct kpnp_time_us { uint64_t v; } kpnp_time_us;\n"
            "uint32_t kpnp_thing_of(uint32_t v);\n"
            "kpnp_seq kpnp_seq_of_bytes(uint32_t n);\n"
            "kpnp_entity kpnp_entity_of_slot(uint32_t slot);\n"
            "kpnp_time_us kpnp_time_us_of(uint64_t);\n",
        )
        code, out = self.check()
        self.assertEqual(code, 0, out)
        self.assertIn("parameter 'uint32_t v' of kpnp_thing_of", out)
        self.assertIn("parameter 'uint32_t n' of kpnp_seq_of_bytes", out)
        self.assertIn("parameter 'uint32_t slot' of kpnp_entity_of_slot", out)
        self.assertIn("parameter 'uint64_t' of kpnp_time_us_of", out)
        self.assertIn("R7: 4 ", out)

    def test_r7_constructor_with_another_return_type_is_listed(self):
        self.append(
            "include/kpnp/types.h",
            "typedef struct kpnp_seq { uint64_t v; } kpnp_seq;\n"
            "typedef struct kpnp_tick { uint64_t v; } kpnp_tick;\n"
            "uint32_t kpnp_seq_of(uint32_t v);\n"
            "static inline kpnp_seq kpnp_tick_of_ms(uint32_t ms) { kpnp_seq r; r.v = ms; return r; }\n"
            "static inline kpnp_tick kpnp_tick_of(uint64_t v) { kpnp_tick r; r.v = v; return r; }\n",
        )
        code, out = self.check()
        self.assertEqual(code, 0, out)
        self.assertIn("parameter 'uint32_t v' of kpnp_seq_of", out)
        self.assertIn("parameter 'uint32_t ms' of kpnp_tick_of_ms", out)
        self.assertNotIn("of kpnp_tick_of\n", out)
        self.assertIn("R7: 2 ", out)

    def test_r7_constructor_stem_differs_from_type_name(self):
        self.append(
            "include/kpnp/types.h",
            "typedef struct kpnp_dur_us { uint64_t v; } kpnp_dur_us;\n"
            "kpnp_dur_us kpnp_dur_of(uint64_t v);\n"
            "kpnp_dur_us kpnp_dur_of_ms(uint32_t ms);\n"
            "uint32_t kpnp_dur_scale(uint32_t factor);\n",
        )
        code, out = self.check()
        self.assertEqual(code, 0, out)
        self.assertNotIn("kpnp_dur_of", out)
        self.assertIn("parameter 'uint32_t factor' of kpnp_dur_scale", out)

    def test_r7_reviewed_entry_is_counted_not_listed(self):
        self.append("src/base/kpnp_names.h", "void kpnp_names_len(uint8_t n);\n")
        model = self.model_with(
            lambda d: d.__setitem__("r7_reviewed", [{"function": "kpnp_names_len", "param": "n", "reason": "a count"}])
        )
        code, out = self.check("--model", model)
        self.assertEqual(code, 0, out)
        self.assertNotIn("of kpnp_names_len", out)
        self.assertIn("R7: 0 ", out)
        self.assertIn("  reviewed (not listed): 1\n    kpnp_names_len / n: a count\n", out)

    def test_r7_stale_reviewed_entry_is_a_finding_at_its_line(self):
        self.append("src/base/kpnp_names.h", "void kpnp_names_len(uint8_t n);\n")
        entries = [
            {"function": "kpnp_names_len", "param": "n", "reason": "a count"},
            {"function": "kpnp_names_len", "param": "m", "reason": "a count"},
        ]
        model = self.model_with(lambda d: d.__setitem__("r7_reviewed", entries))
        with open(model, encoding="utf-8") as f:
            lines = f.read().split("\n")
        functions = [n for n, line in enumerate(lines, 1) if '"function": "kpnp_names_len"' in line]
        self.assertEqual(len(functions), 2)
        out = self.assert_breach("R7", "kpnp_names_len / m", "--model", model)
        self.assertIn(f"model.json:{functions[1]} r7_reviewed entry kpnp_names_len / m", out)
        self.assertIn("(stale)", out)

    def test_r7_exported_constructor_is_skipped(self):
        self.append(
            "include/kpnp/types.h",
            "typedef struct kpnp_seq { uint64_t v; } kpnp_seq;\nKPNP_API kpnp_seq kpnp_seq_of(uint64_t v);\n",
        )
        out = self.assert_clean()
        self.assertIn("R7: 0 ", out)

    def test_r6_value_type_declared_under_src(self):
        self.append("src/base/kpnp_bytes.h", "typedef struct kpnp_seq { uint64_t v; } kpnp_seq;\n")
        self.assert_breach("R6", "value type kpnp_seq is declared outside the public headers")

    def test_undeclared_value_types_are_listed(self):
        out = self.assert_clean()
        self.assertIn("value types no header declares yet:", out)
        self.assertIn("kpnp_arena_mark", out)

    def test_public_declarations(self):
        self.append(
            "include/kpnp/kpnp.h",
            "/* KPNP_API int kpnp_in_comment(void); */\n"
            "KPNP_API kpnp_result\nkpnp_new_call(int a);\n"
            "int kpnp_not_exported(int a);\n"
            "typedef void (*kpnp_alloc_fn)(void *ctx, size_t n);\n"
            "typedef struct kpnp_new { uint32_t size; } kpnp_new;\n"
            "typedef int kpnp_fn_type(int a), *kpnp_int_ptr;\n",
        )
        functions, types = check_model.public_declarations(self.root)
        self.assertIn("kpnp_new_call", functions)
        self.assertNotIn("kpnp_in_comment", functions)
        self.assertNotIn("kpnp_not_exported", functions)
        self.assertTrue({"kpnp_alloc_fn", "kpnp_new", "kpnp_fn_type", "kpnp_int_ptr"} <= types, types)
        self.assertNotIn("kpnp_new_call", types)

    def test_r5_counts_decoders_only(self):
        # kpnp_seq_next is defined by types (not a codec, not marked r5_definer): its callers are not listed
        self.append(
            "include/kpnp/types.h",
            "typedef struct kpnp_seq { uint64_t v; } kpnp_seq;\n"
            "static inline int kpnp_seq_next(kpnp_seq x, kpnp_seq *o) { o->v = x.v + 1; return 1; }\n",
        )
        self.append(
            "src/endpoint/kpnp_server.c", "int kpnp_server_step(kpnp_seq *s)\n{\n\treturn kpnp_seq_next(*s, s);\n}\n"
        )
        self.assertIn("R5: 0 ", self.assert_clean())

    def test_r5_codec_decoder_is_listed(self):
        self.append("src/codec/kpnp_header.c", "int kpnp_header_decode(kpnp_span s)\n{\n\treturn (int)s.n;\n}\n")
        self.append(
            "src/endpoint/kpnp_server.c", "int kpnp_server_peek(kpnp_span s)\n{\n\treturn kpnp_header_decode(s);\n}\n"
        )
        code, out = self.check()
        self.assertEqual(code, 0, out)
        self.assertIn("kpnp_header_decode: src/endpoint/kpnp_server.c:", out)

    def test_json_output(self):
        self.append("src/base/kpnp_bytes.c", '#include "q_shared.h"\n')
        out_path = os.path.join(self.tmp, "out.json")
        code, _ = self.check("--json", out_path)
        self.assertEqual(code, 1)
        with open(out_path, encoding="utf-8") as f:
            data = json.load(f)
        self.assertEqual([f["rule"] for f in data["findings"]], ["R4"])


class Escapes(ModelCheckCase):
    """Ways round the rules found in review: each is caught, and the legitimate forms beside them pass."""

    def test_include_through_a_macro(self):
        self.append("src/base/kpnp_bytes.c", "#define H <time.h>\n#include H\n")
        self.assert_breach("R4", "not a literal")

    def test_include_split_by_continuation(self):
        self.append("src/base/kpnp_bytes.c", "#include \\\n <time.h>\n")
        self.assert_breach("R2", "include of time.h")

    def test_include_after_bom(self):
        self.write("src/base/kpnp_bytes.c", BOM + SPDX_GPL + "#include <time.h>\n")
        self.assert_breach("R2", "include of time.h")

    def test_bom_on_clean_file_passes(self):
        self.write("src/base/kpnp_bytes.c", BOM + self.read("src/base/kpnp_bytes.c"))
        self.assert_clean()

    def test_public_header_by_its_path(self):
        self.append("src/codec/kpnp_header.c", '#include "../../include/kpnp/ports.h"\n')
        self.assert_breach("R2", "kpnp/ports.h below the endpoints")

    def test_public_header_includes_private_one(self):
        self.append("include/kpnp/kpnp.h", '#include "base/kpnp_bytes.h"\n')
        self.assert_breach("R4", "a public header includes only")

    def test_r2_state_behind_macros(self):
        cases = {
            "array size": "#define LEN(x) (x)\nstatic unsigned char buf[LEN(4)];\n",
            "initialiser": "#define INIT(x) {x}\nstatic kpnp_span cur = INIT(0);\n",
            "specifier macro": "#define AL(n)\nstatic AL(8) unsigned char buf[64];\n",
            "block scope": "#define LEN(x) (x)\nint f(void);\nint f(void)\n{\n\tstatic unsigned char b[LEN(2)];\n"
            "\treturn b[0];\n}\n",
            "static in a macro body": "#define STATE static int n\nSTATE;\n",
            "continued macro body": "#define STATE \\\n\tstatic int n\nSTATE;\n",
        }
        for label, code in cases.items():
            with self.subTest(label):
                self.write("src/base/kpnp_bytes.c", SPDX_GPL + code)
                self.assert_breach("R2")

    def test_r2_every_declarator(self):
        cases = {
            "second declarator": "static const int a = 1, *b;\n",
            "extern definition": "extern int g = 1;\n",
            "character quote before": "static const char q = '\"'; static int hidden;\n"
            'static const char *const z = "a";\n',
            "anonymous struct object": "static struct { int a; } st;\n",
        }
        for label, code in cases.items():
            with self.subTest(label):
                self.write("src/base/kpnp_bytes.c", SPDX_GPL + code)
                self.assert_breach("R2")

    def test_r2_legitimate_forms_pass(self):
        self.write(
            "src/base/kpnp_bytes.c",
            SPDX_GPL
            + "\n".join(
                [
                    "#define LEN(x) (x)",
                    "#define AL(n)",
                    "#define KPNP_INLINE static inline",
                    "#define CONSTANT static const int k = 1",
                    "static const unsigned char tbl[LEN(4)] = { 1, 2, 3, 4 };",
                    "static const int a = 1, b = 2;",
                    'static const char *const p = "x", *const q = "y";',
                    "extern int g;",
                    "extern const int h;",
                    "static AL(8) int f(void);",
                    "static const char quote = '\"';",
                    "int kpnp_q(kpnp_span s) { int time = 1; return time + (int)s.n; }",
                    "",
                ]
            ),
        )
        self.assert_clean()

    def test_r2_heap_call_forms(self):
        cases = {
            "parenthesised name": "void *g(void);\nvoid *g(void)\n{\n\treturn (malloc)(8);\n}\n",
            "function pointer": "void *g(void);\nvoid *g(void)\n{\n\tvoid *(*a)(size_t) = malloc;\n\treturn a(8);\n}\n",
            "macro alias": "#define ALLOC malloc\n",
        }
        for label, code in cases.items():
            with self.subTest(label):
                self.write("src/base/kpnp_bytes.c", SPDX_GPL + code)
                self.assert_breach("R2", "malloc")

    def test_r6_size_and_pad_in_one_declaration(self):
        self.append("include/kpnp/kpnp.h", "typedef struct kpnp_y { uint32_t size, pad; void *p; } kpnp_y;\n")
        self.assert_clean()

    def test_r6_nested_named_struct(self):
        self.append(
            "include/kpnp/kpnp.h",
            "typedef struct kpnp_o { uint32_t size; uint32_t pad; struct kpnp_inner { int x; } in; } kpnp_o;\n",
        )
        self.assert_breach("R6", "kpnp_inner")

    def test_spdx_fixture_folder_is_exempt(self):
        self.write("tools/tests/fixtures/other/x.c", "int x;\n")
        self.write("tools/tool.py", "# SPDX-License-Identifier: GPL-2.0-or-later\n")
        self.assert_clean()


class BrokenModel(ModelCheckCase):
    """A broken model stops the check with a message that names the problem."""

    def assert_refused(self, change, text):
        model = self.model_with(change)
        with self.assertRaises(SystemExit) as caught:
            self.check("--model", model)
        self.assertIn(text, str(caught.exception))

    def test_unknown_sideways_component(self):
        self.assert_refused(lambda d: d["allowed_sideways"].append(["records", "nosuch"]), "nosuch")

    def test_level_not_in_levels(self):
        def change(data):
            data["components"][0]["level"] = 9

        self.assert_refused(change, "level 9 is not in levels")

    def test_file_listed_twice(self):
        self.assert_refused(
            add_file("names", "src/base/kpnp_bytes.c"), "src/base/kpnp_bytes.c is listed by names and bytes"
        )

    def test_file_listed_by_a_glob_of_another(self):
        self.assert_refused(add_file("types", "include/kpnp/codec/x.h"), "through include/kpnp/codec/*.h")

    def test_public_header_without_level(self):
        self.assert_refused(add_file("api", "include/kpnp/extra.h"), "no entry in public_headers")

    def test_public_headers_names_unlisted_file(self):
        def change(data):
            data["public_headers"]["include/kpnp/other.h"] = 0

        self.assert_refused(change, "which no component lists")

    def test_not_json(self):
        path = os.path.join(self.tmp, "model.json")
        with open(path, "w", encoding="utf-8") as f:
            f.write("{ not json")
        with self.assertRaises(SystemExit) as caught:
            self.check("--model", path)
        self.assertIn("cannot read the model", str(caught.exception))

    def test_not_an_object(self):
        path = os.path.join(self.tmp, "model.json")
        with open(path, "w", encoding="utf-8") as f:
            f.write("[]")
        with self.assertRaises(SystemExit) as caught:
            self.check("--model", path)
        self.assertIn("not a JSON object", str(caught.exception))

    def test_unsupported_schema(self):
        self.assert_refused(lambda d: d.__setitem__("schema", 2), "unsupported schema 2")

    def test_level_key_not_a_number(self):
        self.assert_refused(lambda d: d["levels"].__setitem__("x", "extra"), "level 'x' is not a number")

    def test_component_listed_twice(self):
        self.assert_refused(lambda d: d["components"].append(dict(d["components"][0])), "is listed twice")

    def test_public_header_level_not_in_levels(self):
        self.assert_refused(
            lambda d: d["public_headers"].__setitem__("include/kpnp/types.h", 9),
            "public header include/kpnp/types.h: level 9 is not in levels",
        )

    def test_empty_reviewed_and_stems_are_valid(self):
        def change(data):
            data["r7_reviewed"] = []
            data["value_type_stems"] = {}

        self.assert_clean("--model", self.model_with(change))

    def test_reviewed_not_a_list(self):
        self.assert_refused(lambda d: d.__setitem__("r7_reviewed", {}), "r7_reviewed is not a list")

    def test_reviewed_entry_not_an_object(self):
        self.assert_refused(lambda d: d.__setitem__("r7_reviewed", ["kpnp_x"]), "entry 0 is not an object")

    def test_reviewed_function_not_a_string(self):
        self.assert_refused(
            lambda d: d.__setitem__("r7_reviewed", [{"function": 3, "param": "n", "reason": "a count"}]),
            "needs a function",
        )

    def test_reviewed_entry_without_param(self):
        self.assert_refused(
            lambda d: d.__setitem__("r7_reviewed", [{"function": "kpnp_x", "reason": "a count"}]), "needs a param"
        )

    def test_reviewed_entry_without_reason(self):
        self.assert_refused(
            lambda d: d.__setitem__("r7_reviewed", [{"function": "kpnp_x", "param": "n", "reason": " "}]),
            "needs a reason",
        )

    def test_reviewed_reason_not_a_string(self):
        self.assert_refused(
            lambda d: d.__setitem__("r7_reviewed", [{"function": "kpnp_x", "param": "n", "reason": ["a"]}]),
            "needs a reason",
        )

    def test_reviewed_entry_twice(self):
        entry = {"function": "kpnp_x", "param": "n", "reason": "a count"}
        self.assert_refused(
            lambda d: d.__setitem__("r7_reviewed", [entry, dict(entry)]), "entry 1 (kpnp_x / n): listed twice"
        )

    def test_missing_reviewed_key(self):
        self.assert_refused(lambda d: d.pop("r7_reviewed"), "r7_reviewed")

    def test_missing_stems_key(self):
        self.assert_refused(lambda d: d.pop("value_type_stems"), "value_type_stems")

    def test_stems_not_an_object(self):
        self.assert_refused(lambda d: d.__setitem__("value_type_stems", []), "value_type_stems is not an object")

    def test_stem_of_a_type_that_is_not_a_value_type(self):
        self.assert_refused(
            lambda d: d["value_type_stems"].__setitem__("kpnp_nosuch", "nosuch"),
            "value_type_stems names kpnp_nosuch, which is not a value type",
        )

    def test_stem_with_other_characters(self):
        self.assert_refused(
            lambda d: d["value_type_stems"].__setitem__("kpnp_seq", "Seq-1"), "the stem 'Seq-1', which does not match"
        )

    def test_stem_not_a_string(self):
        self.assert_refused(lambda d: d["value_type_stems"].__setitem__("kpnp_seq", 1), "the stem 1, which does not")

    def test_stem_used_twice(self):
        self.assert_refused(
            lambda d: d["value_type_stems"].__setitem__("kpnp_time_us", "dur"),
            "the stem dur is used by kpnp_time_us and kpnp_dur_us",
        )

    def test_stem_clashes_with_a_default_stem(self):
        def change(data):
            data["value_type_stems"]["kpnp_seq"] = "sequence"
            data["value_type_stems"]["kpnp_tick"] = "seq"

        self.assert_refused(change, "gives kpnp_tick the stem seq, the default stem of kpnp_seq")

    def test_missing_key(self):
        self.assert_refused(lambda d: d.pop("spdx_scan"), "spdx_scan")

    def test_spdx_without_default(self):
        self.assert_refused(lambda d: d["spdx"].pop(""), "no default licence")


class RealTree(unittest.TestCase):
    def test_real_tree_passes(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = check_model.main([REPO])
        self.assertEqual(code, 0, out.getvalue())

    def test_check_quick_exits_zero(self):
        proc = subprocess.run([sys.executable, CHECK, "--quick"], capture_output=True, text=True, check=False)
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn("model", proc.stdout)


if __name__ == "__main__":
    unittest.main()
