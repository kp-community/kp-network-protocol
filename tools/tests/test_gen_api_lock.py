# SPDX-License-Identifier: GPL-2.0-or-later
"""tools.api_lock: gen_api_lock.py on a small tree of the headers of API v1.

The tree holds every header the lock reads; only kpnp/kpnp.h and kpnp/version.h say anything. A lock written from
it passes the check. Each incompatible change fails it: a member moved, a constant given another value, a function
removed, a member added before the locked ones, a declaration hidden by a conditional, a struct repacked by a pragma
or an attribute, KPNP_API dropped, an inline body changed, a type redefined by a macro, a member added to a struct
that does not start with size, an enum number reused or a constant inserted before the locked ones. A member added
at the end of a struct that starts with size, and a constant at the end of its enum, pass once KPNP_API_REVISION is
raised and the addition is recorded under that revision, and fail while it is not. A provisional line may change
with a revision. The real headers hold the repository's lock (api.frozen runs the same check). The trees are made in
the system temp folder (KPNP_TEST_TMP overrides it).
"""

import contextlib
import io
import os
import shutil
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
sys.path.insert(0, TOOLS)
import gen_api_lock as gal  # noqa: E402  (the module under test)

KPNP_H = """typedef struct kpnp_thing kpnp_thing;
#define KPNP_LIMIT 64u
enum { KPNP_KIND_A = 1, KPNP_KIND_B = 2 };
typedef struct kpnp_pair {
	uint32_t size;
	uint32_t pad;
	uint64_t first;
	uint64_t second;
} kpnp_pair;
typedef struct kpnp_val {
	uint32_t v;
} kpnp_val;
static inline bool kpnp_val_ok(kpnp_val x)
{
	return x.v != 0u;
}
KPNP_API kpnp_result kpnp_thing_make(const kpnp_pair *p, kpnp_thing **out);
KPNP_API void kpnp_thing_free(kpnp_thing *t);
KPNP_API kpnp_result kpnp_thing_try(kpnp_thing *t, uint32_t n);
"""
VERSION_H = """#ifndef KPNP_VERSION_H
#define KPNP_VERSION_H
#define KPNP_API_VERSION 1u
#define KPNP_API_REVISION {revision}u
#endif
"""
PROVISIONAL = ("function kpnp_thing_try",)


class Tree:
    """A repository of the scoped headers in a fresh folder; kpnp.h and version.h as given."""

    def __init__(self, base):
        self.root = tempfile.mkdtemp(prefix="api_lock_", dir=base)
        os.makedirs(os.path.join(self.root, "include", "kpnp", "codec"))
        os.makedirs(os.path.join(self.root, "tests", "api"))
        for rel in gal.SCOPE:
            self.write(rel, "")
        self.write("kpnp/kpnp.h", KPNP_H)
        self.revision(0)

    def write(self, rel, text):
        with open(os.path.join(self.root, "include", rel), "w", encoding="utf-8", newline="\n") as f:
            f.write(text)

    def edit(self, old, new):
        path = os.path.join(self.root, "include", "kpnp", "kpnp.h")
        with open(path, encoding="utf-8") as f:
            text = f.read()
        assert old in text, old
        self.write("kpnp/kpnp.h", text.replace(old, new))

    def revision(self, n):
        self.write("kpnp/version.h", VERSION_H.replace("{revision}", str(n)))

    def run(self, *args, provisional=PROVISIONAL):
        """The tool's exit status and output, with the provisional names given (those of these tests)."""
        out = io.StringIO()
        keep = gal.PROVISIONAL
        gal.PROVISIONAL = provisional
        try:
            with contextlib.redirect_stdout(out):
                status = gal.main([*args, self.root])
        finally:
            gal.PROVISIONAL = keep
        return status, out.getvalue()

    def lock(self):
        with open(os.path.join(self.root, gal.LOCK), encoding="utf-8") as f:
            return f.read()


