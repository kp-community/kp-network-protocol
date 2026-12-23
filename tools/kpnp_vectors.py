# SPDX-License-Identifier: GPL-2.0-or-later
"""The driver of the KPNP test vectors: runs them against a testee over the pipe protocol of vectors/README.md.

    python tools/kpnp_vectors.py check --testee CMD [ARG...] [--require AREA|all] [--expect-fail FILE] [--junit FILE]
                                       [--timeout S] PATHS
    python tools/kpnp_vectors.py fill  --testee CMD [ARG...] --testee CMD [ARG...] PATHS
    python tools/kpnp_vectors.py list  [--policy B.34] [--area AREA] [--kind KIND] [--origin ORIGIN] PATHS
    python tools/kpnp_vectors.py xcheck --testee CMD [ARG...] [--require AREA|delivery|session|all] [--expect-fail FILE]
                                        [--junit FILE] [--draft DRAFT] PATHS
    python tools/kpnp_vectors.py xpair  --a CMD [ARG...] --b CMD [ARG...] [--draft DRAFT] PATHS

PATHS are vector directories (the one that holds core/) or source files of one (core/prim.txt); put `--` before them
when they follow --testee. `check` starts the testee once, replays each vector's setup, decodes the vector's bytes
and compares every value path and its literal with the vector's value block (the sets of paths too), and, for a
vector with `encode: exact`, encodes the input paths and compares the bytes. A vector is pass, fail or pending
(the testee answered "unsupported"); pending is not a pass, and `--require AREA` (an area is a file of core/, or
`all`) makes it a failure. A path in a vector's value or start block that its kind does not list is a failure
before the testee is asked, so a mistyped path never passes silently. `--expect-fail FILE` names the vectors that
are known to fail, one <area>/<vector> to a line followed by a tab and the reason (a line that starts with # is a
comment): a listed vector that fails is expected and does not make the run fail, a failing vector that is not
listed does, and so does a listed one that does not fail (delete its line); a vector that is pending in a
required area fails. The junit file still shows them as failures. `fill` encodes every accepted vector with
each testee given and prints the bytes where they all agree (it never edits a source file, and its exit status is 1 when
the testees do not all agree). `list` prints the vectors
selected. The JSON mirror is kpnp_vecfmt's (--check and --write).

`xcheck` runs the exchange vectors of vectors/delivery (PATHS: the vectors folder, its delivery/ folder or a file in it)
and the session vectors of vectors/session (PATHS: the session/ folder or a file in it; vectors/README.md, "Session
vectors": the same schedule, with the events a testee gives and the messages it sends judged as well)
against a testee of the delivery pipe (vectors/README.md, "The delivery pipe"): it feeds each vector's steps, polls the
testee at every step's time and at every wake it reports, records every datagram with the time it was polled, and then
evaluates the `expect` steps over that record and the always-on rules over every datagram (tools/kpnp_xvec.py). A vector
tagged `policy: alike` is reported and never a failure. `xpair` pairs two testees (--a and --b, each a command line or
one quoted string) over a virtual link and runs each pair script of PATHS twice, each testee once as the client; a
testee that answers unsupported leaves the run pending, which fails it.

The exit status is 0 when nothing failed, 1 when a vector failed, a format fault was found or a required area has a
vector pending, and 2 for a wrong command line. Standard library only; the parser is kpnp_vecfmt's.
"""

import argparse
import contextlib
import copy
import heapq
import os
import queue
import re
import shlex
import subprocess
import sys
import threading
import time
import xml.etree.ElementTree as ET

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import kpnp_vecfmt as vf  # the parser of the vector format
import kpnp_xvec as xvec  # the reader and checker of exchange vectors

DEFAULT_TIMEOUT = 10.0  # seconds one answer may take after the first
START_TIMEOUT_ENV = "KPNP_START_TIMEOUT"
DEFAULT_START_TIMEOUT = 120.0  # seconds the first answer (the start-up hello) may take: a cold process on a loaded host


def default_start_timeout():
    """The limit for a testee's first answer: the environment's, else DEFAULT_START_TIMEOUT."""
    text = os.environ.get(START_TIMEOUT_ENV)
    try:
        value = float(text) if text else DEFAULT_START_TIMEOUT
    except ValueError:
        return DEFAULT_START_TIMEOUT
    return value if value > 0 else DEFAULT_START_TIMEOUT


HELLO_PARAMS = (
    "params/#/id",
    "params/#/value",
    "params/#/values/#",
    "params/#/text",
    "params/#/base",
    "params/#/name",
    "params/#/data",
    "params/#/raw",
)
FIELD = r"[A-Za-z_.][A-Za-z0-9_.]*"  # one segment: field names keep their dots (sent/origin.x)
IN, OUT, CLASS = "in", "out", "class"  # an input, a derived path, and `class`, which is either (see roles)


# ---- the kind table of vectors/README.md: the paths of each kind and type ------------------------------------------


def _rows(inputs=(), derived=()):
    return [(p, IN) for p in inputs] + [(p, OUT) for p in derived]


def record_rules(rtype, prefix=""):
    """The paths of one record of rtype below prefix ("", "player/", "entities/#/", "records/#/")."""
    rules = [("head", IN), ("row/{f}", IN), ("sent/{f}", OUT), ("start", OUT)]
    if rtype == "entity":
        rules += [("ref", IN), ("step", IN), ("entity", OUT), ("class", CLASS)]
    elif rtype == "player":
        rules += [("ref", IN), ("class", CLASS)]
    elif rtype == "event":
        rules += [("cmd", IN), ("class", IN)]
    elif rtype == "cevent":
        rules += [("class", IN)]
    elif rtype == "command":
        rules += [("class", OUT)]
    elif rtype == "baseline":
        rules += [("entity", IN), ("class", IN)]
    return [(prefix + p, role) for p, role in rules]


BODY_RULES = {
    "HELLO": _rows(HELLO_PARAMS, ("present", "params/#/name_ok")),
    "PARAM": _rows(HELLO_PARAMS, ("present", "params/#/name_ok")),
    "CLOSE": _rows(("reason", "text")),
    "COMMAND": _rows(("after", "text")),
    "USERINFO": _rows(("text",)),
    "STREAM": _rows(("stream", "offset", "data")),
    "LEVEL": _rows(("serial", "flags", "tick_usec", "player", "game", "map", "title", "movement", "move_id")),
    "CLASSDEF": _rows(
        ("class", "kind", "name", "rate", *(f"fields/#/{k}" for k in ("name", "form", "enc", "param", "flags"))),
        ("max_record",),
    ),
    "TABLEDEF": _rows(("table", "name", "entries", "length")),
    "TABLESET": _rows(("table", "index", "value")),
    "MANIFEST": _rows(tuple(f"entries/#/{k}" for k in ("path", "size", "hash", "flags")), ("count",)),
    "READY": _rows(("serial",)),
    "ENTER": _rows(("serial",)),
    "FILEREQ": _rows(("serial", "entry", "offset")),
    "FILEDATA": _rows(("serial", "entry", "offset", "status", "data")),
    "SNAP": _rows(("level", "number", "base", "tick", "pf", "input", "vis"))
    + record_rules("player", "player/")
    + record_rules("entity", "entities/#/"),
    "EVENT": _rows(("level", "tick")) + record_rules("event", "records/#/"),
    "CEVENT": _rows(("level", "after")) + record_rules("cevent", "records/#/"),
    "INPUT": _rows(("level", "snap", "newest"), ("count",)) + record_rules("command", "commands/#/"),
    "BASELINE": record_rules("baseline"),
    "LEGACY": _rows(("level", "messages")),
    "GAMEDATA": _rows(("level", "items/#/kind", "items/#/value", "items/#/pos/#")),
}

KIND_RULES = {
    "value": _rows(("value",)),
    "datagram": [
        *_rows(
            (f"header/{k}" for k in ("flags", "conn", "seq", "ack", "ack_bits", "ack_delay")),
            ("messages/#/rule",),
        ),
        ("messages/#/type", IN),
        ("messages/#/body", IN),
    ],
    "message": _rows(("type", "body")),
    "connect/request": _rows((), ("word", "versions/#")),
    "connect/split": _rows((), ("args/#",)),
    "connect/answer": _rows(("sent/#",), ("kind", "version", "conn")),
    "connect/refusal": _rows(("text", "request_len", "versions/#")),
    "stuffed": _rows((), ("commands/#/action", "commands/#/command", "commands/#/arg", "commands/#/sounds/#")),
    "unit": _rows(("unit",), ("verdict",)),
    "demo": _rows(("records/#/kind", "records/#/time", "records/#/body"), ("end",)),
}
START_RULES = _rows(("prev", "start_class", "start/{f}"))


