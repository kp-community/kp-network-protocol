# SPDX-License-Identifier: GPL-2.0-or-later
"""peer.usage: kpnp-peer refuses a command line it cannot run, with exit status 2 and a reason on standard error;
with no arguments it also prints its usage. The limits a client states are refused outside the range a HELLO may
state them in (4.5) and taken at its ends: a client with no server to reach then runs and fails (exit status 1),
which is not a refusal.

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
    ["pair", "--classes", "nosuch"],
    ["connect", "--classes"],
    ["serve", "--max-entities", "64"],
    ["serve", "--history", "32"],
    ["connect", "--max-entities", "0"],
    ["connect", "--max-entities", "4294967296"],
    ["pair", "--max-classes", "0"],
    ["pair", "--max-classes", "4294967296"],
    ["connect", "--history", "15"],
    ["connect", "--history", "1025"],
    ["pair", "--max-parts", "0"],
    ["pair", "--max-parts", "256"],
]

# Taken: each limit at the ends of its range, and both class profiles. The client has no server on port 1.
NO_SERVER = ["connect", "--port", "1", "--seconds", "1"]
TAKEN = [
    [*NO_SERVER, "--max-entities", "1", "--max-classes", "1", "--history", "16", "--max-parts", "1"],
    [*NO_SERVER, "--max-classes", "4294967295", "--history", "1024", "--max-parts", "255", "--classes", "kingpin"],
    [*NO_SERVER, "--classes", "classic", "--judge", "connection"],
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


def taken_problems(peer, args):
    done = subprocess.run([peer, *args], capture_output=True, text=True, timeout=30, check=False)
    if done.returncode == 2:
        return [f"{' '.join(args)}: refused ({done.stderr.strip()}), wanted it taken"]
    return []


def main():
    if len(sys.argv) != 2:
        print("usage: check_usage.py <kpnp-peer>", file=sys.stderr)
        return 2
    problems = []
    for args in REFUSED:
        problems.extend(refusal_problems(sys.argv[1], args))
    for args in TAKEN:
        problems.extend(taken_problems(sys.argv[1], args))
    for problem in problems:
        print(f"peer.usage: {problem}")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
