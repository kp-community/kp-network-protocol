# SPDX-License-Identifier: GPL-2.0-or-later
"""Differential fuzzing of two KPNP testees over the pipe protocol of vectors/README.md, with one as the oracle of the
other: where two programs written from the RFC alone disagree, one of them (or the RFC) is wrong.

    python tools/kpnp_diff.py --a CMD --b CMD --seed N --cases N [--kinds K,...] [--gen] [--strict] [--out DIR]
                              [--known FILE] [--timeout S] [--start-timeout S] [--vectors DIR]
                              [--max-written N] [--fail-unused]

--a and --b are the testees' command lines, each one string (`--b "python tests/xcodec/testee_x09.py"`). The cases are
made from the vectors of --vectors (default: vectors/ of this repository; a vector of more than 8192 bytes is no
source): a case takes the bytes of one vector (any outcome), mutates them (bit flips, byte changes, truncation,
insertion, deletion, a varint written longer, a count raised, a splice with another vector of the same kind, a repeated
chunk; one to three mutations on top of each other), and decodes the result in the vector's setup with both testees.
The answers must agree in status, in the outcome of a rejection and, for an accepted input, in every path and literal.
With --gen the values of the generator module tools/kpnp_gen.py (its docstring describes the interface) are encoded by
both testees; the bytes must be equal, each testee decodes them, the answers must agree, and each must be what the
value says (its outcome and its input paths), so that two testees that are wrong alike still fail.

An answer of "unsupported" from either side ends a case as pending (counted by side and kind, not a finding). An
answer of `error` from both testees is a refusal of the request itself and is counted; `error` from one only, a
timeout, a dead testee or a line that is not the protocol's is a finding. There is no other exclusion: an expected
difference is a line of the --known file.

--kinds limits the cases to the vectors of those kinds: `body`, `record`, ... or `body/SNAP`, `connect/request`,
... (a comma list, one level or two). The cases are grouped by setup (a few dozen of one setup in turn) so that a
context is built once for many cases; the run is deterministic in --seed, --cases and the vectors (a new vector
shifts the case stream).

A disagreement is shrunk (the bytes: cut, drop ranges, simplify bytes; a generated value: drop list members and
fields) for as long as it keeps its signature, then written to DIR/diff-<seed>-<n>.txt as a vector skeleton (a vector
in the format of the README with the first testee's answer as its expectation, the second testee's answer in
comments; a generated case also gets a setup and one vector for each declaration). The signature is the kind, the two
statuses and every path that differs (list indices as #); a disagreement of status alone has no path, so the first
bytes of the shrunk input are part of its name. Disagreements with one signature are written once and counted. The
exit status is 1 when a disagreement was found that --known does not list, 0 otherwise, 2 for a wrong command line.
--known names a file of signatures, one to a line, then a tab and the reason (a line that starts with # is a
comment); the summary prints each signature in that form so that a reviewer can copy a triaged one in. A line whose
signature ends in `*` names a class: every signature that begins with the rest of it (the inputs of one kind of
failure that differ only in their shrunk bytes).

--strict empties the generator's AVOID set (the places it steers clear of).

The summary ends with the --known lines that no disagreement of the run matched ("unused"): a line that the code no
longer needs, or one the run did not reach (a run with --kinds or few cases reaches little). --fail-unused makes
such a line fail the run; use it over runs that together reach every line, not over one short run.

Standard library only; the parser, the testee session and the comparison are kpnp_vectors'.
"""

import argparse
import copy
import itertools
import os
import random
import re
import shlex
import sys
import time
from collections import Counter, defaultdict

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import kpnp_vecfmt as vf  # the parser of the vector format
import kpnp_vectors as kv  # the testee session, the kind table and the comparison

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GROUP = 40  # cases of one setup in a row
GEN_SETUP_CASES = 6  # generated cases that share one generated setup
MAX_SOURCE = 8192  # a vector with more bytes is no source (the pipe spells every byte out: a run would crawl)
MAX_SHRINK_TRIES = 600  # requests a shrink may make
NO_DECODE = (("connect", "refusal"),)  # only ever encoded


class SetupFault(Exception):
    """A testee refused the context a case needs (not a finding of the input)."""


# ---- answers and their comparison ----------------------------------------------------------------------------------


def status_text(answer):
    """The status of an answer as the signature names it: the words, and a rejection's outcome."""
    return answer.status if answer.word == "reject" else answer.word


def fault_answer(message):
    """An Answer for a testee that timed out, died or spoke out of protocol."""
    return kv.Answer("fault " + message, {})


def differences(a, b):
    """None when the two answers agree (or either is `unsupported`), else {"text", "paths", "pending"}."""
    if a.word == "unsupported" or b.word == "unsupported":
        return None
    if a.word != b.word or (a.word == "reject" and a.rest != b.rest):
        return {"text": f"{a.status} / {b.status}", "paths": [], "statuses": (status_text(a), status_text(b))}
    if a.word == "fault":
        return {"text": f"{a.status} / {b.status}", "paths": [], "statuses": (status_text(a), status_text(b))}
    if a.word != "ok":
        return None
    paths = sorted(p for p in set(a.params) | set(b.params) if a.params.get(p) != b.params.get(p))
    if not paths:
        return None
    notes = []
    for path in paths[:4]:
        lit_a, lit_b = a.params.get(path), b.params.get(path)
        notes.append(f"{path}: {kv.shown(lit_a) if lit_a else '-'} / {kv.shown(lit_b) if lit_b else '-'}")
    more = " ..." if len(paths) > 4 else ""
    return {"text": "; ".join(notes) + more, "paths": paths, "statuses": ("ok", "ok")}