def _regex(template):
    """The regular expression of a template: # is a list index (paths are normalised), {f} a field name."""
    return re.compile("".join(FIELD if part == "{f}" else re.escape(part) for part in re.split(r"(\{f\})", template)))


def rules_for(item):
    """The (regex, role) rows of an item's kind and type, or None for a kind with no table."""
    kind, vtype = item.fields.get("kind"), item.fields.get("type")
    if kind == "body":
        rows = BODY_RULES.get(vtype)
    elif kind == "record":
        rows = record_rules(vtype)
    elif kind == "connect":
        rows = KIND_RULES.get(f"connect/{vtype}")
    else:
        rows = KIND_RULES.get(kind)
    return None if rows is None else [(_regex(t), role) for t, role in rows]


def flatten(tree, prefix=""):
    """(path, Lit) pairs of a value tree, in the order of the file."""
    if isinstance(tree, vf.Lit):
        yield prefix, tree
    elif isinstance(tree, list):
        for i, node in enumerate(tree):
            yield from flatten(node, f"{prefix}/{i}" if prefix else str(i))
    else:
        for key, node in tree.items():
            yield from flatten(node, f"{prefix}/{key}" if prefix else key)


def normal(path):
    return "/".join("#" if seg.isdigit() else seg for seg in path.split("/"))


def roles_of(item, block="value"):
    """{path: role} for the paths of a block, or a string naming the first path the kind does not list."""
    paths = [p for p, _ in flatten(item.blocks.get(block, {}))]
    if block == "start":
        table = [(_regex(t), role) for t, role in START_RULES]
    else:
        table = rules_for(item)
        if table is None:
            return f"the kind {item.fields.get('kind')} {item.fields.get('type', '')} has no table of paths".strip()
    roles = {}
    for path in paths:
        role = next((r for rx, r in table if rx.fullmatch(normal(path))), None)
        if role is None:
            return f"{block} path {path!r} is not a path of a {kind_name(item)} vector"
        if role == CLASS:  # an input when the record has a "ref": the class a ref names is the one written
            parent = path.rsplit("/", 1)[0] + "/" if "/" in path else ""
            role = IN if parent + "ref" in paths else OUT
        roles[path] = role
    return roles


def kind_name(item):
    return " ".join(w for w in (item.fields.get("kind"), item.fields.get("type")) if w)


# ---- literals on the pipe ------------------------------------------------------------------------------------------


class TesteeError(Exception):
    """The testee did not answer as the protocol says: it timed out, ended, or sent a line that is no answer."""


class Answer:
    def __init__(self, status, params):
        self.status = status  # the first line: ok, reject X, unsupported, error T
        self.params = params  # {path: Lit}
        self.word = status.split(" ", 1)[0]
        self.rest = status.split(" ", 1)[1] if " " in status else ""


class Testee:
    """One testee process and the request/response exchange with it."""

    def __init__(self, command, timeout, start_timeout=None):
        self.command = command
        self.timeout = timeout  # the limit of every answer after the first
        self.start_timeout = default_start_timeout() if start_timeout is None else start_timeout
        self.first = True  # the next answer is the first of this process
        self.limit = timeout  # the limit the current answer runs under, for the message
        self.proc = None
        self.lines = queue.Queue()

    def start(self):
        self.lines = queue.Queue()
        self.first = True
        try:
            self.proc = subprocess.Popen(self.command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)
        except OSError as err:
            raise TesteeError(f"cannot start the testee: {err}") from err
        threading.Thread(target=self._read, args=(self.proc.stdout, self.lines), daemon=True).start()

    @staticmethod
    def _read(stream, lines):
        try:
            for raw in iter(stream.readline, b""):
                lines.put(raw)
        except (OSError, ValueError):
            pass
        lines.put(None)

    def stop(self):
        proc, self.proc = self.proc, None
        if proc is None:
            return
        with contextlib.suppress(OSError):
            proc.stdin.close()
        try:
            proc.wait(timeout=2)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
        proc.stdout.close()

    def kill(self):
        proc = self.proc
        if proc is not None and proc.poll() is None:
            proc.kill()
        self.stop()

    def ask(self, op, params=()):
        """Sends one request (op: the words after "op ") and returns the Answer."""
        if self.proc is None:
            self.start()
        text = f"op {op}\n" + "".join(f"{path} = {vf.format_literal(lit)}\n" for path, lit in params) + "end\n"
        try:
            self.proc.stdin.write(text.encode("ascii"))
            self.proc.stdin.flush()
        except OSError as err:
            self.kill()
            raise TesteeError(f"the testee closed its input: {err}") from err
        return self._answer(op)

    @staticmethod
    def literal(text):
        """The literal of one `path = literal` line of an answer."""
        return vf.parse_literal(text)

    def _limit_name(self):
        if self.first:
            return f"the start-up limit, set by {START_TIMEOUT_ENV} or --start-timeout"
        return "the per-answer limit, set by --timeout"

    def _line(self, deadline, op):
        left = deadline - time.monotonic()
        try:
            raw = self.lines.get(timeout=max(left, 0.0))
        except queue.Empty:
            self.kill()
            raise TesteeError(
                f"no answer to 'op {op.split(' ')[0]}' in {self.limit:g} s ({self._limit_name()}): "
                "does the testee flush?"
            ) from None
        if raw is None:
            self.kill()
            raise TesteeError(f"the testee ended while 'op {op.split(' ')[0]}' was waiting")
        return raw.decode("latin-1").rstrip("\n").rstrip("\r")

    def _answer(self, op):
        self.limit = self.start_timeout if self.first else self.timeout
        deadline = time.monotonic() + self.limit
        status = self._line(deadline, op)
        params = {}
        while True:
            line = self._line(deadline, op)
            if line == "end":
                self.first = False
                return Answer(status, params)
            path, sep, text = line.partition(" = ")
            if not sep or not vf.PATH.fullmatch(path):
                self.kill()
                raise TesteeError(f"not a 'path = literal' line: {line!r}")
            if path in params:
                self.kill()
                raise TesteeError(f"the answer gives {path} twice")
            try:
                params[path] = self.literal(text)
            except vf.FormatError as err:
                self.kill()
                raise TesteeError(f"{path}: {err.message}") from err


# ---- the vectors and what a run needs of them ----------------------------------------------------------------------


class World:
    """The items of one vector directory by name, for setups, bases and baselines."""

    def __init__(self, areas):
        self.areas = areas
        self.by_name = {i.name: i for items in areas.values() for i in items}

    def setup_baselines(self, name):
        """{entity: (class, {field: Lit})} of the BASELINE bodies a setup applies."""
        out = {}
        setup = self.by_name.get(name) if name else None
        for applied in vf.words(setup.fields.get("apply", "")) if setup else []:
            item = self.by_name[applied]
            if item.fields.get("type") != "BASELINE":
                continue
            paths = dict(flatten(item.blocks["value"]))
            row = {p[4:]: lit for p, lit in paths.items() if p.startswith("row/")}
            out[paths["entity"].val] = (paths["class"].val, row)
        return out

    def snapshot(self, item):
        """The snapshot of a SNAP vector on its base: {"player": (class, row) or None, "entities": {n: ...}}."""
        snap = {"player": None, "entities": {}}
        if "base" in item.fields:
            snap = self.snapshot(self.by_name[item.fields["base"]])
        snap = copy.deepcopy(snap)
        baselines = self.setup_baselines(item.fields.get("uses"))
        paths = dict(flatten(item.blocks["value"]))
        entities = sorted({int(m.group(1)) for p in paths if (m := re.match(r"entities/(\d+)/", p))})
        for i in entities:
            prefix = f"entities/{i}/"
            head = paths[prefix + "head"].val if prefix + "head" in paths else ()
            removal = 0 in head  # a removal has no class (the README: "has no start and no class")
            if prefix + "entity" not in paths or (prefix + "class" not in paths and not removal):
                raise Failed(
                    f"base {item.name}: {prefix}entity and {prefix}class (unless a removal) are needed "
                    "to assemble a snapshot"
                )
            number = paths[prefix + "entity"].val
            if removal:
                snap["entities"].pop(number, None)
                continue
            start = self._start_row(paths, prefix, snap["entities"].get(number), baselines.get(number))
            snap["entities"][number] = (paths[prefix + "class"].val, self._row(paths, prefix, start))
        if "player/head" in paths or "player/class" in paths:
            start = self._start_row(paths, "player/", snap["player"], baselines.get(0))
            snap["player"] = (paths["player/class"].val, self._row(paths, "player/", start))
        return snap

    @staticmethod
    def _start_row(paths, prefix, base, baseline):
        start = paths[prefix + "start"].val if prefix + "start" in paths else "zero"
        held = {"base": base, "baseline": baseline}.get(start)
        return dict(held[1]) if held else {}

    @staticmethod
    def _row(paths, prefix, start):
        row = dict(start)
        row.update({p[len(prefix) + 4 :]: lit for p, lit in paths.items() if p.startswith(prefix + "row/")})
        return row


