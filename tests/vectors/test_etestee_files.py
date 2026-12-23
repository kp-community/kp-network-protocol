# SPDX-License-Identifier: GPL-2.0-or-later
"""A file fetched in-band through two kpnp-etestee processes, a server and a client, joined by this script through
the session pipe (each datagram one side's poll gives is the other side's recv): the server's game lists one file,
the client answers FETCH, the server's game answers every file_need, and the client reports file_done.

    python test_etestee_files.py <path of kpnp-etestee> [--size N] [--resume N] [--verbose]

Checked: file_want carries the path, size, flags and hash the manifest gave; with --resume, file_resume names the
bytes held and the first file_need starts there; every file_data continues at the next offset with the file's bytes;
file_done comes, and no file_failed. Exit 0 when all hold, 1 otherwise.
"""

import argparse
import contextlib
import hashlib
import subprocess
import sys

CONN = "0x5E01C2A7"
STEP_US = 20_000
END_US = 20_000_000
PATH = "maps/test.bsp"
FLAGS = 3


class Failure(Exception):
    """A check that did not hold."""


def check(cond, what):
    if not cond:
        raise Failure(what)


class Peer:
    """One testee process behind the pipe."""

    def __init__(self, exe, name, verbose):
        self.name = name
        self.verbose = verbose
        self.proc = subprocess.Popen([exe], stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)

    def ask(self, op, **params):
        text = f"op {op}\n" + "".join(f"{k.replace('__', '/')} = {v}\n" for k, v in params.items()) + "end\n"
        if self.verbose:
            print(f"[{self.name}] > {text.strip().replace(chr(10), ' | ')[:200]}")
        self.proc.stdin.write(text.encode("ascii"))
        self.proc.stdin.flush()
        status = self.proc.stdout.readline().decode("latin-1").rstrip("\r\n")
        answer = {}
        while True:
            line = self.proc.stdout.readline().decode("latin-1").rstrip("\r\n")
            if line == "end":
                break
            if line == "":
                raise Failure(f"{self.name}: the testee ended during {op}")
            path, _, lit = line.partition(" = ")
            answer[path] = lit
        if self.verbose:
            print(f"[{self.name}] < {status} {answer if len(str(answer)) < 200 else '...'}")
        return status, answer

    def events(self):
        status, a = self.ask("events", now=0)
        check(status == "ok", f"{self.name}: events: {status}")
        out = {}
        for path, lit in a.items():
            _, i, name = path.split("/")
            out.setdefault(int(i), {})[name] = lit
        return [out[i] for i in sorted(out)]

    def close(self):
        """Ends the testee; one that does not end within ten seconds is killed."""
        with contextlib.suppress(OSError):
            self.proc.stdin.close()
        try:
            self.proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait()


def hexlit(data):
    return 'x"' + data.hex(" ").upper() + '"'


def parse_hex(lit):
    return bytes.fromhex(lit[2:-1].replace(" ", ""))


def text_of(lit):
    return lit[1:-1] if len(lit) >= 2 and lit[0] == '"' and lit[-1] == '"' else lit


def word(ev):
    return text_of(ev["kind"])


