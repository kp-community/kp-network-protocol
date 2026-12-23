# SPDX-License-Identifier: GPL-2.0-or-later
"""peer.connect: two kpnp-peer processes over UDP on 127.0.0.1, a server and a client, as an engine and the peer
would run. The client judges the world, two files compared with the seed's bytes included; then a client judges
the connection alone, two files done included, as it does against a server that is not the peer's own. Every
process is stopped before the script ends.

python check_connect.py <path to kpnp-peer>
"""

import json
import subprocess
import sys

SERVER_SECONDS = 5
CLIENT_SECONDS = 2
RUNS = [
    ("world", ["--files", "2"], ["--seed", "11", "--files", "2"]),
    ("connection", ["--files", "2"], ["--judge", "connection", "--files", "2"]),
]


def server_port(server):
    """The port of the server's "listening" line."""
    for line in server.stdout:
        event = json.loads(line)
        if event.get("what") == "listening":
            return int(event["detail"].split()[1])
    return None


def stop(proc):
    if proc.poll() is None:
        proc.kill()
    proc.wait(timeout=30)


def one_run(peer, name, server_args, client_args):
    server = subprocess.Popen(
        [peer, "serve", "--port", "0", "--seconds", str(SERVER_SECONDS), "--seed", "11", *server_args],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    problems = []
    try:
        port = server_port(server)
        if port is None:
            return [f"{name}: the server gave no port"]
        client = subprocess.run(
            [peer, "connect", "--port", str(port), "--seconds", str(CLIENT_SECONDS), *client_args],
            capture_output=True,
            text=True,
            timeout=30,
            check=False,
        )
        if client.returncode != 0:
            problems.append(f"{name}: client exit status {client.returncode}: {client.stdout.strip()[-300:]}")
        rest, _ = server.communicate(timeout=30)
        if server.returncode != 0:
            problems.append(f"{name}: server exit status {server.returncode}: {rest.strip()[-300:]}")
    finally:
        stop(server)
    return problems


def main():
    if len(sys.argv) != 2:
        print("usage: check_connect.py <kpnp-peer>", file=sys.stderr)
        return 2
    problems = []
    for name, server_args, client_args in RUNS:
        problems.extend(one_run(sys.argv[1], name, server_args, client_args))
    for problem in problems:
        print(f"peer.connect: {problem}")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