def start_params(snap):
    """The parameters of the `start` request for a snapshot."""
    params = []
    if snap["player"]:
        params.append(("player/class", vf.Lit("u", snap["player"][0])))
        params += [(f"player/{f}", lit) for f, lit in snap["player"][1].items()]
    for number in sorted(snap["entities"]):
        cls, row = snap["entities"][number]
        params.append((f"entity/{number}/class", vf.Lit("u", cls)))
        params += [(f"entity/{number}/{f}", lit) for f, lit in row.items()]
    return params


def op_line(op, item):
    words = [op, item.fields["kind"]]
    if "type" in item.fields:
        words.append(item.fields["type"])
    if "from" in item.fields:
        words.append("from=" + item.fields["from"])
    if op == "decode" and "in" in item.fields:
        words.append("in=" + item.fields["in"])
    return " ".join(words)


class Result:
    def __init__(self, area, name, status, message="", alike=False):
        self.area, self.name, self.status, self.message = area, name, status, message  # pass, fail, pending
        self.alike = alike  # an exchange vector tagged policy: alike: reported, never a failure


def shown(lit):
    text = vf.format_literal(lit)
    return text if len(text) <= 60 else text[:57] + "..."


def compare(want, got):
    """None when the two {path: Lit} agree in paths and literals, else the difference."""
    problems = []
    missing = [p for p in want if p not in got]
    extra = [p for p in got if p not in want]
    if missing:
        problems.append("missing " + ", ".join(missing[:4]) + (" ..." if len(missing) > 4 else ""))
    if extra:
        problems.append("unexpected " + ", ".join(extra[:4]) + (" ..." if len(extra) > 4 else ""))
    for path, lit in want.items():
        if path in got and got[path] != lit:
            problems.append(f"{path}: expected {shown(lit)}, got {shown(got[path])}")
            if len(problems) >= 4:
                break
    return "; ".join(problems) if problems else None


class Session:
    """A testee and the context it holds, over one World."""

    def __init__(self, testee, world):
        self.testee = testee
        self.world = world
        self.context = False  # the `uses` the testee holds now; False: not known
        self.name = ""

    def hello(self, draft):
        """Starts the exchange; a testee for another draft than the vectors' is a fault."""
        answer = self.testee.ask("hello")
        if answer.word != "ok":
            raise TesteeError(f"hello was answered {answer.status!r}")
        name = answer.params.get("testee")
        self.name = name.val.decode("latin-1") if name is not None and name.tag == "str" else "?"
        if draft is not None and answer.params.get("draft") != vf.Lit("str", draft.encode("ascii")):
            raise TesteeError(f"the testee is not for draft {draft}: it answered {answer.params.get('draft')}")

    def restart(self, draft):
        self.testee.kill()
        self.context = False
        self.testee.start()
        self.hello(draft)

    def enter(self, item):
        """Brings the testee's context to the vector's setup (reset, limits, level, then each declaration); raises
        Pending or Failed when the testee cannot or will not."""
        uses = item.fields.get("uses")
        if self.context == uses:
            return
        self.context = False
        expect_ok(self.testee.ask("reset"), "reset")
        setup = self.world.by_name.get(uses) if uses else None
        if setup is not None:
            limits = [
                (n, vf.Lit("u", int(v))) for n, v in (p.split("=") for p in vf.words(setup.fields.get("limits", "")))
            ]
            if limits:
                expect_ok(self.testee.ask("limits", limits), "limits")
            if "level" in setup.fields:
                expect_ok(self.testee.ask("level", [("serial", vf.Lit("u", int(setup.fields["level"])))]), "level")
            for name in vf.words(setup.fields.get("apply", "")):
                body = self.world.by_name[name]
                got = self.testee.ask(f"declare {body.fields['type']}", [("bytes", vf.Lit("hex", bytes_of(body)))])
                expect_ok(got, f"declare {name}")
        self.context = uses


def expect_ok(answer, what):
    """Raises Pending when the testee does not do what is asked yet, Failed when it refuses."""
    if answer.word == "unsupported":
        raise Pending(f"{what} is unsupported")
    if answer.word != "ok":
        raise Failed(f"{what} was answered {answer.status!r}")


class Pending(Exception):
    pass


class Failed(Exception):
    pass


def bytes_of(item):
    return vf.parse_hexrun(item.fields["bytes"], 0) if "bytes" in item.fields else b""


def decode_params(item):
    params = [("bytes", vf.Lit("hex", bytes_of(item)))]
    if "conn" in item.fields:
        params.append(("conn", vf.Lit("u", int(item.fields["conn"], 16))))
    if "start" in item.blocks:
        params += list(flatten(item.blocks["start"]))
    if (item.fields["kind"], item.fields.get("type")) == ("connect", "answer"):  # the list the client sent: context
        params += [(p, lit) for p, lit in flatten(item.blocks["value"]) if p.startswith("sent/")]
    return params


def send_start(session, item):
    """The start rows a SNAP vector reads: those of its base, or none (which clears the last ones)."""
    if (item.fields["kind"], item.fields.get("type")) == ("body", "SNAP"):
        base = session.world.by_name.get(item.fields.get("base"))
        snap = session.world.snapshot(base) if base is not None else None
        expect_ok(session.testee.ask("start", start_params(snap) if snap else []), "start")


def check_decode(session, item):
    """Decodes the vector's bytes; returns None for a pass, raises Pending or Failed."""
    send_start(session, item)
    if (item.fields["kind"], item.fields.get("type")) == ("connect", "refusal"):
        return  # a refusal is only ever encoded
    answer = session.testee.ask(op_line("decode", item), decode_params(item))
    outcome = item.fields["outcome"]
    if answer.word == "unsupported":
        raise Pending("decode is unsupported")
    if answer.word == "error":
        raise Failed(f"decode: error {answer.rest}")
    if outcome == "accept":
        if answer.word != "ok":
            raise Failed(f"decode: expected accept, got {answer.status}")
        difference = compare(dict(flatten(item.blocks["value"])), answer.params)
        if difference:
            raise Failed(f"decode: {difference}")
    elif answer.word != "reject" or answer.rest != outcome:
        raise Failed(f"decode: expected reject {outcome}, got {answer.status}")


def encode_params(item, roles):
    """What an encode is given: the input paths, and the start of a record vector (prev, start_class, start/<field>)."""
    return [(p, lit) for p, lit in flatten(item.blocks["value"]) if roles[p] == IN] + list(
        flatten(item.blocks.get("start", {}))
    )


def check_encode(session, item, roles):
    answer = session.testee.ask(op_line("encode", item), encode_params(item, roles))
    if answer.word == "unsupported":
        raise Pending("encode is unsupported")
    if answer.word != "ok":
        raise Failed(f"encode: expected ok, got {answer.status}")
    want = {"bytes": vf.Lit("hex", bytes_of(item))} if "bytes" in item.fields else {}
    difference = compare(want, answer.params)
    if difference:
        raise Failed(f"encode: {difference}")


