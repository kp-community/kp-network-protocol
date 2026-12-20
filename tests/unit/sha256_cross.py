# SPDX-License-Identifier: GPL-2.0-or-later
"""py.sha256_cross: the library's SHA-256 (through sha256_cli) against Python's hashlib, a separate implementation.

Usage: sha256_cross.py SHA256_CLI
300 seeded messages of 0 to 1000 bytes and one of 8000 bytes, as hex on sha256_cli's command line. The messages go
in as few runs as the command-line limit allows (Windows: 32767 characters in all).
"""

import hashlib
import random
import subprocess
import sys

MESSAGES = 300
MAX_LEN = 1000
LARGE_LEN = 8000  # 16000 hex digits: one message well inside the command-line limit
ARGV_BUDGET = 30000  # characters of hex per run, under the Windows limit with room for the program's path
SEED = 20261219


class CliFailed(Exception):
    pass


def run_cli(cli, hex_args):
    """The digests sha256_cli prints for the messages, one per argument."""
    done = subprocess.run([cli, *hex_args], capture_output=True, text=True, timeout=60, check=False)
    if done.returncode != 0:
        raise CliFailed(f"sha256_cli exited with {done.returncode}: {done.stderr.strip()}")
    lines = done.stdout.split()
    if len(lines) != len(hex_args):
        raise CliFailed(f"sha256_cli printed {len(lines)} digests for {len(hex_args)} messages")
    return lines


def batches(hex_args):
    """The arguments cut into runs of at most ARGV_BUDGET characters (one space between arguments)."""
    run, size = [], 0
    for arg in hex_args:
        if run and size + len(arg) + 1 > ARGV_BUDGET:
            yield run
            run, size = [], 0
        run.append(arg)
        size += len(arg) + 1
    if run:
        yield run


def digests(cli, messages):
    got = []
    for run in batches([m.hex() for m in messages]):
        got.extend(run_cli(cli, run))
    return got


def make_messages(rng):
    messages = []
    for n in range(MESSAGES):
        # the first lengths walk the block edges, the rest are random
        length = n if n < 130 else rng.randint(0, MAX_LEN)
        messages.append(rng.randbytes(length))
    messages.append(rng.randbytes(LARGE_LEN))
    return messages


def main(argv):
    if len(argv) != 2:
        print("usage: sha256_cross.py SHA256_CLI", file=sys.stderr)
        return 2
    messages = make_messages(random.Random(SEED))
    try:
        got = digests(argv[1], messages)
    except (CliFailed, OSError, subprocess.TimeoutExpired) as e:
        print(f"FAIL: {e}", file=sys.stderr)
        return 1
    for n, (data, digest) in enumerate(zip(messages, got, strict=False)):
        want = hashlib.sha256(data).hexdigest()
        if digest != want:
            print(f"FAIL: message {n} ({len(data)} bytes): got {digest}, want {want}", file=sys.stderr)
            return 1
    print(f"ok: {len(messages)} messages agree with hashlib")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
