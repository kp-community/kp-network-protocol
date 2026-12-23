# SPDX-License-Identifier: GPL-2.0-or-later
"""peer.usage: kpnp-peer refuses a command line it cannot run, with exit status 2 and a reason on standard error;
with no arguments it also prints its usage.

python check_usage.py <path to kpnp-peer>
"""

import subprocess
import sys

REFUSED = [
    [],
    ["nosuch"],
    ["serve", "--clients", "2"],
    ["serve", "--port", "1", "--port", "2"],
    ["serve", "--port"],
    ["serve", "--port", "65536"],
    ["connect", "--port", "0"],
    ["serve", "--seconds", "0"],
    ["serve", "--seed", "-1"],
    ["serve", "--seed", "1x"],
    ["serve", "--files", "17"],
    ["serve", "--judge", "world"],
    ["connect", "--judge", "rows"],
    ["pair", "--link", "nosuch"],
    ["pair", "--clients", "9"],
    ["pair", "--rate", "0"],
    ["connect", "--starve"],
    ["pair", "--judge-shift", "256"],
    ["serve", "--rate", "5000"],
    ["pair", "--judge", "connection"],
]


def refusal_problems(peer, args):
    done = subprocess.run([peer, *args], capture_output=True, text=True, timeout=30, check=False)
    problems = []
    if done.returncode != 2:
        problems.append(f"exit status {done.returncode}, wanted 2")
    if not done.stderr.startswith("kpnp-peer: ") or len(done.stderr.splitlines()[0]) <= len("kpnp-peer: "):
        problems.append("no reason on standard error")
    if "usage: kpnp-peer" not in done.stderr:
        problems.append("no usage line on standard error")
    if done.stdout:
        problems.append("output on standard output")
    return [f"{' '.join(args) or '(no arguments)'}: {problem}" for problem in problems]


def main():
    if len(sys.argv) != 2:
        print("usage: check_usage.py <kpnp-peer>", file=sys.stderr)
        return 2
    problems = []
    for args in REFUSED:
        problems.extend(refusal_problems(sys.argv[1], args))
    for problem in problems:
        print(f"peer.usage: {problem}")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