def run_vector(session, item, area, draft):
    """One vector against the session's testee: a Result."""
    roles = roles_of(item)
    problem = roles if isinstance(roles, str) else None
    if problem is None and "start" in item.blocks:
        start = roles_of(item, "start")
        problem = start if isinstance(start, str) else None
    if problem is not None:
        return Result(area, item.name, "fail", problem)
    pending = ""
    try:
        session.enter(item)
        steps = [lambda: check_decode(session, item)]
        if item.fields.get("encode") == "exact":
            steps.append(lambda: check_encode(session, item, roles))
        for step in steps:
            try:
                step()
            except Pending as err:
                pending = pending or str(err)
    except Pending as err:
        return Result(area, item.name, "pending", str(err))
    except Failed as err:
        return Result(area, item.name, "fail", str(err))
    except TesteeError as err:
        try:
            session.restart(draft)
        except TesteeError as again:
            err = TesteeError(f"{err}; and it did not restart: {again}")
        return Result(area, item.name, "fail", str(err))
    return Result(area, item.name, "pending", pending) if pending else Result(area, item.name, "pass")


# ---- the commands --------------------------------------------------------------------------------------------------


def roots_of(paths):
    """[(root, files)]: each vector directory named by PATHS and the source files chosen in it (None: all)."""
    chosen = {}
    for path in paths:
        full = os.path.abspath(path)
        if os.path.isdir(full) and os.path.isdir(os.path.join(full, "core")):
            chosen[full] = None
        elif os.path.isdir(full) and os.path.basename(full) == "core":
            chosen[os.path.dirname(full)] = None
        elif os.path.isfile(full) and full.endswith(".txt"):
            root = os.path.dirname(os.path.dirname(full))
            if chosen.get(root, ()) is not None:
                chosen.setdefault(root, set()).add(os.path.basename(full)[:-4])
        else:
            usage(f"{path} is neither a vector directory nor a source file of one")
    return list(chosen.items())


def load_roots(paths, requirements):
    """[(world, [(area, item)])], and the findings of the format check as lines."""
    worlds, lines = [], []
    for root, files in roots_of(paths):
        areas, found = vf.load(root, requirements)
        lines += [f"{rel}:{line}: {msg}" if line else f"{rel}: {msg}" for rel, line, msg in found]
        selected = [
            (a, i) for a, items in areas.items() if files is None or a in files for i in items if i.kind == "vector"
        ]
        worlds.append((World(areas), selected, root))
    return worlds, lines


def requirements_of(path):
    try:
        return vf.active_requirements(path)
    except FileNotFoundError:
        return None  # no requirements file: the ids are not checked


def draft_of(root):
    """The draft the vectors name in their README ("Draft -09"), or None."""
    try:
        with open(os.path.join(root, "README.md"), encoding="utf-8") as handle:
            match = re.search(r"Draft (-[0-9]+)", handle.read(2000))
    except OSError:
        return None
    return match.group(1) if match else None


def clean(text):
    """Text that XML can hold: printable ASCII only."""
    return re.sub(r"[^ -~]", "?", text)


def write_junit(path, results, required):
    suite = ET.Element("testsuite", name="kpnp-vectors", tests=str(len(results)))
    failures = skipped = 0
    for r in results:
        case = ET.SubElement(suite, "testcase", classname=r.area, name=r.name)
        if (r.status == "fail" or (r.status == "pending" and r.area in required)) and not r.alike:
            failures += 1
            ET.SubElement(case, "failure", message=clean(r.message) or "required, and the testee answered unsupported")
        elif r.status in ("pending", "fail"):
            skipped += 1
            ET.SubElement(case, "skipped", message=clean(r.message))
    suite.set("failures", str(failures))
    suite.set("skipped", str(skipped))
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    ET.ElementTree(suite).write(path, encoding="utf-8", xml_declaration=True)


def usage(message):
    """A fault of the command line: said, and the exit status 2."""
    print(f"kpnp_vectors: {message}", file=sys.stderr)
    raise SystemExit(2)


def command_of(args):
    if not args.testee or len(args.testee) != 1:
        usage("check takes one --testee")
    return args.testee[0]


def cmd_check(args):
    requirements = requirements_of(args.requirements)
    worlds, lines = load_roots(args.paths, requirements)
    for line in lines:
        print(line, file=sys.stderr)
    areas = sorted({a for _, selected, _ in worlds for a, _ in selected})
    required = set(areas) if "all" in args.require else set(args.require)
    unknown = required - set(areas)
    if unknown:
        usage(f"--require names no area: {', '.join(sorted(unknown))}")
    if lines:
        return 1
    expected = expected_failures(args.expect_fail) if args.expect_fail else {}
    results = []
    testee = Testee(command_of(args), args.timeout, args.start_timeout)
    try:
        for world, selected, root in worlds:
            draft = draft_of(root)
            session = Session(testee, world)
            try:
                testee.start()
                session.hello(draft)
            except TesteeError as err:
                print(f"kpnp_vectors: {err}", file=sys.stderr)
                if args.junit:
                    write_junit(args.junit, [Result("testee", "start", "fail", str(err))], required)
                return 1
            for area, item in selected:
                results.append(run_vector(session, item, area, draft))
    finally:
        testee.stop()
    return report(results, required, args.junit, args.verbose, expected)


def expected_failures(path):
    """{area/vector: reason} of an --expect-fail file."""
    names = {}
    try:
        with open(path, encoding="utf-8") as handle:
            lines = handle.read().split("\n")
    except OSError as err:
        usage(f"--expect-fail: {err}")
    for number, line in enumerate(lines, 1):
        if not line.strip() or line.startswith("#"):
            continue
        name, tab, reason = line.partition("\t")
        if not tab or not reason.strip() or not re.fullmatch(r"[a-z0-9-]+/[a-z0-9-]+", name):
            usage(f"{path}:{number}: a line is <area>/<vector>, a tab and the reason")
        names[name] = reason
    return names


def report(results, required, junit, verbose=False, expected=None):
    expected = expected or {}
    failed = [
        r for r in results if (r.status == "fail" or (r.status == "pending" and r.area in required)) and not r.alike
    ]
    bad = [r for r in failed if f"{r.area}/{r.name}" not in expected]
    for r in results:
        if r.alike and r.status != "pass":
            print(f"alike {r.area}/{r.name}: {r.status}: {r.message}")
    for r in bad:
        print(
            f"FAIL {r.area}/{r.name}: {r.message or 'required, and the testee answered unsupported'}", file=sys.stderr
        )
    for r in failed:
        if f"{r.area}/{r.name}" in expected:
            print(f"expected failure {r.area}/{r.name}: {expected[f'{r.area}/{r.name}']}")
    stale = sorted(set(expected) - {f"{r.area}/{r.name}" for r in failed})
    for name in stale:
        print(f"FAIL {name}: listed as an expected failure, and it does not fail: delete its line", file=sys.stderr)
    for r in results if verbose else ():
        if r.status == "pending":
            print(f"pending {r.area}/{r.name}: {r.message}")
    for area in sorted({r.area for r in results}):
        counts = {s: sum(1 for r in results if r.area == area and r.status == s) for s in ("pass", "pending", "fail")}
        mark = "  (required)" if area in required else ""
        print(f"{area:14} {counts['pass']:4} pass {counts['pending']:4} pending {counts['fail']:4} fail{mark}")
    total = {s: sum(1 for r in results if r.status == s) for s in ("pass", "pending", "fail")}
    print(f"vectors: {total['pass']} passed, {total['pending']} pending, {total['fail']} failed")
    if junit:
        write_junit(junit, results, required)
    return 1 if bad or stale else 0


def cmd_fill(args):
    if not args.testee or len(args.testee) < 2:
        usage("fill takes two or more --testee")
    worlds, lines = load_roots(args.paths, requirements_of(args.requirements))
    for line in lines:
        print(line, file=sys.stderr)
    if lines:
        return 1
    testees = [Testee(command, args.timeout, args.start_timeout) for command in args.testee]
    agreed = disagreed = 0
    try:
        for world, selected, root in worlds:
            sessions = [Session(t, world) for t in testees]
            for session in sessions:
                session.testee.start()
                session.hello(draft_of(root))
            for _, item in selected:
                agreed, disagreed = fill_one(sessions, item, agreed, disagreed)
    finally:
        for t in testees:
            t.stop()
    print(f"fill: {agreed} agreed, {disagreed} not")
    return 1 if disagreed else 0