class Run:
    """The state of one fetch, as the events show it."""

    def __init__(self, data, digest, resume):
        self.data = data
        self.digest = digest
        self.resume = resume
        self.answered = False
        self.need = None
        self.first_need = True
        self.got = bytearray()
        self.done = False
        self.resumed = False

    def server_event(self, srv, ev, now):
        if word(ev) == "hello":
            check(srv.ask("level", now=now)[0] == "ok", "level")
        elif word(ev) == "file_need":
            if self.first_need:
                check(int(ev["offset"]) == self.resume, f"the first file_need at {ev['offset']}, not {self.resume}")
                self.first_need = False
            self.need = ev

    def want(self, cli, ev, now):
        check(not self.answered, "a second file_want")
        check(text_of(ev["path"]) == PATH, f"file_want path {ev['path']}")
        check(int(ev["size"]) == len(self.data), f"file_want size {ev['size']}")
        check(int(ev["flags"]) == FLAGS, f"file_want flags {ev['flags']}")
        check(parse_hex(ev["hash"]) == self.digest, "file_want hash")
        self.answered = True
        extra = {"from": self.resume} if self.resume else {}
        st, _ = cli.ask("answer", now=now, serial=ev["serial"], entry=ev["entry"], answer="fetch", **extra)
        check(st == "ok", f"answer: {st}")

    def client_event(self, cli, ev, now):
        kind = word(ev)
        if kind == "file_want":
            self.want(cli, ev, now)
        elif kind == "file_resume":
            check(int(ev["from"]) == self.resume, f"file_resume from {ev['from']}, not {self.resume}")
            self.resumed = True
            held = hexlit(self.data[: self.resume])
            st, _ = cli.ask("client_bytes", now=now, serial=ev["serial"], entry=ev["entry"], offset=0, bytes=held)
            check(st == "ok", f"client_bytes: {st}")
        elif kind == "file_data":
            off = int(ev["offset"])
            check(off == self.resume + len(self.got), f"file_data at {off}, not {self.resume + len(self.got)}")
            piece = parse_hex(ev["data"])
            check(piece == self.data[off : off + len(piece)], f"file_data at {off}: not the file's bytes")
            self.got += piece
        elif kind == "file_done":
            self.done = True
        elif kind == "file_failed":
            raise Failure(f"file_failed: {ev}")

    def serve(self, srv, now):
        if self.need is None:
            return
        off, room = int(self.need["offset"]), int(self.need["max_bytes"])
        piece = self.data[off : off + room]
        st, _ = srv.ask(
            "file_bytes", now=now, serial=self.need["serial"], entry=self.need["entry"], offset=off, bytes=hexlit(piece)
        )
        check(st == "ok", f"file_bytes: {st}")
        self.need = None


def relay(srv, cli, now):
    for me, other in ((cli, srv), (srv, cli)):
        while True:
            _, a = me.ask("poll", now=now)
            if a.get("bytes", "none") == "none":
                break
            other.ask("recv", now=now, bytes=a["bytes"])


def fetch(srv, cli, run):
    srv.ask("open", side="server", conn=CONN, now=0)
    status, _ = srv.ask(
        "manifest",
        now=0,
        count=1,
        entries__0__path=f'"{PATH}"',
        entries__0__size=len(run.data),
        entries__0__flags=FLAGS,
        entries__0__hash=hexlit(run.digest),
    )
    check(status == "ok", f"manifest: {status}")
    cli.ask("open", side="client", conn=CONN, now=0)
    for now in range(0, END_US, STEP_US):
        relay(srv, cli, now)
        for ev in srv.events():
            run.server_event(srv, ev, now)
        for ev in cli.events():
            run.client_event(cli, ev, now)
        run.serve(srv, now)
        if run.done:
            break
    check(run.done, f"no file_done: {len(run.got)} bytes of {len(run.data) - run.resume}")
    check(run.resumed == (run.resume != 0), "file_resume came, or did not, against --resume")
    check(bytes(run.got) == run.data[run.resume :], "the bytes given are not the file's")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("testee")
    ap.add_argument("--size", type=int, default=40000)
    ap.add_argument("--resume", type=int, default=0, help="bytes the client holds of the file (a resumed fetch)")
    ap.add_argument("--verbose", action="store_true")
    args = ap.parse_args()
    data = bytes((i * 7 + 3) & 0xFF for i in range(args.size))
    run = Run(data, hashlib.sha256(data).digest(), args.resume)
    peers = []
    try:
        peers.append(Peer(args.testee, "server", args.verbose))
        peers.append(Peer(args.testee, "client", args.verbose))
        fetch(peers[0], peers[1], run)
    except Failure as f:
        print(f"FAIL: {f}")
        return 1
    finally:
        for peer in peers:
            peer.close()
    print(f"ok: {len(run.got)} bytes of {len(data)} in-band, file_done")
    return 0


if __name__ == "__main__":
    sys.exit(main())
