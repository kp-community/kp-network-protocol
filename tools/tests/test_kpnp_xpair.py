# SPDX-License-Identifier: GPL-2.0-or-later
"""vectors.xpair_driver: `kpnp_vectors.py xpair`, which pairs two testees over a virtual link, against two fakes.

The fake (fixtures/xpair_fake.py) is a small reliable delivery layer of its own, so a pair script that it passes shows
the driver's shuttle works: datagrams cross the link, a scripted loss, reordering and duplication are survived, the
bytes delivered both ways are compared with the bytes sent, each testee is the client once, and a CLOSE ends one side
as `closed` and the other as `peer`. With a bug switched on, the fake loses a byte, breaks the mtu or answers
unsupported, and the driver must say so. Scratch folders are made under KPNP_TEST_TMP (the system temp folder when it is
not set).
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
import kpnp_vectors as kv  # noqa: E402

FAKE = os.path.join(HERE, "fixtures", "xpair_fake.py")

HEAD = """pair: {name}
rfc: 5.3,6.4
why: a test
conn: 0x5E01C2A7
seed: {seed}
end: {end}
"""
SENDS = """send client: at 0 stream 0 type 48 bytes 1500
send server: at 0 stream 0 type 48 bytes 1500
send server: at 0 stream 1 type 35 bytes 900
"""
LINK = "link c>s: delay = 20000{extra}\nlink s>c: delay = 20000{extra}\n"


def script(name="t", seed=1, end=20_000_000, extra="", sends=SENDS, tail=""):
    return HEAD.format(name=name, seed=seed, end=end) + LINK.format(extra=extra) + sends + tail


def run(argv):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        try:
            status = kv.main(argv)
        except SystemExit as stop:
            status = stop.code
    return status, out.getvalue(), err.getvalue()


class Case(unittest.TestCase):
    def setUp(self):
        base = os.environ.get("KPNP_TEST_TMP") or tempfile.gettempdir()
        os.makedirs(base, exist_ok=True)
        self.tmp = tempfile.mkdtemp(prefix="kpnp-xpair-", dir=base)
        self.addCleanup(shutil.rmtree, self.tmp, True)

    def pairs(self, **scripts):
        folder = os.path.join(self.tmp, "pairs")
        os.makedirs(folder, exist_ok=True)
        for name, text in scripts.items():
            with open(os.path.join(folder, f"{name}.txt"), "w", encoding="ascii", newline="\n") as handle:
                handle.write(text)
        return folder

    def xpair(self, folder, bug=None):
        saved = os.environ.get("FAKE_BUG")
        try:
            if bug is None:
                os.environ.pop("FAKE_BUG", None)
            else:
                os.environ["FAKE_BUG"] = bug
            command = [sys.executable, FAKE]
            return run(
                ["xpair", "--a", *command, "--b", *command, "--timeout", "10", "--start-timeout", "30", "--", folder]
            )
        finally:
            if saved is None:
                os.environ.pop("FAKE_BUG", None)
            else:
                os.environ["FAKE_BUG"] = saved


class Shuttle(Case):
    def test_a_clean_link(self):
        status, out, err = self.xpair(self.pairs(clean=script("clean")))
        self.assertEqual((status, err), (0, ""))
        self.assertIn("pass clean (a as client)", out)
        self.assertIn("pass clean (b as client)", out)
        self.assertIn("pairs: 2 passed, 0 failed", out)

    def test_loss_reordering_and_duplicates_are_survived(self):
        folder = self.pairs(
            loss=script("loss", seed=7, extra=", jitter = 5000, loss = 300"),
            mixed=script("mixed", seed=3, extra=", jitter = 10000, reorder = 300, dup = 300"),
        )
        status, out, err = self.xpair(folder)
        self.assertEqual((status, err), (0, ""))
        self.assertIn("pairs: 4 passed, 0 failed", out)

    def test_a_message_over_a_small_window(self):
        sends = "send client: at 0 stream 0 type 48 bytes 9000\nsend server: at 0 stream 0 type 48 bytes 9000\n"
        head = script("window", sends=sends).replace(
            "conn:", "own client: window = 4096, max_message = 65536\nconn:", 1
        )
        self.assertEqual(self.xpair(self.pairs(window=head))[0], 0)

    def test_close_ends_the_closer_as_closed_and_the_other_as_peer(self):
        tail = 'close client: at 2000000 reason 0 text "done"\n'
        status, out, err = self.xpair(self.pairs(close=script("close", tail=tail)))
        self.assertEqual((status, err), (0, ""))
        self.assertIn("pass close (a as client)", out)

    def test_the_server_may_close_as_well(self):
        folder = self.pairs(
            open=script("open"), close=script("close", tail='close server: at 2000000 reason 4 text "x"\n')
        )
        self.assertEqual(self.xpair(folder)[0], 0)  # a server may close as well

    def test_a_link_that_loses_everything_delivers_nothing(self):
        status, out, err = self.xpair(self.pairs(gone=script("gone", extra=", loss = 1000")))
        self.assertEqual(status, 1)
        self.assertIn("FAIL gone (a as client)", out)
        self.assertIn("delivered 0 bytes", err)

    def test_the_same_seed_gives_the_same_run(self):
        folder = self.pairs(loss=script("loss", seed=11, extra=", jitter = 5000, loss = 300, dup = 200"))
        first = self.xpair(folder)
        self.assertEqual(self.xpair(folder), first)


class Findings(Case):
    def test_a_lost_byte_is_a_misdelivery(self):
        status, out, err = self.xpair(self.pairs(clean=script("clean")), bug="drop")
        self.assertEqual(status, 1)
        self.assertIn("FAIL clean (a as client)", out)
        self.assertIn("stream 0 delivered", err)
        self.assertIn("the first difference at byte", err)

    def test_an_always_on_rule_broken_is_found(self):
        status, _, err = self.xpair(self.pairs(clean=script("clean")), bug="oversize")
        self.assertEqual(status, 1)
        self.assertIn("over the peer's mtu 576", err)

    def test_unsupported_is_pending_and_fails_the_run(self):
        status, _, err = self.xpair(self.pairs(clean=script("clean")), bug="unsupported")
        self.assertEqual(status, 1)
        self.assertIn("pending: open is unsupported", err)

    def test_a_script_that_does_not_parse(self):
        status, _, err = self.xpair(self.pairs(bad="pair: bad\nnonsense\n"))
        self.assertEqual(status, 1)
        self.assertIn("bad.txt:2: not a line of a pair script", err)

    def test_a_script_that_breaks_a_rule_of_the_format(self):
        status, _, err = self.xpair(self.pairs(bad=script("bad", sends="")))
        self.assertEqual(status, 1)
        self.assertIn("no send line", err)

    def test_no_script(self):
        os.makedirs(os.path.join(self.tmp, "empty"))
        status, _, err = self.xpair(os.path.join(self.tmp, "empty"))
        self.assertEqual(status, 2)
        self.assertIn("finds no pair script", err)

    def test_a_missing_path(self):
        status, _, err = self.xpair(os.path.join(self.tmp, "nowhere"))
        self.assertEqual(status, 2)
        self.assertIn("neither a pair script nor a folder", err)


class Draft(Case):
    def test_scripts_in_a_vectors_folder_take_its_draft(self):
        root = os.path.join(self.tmp, "vectors")
        os.makedirs(os.path.join(root, "delivery"))
        with open(os.path.join(root, "README.md"), "w", encoding="ascii") as handle:
            handle.write("Test vectors for KP-RFC 0003 (Draft -99)\n")
        folder = os.path.join(root, "delivery", "pairs")
        os.makedirs(folder)
        with open(os.path.join(folder, "clean.txt"), "w", encoding="ascii", newline="\n") as handle:
            handle.write(script("clean"))
        status, _, err = self.xpair(folder)
        self.assertEqual(status, 1)
        self.assertIn("not for draft -99", err)


class Ends(unittest.TestCase):
    """The end each side must reach: what a close line asks for, and otherwise open or a give-up after 30 s."""

    def findings(self, end, ended_at, heard, tail=""):
        pair = kv.vf.parse_pair_file((script("e") + tail).encode("ascii"), "e.txt")
        side = kv.PairSide(None, kv.xvec.AlwaysOn())
        side.end, side.ended_at, side.heard = end, ended_at, heard
        return kv.PairRun(pair, {"client": side, "server": side}).end_findings("client", side)

    def test_with_no_close(self):
        self.assertEqual(self.findings(None, None, 0), [])
        self.assertEqual(self.findings(("timeout", None), 31_000_000, 1_000_000), [])
        self.assertTrue(self.findings(("timeout", None), 31_000_000, 2_000_000))  # 29 s of silence
        self.assertTrue(self.findings(("error", 1), 1_000_000, 0))

    def test_with_a_close(self):
        tail = 'close client: at 2000000 reason 0 text "done"\n'
        self.assertEqual(self.findings(("closed", 0), 2_000_000, 0, tail), [])
        self.assertTrue(self.findings(None, None, 0, tail))
        self.assertTrue(self.findings(("timeout", None), 40_000_000, 0, tail))


class Generator(unittest.TestCase):
    def test_splitmix64(self):
        mix = kv.Mix(0)
        self.assertEqual([mix.next() for _ in range(3)], [0xE220A8397B1DCDAF, 0x6E789E6AA1B965F4, 0x06C45D188009454F])

    def test_below(self):
        mix = kv.Mix(5)
        self.assertEqual({mix.below(1) for _ in range(10)}, {0})
        self.assertEqual({mix.below(0) for _ in range(10)}, {0})
        self.assertTrue(all(0 <= mix.below(1000) < 1000 for _ in range(200)))

    def test_the_pattern_shows_misordering(self):
        body = kv.pattern(7, 0, 0, 600)
        self.assertEqual(len(body), 600)
        self.assertNotEqual(body[:251], body[1:252])
        self.assertNotEqual(kv.pattern(7, 0, 0, 10), kv.pattern(7, 1, 0, 10))
        self.assertNotEqual(kv.pattern(7, 0, 0, 10), kv.pattern(7, 0, 1, 10))


if __name__ == "__main__":
    unittest.main()