def fill_one(sessions, item, agreed, disagreed):
    roles = roles_of(item)
    decoded_only = item.fields["kind"] == "connect" and item.fields.get("type") != "refusal"
    if isinstance(roles, str) or item.fields.get("outcome") != "accept" or decoded_only:
        return agreed, disagreed
    found = []
    for session in sessions:
        try:
            session.enter(item)
            send_start(session, item)
            answer = session.testee.ask(op_line("encode", item), encode_params(item, roles))
            found.append(answer.params.get("bytes") if answer.word == "ok" else None)
        except (Pending, Failed, TesteeError):
            found.append(None)
    if all(f is not None for f in found) and all(f == found[0] for f in found):
        same = "equal to the vector's bytes" if found[0].val == bytes_of(item) else "differs from the vector's bytes"
        print(f"{item.name}: agreed, {same}: {vf.format_literal(found[0])}")
        return agreed + 1, disagreed
    print(f"{item.name}: not agreed")
    return agreed, disagreed + 1


def cmd_list(args):
    worlds, lines = load_roots(args.paths, requirements_of(args.requirements))
    for line in lines:
        print(line, file=sys.stderr)
    if lines:
        return 1
    for _, selected, _ in worlds:
        for area, item in selected:
            f = item.fields
            if (
                (args.policy and args.policy not in f.get("policy", "").split(","))
                or (args.area and args.area != area)
                or (args.kind and args.kind != f.get("kind"))
                or (args.origin and args.origin != f.get("origin"))
            ):
                continue
            print(
                f"{area} {item.name} {kind_name(item)} {f.get('outcome')}"
                + (f" {f['policy']}" if "policy" in f else "")
            )
    return 0


# ---- exchange vectors: xcheck and xpair ----------------------------------------------------------------------------

MAX_POLLS_AT_ONE_TIME = 64  # polls at one time that give no datagram before the driver calls the wake stuck
MAX_DATAGRAMS_AT_ONE_TIME = 65536  # datagrams one poll time may give before the driver calls the testee stuck
SILENCE_US = 30_000_000  # 5.6: no give-up for silence before 30 seconds without a received datagram
GIVE_UPS = ("lost", "silence", "abandoned")  # a testee's words for a give-up, read as timeout
HELLO_BODY = bytes.fromhex("010101")  # offered: version 1; the first message of stream 0 of a pair run (type 9)
HELLO_TYPE = 9
HELLO_BYTES = vf.message_bytes(HELLO_TYPE, HELLO_BODY)


class XTestee(Testee):
    """A testee of the delivery pipe: its answers may write hex bytes without spaces."""

    @staticmethod
    def literal(text):
        return vf.parse_pipe_literal(text)


def num(value):
    return vf.Lit("u", value)


def hexlit(data):
    return vf.Lit("hex", data)


def ask_x(testee, op, now, params=()):
    """One request of the delivery pipe at time now; Pending when the testee does not do it yet, Failed on `error`."""
    answer = testee.ask(op, [("now", num(now)), *params])
    if answer.word == "unsupported":
        raise Pending(f"{op} is unsupported")
    if answer.word == "error":
        raise Failed(f"{op}: error {answer.rest}")
    return answer


def open_params(setup):
    params = [("side", vf.Lit("sym", setup["side"])), ("conn", vf.Lit("x32", setup["conn"]))]
    params += [(f"own/{name}", num(value)) for name, value in setup["own"].items()]
    params += [(f"peer/{name}", num(value)) for name, value in (setup["peer"] or {}).items()]
    return params


def lit_text(lit):
    return lit.val.decode("latin-1") if lit is not None and lit.tag in ("str", "sym") else None


def recv_answer(answer):
    """(outcome, messages, delivered) of an answer to recv; Failed when it is none of the three outcomes."""
    outcome = {"ok": "accept", "discard": "discard", "close": "close 1"}.get(answer.word)
    if outcome is None or (answer.word == "close" and answer.rest != "1"):
        raise Failed(f"recv: answered {answer.status!r}: expected ok, discard or close 1")
    found = {}
    delivered = {}
    for path, lit in answer.params.items():
        match = re.fullmatch(r"msg/(\d+)/(type|place|body)", path)
        if match:
            found.setdefault(int(match.group(1)), {})[match.group(2)] = lit
            continue
        match = re.fullmatch(r"delivered/(\d+)", path)
        if match and lit.tag == "hex":
            delivered[int(match.group(1))] = lit.val
    if any(set(found[i]) != {"type", "place", "body"} for i in found):
        raise Failed("recv: a msg/<i> without its type, place and body")
    messages = tuple((found[i]["type"].val, lit_text(found[i]["place"]), found[i]["body"].val) for i in sorted(found))
    return outcome, messages, delivered


def ended_answer(answer):
    """None while the connection is open, else (cause, reason) with a give-up's own word read as timeout."""
    if answer.word == "open":
        return None
    if answer.word != "ok":
        raise Failed(f"ended: answered {answer.status!r}")
    cause = lit_text(answer.params.get("cause"))
    reason = answer.params.get("reason")
    if cause is None or reason is None:
        raise Failed("ended: the answer has no cause and reason")
    return ("timeout" if cause in GIVE_UPS else cause, reason.val if reason.tag == "u" else None)


def poll_answer(answer):
    """(bytes or None, wake) of an answer to poll."""
    data, wake = answer.params.get("bytes"), answer.params.get("wake")
    if data is None or wake is None or wake.tag != "u" or data.tag not in ("hex", "none"):
        raise Failed('poll: the answer needs bytes = x"..." or none, and wake = <number>')
    return (data.val if data.tag == "hex" else None), wake.val


def step_send(testee, step, t, check):
    """A send step. A testee may refuse a stream message whose body is longer than the peer's max_message (4096 until
    its HELLO is read, Sections 4.5 and 6.2) with `error`: the message is then not sent, an accepted outcome."""
    params = [("type", num(step["type"])), ("body", hexlit(step["body"]))]
    if step["op"] == "send_stream":
        params.append(("stream", num(step["stream"])))
    else:
        until = num(step["until"]) if step["until"] is not None else vf.Lit("none", None)
        params += [("direct", num(1)), ("expires", until)]
    try:
        ask_x(testee, "send", t, params)
    except Failed:
        limit = 4096 if check.peer is None else check.peer["max_message"]
        if step["op"] != "send_stream" or len(step["body"]) <= limit:
            raise


def step_recv(testee, step, t, run, check):
    answer = ask_x(testee, "recv", t, [("bytes", hexlit(step["bytes"]))])
    outcome, messages, delivered = recv_answer(answer)
    if step["outcome"] != "any" and outcome != step["outcome"]:
        raise Failed(f"recv: expected {step['outcome']}, got {outcome}")
    run.recvs.append(xvec.Recv(t, outcome, messages, delivered))
    check.received(t, outcome, step["bytes"])


def peer_params(values):
    return [(f"peer/{name}", num(value)) for name, value in values.items()]


def apply_step(testee, step, t, run, check):
    """One action step at time t (the expect steps are evaluated after the run); a fault names the step's line."""
    op = step["op"]
    try:
        if op == "recv":
            step_recv(testee, step, t, run, check)
        elif op in ("send_stream", "send_direct"):
            step_send(testee, step, t, check)
        elif op == "hello":
            ask_x(testee, "hello_peer", t, peer_params(step["values"]))
            check.set_peer(step["values"])
        elif op == "rate":
            ask_x(testee, "rate", t, [("rate", num(step["rate"]))])
        elif op == "close":
            ask_x(testee, "close", t, [("reason", num(step["reason"])), ("text", vf.Lit("str", step["text"]))])
    except Failed as err:
        raise Failed(f"line {step['line']}: {err}") from None


def poll_until_idle(testee, t, take):
    """Polls at time t until the testee has nothing to send and reports a later wake, which it returns; gives each
    datagram to take. A wake that does not move on in 64 polls without a datagram, or a testee that never stops
    sending at one time, is a fault."""
    idle = sent = 0
    while True:
        data, wake = poll_answer(ask_x(testee, "poll", t))
        if data is not None:
            sent += 1
            if sent > MAX_DATAGRAMS_AT_ONE_TIME:
                raise Failed(f"poll: more than {MAX_DATAGRAMS_AT_ONE_TIME} datagrams at {t}")
            take(data)
        elif wake > t:
            return wake
        else:
            idle += 1
            if idle == MAX_POLLS_AT_ONE_TIME:
                raise Failed(f"poll: {MAX_POLLS_AT_ONE_TIME} polls at {t} and the wake never moved on")


