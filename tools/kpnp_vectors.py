# SPDX-License-Identifier: GPL-2.0-or-later
"""The driver of the KPNP test vectors: runs them against a testee over the pipe protocol of vectors/README.md.

    python tools/kpnp_vectors.py check --testee CMD [ARG...] [--require AREA|all] [--expect-fail FILE] [--junit FILE]
                                       [--timeout S] PATHS
    python tools/kpnp_vectors.py fill  --testee CMD [ARG...] --testee CMD [ARG...] PATHS
    python tools/kpnp_vectors.py list  [--policy B.34] [--area AREA] [--kind KIND] [--origin ORIGIN] PATHS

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

The exit status is 0 when nothing failed, 1 when a vector failed, a format fault was found or a required area has a
vector pending, and 2 for a wrong command line. Standard library only; the parser is kpnp_vecfmt's.
"""

import argparse
import contextlib
import copy
import os
import queue
import re
import subprocess
import sys
import threading
import time
import xml.etree.ElementTree as ET

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import kpnp_vecfmt as vf  # the parser of the vector format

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
                params[path] = vf.parse_literal(text)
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
    def __init__(self, area, name, status, message=""):
        self.area, self.name, self.status, self.message = area, name, status, message  # pass, fail, pending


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
        if r.status == "fail" or (r.status == "pending" and r.area in required):
            failures += 1
            ET.SubElement(case, "failure", message=clean(r.message) or "required, and the testee answered unsupported")
        elif r.status == "pending":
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
    failed = [r for r in results if r.status == "fail" or (r.status == "pending" and r.area in required)]
    bad = [r for r in failed if f"{r.area}/{r.name}" not in expected]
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
    lst = sub.add_parser("list")
    for flag in ("policy", "area", "kind", "origin"):
        lst.add_argument(f"--{flag}")
    lst.add_argument("paths", nargs="+", metavar="PATHS")
    return top


def main(argv=None):
    args = parser().parse_args(argv)
    if getattr(args, "require", None) is not None:
        args.require = [a for chunk in args.require for a in chunk.split(",")]
    return {"check": cmd_check, "fill": cmd_fill, "list": cmd_list}[args.command](args)


if __name__ == "__main__":
    sys.exit(main())