def signature(kind, vtype, diff):
    """The stable name of a disagreement: kind, statuses and the paths that differ (list indices as #)."""
    paths = sorted({kv.normal(p) for p in diff["paths"]})
    shown = ",".join(paths) if paths else "-"
    return f"{kind}/{vtype or '-'}|{diff['statuses'][0]}|{diff['statuses'][1]}|{shown}"


# ---- the two testees -----------------------------------------------------------------------------------------------


class Pair:
    """Two sessions over one World, and the counts of a run."""

    def __init__(self, world, a, b, draft, names=("a", "b")):
        self.world = world
        self.sessions = [kv.Session(a, world), kv.Session(b, world)]
        self.draft = draft
        self.names = list(names)
        self.pending = Counter()  # "<side> <kind/type>" -> cases ended as unsupported
        self.requests = 0
        self.generation = 0  # raised when a testee is restarted: its context is gone

    def start(self):
        for session in self.sessions:
            session.testee.start()
            session.hello(self.draft)
        self.names = [s.name for s in self.sessions]

    def stop(self):
        for session in self.sessions:
            session.testee.stop()

    def guarded(self, session, call):
        """call() on one session: its Answer, None when unsupported, a fault answer for a dead or mute testee."""
        self.requests += 1
        try:
            return call()
        except kv.Pending:
            return None
        except kv.Failed as err:
            raise SetupFault(f"{session.name}: {err}") from err
        except kv.TesteeError as err:
            self.generation += 1
            try:
                session.restart(self.draft)
            except kv.TesteeError as again:
                raise SystemExit(f"kpnp_diff: {session.name} cannot be restarted: {again}") from again
            return fault_answer(str(err))

    def ask(self, session, op, params):
        return self.guarded(session, lambda: session.testee.ask(op, params))

    def decode_both(self, item):
        """The two answers to decoding item in its setup; an answer None is a testee that said unsupported."""
        answers = []
        for session in self.sessions:

            def call(session=session):
                session.enter(item)
                kv.send_start(session, item)
                return session.testee.ask(kv.op_line("decode", item), kv.decode_params(item))

            answers.append(self.guarded(session, call))
        return answers

    def note_pending(self, item, answers):
        label = kv.kind_name(item)
        for session, answer in zip(self.sessions, answers, strict=True):
            if answer is None or answer.word == "unsupported":
                self.pending[f"{session.name} {label}"] += 1


# ---- the mutation of bytes -----------------------------------------------------------------------------------------

INTERESTING = (0x00, 0x01, 0x7F, 0x80, 0xFF, 0xFE, 0x81)


def m_flip(rng, data, _others):
    if not data:
        return data, "flip (nothing)"
    out = bytearray(data)
    for _ in range(rng.choice((1, 1, 2, 3))):
        out[rng.randrange(len(out))] ^= 1 << rng.randrange(8)
    return bytes(out), "bit flips"


def m_byte(rng, data, _others):
    if not data:
        return data, "byte (nothing)"
    out = bytearray(data)
    out[rng.randrange(len(out))] = rng.choice((*INTERESTING, rng.randrange(256)))
    return bytes(out), "byte changed"


def m_truncate(rng, data, _others):
    return data[: rng.randrange(len(data) + 1)] if data else data, "truncated"


def m_insert(rng, data, _others):
    at = rng.randrange(len(data) + 1)
    extra = bytes(rng.choice((*INTERESTING, rng.randrange(256))) for _ in range(rng.choice((1, 1, 2, 4))))
    return data[:at] + extra + data[at:], "bytes inserted"


def m_delete(rng, data, _others):
    if not data:
        return data, "delete (nothing)"
    at = rng.randrange(len(data))
    return data[:at] + data[at + rng.choice((1, 1, 2, 5)) :], "bytes deleted"


def m_varint_longer(rng, data, _others):
    """A byte that ends a varint written as two: the byte with its continuation bit, then a zero."""
    spots = [i for i, b in enumerate(data) if b < 0x80]
    if not spots:
        return data, "varint (nothing)"
    i = rng.choice(spots)
    pad = bytes([0x80]) * rng.choice((0, 0, 1, 4)) + b"\x00"
    return data[:i] + bytes([data[i] | 0x80]) + pad + data[i + 1 :], "varint lengthened"


def m_count_up(rng, data, _others):
    """A byte early in the input (where counts and lengths are) raised, or set to a large count."""
    if not data:
        return data, "count (nothing)"
    i = rng.randrange(min(len(data), 16))
    out = bytearray(data)
    out[i] = rng.choice(((out[i] + rng.choice((1, 2, 8))) & 0xFF, 0x7F, 0xFF, min(255, out[i] * 2)))
    return bytes(out), "count raised"


def m_splice(rng, data, others):
    if not others:
        return data, "splice (nothing)"
    other = rng.choice(others)
    return data[: rng.randrange(len(data) + 1)] + other[rng.randrange(len(other) + 1) :], "spliced"