def poll_side(testee, t, run, check, schedule, end):
    """Polls at time t until the testee is idle, records each datagram and schedules the wake."""
    wake = poll_until_idle(testee, t, lambda data: run.datagrams.append((t, data, check.sent(t, data))))
    if wake <= end:
        schedule(wake)


def execute(testee, vec):
    """Feeds one exchange vector to the testee, polling at every step's time and every wake it reports; returns the
    Run, which the expect steps are then evaluated over."""
    ask_x(testee, "open", 0, open_params(vec.setup))
    run = xvec.Run()
    check = xvec.AlwaysOn(vec.setup["peer"])
    todo = {0, vec.end}
    actions = {}
    for step in xvec.expand(vec.steps):
        todo |= {step["at"], step["to"]}
        if not step["op"].startswith("expect"):
            actions.setdefault(step["at"], []).append(step)
    done = set()
    while todo - done:
        t = min(todo - done)
        done.add(t)
        for step in actions.get(t, ()):
            apply_step(testee, step, t, run, check)
        poll_side(testee, t, run, check, todo.add, vec.end)
        run.ends.append((t, ended_answer(ask_x(testee, "ended", t))))
    run.faults = check.found
    return run


def run_exchange(testee, area, vec):
    """One exchange vector against the testee: a Result."""
    alike = bool({"alike", "should"} & set(vf.listing(vec.fields.get("policy", ""))))
    try:
        run = execute(testee, vec)
    except Pending as err:
        return Result(area, vec.name, "pending", str(err), alike)
    except Failed as err:
        return Result(area, vec.name, "fail", str(err), alike)
    problems = xvec.evaluate(vec.steps, run) + run.faults
    if problems:
        return Result(area, vec.name, "fail", "; ".join(problems[:4]), alike)
    return Result(area, vec.name, "pass", "", alike)


def command_words(words):
    """The command line of a testee given as words, or as one string that holds the whole line."""
    if len(words) == 1 and " " in words[0].strip():
        return [w.strip("\"'") for w in shlex.split(words[0], posix=False)]
    return words


FAMILIES = ("delivery", "session")  # the folders of vectors a driver runs with xcheck


def xroots(paths):
    """[(root, family, areas or None)]: for each path, the vectors folder that holds it, the family of its vectors
    (delivery or session) and the areas chosen. A vectors folder itself stands for its delivery/ folder."""
    chosen = {}
    for path in paths:
        full = os.path.abspath(path)
        parent = os.path.basename(os.path.dirname(full))
        if os.path.isfile(full) and full.endswith(".txt") and parent in FAMILIES:
            key = (os.path.dirname(os.path.dirname(full)), parent)
            if chosen.get(key, ()) is not None:
                chosen.setdefault(key, set()).add(os.path.basename(full)[:-4])
        elif os.path.isdir(full) and os.path.basename(full) in FAMILIES:
            chosen[(os.path.dirname(full), os.path.basename(full))] = None
        elif os.path.isdir(os.path.join(full, "delivery")):
            chosen[(full, "delivery")] = None
        else:
            usage(
                f"{path} is neither a vectors folder with delivery/ in it, nor delivery/ or session/ itself, "
                "nor a file in one"
            )
    return [(root, family, areas) for (root, family), areas in chosen.items()]


def load_xroots(paths, requirements):
    """[(root, [(area, vector)])], the areas of each family, and the findings of the format check as lines."""
    worlds, lines, families = [], [], {f: set() for f in FAMILIES}
    for root, family, files in xroots(paths):
        if family == "session":
            areas, found = vf.load_session(root, requirements)
        else:
            areas, _, found = vf.load_delivery(root, requirements)
        lines += [f"{rel}:{line}: {msg}" if line else f"{rel}: {msg}" for rel, line, msg in found]
        selected = [(a, v) for a, vectors in areas.items() if files is None or a in files for v in vectors]
        families[family] |= {a for a, _ in selected}
        worlds.append((root, selected))
    return worlds, lines, families


def x_required(args, families):
    """The areas that must have no vector pending: those named, all of them for `all`, and all of a family for its
    name (`delivery`, `session`)."""
    wanted = {a for chunk in args.require for a in chunk.split(",") if a}
    every = set().union(*families.values())
    required = set(every) if "all" in wanted else set()
    for family in FAMILIES:
        if family in wanted:
            required |= families[family]
    required |= wanted - {"all", *FAMILIES}
    unknown = required - every
    if unknown:
        usage(f"--require names no area: {', '.join(sorted(unknown))}")
    return required


def cmd_xcheck(args):
    worlds, lines, families = load_xroots(args.paths, requirements_of(args.requirements))
    for line in lines:
        print(line, file=sys.stderr)
    required = x_required(args, families)
    if lines:
        return 1
    expected = expected_failures(args.expect_fail) if args.expect_fail else {}
    results = []
    testee = XTestee(command_words(command_of(args)), args.timeout, args.start_timeout)
    session = Session(testee, None)
    try:
        for root, selected in worlds:
            draft = None if args.draft == "any" else args.draft or draft_of(root)
            try:
                testee.start()
                session.hello(draft)
            except TesteeError as err:
                print(f"kpnp_vectors: {err}", file=sys.stderr)
                return 1
            for area, vec in selected:
                results.append(run_guarded(session, testee, area, vec, draft))
    finally:
        testee.stop()
    return report(results, required, args.junit, args.verbose, expected)


def run_guarded(session, testee, area, vec, draft):
    try:
        if vec.fields.get("kind") == "session":
            return run_session(testee, area, vec)
        return run_exchange(testee, area, vec)
    except TesteeError as err:
        try:
            session.restart(draft)
        except TesteeError as again:
            err = TesteeError(f"{err}; and it did not restart: {again}")
        return Result(area, vec.name, "fail", str(err))


# ---- session vectors: xcheck of vectors/session ----------------------------------------------------------------------

EVENT_PATH = re.compile(r"event/(\d+)/([a-z_]+)")


def session_open_params(setup):
    params = [("side", vf.Lit("sym", setup["side"])), ("conn", vf.Lit("x32", setup["conn"]))]
    return params + [(f"own/{name}", num(value)) for name, value in setup["own"].items()]


def events_answer(answer):
    """[(kind, {name: value})] of an answer to `events`, in order; a value is an int or bytes."""
    found = {}
    for path, lit in answer.params.items():
        match = EVENT_PATH.fullmatch(path)
        if not match:
            raise Failed(f"events: {path} is not event/<i>/<name>")
        found.setdefault(int(match.group(1)), {})[match.group(2)] = lit
    out = []
    for i in sorted(found):
        kind = lit_text(found[i].pop("kind", None))
        if kind is None:
            raise Failed(f"events: event/{i} has no kind")
        for name in vf.SESSION_HEX_VALUES:
            if name in found[i] and found[i][name].tag != "hex":
                raise Failed(f'events: event/{i}/{name} is written as hex, x"..."')
        out.append((kind, {name: lit.val for name, lit in found[i].items() if lit.tag in ("u", "str", "sym", "hex")}))
    return out


def session_recv(testee, step, t, check):
    answer = ask_x(testee, "recv", t, [("bytes", hexlit(step["bytes"]))])
    outcome = recv_answer(answer)[0]
    if step["outcome"] != "any" and outcome != step["outcome"]:
        raise Failed(f"recv: expected {step['outcome']}, got {outcome}")
    check.received(t, outcome, step["bytes"])


def file_params(step):
    """The request paths of a manifest, file_bytes or answer step (vectors/README.md, "The session pipe"): a manifest
    step is one entry, numbered on from those of the manifest steps before it."""
    op = step["op"]
    if op == "manifest":
        return [
            ("count", num(1)),
            ("entries/0/path", vf.Lit("str", step["path"])),
            ("entries/0/size", num(step["size"])),
            ("entries/0/flags", num(step["flags"])),
            ("entries/0/hash", hexlit(step["hash"])),
        ]
    params = [("serial", num(step["serial"])), ("entry", num(step["entry"]))]
    if op == "file_bytes":
        params += [("offset", num(step["offset"])), ("bytes", hexlit(step["bytes"]))]
    else:
        params.append(("answer", vf.Lit("sym", step["answer"])))
        if step["from"] is not None:
            params.append(("from", num(step["from"])))
    return params


