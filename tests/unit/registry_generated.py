# SPDX-License-Identifier: GPL-2.0-or-later
"""py.registry_generated: the committed registry tables are what the generator writes.

    python registry_generated.py <source root>

Runs tools/gen_registry.py on the tables file and types.h of the source tree, writing into a temporary folder, and
compares the result with src/base/kpnp_registry_tables.h byte for byte. A difference means the tables file or
the generator changed and the generator was not run again (or the generated file was edited by hand). The
differing lines are printed; the exit status is 1 when there is any.
"""

import difflib
import os
import subprocess
import sys
import tempfile

GENERATED = os.path.join("src", "base", "kpnp_registry_tables.h")


def main(argv):
    if len(argv) != 2:
        print(__doc__)
        return 2
    root = argv[1]
    with tempfile.TemporaryDirectory() as tmp:
        out = os.path.join(tmp, "kpnp_registry_tables.h")
        gen = [sys.executable, os.path.join(root, "tools", "gen_registry.py"), "--out", out]
        run = subprocess.run(gen, check=False)
        if run.returncode != 0:
            print(f"gen_registry.py exited with {run.returncode}")
            return 1
        with open(out, "rb") as f:
            fresh = f.read()
    with open(os.path.join(root, GENERATED), "rb") as f:
        committed = f.read()
    if fresh == committed:
        print(f"registry_generated: {GENERATED} is what the generator writes")
        return 0
    diff = difflib.unified_diff(
        committed.decode("utf-8", "replace").splitlines(),
        fresh.decode("utf-8", "replace").splitlines(),
        GENERATED,
        "generated",
        lineterm="",
    )
    for line in diff:
        print(line)
    print(f"registry_generated: {GENERATED} differs from what tools/gen_registry.py writes; run it again")
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