def m_repeat(rng, data, _others):
    if not data:
        return data, "repeat (nothing)"
    at = rng.randrange(len(data))
    end = min(len(data), at + rng.choice((1, 2, 4, 8)))
    return data[:end] + data[at:end] + data[end:], "chunk repeated"


MUTATORS = (
    (m_flip, 3),
    (m_byte, 3),
    (m_truncate, 3),
    (m_insert, 2),
    (m_delete, 2),
    (m_varint_longer, 3),
    (m_count_up, 3),
    (m_splice, 2),
    (m_repeat, 1),
)


def mutate(rng, data, others=()):
    """(bytes, description) of one to three mutations of data; others are the bytes of vectors of the same kind."""
    methods = [m for m, w in MUTATORS for _ in range(w)]
    notes = []
    for _ in range(rng.choice((1, 1, 1, 2, 3))):
        data, note = rng.choice(methods)(rng, data, others)
        notes.append(note)
    return data, ", ".join(notes)


# ---- items made of bytes -------------------------------------------------------------------------------------------


def hexrun_text(data):
    """The bytes as a hexrun, a run of one byte written with a repeat count (the README's spelling, and much shorter
    to parse than the bytes spelled out)."""
    words = []
    for key, group in itertools.groupby(data):
        count = len(list(group))
        words.append(f"{key:02X}" + (f"*{count}" if count > 1 else ""))
    return " ".join(words)


def mutant_item(src, data, name="mutant"):
    """A vector like src whose bytes are data (the blocks the testee is given are kept: start, a connect answer's
    sent/ list)."""
    item = vf.Item("vector", name, 0)
    item.fields = {k: v for k, v in src.fields.items() if k != "bytes"}
    if data:
        item.fields["bytes"] = hexrun_text(data)
    item.blocks = {k: v for k, v in src.blocks.items() if k in ("start", "value")}
    item.file = src.file
    return item


def sources_of(world, kinds):
    """[(area, item)] of the vectors with bytes that a decode applies to, in file order, filtered by kinds."""
    out = []
    for area, items in world.areas.items():
        for item in items:
            if item.kind != "vector" or "bytes" not in item.fields:
                continue
            key = (item.fields["kind"], item.fields.get("type"))
            if key in NO_DECODE or isinstance(kv.roles_of(item), str) or len(kv.bytes_of(item)) > MAX_SOURCE:
                continue
            if kinds and not any(item_matches(item, k) for k in kinds):
                continue
            out.append((area, item))
    return out


def item_matches(item, spec):
    kind, _, vtype = spec.partition("/")
    return item.fields["kind"] == kind and (not vtype or item.fields.get("type") == vtype)


def group_by_setup(sources):
    groups = defaultdict(list)
    for area, item in sources:
        groups[item.fields.get("uses")].append((area, item))
    return sorted(groups.items(), key=lambda kv_: kv_[0] or "")


# ---- shrinking -----------------------------------------------------------------------------------------------------