def session_step(testee, step, t, check):
    """One action step of a session vector at time t. A refused enter, snapshot or command (`error`) is an accepted
    outcome: a side does not send ENTER for a level whose READY it has not read (11.1), a server sends no SNAP before
    ENTER (11.1), a client has no command to send before a level, and what it sent is judged by the expect steps."""
    op = step["op"]
    try:
        if op == "recv":
            session_recv(testee, step, t, check)
        elif op == "level":
            ask_x(testee, "level", t)
        elif op == "tick":
            ask_x(testee, "tick", t, [("tick", num(step["tick"]))])
        elif op == "enter":
            with contextlib.suppress(Failed):
                ask_x(testee, "enter", t, [("serial", num(step["serial"]))])
        elif op in ("snapshot", "command"):
            with contextlib.suppress(Failed):
                ask_x(testee, op, t)
        elif op == "close":
            ask_x(testee, "close", t, [("reason", num(step["reason"])), ("text", vf.Lit("str", step["text"]))])
        elif op in ("manifest", "file_bytes", "answer"):
            ask_x(testee, op, t, file_params(step))
    except Failed as err:
        raise Failed(f"line {step['line']}: {err}") from None


def execute_session(testee, vec):
    """Feeds one session vector to the testee as execute does an exchange vector, and takes the events the testee
    gave at each time; returns the Run."""
    ask_x(testee, "open", 0, session_open_params(vec.setup))
    run = xvec.Run()
    check = xvec.SessionCheck(vec.setup["side"])
    todo = {0, vec.end}
    actions = {}
    for step in xvec.expand(vec.steps):
        todo |= {step["at"], step["to"]}
        if not step["op"].startswith("expect"):
            actions.setdefault(step["at"], []).append(step)
    done = set()
    while todo - done:
        t = min(todo - done)
        done.add(t)
        for step in actions.get(t, ()):
            session_step(testee, step, t, check)
        poll_side(testee, t, run, check, todo.add, vec.end)
        run.events += [(t, kind, values) for kind, values in events_answer(ask_x(testee, "events", t))]
        run.ends.append((t, ended_answer(ask_x(testee, "ended", t))))
    run.sent = list(check.own_stream.messages)
    run.sent_in = list(check.carried_in)
    run.faults = check.found
    return run


def run_session(testee, area, vec):
    """One session vector against the testee: a Result."""
    alike = bool({"alike", "should"} & set(vf.listing(vec.fields.get("policy", ""))))
    try:
        run = execute_session(testee, vec)
    except Pending as err:
        return Result(area, vec.name, "pending", str(err), alike)
    except Failed as err:
        return Result(area, vec.name, "fail", str(err), alike)
    problems = xvec.evaluate_session(vec.steps, run) + run.faults
    if problems:
        return Result(area, vec.name, "fail", "; ".join(problems[:4]), alike)
    return Result(area, vec.name, "pass", "", alike)


# ---- xpair: two testees over a virtual link ------------------------------------------------------------------------


class Mix:
    """SplitMix64: the generator of a pair run's jitter, loss, reordering and duplication (vectors/README.md)."""

    MASK = 0xFFFFFFFFFFFFFFFF

    def __init__(self, seed):
        self.state = seed & self.MASK

    def next(self):
        self.state = (self.state + 0x9E3779B97F4A7C15) & self.MASK
        z = self.state
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & self.MASK
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & self.MASK
        return z ^ (z >> 31)

    def below(self, n):
        return self.next() % n if n > 0 else 0


def pattern(seed, stream, index, length):
    """The body of a scripted message: bytes that show a misordering or a lost byte."""
    return bytes((i * 7 + seed + 13 * stream + 31 * index) % 251 for i in range(length))


def other(role):
    return "server" if role == "client" else "client"


class PairSide:
    """One side of a pair run: its testee, the bytes it was told to send into each stream, and those delivered to it."""

    def __init__(self, testee, check):
        self.testee, self.check = testee, check
        self.sent = {0: b"", 1: b""}
        self.got = {0: b"", 1: b""}
        self.hello_sent = False
        self.peer_known = False
        self.waiting = []  # scripted sends that came before this side's own HELLO could go
        self.end = None  # the last answer of ended
        self.ended_at = None  # the time ended first answered other than open
        self.heard = 0  # the time of the last datagram it received (5.6's silence), from open
        self.count = 0  # scripted messages queued, for their patterns
        self.file_offset = 0  # the offset in the scripted file of the next FILEDATA's data

    def queue_stream(self, now, stream, mtype, body):
        params = [("type", num(mtype)), ("body", hexlit(body)), ("stream", num(stream))]
        ask_x(self.testee, "send", now, params)
        self.sent[stream] += vf.message_bytes(mtype, body)


