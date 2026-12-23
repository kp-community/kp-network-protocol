# SPDX-License-Identifier: GPL-2.0-or-later
"""peer.usage: kpnp-peer run with no arguments prints its usage and exits with status 2.

python check_usage.py <path to kpnp-peer>
"""

import subprocess
import sys


def main():
    if len(sys.argv) != 2:
        print("usage: check_usage.py <kpnp-peer>", file=sys.stderr)
        return 2
    done = subprocess.run([sys.argv[1]], capture_output=True, text=True, timeout=30, check=False)
    problems = []
    if done.returncode != 2:
        problems.append(f"exit status {done.returncode}, wanted 2")
    if "usage: kpnp-peer" not in done.stderr:
        problems.append("no usage line on standard error")
    for problem in problems:
        print(f"peer.usage: {problem}")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
