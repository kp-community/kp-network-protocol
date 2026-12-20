# SPDX-License-Identifier: GPL-2.0-or-later
"""py.registry_generated: the committed registry tables and constants are what the generator writes.

    python registry_generated.py <source root>

Copies the two public headers that hold generated constants (kpnp/types.h and kpnp/codec/gamebytes.h) into a
temporary folder, runs tools/gen_registry.py on the tables file of the source tree with that folder as its include
folder, and compares each result with the committed file byte for byte: src/base/kpnp_registry_tables.h and the
two headers. A difference means the tables file or the generator changed and the generator was not run again (or a
generated part was edited by hand). The differing lines are printed; the exit status is 1 when there is any.
"""

import difflib
import os
import shutil
import subprocess
import sys
import tempfile

GENERATED = os.path.join("src", "base", "kpnp_registry_tables.h")
HEADERS = (os.path.join("kpnp", "types.h"), os.path.join("kpnp", "codec", "gamebytes.h"))


def differs(committed_path, fresh, name):
    """Prints the lines that differ; True when there are any."""
    with open(committed_path, "rb") as f:
        committed = f.read()
    if fresh == committed:
        print(f"registry_generated: {name} is what the generator writes")
        return False
    diff = difflib.unified_diff(
        committed.decode("utf-8", "replace").splitlines(),
        fresh.decode("utf-8", "replace").splitlines(),
        name,
        "generated",
        lineterm="",
    )
    for line in diff:
        print(line)
    print(f"registry_generated: {name} differs from what tools/gen_registry.py writes; run it again")
    return True


def main(argv):
    if len(argv) != 2:
        print(__doc__)
        return 2
    root = argv[1]
    include = os.path.join(root, "include")
    with tempfile.TemporaryDirectory() as tmp:
        out = os.path.join(tmp, "kpnp_registry_tables.h")
        for rel in HEADERS:
            os.makedirs(os.path.dirname(os.path.join(tmp, "include", rel)), exist_ok=True)
            shutil.copyfile(os.path.join(include, rel), os.path.join(tmp, "include", rel))
        gen = [
            sys.executable,
            os.path.join(root, "tools", "gen_registry.py"),
            "--out",
            out,
            "--include",
            os.path.join(tmp, "include"),
        ]
        run = subprocess.run(gen, check=False)
        if run.returncode != 0:
            print(f"gen_registry.py exited with {run.returncode}")
            return 1
        outputs = [(os.path.join(root, GENERATED), out, GENERATED)]
        for rel in HEADERS:
            outputs.append((os.path.join(include, rel), os.path.join(tmp, "include", rel), "include/" + rel))
        bad = False
        for committed, fresh_path, name in outputs:
            with open(fresh_path, "rb") as f:
                bad = differs(committed, f.read(), name.replace(os.sep, "/")) or bad
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