class Lock(unittest.TestCase):
    def setUp(self):
        self.base = tempfile.mkdtemp(prefix="api_lock_tests_", dir=os.environ.get("KPNP_TEST_TMP") or None)
        self.addCleanup(shutil.rmtree, self.base, True)
        self.tree = Tree(self.base)
        status, out = self.tree.run()
        self.assertEqual(status, 0, out)

    def check(self):
        return self.tree.run("--check")

    def assert_broken(self, needle):
        status, out = self.check()
        self.assertEqual(status, 1, out)
        self.assertIn(needle, out)

    def test_written_lock_holds(self):
        status, out = self.check()
        self.assertEqual(status, 0, out)
        lock = self.tree.lock()
        self.assertIn("\nKPNP_API_VERSION 1\n", lock)
        self.assertIn("\nKPNP_API_REVISION 0\n", lock)
        self.assertIn("function kpnp_thing_make(const kpnp_pair *, kpnp_thing **) -> kpnp_result\n", lock)
        self.assertIn("member kpnp_pair.second uint64_t\n", lock)
        self.assertIn("constant KPNP_KIND_B = 2 (enum KPNP_KIND_A)\n", lock)
        self.assertIn("directive kpnp/version.h 1 #ifndef KPNP_VERSION_H\n", lock)
        self.assertIn("constant KPNP_LIMIT = 64u\n", lock)
        self.assertIn("provisional function kpnp_thing_try(kpnp_thing *, uint32_t) -> kpnp_result\n", lock)
        self.assertNotIn("constant KPNP_API_REVISION", lock)

    def test_member_moved_fails(self):
        self.tree.edit("\tuint64_t first;\n\tuint64_t second;\n", "\tuint64_t second;\n\tuint64_t first;\n")
        self.assert_broken("kpnp_pair: the locked members are no longer its first members")

    def test_member_retyped_fails(self):
        self.tree.edit("\tuint64_t second;\n", "\tuint32_t second;\n")
        self.assert_broken("changed: member kpnp_pair.second uint64_t")

    def test_constant_value_changed_fails(self):
        self.tree.edit("KPNP_KIND_B = 2", "KPNP_KIND_B = 3")
        self.assert_broken("changed: constant KPNP_KIND_B = 2")
        self.tree.edit("KPNP_KIND_B = 3", "KPNP_KIND_B = 2")
        self.tree.edit("#define KPNP_LIMIT 64u", "#define KPNP_LIMIT 65u")
        self.assert_broken("changed: constant KPNP_LIMIT = 64u")

    def test_function_removed_fails(self):
        self.tree.edit("KPNP_API void kpnp_thing_free(kpnp_thing *t);\n", "")
        self.assert_broken("removed: function kpnp_thing_free(kpnp_thing *) -> void")

    def test_parameter_renamed_passes(self):
        self.tree.edit("kpnp_thing_free(kpnp_thing *t)", "kpnp_thing_free(kpnp_thing *thing)")
        status, out = self.check()
        self.assertEqual(status, 0, out)

    def test_member_added_at_the_end(self):
        self.tree.edit("\tuint64_t second;\n", "\tuint64_t second;\n\tuint64_t third;\n")
        self.assert_broken("not recorded: member kpnp_pair.third uint64_t")
        status, out = self.tree.run()
        self.assertEqual(status, 1, out)
        self.assertIn("raise KPNP_API_REVISION first", out)
        self.tree.revision(1)
        status, out = self.tree.run()
        self.assertEqual(status, 0, out)
        self.assertTrue(self.tree.lock().endswith("\nKPNP_API_REVISION 1\nmember kpnp_pair.third uint64_t\n"))
        status, out = self.check()
        self.assertEqual(status, 0, out)

    def test_revision_raised_without_record_fails(self):
        self.tree.revision(1)
        self.assert_broken("KPNP_API_REVISION is 1; the highest revision the lock records is 0")

    def test_member_added_before_the_locked_ones_fails(self):
        self.tree.edit("\tuint64_t first;\n", "\tuint64_t zeroth;\n\tuint64_t first;\n")
        self.tree.revision(1)
        status, out = self.tree.run()
        self.assertEqual(status, 1, out)
        self.assert_broken("kpnp_pair: the locked members are no longer its first members")

    def test_conditional_around_a_function_fails(self):
        self.tree.edit(
            "KPNP_API void kpnp_thing_free(kpnp_thing *t);\n",
            "#if 0\nKPNP_API void kpnp_thing_free(kpnp_thing *t);\n#endif\n",
        )
        self.assert_broken("not recorded: directive kpnp/kpnp.h 1 #if 0")

    def test_conditional_around_a_member_fails(self):
        self.tree.edit("\tuint64_t second;\n", "#ifdef KPNP_X\n\tuint64_t second;\n#endif\n")
        self.assert_broken("not recorded: directive kpnp/kpnp.h 1 #ifdef KPNP_X")

    def test_pragma_pack_fails(self):
        self.tree.edit("typedef struct kpnp_val {", "#pragma pack(push, 1)\ntypedef struct kpnp_val {")
        self.assert_broken("not recorded: directive kpnp/kpnp.h 1 #pragma pack(push, 1)")

    def test_attribute_refused(self):
        self.tree.edit("} kpnp_val;", "} __attribute__((aligned(64))) kpnp_val;")
        self.assert_broken("__attribute__ changes a declaration's layout or linkage")

    def test_kpnp_api_dropped_refused(self):
        self.tree.edit("KPNP_API void kpnp_thing_free", "void kpnp_thing_free")
        self.assert_broken("kpnp_thing_free: a function of API v1 is declared with KPNP_API")

    def test_inline_body_changed_fails(self):
        self.assertIn("inline kpnp_val_ok(kpnp_val) -> bool body=", self.tree.lock())
        self.tree.edit("return x.v != 0u;", "return x.v > 1u;")
        self.assert_broken("changed: inline kpnp_val_ok(kpnp_val) -> bool body=")

    def test_type_redefined_by_a_macro_refused(self):
        self.tree.edit("#define KPNP_LIMIT 64u", "#define KPNP_LIMIT 64u\n#define size_t uint32_t")
        self.assert_broken("#define size_t: a header of API v1 defines KPNP_ names only")

    def test_member_added_to_a_struct_without_size_fails(self):
        self.tree.edit("\tuint32_t v;\n", "\tuint32_t v;\n\tuint32_t w;\n")
        self.tree.revision(1)
        status, out = self.tree.run()
        self.assertEqual(status, 1, out)
        self.assert_broken("kpnp_val may not grow: member kpnp_val.w uint32_t")

    def test_enum_constant_added_at_the_end(self):
        self.tree.edit("KPNP_KIND_B = 2 }", "KPNP_KIND_B = 2, KPNP_KIND_C = 3 }")
        self.tree.revision(1)
        status, out = self.tree.run()
        self.assertEqual(status, 0, out)
        status, out = self.check()
        self.assertEqual(status, 0, out)

    def test_enum_number_reused_fails(self):
        self.tree.edit("KPNP_KIND_B = 2 }", "KPNP_KIND_B = 2, KPNP_KIND_C = 2 }")
        self.tree.revision(1)
        status, out = self.tree.run()
        self.assertEqual(status, 1, out)
        self.assert_broken("KPNP_KIND_C = 2 (enum KPNP_KIND_A) reuses the number of constant KPNP_KIND_B")

    def test_enum_constant_inserted_fails(self):
        self.tree.edit("KPNP_KIND_A = 1, KPNP_KIND_B = 2 }", "KPNP_KIND_A = 1, KPNP_KIND_C = 3, KPNP_KIND_B = 2 }")
        self.tree.revision(1)
        self.assert_broken("enum KPNP_KIND_A: the locked members are no longer its first members")

    def test_unnamed_parameter_refused(self):
        self.tree.edit("kpnp_thing_free(kpnp_thing *t)", "kpnp_thing_free(kpnp_thing *)")
        self.assert_broken("a parameter without a name")

    def test_provisional_changes_with_a_revision(self):
        self.tree.edit("kpnp_thing_try(kpnp_thing *t, uint32_t n)", "kpnp_thing_try(kpnp_thing *t, uint64_t n)")
        self.assert_broken("not recorded: provisional function kpnp_thing_try(kpnp_thing *, uint64_t)")
        self.tree.revision(1)
        status, out = self.tree.run()
        self.assertEqual(status, 0, out)
        status, out = self.check()
        self.assertEqual(status, 0, out)
        self.tree.edit("KPNP_API kpnp_result kpnp_thing_try(kpnp_thing *t, uint64_t n);\n", "")
        self.tree.revision(2)
        status, out = self.tree.run(provisional=())
        self.assertEqual(status, 0, out)
        self.assertTrue(self.tree.lock().endswith("\nKPNP_API_REVISION 2\ndrop function kpnp_thing_try\n"))

    def test_incompatible_change_is_never_written(self):
        self.tree.edit("KPNP_KIND_B = 2", "KPNP_KIND_B = 3")
        before = self.tree.lock()
        self.tree.revision(1)
        status, out = self.tree.run()
        self.assertEqual(status, 1, out)
        self.assertIn("incompatible change is not recorded", out)
        self.assertEqual(self.tree.lock(), before)


class RealHeaders(unittest.TestCase):
    def test_repository_lock_holds(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = gal.main(["--check", os.path.dirname(TOOLS)])
        self.assertEqual(status, 0, out.getvalue())


if __name__ == "__main__":
    unittest.main()