class PairRun:
    """The virtual clock, the link and the two sides of one run of a pair script."""

    def __init__(self, pair, sides):
        self.pair, self.sides = pair, sides  # sides: {"client": PairSide, "server": PairSide}
        self.rng = Mix(pair.seed)
        self.events = []
        self.order = 0

    def at(self, when, kind, role, payload=None):
        if when <= self.pair.end:
            self.order += 1
            heapq.heappush(self.events, (when, self.order, kind, role, payload))

    def transmit(self, when, role, data):
        link = self.pair.link["c>s" if role == "client" else "s>c"]
        delay = link.get("delay", 0)
        if self.rng.below(1000) < link.get("loss", 0):
            return
        wait = delay + self.rng.below(link.get("jitter", 0) + 1)
        if self.rng.below(1000) < link.get("reorder", 0):
            wait += 2 * delay + 20000
        self.at(when + wait, "deliver", other(role), data)
        if self.rng.below(1000) < link.get("dup", 0):
            self.at(when + wait + delay // 2 + 1000, "deliver", other(role), data)

    def poll(self, when, role):
        side = self.sides[role]

        def take(data):
            side.check.sent(when, data)
            self.transmit(when, role, data)

        try:
            self.at(poll_until_idle(side.testee, when, take), "poll", role)
        except Failed as err:
            raise Failed(f"{role}: {err}") from None

    def send_hello(self, when, role):
        side = self.sides[role]
        side.queue_stream(when, 0, HELLO_TYPE, HELLO_BODY)
        side.hello_sent = True
        self.flush(when, side)

    def flush(self, when, side):
        """The scripted messages go once the side has sent its HELLO and read the peer's (4.5: until then 4096 bytes
        is the most a message may hold)."""
        if side.hello_sent and side.peer_known:
            for stream, mtype, body in side.waiting:
                side.queue_stream(when, stream, mtype, body)
            side.waiting = []

    def script_send(self, when, role, entry):
        side = self.sides[role]
        _, _, stream, mtype, length, _ = entry
        body = pattern(self.pair.seed, stream, side.count, length)
        side.count += 1
        if mtype == vf.FILEDATA_TYPE:  # 12.3: serial, entry, offset and status 0, then the data
            head = b"".join(vf.varint_bytes(v) for v in (1, 0, side.file_offset, 0))
            side.file_offset += length
            body = head + body
        side.waiting.append((stream, mtype, body))
        self.flush(when, side)

    def deliver(self, when, role, data):
        side = self.sides[role]
        outcome, _, delivered = recv_answer(ask_x(side.testee, "recv", when, [("bytes", hexlit(data))]))
        side.check.received(when, outcome, data)
        if outcome != "discard":
            side.heard = when
        for stream, chunk in delivered.items():
            side.got[stream] = side.got.get(stream, b"") + chunk
        if not side.peer_known and side.got[0].startswith(HELLO_BYTES):
            self.peer_hello(when, role)

    def peer_hello(self, when, role):
        """What a session does once it has read the peer's HELLO: delivery is told the peer's values."""
        side = self.sides[role]
        side.peer_known = True
        peer_own = self.pair.own[other(role)]
        ask_x(side.testee, "hello_peer", when, peer_params(peer_own))
        side.check.set_peer(peer_own)
        if role == "server" and not side.hello_sent:
            self.send_hello(when, role)
        self.flush(when, side)

    def step(self):
        when, _, kind, role, payload = heapq.heappop(self.events)
        side = self.sides[role]
        if kind == "deliver":
            self.deliver(when, role, payload)
        elif kind == "send":
            self.script_send(when, role, payload)
        elif kind == "close":
            _, _, reason, text, _ = payload
            ask_x(side.testee, "close", when, [("reason", num(reason)), ("text", vf.Lit("str", text))])
        elif kind == "hello":
            self.send_hello(when, role)
        self.poll(when, role)
        side.end = ended_answer(ask_x(side.testee, "ended", when))
        if side.end is not None and side.ended_at is None:
            side.ended_at = when

    def run(self):
        for role, side in self.sides.items():
            setup = {"side": role, "conn": self.pair.conn, "own": self.pair.own[role], "peer": None}
            ask_x(side.testee, "open", 0, open_params(setup))
        self.at(0, "hello", "client")
        for entry in self.pair.sends:
            self.at(entry[1], "send", entry[0], entry)
        for entry in self.pair.closes:
            self.at(entry[1], "close", entry[0], entry)
        for role in self.sides:
            self.at(0, "poll", role)
        while self.events:
            self.step()
        return self.findings()

    def findings(self):
        out = []
        for role, side in self.sides.items():
            peer = self.sides[other(role)]
            for stream in (0, 1):
                if side.got[stream] != peer.sent[stream]:
                    out.append(
                        f"{role}: stream {stream} delivered {len(side.got[stream])} bytes, {len(peer.sent[stream])} "
                        f"were sent, {first_difference(side.got[stream], peer.sent[stream])}"
                    )
            out += [f"{role}: {text}" for text in side.check.found]
            out += self.end_findings(role, side)
        return out

    def end_findings(self, role, side):
        """A close line ends the closer as closed and the other as peer. With none, a side stays open or gives up
        for silence (keep-alives are a SHOULD, 5.6), but not before 30 seconds without a datagram, as far as the
        driver sees it: the give-up shows at the side's next poll."""
        if self.pair.closes:
            closer, _, reason, _, _ = self.pair.closes[0]
            want = ("closed" if closer == role else "peer", reason)
            return [] if side.end == want else [f"{role}: the connection ended as {side.end}, wanted {want}"]
        if side.end is None:
            return []
        if side.end == ("timeout", None) and side.ended_at - side.heard >= SILENCE_US:
            return []
        quiet = (side.ended_at - side.heard) / 1e6
        return [f"{role}: the connection ended as {side.end} at {side.ended_at}, {quiet:g} s after its last datagram"]


def first_difference(got, sent):
    for i, (a, b) in enumerate(zip(got, sent, strict=False)):
        if a != b:
            return f"the first difference at byte {i}"
    return "the shorter is a prefix of the other"


def pairs_draft(files):
    """The draft of the vectors' README when the scripts lie in its delivery/pairs/ folder, else None."""
    for path in files:
        folder = os.path.dirname(os.path.dirname(path))
        if os.path.basename(folder) == "delivery":
            return draft_of(os.path.dirname(folder))
    return None


def pair_files(paths):
    files = []
    for path in paths:
        full = os.path.abspath(path)
        if os.path.isdir(full):
            files += sorted(os.path.join(full, n) for n in os.listdir(full) if n.endswith(".txt"))
        elif os.path.isfile(full):
            files.append(full)
        else:
            usage(f"{path} is neither a pair script nor a folder of them")
    return files


def load_pairs(paths):
    """([Pair], findings as lines)."""
    pairs, lines = [], []
    for path in pair_files(paths):
        rel = os.path.basename(path)
        with open(path, "rb") as handle:
            data = handle.read()
        try:
            pair = vf.parse_pair_file(data, rel)
        except vf.FormatError as err:
            lines.append(f"{rel}:{err.line}: {err.message}")
            continue
        lines += [f"{rel}:{line}: {message}" for line, message in vf.check_pair(pair)]
        pairs.append(pair)
    return pairs, lines


def xpair_one(pair, testees, a_client):
    """One run of a pair script, testee A as the client and B as the server or the reverse: (name, findings)."""
    name = f"{pair.name} ({'a' if a_client else 'b'} as client)"
    client, server = (testees[0], testees[1]) if a_client else (testees[1], testees[0])
    sides = {"client": PairSide(client, xvec.AlwaysOn()), "server": PairSide(server, xvec.AlwaysOn())}
    try:
        return name, PairRun(pair, sides).run()
    except Pending as err:
        return name, [f"pending: {err}"]
    except Failed as err:
        return name, [f"failed: {err}"]


def cmd_xpair(args):
    pairs, lines = load_pairs(args.paths)
    for line in lines:
        print(line, file=sys.stderr)
    if lines:
        return 1
    if not pairs:
        usage("xpair finds no pair script")
    testees = [XTestee(command_words(c), args.timeout, args.start_timeout) for c in (args.a, args.b)]
    draft = None if args.draft == "any" else args.draft or pairs_draft(pair_files(args.paths))
    results = []
    try:
        for testee in testees:
            testee.start()
            Session(testee, None).hello(draft)
        results = [xpair_one(pair, testees, a_client) for pair in pairs for a_client in (True, False)]
    except TesteeError as err:
        print(f"kpnp_vectors: {err}", file=sys.stderr)
        return 1
    finally:
        for testee in testees:
            testee.stop()
    failed = [name for name, problems in results if problems]
    for name, problems in results:
        print(f"{'FAIL' if problems else 'pass'} {name}")
        for text in problems[:6]:
            print(f"  {text}", file=sys.stderr)
    print(f"pairs: {len(results) - len(failed)} passed, {len(failed)} failed")
    return 1 if failed else 0


def parser():
    top = argparse.ArgumentParser(description="Run the KPNP test vectors against a testee.")
    top.add_argument("--requirements", default=vf.REQUIREMENTS, help="the requirements file (default: tests/data)")
    sub = top.add_subparsers(dest="command", required=True)
    for name in ("check", "fill"):
        p = sub.add_parser(name)
        p.add_argument("--testee", action="append", nargs="+", metavar="CMD", help="the testee's command line")
        p.add_argument(
            "--timeout", type=float, default=DEFAULT_TIMEOUT, help="seconds a request may take after the first"
        )
        p.add_argument(
            "--start-timeout",
            type=float,
            default=default_start_timeout(),
            help=f"seconds the first answer (hello) may take (default: ${START_TIMEOUT_ENV}, else 120)",
        )
        p.add_argument("paths", nargs="+", metavar="PATHS")
        if name == "check":
            p.add_argument(
                "--require", action="append", default=[], metavar="AREA", help="an area, or all, with no pending"
            )
            p.add_argument("--junit", metavar="FILE", help="write a junit file, one case for each vector")
            p.add_argument("--expect-fail", metavar="FILE", help="vectors known to fail, with a reason each")
            p.add_argument("--verbose", "-v", action="store_true", help="say why each vector is pending")
    for name in ("xcheck", "xpair"):
        p = sub.add_parser(name)
        p.add_argument(
            "--timeout", type=float, default=DEFAULT_TIMEOUT, help="seconds a request may take after the first"
        )
        p.add_argument(
            "--start-timeout",
            type=float,
            default=default_start_timeout(),
            help=f"seconds the first answer (hello) may take (default: ${START_TIMEOUT_ENV}, else 120)",
        )
        p.add_argument("--draft", help="the draft the testee must name (default: the vectors' README; any: none)")
        if name == "xcheck":
            p.add_argument("--testee", action="append", nargs="+", metavar="CMD", help="the testee's command line")
            p.add_argument("--require", action="append", default=[], metavar="AREA", help="an area, a family or all")
            p.add_argument("--junit", metavar="FILE", help="write a junit file, one case for each vector")
            p.add_argument("--expect-fail", metavar="FILE", help="vectors known to fail, with a reason each")
            p.add_argument("--verbose", "-v", action="store_true", help="say why each vector is pending")
        else:
            p.add_argument("--a", nargs="+", required=True, metavar="CMD", help="the first testee's command line")
            p.add_argument("--b", nargs="+", required=True, metavar="CMD", help="the second testee's command line")
        p.add_argument("paths", nargs="+", metavar="PATHS")
    lst = sub.add_parser("list")
    for flag in ("policy", "area", "kind", "origin"):
        lst.add_argument(f"--{flag}")
    lst.add_argument("paths", nargs="+", metavar="PATHS")
    return top


def main(argv=None):
    args = parser().parse_args(argv)
    if getattr(args, "require", None) is not None:
        args.require = [a for chunk in args.require for a in chunk.split(",")]
    commands = {"check": cmd_check, "fill": cmd_fill, "list": cmd_list, "xcheck": cmd_xcheck, "xpair": cmd_xpair}
    return commands[args.command](args)


if __name__ == "__main__":
    sys.exit(main())