def shrink_bytes(data, still, budget=MAX_SHRINK_TRIES):
    """The smallest bytes found from data for which still(bytes) is true: cut the end, drop ranges (halves down to
    single bytes), set bytes to zero. still(data) is assumed true."""
    tries = 0

    def ok(candidate):
        nonlocal tries
        tries += 1
        return still(candidate)

    changed = True
    while changed and tries < budget:
        changed = False
        for cut in range(len(data) - 1, -1, -max(1, len(data) // 8)):
            if tries < budget and cut < len(data) and ok(data[:cut]):
                data, changed = data[:cut], True
                break
        size = max(1, len(data) // 2)
        while size >= 1 and tries < budget:
            at = 0
            while at < len(data) and tries < budget:
                candidate = data[:at] + data[at + size :]
                if candidate != data and ok(candidate):
                    data, changed = candidate, True
                else:
                    at += size
            size //= 2
        for i in range(len(data)):
            if tries >= budget:
                break
            for simpler in dict.fromkeys((0x00, 0x01, 0x80, data[i] & 0x80, data[i] & 0x7F)):
                if tries < budget and simpler < data[i] and ok(data[:i] + bytes([simpler]) + data[i + 1 :]):
                    data, changed = data[:i] + bytes([simpler]) + data[i + 1 :], True
                    break
    return data


def tree_nodes(tree, prefix=()):
    """Every container of a tree as (path-tuple, container), the root first."""
    yield prefix, tree
    children = enumerate(tree) if isinstance(tree, list) else tree.items() if isinstance(tree, dict) else ()
    for key, node in children:
        if isinstance(node, list | dict):
            yield from tree_nodes(node, (*prefix, key))


def tree_variants(tree):
    """Copies of tree with one list member or one field dropped (a list closes up), smaller ones first, made one at
    a time. A copy shares everything with tree but the containers on the path to the dropped member, so that a
    tree of thousands of nodes costs one short copy for each variant (a deep copy of the whole tree for each made a
    shrink quadratic in its size)."""
    for path, node in list(tree_nodes(tree)):
        keys = range(len(node) - 1, -1, -1) if isinstance(node, list) else list(node) if isinstance(node, dict) else ()
        for key in keys:
            root = copy.copy(tree)  # keeps the attributes of a tree object
            parent = root
            for step in path:
                parent[step] = child = copy.copy(parent[step])
                parent = child
            del parent[key]
            yield root


def shrink_tree(tree, still, budget=MAX_SHRINK_TRIES):
    """The smallest tree found from tree for which still(tree) is true, by dropping members and fields."""
    tries = 0
    changed = True
    while changed and tries < budget:
        changed = False
        for candidate in tree_variants(tree):
            tries += 1
            if tries > budget:
                break
            if still(candidate):
                tree, changed = candidate, True
                break
    return tree


# ---- findings ------------------------------------------------------------------------------------------------------


class Finding:
    def __init__(self, n, source, how, item, diff, answers, sig, extra=None):
        self.n = n
        self.source = source  # "<area>/<vector>" the case came from, or "generated"
        self.how = how  # the mutations, or what a generated case showed
        self.item = item
        self.diff = diff
        self.answers = answers
        self.extra = extra or {}  # generated cases: {"declare": [(type, bytes, tree)], "tree": tree, "shrunk": bool}
        self.sig = sig
        self.count = 1
        self.sources = {source}
        self.path = None


def tree_lines(tree, indent="  "):
    return [f"{indent}{path} = {vf.format_literal(lit)}" for path, lit in kv.flatten(tree)]


def params_lines(params, indent="  "):
    return [f"{indent}{path} = {vf.format_literal(lit)}" for path, lit in params.items()]


def comment(text):
    return "# " + re.sub(r"[^ -~]", "?", text)


def attr(tree, name, default=None):
    """An attribute of a generated tree, read where it is used (the generator's Tree carries them)."""
    return getattr(tree, name, default)


def skeleton(finding, seed, names):
    """The text of a finding: a vector in the README's format with the first testee's answer, comments for the rest."""
    a, b = finding.answers
    item, name = finding.item, f"diff-{seed}-{finding.n}"
    lines = [
        comment(f"differential finding {name}: {finding.sig}"),
        comment(f"source: {finding.source}; {finding.how}"),
        comment(f"{names[0]} (a): {a.status}"),
        comment(f"{names[1]} (b): {b.status}"),
        comment(f"differs: {finding.diff['text']}"),
        comment("classify: C library wrong / second codec wrong / the RFC does not decide"),
    ]
    if finding.extra.get("shrunk"):
        lines.append(comment("shrunk by dropping members: the value may no longer be one the RFC allows; check it"))
    if b.params:
        lines += [comment(f"{names[1]} (b) answered:")] + [comment(x) for x in params_lines(b.params)]
    decls = finding.extra.get("declare", [])
    tree = finding.extra.get("tree")
    setup = attr(tree, "setup")
    limits = dict(getattr(setup, "limits", None) or {})
    level = getattr(setup, "level", 1)
    own_setup = bool(decls or limits or level != 1)
    if own_setup:
        lines += ["", f"setup: {name}-setup"]
        if limits:
            lines.append("limits: " + " ".join(f"{k}={v}" for k, v in limits.items()))
        if level != 1:
            lines.append(f"level: {level}")
        if decls:
            lines.append(f"apply: {' '.join(f'{name}-decl{i}' for i in range(len(decls)))}")
        for i, (dtype, dbytes, dtree) in enumerate(decls):
            lines += ["", f"vector: {name}-decl{i}", "kind: body", f"type: {dtype}", f"bytes: {hexrun_text(dbytes)}"]
            lines += ["encode: exact", "outcome: accept", "origin: hand", "value:", *tree_lines(dtree)]
    lines += ["", f"vector: {name}"]
    for key in ("section", "kind", "type", "from", "in", "conn", "uses", "base"):
        if key == "uses" and own_setup:
            lines.append(f"uses: {name}-setup")
        elif key in item.fields and not (key == "section" and own_setup):
            lines.append(f"{key}: {item.fields[key]}")
    if "bytes" in item.fields:
        lines.append(f"bytes: {item.fields['bytes']}")
    values = tree if tree is not None and attr(tree, "mode", "both") != "decode" else None
    if "bytes" not in item.fields and values is None:
        lines.append('# bytes: (empty: the format has no spelling for it; the request carries bytes = x"")')
    if values is not None:
        lines += ["encode: exact", "outcome: accept", "origin: hand", "value:", *tree_lines(values)]
    elif a.word == "ok":
        lines += ["outcome: accept", "origin: hand", "value:", *params_lines(a.params)]
    else:
        outcome = a.rest if a.word == "reject" else "close 1"
        lines += [f"outcome: {outcome}", f"why: the first testee answered {a.status}", "origin: hand"]
    if "start" in item.blocks:
        lines += ["start:", *tree_lines(item.blocks["start"])]
    return "\n".join(lines) + "\n"


def write_finding(finding, out_dir, seed, names):
    os.makedirs(out_dir, exist_ok=True)
    finding.path = os.path.join(out_dir, f"diff-{seed}-{finding.n}.txt")
    with open(finding.path, "w", encoding="ascii", newline="\n") as handle:
        handle.write(skeleton(finding, seed, names))


def fine_signature(coarse, diff, item):
    """The name a finding is listed under: the coarse signature, and for a disagreement of status alone (no path
    differs) the first bytes of the shrunk input, so that a known line masks one input and not every input that
    fails in that way."""
    if diff["paths"]:
        return coarse
    data = kv.bytes_of(item)
    return f"{coarse}|{data[:24].hex().upper() or '-'}"


def tree_from(params):
    """The value tree of a testee's answer ({path: Lit}), or None when the paths do not make a tree."""

    def order(path):
        return tuple((0, int(seg), "") if seg.isdigit() else (1, 0, seg) for seg in path.split("/"))

    tree = {}
    try:
        for path in sorted(params, key=order):
            vf.insert(tree, path, params[path], 0)
    except vf.FormatError:
        return None
    return tree


# ---- the run -------------------------------------------------------------------------------------------------------


class Run:
    def __init__(self, pair, args, known):
        self.pair, self.args, self.known = pair, args, known
        self.findings = {}  # signature -> Finding
        self.cases = 0
        self.setup_faults = Counter()
        self.unused = []
        self.refused = Counter()  # "<side> <kind/type>" -> mutants that both testees refused as a request (`error`)
        self.written = 0
        self.shrunk = {}  # (coarse signature, source vector) -> the signature its shrunk input is listed under
        self.prepared = None  # (setup, generation, declarations): the context a generated case left in the testees
        self.gen = None

    def decode_judged(self, item):
        """(answers, diff): the testees' answers to decoding item and their difference; (None, None) when a testee
        could not be set up for it."""
        try:
            answers = self.pair.decode_both(item)
        except SetupFault:
            return None, None
        if None in answers:
            return answers, None
        return answers, differences(*answers)

    def record(self, n, source, how, item, diff, answers, coarse, extra=None):
        """Lists a finding under its signature: counts a repeat, writes the first of each."""
        sig = fine_signature(coarse, diff, item)
        found = self.findings.get(sig)
        if found is not None:
            found.count += 1
            found.sources.add(source)
            return sig
        finding = Finding(n, source, how, item, diff, answers, sig, extra)
        self.findings[sig] = finding
        if self.written < self.args.max_written:
            write_finding(finding, self.args.out, self.args.seed, self.pair.names)
            self.written += 1
        return sig

    def decode_case(self, n, area, src, data, how):
        item = mutant_item(src, data, f"mutant-{n}")
        try:
            answers = self.pair.decode_both(item)
        except SetupFault as err:
            self.setup_faults[str(err)] += 1
            return
        self.pair.note_pending(item, answers)
        if None in answers:
            return
        if all(a.word == "error" for a in answers):
            self.refused[kind_label(item)] += 1  # both adapters refuse the request: no answer to compare
            return
        diff = differences(*answers)
        if diff is None:
            return
        kind, vtype = src.fields["kind"], src.fields.get("type")
        coarse = signature(kind, vtype, diff)
        key = (coarse, f"{area}/{src.name}")
        if key in self.shrunk:  # this vector has shown this difference before: its shrunk input is listed
            listed = self.findings[self.shrunk[key]]
            listed.count += 1
            return

        def still(candidate):
            _, found = self.decode_judged(mutant_item(src, candidate))
            return found is not None and signature(kind, vtype, found) == coarse

        small = shrink_bytes(data, still)
        shrunk = mutant_item(src, small, f"mutant-{n}")
        small_answers, small_diff = self.decode_judged(shrunk)
        if small_diff is None or signature(kind, vtype, small_diff) != coarse:
            shrunk, small_answers, small_diff = item, answers, diff  # the shrink did not hold: keep the case
        self.shrunk[key] = self.record(n, f"{area}/{src.name}", how, shrunk, small_diff, small_answers, coarse)

    def mutation_cases(self, rng, world, sources):
        groups = group_by_setup(sources)
        weights = [len(items) for _, items in groups]
        n = 0
        while n < self.args.cases:
            _, items = rng.choices(groups, weights=weights)[0]
            for _ in range(min(GROUP, self.args.cases - n)):
                area, src = rng.choice(items)
                same = [
                    kv.bytes_of(i)
                    for _, i in items
                    if i is not src
                    and i.fields["kind"] == src.fields["kind"]
                    and i.fields.get("type") == src.fields.get("type")
                ]
                data, how = mutate(rng, kv.bytes_of(src), same)
                n += 1
                self.cases += 1
                self.decode_case(n, area, src, data, how)

    # -- generated values (the interface is described in the docstring of tools/kpnp_gen.py) --

    def gen_cases(self, rng, gen, start):
        specs = [spec_of(s) for s in gen.kinds()]
        if self.args.kinds:
            specs = [s for s in specs if any(match_spec(s, k) for k in self.args.kinds)]
        if not specs:
            print("kpnp_diff: the generator offers no kind that --kinds selects", file=sys.stderr)
            return
        needs = set(getattr(gen, "NEEDS_SETUP", ()))
        make_setup = getattr(gen, "make_setup", None)
        self.gen = gen
        setup, used = None, 0
        for n in range(start + 1, start + self.args.cases + 1):
            kind, vtype = rng.choice(specs)
            if make_setup is not None and (kind, vtype) in needs:
                if setup is None or used >= GEN_SETUP_CASES:
                    setup, used = make_setup(rng), 0
                used += 1
                tree = gen.generate(kind, vtype, rng, setup)
            else:
                tree = gen.generate(kind, vtype, rng)
            self.cases += 1
            self.gen_case(n, tree)

    def prepare(self, tree):
        """Brings both testees to the setup of the tree (reset, the setup's replay, its declarations encoded by both
        and declared to both). Returns the declarations as (type, bytes, tree) when the context is ready, a tuple
        (type, tree, answers, diff) when the two encoders disagree on a declaration, None when a testee cannot."""
        setup = attr(tree, "setup")
        prepared = self.prepared
        if prepared is not None and prepared[0] is setup and prepared[1] == self.pair.generation:
            return prepared[2]
        self.prepared = None
        sessions = self.pair.sessions
        for session in sessions:
            session.context = False
            ops = list(setup.replay()) if hasattr(setup, "replay") else [("reset", [])]
            for op, params in ops:
                self.pair.ask(session, op, params)
        declared = []
        for dtype, dtree in getattr(setup, "declarations", ()):
            params = list(kv.flatten(dtree))
            enc = [self.pair.ask(s, f"encode body {dtype} from=server", params) for s in sessions]
            if any(e is None or e.word == "unsupported" for e in enc):
                self.setup_faults[f"a testee cannot encode the declaration {dtype}"] += 1
                return None
            diff = differences(*enc)
            if diff:
                return dtype, dtree, enc, diff
            if enc[0].word != "ok":
                self.setup_faults[f"both testees refuse to encode the declaration {dtype}: {enc[0].status}"] += 1
                return None
            data = enc[0].params["bytes"]
            for session in sessions:
                got = self.pair.ask(session, f"declare {dtype}", [("bytes", data)])
                if got is None or got.word != "ok":
                    self.setup_faults[f"{session.name} refuses the declaration {dtype} that both encoders wrote"] += 1
                    return None
            declared.append((dtype, data.val, dtree))
        self.prepared = (setup, self.pair.generation, declared)  # the setup is held: its identity stays its own
        return declared

    def gen_case(self, n, tree):
        kind, vtype = tree.kind, tree.type
        declared = self.prepare(tree)
        if declared is None:
            return
        if isinstance(declared, tuple):  # the encoders disagree on a declaration of the setup
            dtype, dtree, enc, diff = declared
            decl = Declaration(dtree, dtype)
            item = case_item(decl)
            how = f"generated; the encoders disagree on the declaration {dtype}"
            self.record(n, "generated", how, item, diff, enc, signature("body", dtype, diff))
            return
        found = self.compare_case(tree)
        if not found:
            return
        diff, answers, item, label = found
        coarse = signature(kind, vtype, diff)

        def still(trial):
            if self.prepare(trial) is None:
                return False
            got = self.compare_case(trial)
            return bool(got) and signature(kind, vtype, got[0]) == coarse

        if attr(tree, "mode", "both") == "decode":
            data = shrink_bytes(tree["bytes"].val, lambda d: still(with_value(tree, "bytes", vf.Lit("hex", d))))
            small = with_value(tree, "bytes", vf.Lit("hex", data))
        else:
            small = shrink_tree(tree, still)
        shrunk = small is not tree and small != tree
        if self.prepare(small) is not None:
            again = self.compare_case(small)
            if again and signature(kind, vtype, again[0]) == coarse:
                diff, answers, item, label = again
        self.record(
            n, "generated", label, item, diff, answers, coarse, {"declare": declared, "tree": small, "shrunk": shrunk}
        )

    def compare_case(self, tree):
        """None when both testees encode the value alike, decode the bytes alike, and each decoding is what the value
        says; else the difference as (diff, answers, item, label)."""
        item = case_item(tree)
        mode = attr(tree, "mode", "both")
        base = attr(tree, "base")
        if base is not None or (tree.kind, tree.type) == ("body", "SNAP"):
            params = self.gen.start_params(base) if base is not None else []
            for session in self.pair.sessions:
                self.pair.ask(session, "start", params)
        if mode == "decode":
            lit = tree["bytes"]
        else:
            roles = kv.roles_of(item)
            if isinstance(roles, str):
                self.setup_faults[f"the generator made {roles}"] += 1
                return None
            params = kv.encode_params(item, roles)
            enc = [self.pair.ask(s, kv.op_line("encode", item), params) for s in self.pair.sessions]
            if any(e is None or e.word == "unsupported" for e in enc):
                self.pair.note_pending(item, enc)
                return None
            if enc[0].word == "error" and enc[1].word == "error":
                text = f"both refused a valid value: {enc[0].status} / {enc[1].status}"
                diff = {"text": text, "paths": [], "statuses": ("error", "error")}
                return diff, enc, item, "generated; both encoders refused it"
            diff = differences(*enc)
            if diff:
                diff["text"] += self.cross_decode(tree, item, enc)
                return diff, enc, with_bytes(item, enc[0]), "generated; the encoders disagree"
            if enc[0].word != "ok" or mode == "encode":
                return None
            lit = enc[0].params["bytes"]
        answers = self.decode_bytes(tree, item, lit)
        if None in answers:
            return None
        diff = differences(*answers) or self.against_value(tree, item, answers)
        if diff:
            return diff, answers, with_bytes(item, None, lit), "generated; decoding the encoded bytes"
        return None

    def against_value(self, tree, item, answers):
        """A difference record when a decoding is not what the generated value says (the outcome the tree names, or
        the value's own input paths), else None: two testees that are both wrong still fail."""
        outcome = attr(tree, "outcome")
        want = {}
        if not outcome and attr(tree, "mode", "both") == "both":
            roles = kv.roles_of(item)
            want = {} if isinstance(roles, str) else {p: lit for p, lit in kv.flatten(tree) if roles[p] == kv.IN}
        wrong, paths, notes = [], set(), []
        for i, answer in enumerate(answers):
            good = (answer.word, answer.rest) == ("reject", outcome) if outcome else answer.word == "ok"
            if good and want:
                back = tree_from(answer.params)
                back_roles = kv.roles_of(case_item_of(item, back)) if back is not None else "no tree"
                if isinstance(back_roles, str):
                    good, got = False, {}
                else:
                    got = {p: lit for p, lit in answer.params.items() if back_roles[p] == kv.IN}
                    bad = sorted(p for p in set(want) | set(got) if want.get(p) != got.get(p))
                    if bad:
                        good = False
                        paths.update(bad)
                        notes.append(f"{'ab'[i]} decodes {bad[0]} as {kv.shown(got[bad[0]]) if bad[0] in got else '-'}")
            if not good:
                wrong.append(i)
                notes.append(f"{'ab'[i]} answered {answer.status}")
        if not wrong:
            return None
        states = tuple("wrong" if i in wrong else "ok" for i in range(2))
        return {"text": "against the value: " + "; ".join(notes), "paths": sorted(paths), "statuses": states}

    def decode_bytes(self, tree, item, lit):
        params = [("bytes", lit)]
        start = attr(tree, "start")
        if start:
            params += list(kv.flatten(start))
        conn = attr(tree, "conn")
        if conn is not None:
            params.append(("conn", conn))
        if (tree.kind, tree.type) == ("connect", "answer"):
            params += [(p, v) for p, v in kv.flatten(tree) if p.startswith("sent/")]
        op = kv.op_line("decode", item)
        return [self.pair.ask(s, op, params) for s in self.pair.sessions]

    def cross_decode(self, tree, item, enc):
        """When the encoders disagree: what each testee makes of the bytes of each, as text for the report."""
        notes = []
        for i, answer in enumerate(enc):
            lit = answer.params.get("bytes") if answer.word == "ok" else None
            if lit is None:
                continue
            got = self.decode_bytes(tree, item, lit)
            if None not in got:
                notes.append(f"the bytes of {'ab'[i]} decode as {got[0].word} / {got[1].word}")
        return ("; " + "; ".join(notes)) if notes else ""


def kind_label(item):
    return kv.kind_name(item).replace(" ", "/")


def match_spec(spec, wanted):
    kind, _, vtype = wanted.partition("/")
    return spec[0] == kind and (not vtype or spec[1] == vtype)


def spec_of(spec):
    """(kind, type or None) from a (kind, type) pair or a "kind/type" word."""
    if isinstance(spec, tuple | list):
        return spec[0], (spec[1] if len(spec) > 1 else None) or None
    kind, _, vtype = spec.partition("/")
    return kind, vtype or None


class Declaration(dict):
    """A setup's declaration body as a tree for case_item: a server's body of the type."""

    def __init__(self, tree, dtype):
        super().__init__(tree)
        self.kind, self.type, self.side = "body", dtype, "server"


def case_item(tree):
    """The vector-shaped item that the kind table, op_line and encode_params read for a generated tree."""
    item = vf.Item("vector", "generated", 0)
    item.fields = {"kind": tree.kind}
    if tree.type:
        item.fields["type"] = tree.type
    if attr(tree, "side"):
        item.fields["from"] = tree.side
    place = attr(tree, "place")
    if place and place != "D":
        item.fields["in"] = place
    conn = attr(tree, "conn")
    if conn is not None:
        item.fields["conn"] = f"{conn.val:08x}"
    item.blocks = {"value": tree}
    if attr(tree, "start"):
        item.blocks["start"] = tree.start
    return item


def case_item_of(item, tree):
    """item with another value tree (the one a testee's answer makes)."""
    other = copy.copy(item)
    other.blocks = {**item.blocks, "value": tree}
    return other


def with_value(tree, key, lit):
    """A copy of a tree (attributes kept) with one path replaced."""
    other = copy.copy(tree)
    other[key] = lit
    return other


def with_bytes(item, answer, lit=None):
    """item with the bytes of an encode answer (or of a literal) as its bytes field."""
    lit = lit or (answer.params.get("bytes") if answer is not None and answer.word == "ok" else None)
    other = copy.copy(item)
    other.fields = dict(item.fields)
    if lit is not None and lit.val:
        other.fields["bytes"] = hexrun_text(lit.val)
    return other


# ---- the command line ----------------------------------------------------------------------------------------------


def known_signatures(path):
    """{signature: reason} of a --known file."""
    out = {}
    try:
        with open(path, encoding="utf-8") as handle:
            lines = handle.read().split("\n")
    except OSError as err:
        usage(f"--known: {err}")
    for number, line in enumerate(lines, 1):
        if not line.strip() or line.startswith("#"):
            continue
        sig, tab, reason = line.partition("\t")
        if not tab or not reason.strip():
            usage(f"{path}:{number}: a line is a signature, a tab and the reason")
        out[sig] = reason
    return out


def is_known(sig, known):
    """True when --known lists the signature, or a class of them: a line that ends in `*` names every signature that
    begins with the rest of the line (all the inputs that fail in that one way)."""
    return sig in known or any(k.endswith("*") and sig.startswith(k[:-1]) for k in known)


def unused_known(known, signatures):
    """The lines of --known (a signature, or a class that ends in `*`) that none of the signatures matches."""
    return [k for k in known if not any(sig == k or (k.endswith("*") and sig.startswith(k[:-1])) for sig in signatures)]


def split_command(text):
    """The words of a command line: quotes group a word (a path with spaces) and backslashes stay as they are."""
    words = shlex.split(text, posix=False)
    return [w[1:-1] if len(w) > 1 and w[0] == w[-1] and w[0] in "\"'" else w for w in words]


def usage(message):
    print(f"kpnp_diff: {message}", file=sys.stderr)
    raise SystemExit(2)


def parser():
    top = argparse.ArgumentParser(description="Differential fuzzing of two KPNP testees.")
    top.add_argument("--a", required=True, metavar="CMD", help="the first testee's command line, as one string")
    top.add_argument("--b", required=True, metavar="CMD", help="the second testee's command line, as one string")
    top.add_argument("--seed", type=int, default=1)
    top.add_argument("--cases", type=int, default=1000)
    top.add_argument("--kinds", default="", help="comma list: body, record/entity, body/SNAP, ...")
    top.add_argument("--gen", action="store_true", help="also encode the values of tools/kpnp_gen.py with both")
    top.add_argument("--strict", action="store_true", help="with --gen: empty the generator's AVOID set")
    top.add_argument("--vectors", default=os.path.join(ROOT, "vectors"), help="the vector directory (mutation sources)")
    top.add_argument("--out", default=os.path.join("build", "xcodec"), help="where the findings are written")
    top.add_argument("--known", metavar="FILE", help="signatures of findings already triaged")
    top.add_argument("--fail-unused", action="store_true", help="a --known line that nothing matched fails the run")
    top.add_argument(
        "--timeout", type=float, default=kv.DEFAULT_TIMEOUT, help="seconds an answer may take after the first"
    )
    top.add_argument(
        "--start-timeout",
        type=float,
        default=kv.default_start_timeout(),
        help=f"seconds the first answer (hello) may take (default: ${kv.START_TIMEOUT_ENV}, else 120)",
    )
    top.add_argument("--max-written", type=int, default=100, help="the most finding files to write")
    return top


def load_gen():
    try:
        import kpnp_gen
    except ImportError:
        return None
    return kpnp_gen


def summary(run, started):
    pair = run.pair
    print(
        f"kpnp_diff: {run.cases} cases, {pair.requests} requests, {time.monotonic() - started:.1f} s; "
        f"testees: a = {pair.names[0]}, b = {pair.names[1]}"
    )
    for what, count in sorted(pair.pending.items()):
        print(f"pending (unsupported): {what}: {count}")
    for what, count in sorted(run.refused.items()):
        print(f"refused (both testees answered error): {what}: {count}")
    for what, count in run.setup_faults.items():
        print(f"setup fault: {what}: {count}")
    new = [f for f in run.findings.values() if not is_known(f.sig, run.known)]
    for finding in run.findings.values():
        mark = "known" if is_known(finding.sig, run.known) else "NEW"
        where = finding.path or "(not written: --max-written)"
        also = f" +{len(finding.sources) - 1} more sources" if len(finding.sources) > 1 else ""
        print(f"{mark} {finding.sig}  x{finding.count}  {finding.diff['text']}  [{finding.source}{also}; {where}]")
    print(f"disagreements: {len(run.findings)} signatures, {len(new)} not listed in --known")
    unused = unused_known(run.known, [f.sig for f in run.findings.values()])
    for sig in unused:
        print(f"unused {sig}\t{run.known[sig]}")
    if run.known:
        print(f"--known lines that no disagreement of this run matched: {len(unused)} of {len(run.known)}")
    run.unused = unused
    return new


def main(argv=None):
    args = parser().parse_args(argv)
    if args.cases < 0:
        usage("--cases is not negative")
    args.kinds = [k for k in args.kinds.split(",") if k]
    known = known_signatures(args.known) if args.known else {}
    gen = None
    if args.gen:
        gen = load_gen()
        if gen is None:
            print("kpnp_diff: --gen: tools/kpnp_gen.py is not there; no generated cases run", file=sys.stderr)
        elif args.strict and hasattr(gen, "AVOID"):
            gen.AVOID.clear()
    loaded, errors = kv.load_roots([args.vectors], kv.requirements_of(vf.REQUIREMENTS))
    for line in errors:
        print(line, file=sys.stderr)
    if errors:
        return 2
    world, _, root = loaded[0]
    sources = sources_of(world, args.kinds)
    if not sources and not (args.gen and gen):
        usage("--kinds selects no vector with bytes")
    pair = Pair(
        world,
        kv.Testee(split_command(args.a), args.timeout, args.start_timeout),
        kv.Testee(split_command(args.b), args.timeout, args.start_timeout),
        kv.draft_of(root),
    )
    started = time.monotonic()
    run = Run(pair, args, known)
    rng = random.Random(args.seed)
    try:
        pair.start()
        if sources:
            run.mutation_cases(rng, world, sources)
        if args.gen and gen:
            run.gen_cases(rng, gen, run.cases)
    except kv.TesteeError as err:
        print(f"kpnp_diff: {err}", file=sys.stderr)
        return 1
    finally:
        pair.stop()
    new = summary(run, started)
    return 1 if new or (args.fail_unused and run.unused) else 0


if __name__ == "__main__":
    sys.exit(main())
