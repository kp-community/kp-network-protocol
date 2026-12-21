# SPDX-License-Identifier: GPL-2.0-or-later
"""A testee for the vector driver (vectors/README.md, the pipe protocol) over the independent codec kpnp_x09.

    python tests/xcodec/testee_x09.py

The codec was written from the RFC alone and names its own shapes; this file maps them onto the vector format and
decides nothing: a mapping renames, retypes or rebuilds what the codec says and never gives a verdict of its own.
What the codec raises as one of its five outcomes is the answer ("reject <outcome>"); a NotImplementedError, a
ValueError of a decoder (a context entry it was not given, or a fault it reports by ValueError) or an operation it
has no function for is "unsupported", which the driver counts as pending and, with --require, as a failure; a request
the adapter cannot read is "error", and so is any other exception, so that a fault of the adapter cannot pass as
pending. Run the vectors with --require all.

Private names of the codec that the adapter uses, for what its public functions do not give: _split and _is_sep (the
words of stuffed text), _enc_defined (the encodings the codec knows), _start_row, _full_row and _write_values (the
start row of a record), _pair, _input_class, _PARAMS and _PARAM_IDS (parameter names and numbers), _read_params and
_dec_ext (the parameters of a body as the wire carried them) and _R (its reader).
"""

import contextlib
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(HERE)), "tools"))

import kpnp_vecfmt as vf  # the literal syntax of the pipe  # noqa: E402
import kpnp_x09 as k  # noqa: E402

DRAFT = "-12"
U, S, HEX, STR, SET, SYM, NONE, F32 = ("u", "s", "hex", "str", "set", "sym", "none", "f32")
OUTCOMES = (k.Discard, k.ProtocolError, k.Wait, k.Ignore, k.Skip)


class Unsupported(Exception):
    """The operation is not one the codec has a function for."""


class Malformed(Exception):
    """The request is not one the adapter can read."""


# ---- literals and trees --------------------------------------------------------------------------------------------


def f32_lit(raw4):
    return vf.Lit(F32, int.from_bytes(raw4, "little"))  # the codec's form 1 value is the four bytes, little endian


def value_of(item):
    """The Python value of a literal as the codec takes it."""
    tag, val = item
    if tag == F32:
        return val.to_bytes(4, "little")
    if tag == SET:
        return set(val)
    return val


def unflatten(params):
    """{path: Lit} -> nested dicts, with a list for a node whose keys are 0, 1, 2 ..."""
    root = {}
    for path, item in params.items():
        node = root
        parts = path.split("/")
        for part in parts[:-1]:
            node = node.setdefault(part, {})
        node[parts[-1]] = item
    return _lists(root)


def _lists(node):
    if isinstance(node, dict):
        node = {key: _lists(sub) for key, sub in node.items()}
        if node and set(node) == {str(i) for i in range(len(node))}:
            return [node[str(i)] for i in range(len(node))]
    return node


def need(tree, key):
    if not isinstance(tree, dict) or key not in tree:
        raise Malformed(f"the request has no {key}")
    return value_of(tree[key])


def opt(tree, key, default=None):
    return value_of(tree[key]) if isinstance(tree, dict) and key in tree else default


class Out:
    """The paths of an answer, in the order they are given."""

    def __init__(self):
        self.items = []

    def put(self, path, item):
        self.items.append((path, item))

    def uint(self, path, n):
        self.put(path, vf.Lit(U, n))

    def sint(self, path, n):
        self.put(path, vf.Lit(S, n))

    def hexb(self, path, data):
        self.put(path, vf.Lit(HEX, bytes(data)))

    def text(self, path, data):
        self.put(path, vf.Lit(STR, bytes(data)))

    def sym(self, path, word):
        self.put(path, vf.Lit(SYM, word))

    def bits(self, path, members):
        self.put(path, vf.Lit(SET, tuple(sorted(members))))


# ---- the context ---------------------------------------------------------------------------------------------------


class Context:
    def __init__(self):
        self.reset()

    def reset(self):
        self.limits = {}
        self.level = 1
        self.classes = {}
        self.tables = {}
        self.baselines = {}
        self.base = None

    def codec_ctx(self, base=None):
        """The codec's ctx: `base` (or the start rows given by `start`) as ctx["base"], the player record also at 0."""
        ctx = {
            "limits": dict(self.limits),
            "level": self.level,
            "classes": self.classes,
            "tables": self.tables,
            "baselines": self.baselines,
        }
        base = self.base if base is None else base
        if base is not None:
            ctx["base"] = dict(base)
            if "player" in base:
                ctx["base"][0] = base["player"]  # the codec's key for the base's player record
        return ctx


CTX = Context()


def set_start(params):
    """`start`: the start rows of a snapshot, as the codec's ctx["base"] (the player record under "player")."""
    tree = unflatten(params)
    if not tree:
        CTX.base = None
        return
    base = {}
    if "player" in tree:
        base["player"] = (need(tree["player"], "class"), row_of(tree["player"]))
    for entity, sub in tree.get("entity", {}).items():
        base[int(entity)] = (need(sub, "class"), row_of(sub))
    CTX.base = base


def row_of(node):
    """The fields of a node of the tree (not its class) as the codec's row, keyed by the field names as bytes."""
    return {name.encode(): value_of(v) for name, v in node.items() if name != "class"}


# ---- primitives ----------------------------------------------------------------------------------------------------

PRIMITIVES = {
    "varint": (k.dec_varint, k.enc_varint, Out.uint),
    "zigzag": (k.dec_zigzag, k.enc_zigzag, Out.sint),
    "bits": (k.dec_bits, k.enc_bits, Out.bits),
    "run": (k.dec_run, k.enc_run, Out.hexb),
    "string": (k.dec_string, k.enc_string, Out.text),
    "name": (k.dec_name, k.enc_name, Out.text),
}


def prim_decode(vtype, data):
    if vtype not in PRIMITIVES:
        raise Unsupported(vtype)
    read, _, put = PRIMITIVES[vtype]
    value, pos = read(data, 0)
    if pos != len(data):
        raise Malformed("the vector's bytes are one primitive")
    out = Out()
    put(out, "value", value)
    return out


def prim_encode(vtype, tree):
    if vtype not in PRIMITIVES:
        raise Unsupported(vtype)
    return PRIMITIVES[vtype][1](need(tree, "value"))


# ---- datagrams and messages ----------------------------------------------------------------------------------------


def datagram_decode(data, conn, sender):
    got = k.decode_datagram(data, conn, sender)
    head = got["header"]
    out = Out()
    out.uint("header/flags", head["flags"])
    out.uint("header/conn", head["connection_identifier"])  # the codec's key for conn
    out.uint("header/seq", head["sequence"])  # the codec's key for seq
    if "ack" in head:
        out.uint("header/ack", head["ack"])
        out.uint("header/ack_bits", head["ack_bits"])
        out.uint("header/ack_delay", head["ack_delay"])
    for i, msg in enumerate(got["messages"]):  # the codec's "name" is dropped
        out.uint(f"messages/{i}/type", msg["type"])
        out.hexb(f"messages/{i}/body", msg["body"])
        out.sym(f"messages/{i}/rule", msg["rule"])
    return out


def datagram_encode(tree):
    head = tree["header"]
    fields = {"flags": need(head, "flags"), "conn": need(head, "conn"), "sequence": need(head, "seq")}
    for key in ("ack", "ack_bits", "ack_delay"):
        if key in head:
            fields[key] = need(head, key)
    messages = [{"type": need(m, "type"), "body": opt(m, "body", b"")} for m in tree.get("messages", [])]
    return k.encode_datagram(fields, messages)


def message_decode(data, sender, place):
    if place is not None:
        kind, body, used = k.stream_next(data, CTX.limits.get("max_message", k.HELLO_DEFAULTS["max_message"]))
    else:
        pairs = k.split_messages(data)
        if len(pairs) != 1:
            raise Malformed("the vector's bytes are one message")
        (kind, body), used = pairs[0], len(data)
    if used != len(data):
        raise Malformed("the vector's bytes are one message")
    rule = k.message_rule(kind, place or "D", sender)
    if rule == "skip":
        raise k.Skip("skipped by its length")
    if rule == "refuse":
        raise k.ProtocolError("refused here")
    name = k.MESSAGE_NAMES[kind]
    if name in BODY_DECODE:
        BODY_DECODE[name](name, body, sender)
    out = Out()
    out.uint("type", kind)
    out.hexb("body", body)
    return out


# ---- connect text --------------------------------------------------------------------------------------------------


def connect_decode(vtype, data, tree):
    out = Out()
    if vtype == "request":
        word = k.connect_request_word(data)
        if word is None:
            out.put("word", vf.Lit(NONE, None))
        else:
            out.text("word", word)
            for i, version in enumerate(k.parse_connect_word(word)):
                out.uint(f"versions/{i}", version)
    elif vtype == "split":
        for i, arg in enumerate(k.split_arguments(data)):
            out.hexb(f"args/{i}", arg)
    elif vtype == "answer":
        sent = [value_of(v) for v in tree.get("sent", [])]
        verdict, version, conn = k.classify_answer(data, sent)
        for i, version_sent in enumerate(sent):
            out.uint(f"sent/{i}", version_sent)  # the answer repeats the versions the client sent
        out.sym("kind", {"protocol32": "p32"}.get(verdict, verdict))  # the codec's "protocol32"
        if verdict == "kpnp":
            out.uint("version", version)
            out.uint("conn", conn)  # the codec's conn is an integer, as the vectors write it
    else:
        raise Unsupported(f"connect {vtype}")
    return out


def connect_encode(vtype, tree):
    if vtype != "refusal":
        raise Unsupported(f"connect {vtype}")
    versions = [value_of(v) for v in tree.get("versions", [])]
    return k.build_refusal(need(tree, "text"), versions, need(tree, "request_len"))


# ---- stuffed text, game bytes, demos -------------------------------------------------------------------------------


def after_first_word(entry):
    """The text of a command after its first word, without the separators at either end (None: no further word)."""
    command = entry["command"]
    if len(entry["words"]) < 2:
        return None
    rest = command[k._split(command)[0][2] :]
    start, end = 0, len(rest)
    while start < end and k._is_sep(rest[start]):
        start += 1
    while end > start and k._is_sep(rest[end - 1]):
        end -= 1
    return rest[start:end]


def stuffed_decode(data):
    out = Out()
    for i, entry in enumerate(k.stuffed_commands(data)):
        action = {"discard": "discarded"}.get(entry["action"], entry["action"])  # the codec's "discard"
        out.sym(f"commands/{i}/action", action)
        out.text(f"commands/{i}/command", entry["words"][0])  # the vector's command is the first word
        arg = {"cmd": lambda e: e["text"], "play": after_first_word}.get(action, lambda _: None)(entry)
        if arg is None:
            out.put(f"commands/{i}/arg", vf.Lit(NONE, None))
        else:
            out.text(f"commands/{i}/arg", arg)
        for j, sound in enumerate(entry.get("sounds", [])):
            out.text(f"commands/{i}/sounds/{j}", sound)
    return out


def unit_decode(vtype, data):
    if vtype not in ("legacy", "gamedata"):
        raise Unsupported(f"unit {vtype}")
    verdict = k.unit_verdict(vtype, data)
    out = Out()
    out.hexb("unit", data)
    out.sym("verdict", verdict)
    return out


def demo_decode(data):
    records, ended = k.read_demo(data)
    out = Out()
    for i, rec in enumerate(records):
        out.uint(f"records/{i}/kind", rec["kind"])
        out.uint(f"records/{i}/time", rec["time"])
        out.hexb(f"records/{i}/body", rec["body"])
    out.sym("end", ended)  # the codec's end is "end", "cut" or "broken"
    return out


def demo_encode(tree):
    records = [
        {"kind": need(r, "kind"), "time": need(r, "time"), "body": need(r, "body")} for r in tree.get("records", [])
    ]
    return k.write_demo(records)


# ---- bodies without records ----------------------------------------------------------------------------------------


def is_read(name, pid, sender):
    """Whether the receiver reads parameter pid of a HELLO or PARAM (4.5, 4.6): the ids of the codec's table, but a
    client's own parameters are not read from a server's HELLO, and a PARAM reads two."""
    info = k._PARAMS.get(pid)
    if name == "PARAM":
        return pid in (3, 12)
    return info is not None and not (info[1] == "client" and sender == "server")


def hello_decode(name, data, sender):
    """HELLO and PARAM: the codec decides whether the body is accepted; the parameters are then given as the wire
    carried them, in the order of the body (vectors/README.md, Values: a rate below 2500 as sent, the base of a client's
    "ext" as sent, a parameter that the receiver ignores as sent, as `raw`), read from the codec's list of them."""
    ctx = CTX.codec_ctx()
    del ctx["level"]  # no level: a server's snap_usec is not rounded to ticks
    k.decode_body(name, data, ctx, sender)
    out = Out()
    present = set()
    for i, (pid, value) in enumerate(k._read_params(data)):
        prefix = f"params/{i}/"
        out.uint(prefix + "id", pid)
        if not is_read(name, pid, sender):
            out.hexb(prefix + "raw", value)
            continue
        present.add(pid)
        kind = k._PARAMS[pid][2]
        if kind == "ext":
            ext = k._dec_ext(value)
            out.uint(prefix + "base", ext["base"])
            out.text(prefix + "name", ext["name"])
            out.hexb(prefix + "data", ext["data"])
            out.uint(prefix + "name_ok", 1 if k.is_ext_name(ext["name"]) else 0)
        elif kind == "varints":
            r = k._R(value)
            j = 0
            while not r.eof():
                out.uint(f"{prefix}values/{j}", r.varint())
                j += 1
        elif kind == "text":
            out.text(prefix + "text", value)
        else:
            out.uint(prefix + "value", k.dec_varint(value, 0)[0])
    out.bits("present", present)
    return out


def hello_encode(name, tree):
    value, unknown = {}, []
    for param in tree.get("params", []):
        pid = need(param, "id")
        if "raw" in param:
            unknown.append((pid, need(param, "raw")))
            continue
        pname = k._PARAMS[pid][0]
        if "base" in param:
            value.setdefault(pname, []).append(
                {"base": need(param, "base"), "name": need(param, "name"), "data": opt(param, "data", b"")}
            )
        elif "values" in param:
            value[pname] = [value_of(v) for v in param["values"]]
        elif "text" in param:
            value[pname] = need(param, "text")
        else:
            value[pname] = need(param, "value")
    if unknown:
        value["unknown"] = unknown
    return k.encode_body(name, value, CTX.codec_ctx())


def simple_decode(fields):
    """A decoder whose paths are the codec's keys, typed by `fields`: {key: (path, kind)}."""

    def decode(name, data, sender):
        ctx = CTX.codec_ctx()
        if name == "LEVEL":
            del ctx["level"]  # a LEVEL body is read as the first LEVEL of a connection (vectors/README.md)
        got = k.decode_body(name, data, ctx, sender)
        if name == "CLOSE":
            # the codec cuts the text to the 255 bytes shown; the wire text follows a well-formed reason, and with
            # none the codec reads reason 1 and no text (5.6)
            with contextlib.suppress(k.ProtocolError):
                got["text"] = data[k.dec_varint(data, 0)[1] :]
        out = Out()
        for key, (path, kind) in fields.items():
            if key in got:
                {"u": out.uint, "s": out.text, "h": out.hexb}[kind](path, got[key])
        return out

    return decode


def simple_encode(fields):
    def encode(name, tree):
        value = {key: opt(tree, path) for key, (path, _) in fields.items()}
        return k.encode_body(name, {key: v for key, v in value.items() if v is not None}, CTX.codec_ctx())

    return encode


SIMPLE = {
    "CLOSE": {"reason": ("reason", "u"), "text": ("text", "s")},
    "COMMAND": {"after": ("after", "u"), "text": ("text", "s")},
    "USERINFO": {"userinfo": ("text", "s")},
    "STREAM": {"stream": ("stream", "u"), "offset": ("offset", "u"), "data": ("data", "h")},
    "LEVEL": {
        "serial": ("serial", "u"),
        "flags": ("flags", "u"),
        "tick_usec": ("tick_usec", "u"),
        "player": ("player", "u"),
        "game": ("game", "s"),
        "map": ("map", "s"),
        "title": ("title", "s"),
        "movement": ("movement", "s"),
        "move_id": ("move_id", "h"),
    },
    "TABLEDEF": {
        "table": ("table", "u"),
        "name": ("name", "s"),
        "entries": ("entries", "u"),
        "length": ("length", "u"),
    },
    "TABLESET": {"table": ("table", "u"), "index": ("index", "u"), "value": ("value", "s")},
    "READY": {"serial": ("serial", "u")},
    "ENTER": {"serial": ("serial", "u")},
    "FILEREQ": {"serial": ("serial", "u"), "entry": ("entry", "u"), "offset": ("offset", "u")},
    "FILEDATA": {
        "serial": ("serial", "u"),
        "entry": ("entry", "u"),
        "offset": ("offset", "u"),
        "status": ("status", "u"),
        "data": ("data", "h"),
    },
    "LEGACY": {"level": ("level", "u"), "data": ("messages", "h")},
}


def classdef_decode(name, data, sender):
    got = k.decode_body(name, data, CTX.codec_ctx(), sender)
    out = Out()
    out.uint("class", got["class"])
    out.uint("kind", got["kind"])
    out.text("name", got["name"])
    out.uint("rate", got["rate"])
    for i, f in enumerate(got["fields"]):
        out.text(f"fields/{i}/name", f["name"])
        for key in ("form", "enc", "param", "flags"):
            out.uint(f"fields/{i}/{key}", f[key])
    if got["kind"] in (3, 5):  # Sections 9.1 and 9.5 state the bound; for the other kinds the vectors give none
        bound = k.record_max_size(got)
        if bound is None:
            out.put("max_record", vf.Lit(NONE, None))  # Section 9.1 gives no bound for this class
        else:
            out.uint("max_record", bound)
    return out


def classdef_encode(name, tree):
    fields = [{key: need(f, key) for key in ("name", "form", "enc", "param", "flags")} for f in tree.get("fields", [])]
    value = {key: need(tree, key) for key in ("class", "kind", "name", "rate")}
    value["fields"] = fields
    return k.encode_body(name, value, CTX.codec_ctx())


def manifest_decode(name, data, sender):
    got = k.decode_body(name, data, CTX.codec_ctx(), sender)
    out = Out()
    out.uint("count", got["count"])
    for i, e in enumerate(got["entries"]):
        out.text(f"entries/{i}/path", e["path"])
        out.uint(f"entries/{i}/size", e["size"])
        out.hexb(f"entries/{i}/hash", e["hash"])
        out.uint(f"entries/{i}/flags", e["flags"])
    return out


def manifest_encode(name, tree):
    entries = [{key: need(e, key) for key in ("path", "size", "hash", "flags")} for e in tree.get("entries", [])]
    return k.encode_body(name, {"entries": entries}, CTX.codec_ctx())


def gamedata_decode(name, data, sender):
    got = k.decode_body(name, data, CTX.codec_ctx(), sender)
    out = Out()
    out.uint("level", got["level"])
    for i, item in enumerate(got["items"]):
        kind, value = item["kind"], item["value"]
        out.uint(f"items/{i}/kind", kind)
        if kind in (1, 2, 3):
            out.sint(f"items/{i}/value", value)
        elif kind == 4:
            out.put(f"items/{i}/value", f32_lit(value))
        elif kind == 5:
            out.text(f"items/{i}/value", value)
        elif kind == 6:
            for j, coordinate in enumerate(value):
                out.sint(f"items/{i}/pos/{j}", coordinate)
        else:
            out.uint(f"items/{i}/value", value)
    return out


def gamedata_encode(name, tree):
    items = []
    for item in tree.get("items", []):
        kind = need(item, "kind")
        value = [value_of(p) for p in item["pos"]] if kind == 6 else need(item, "value")
        items.append({"kind": kind, "value": value})
    return k.encode_body(name, {"level": need(tree, "level"), "items": items}, CTX.codec_ctx())


# ---- records -------------------------------------------------------------------------------------------------------


def put_value(out, path, f, value):
    if f["form"] == 0:
        (out.sint if f["enc"] in (1, 2, 3) else out.uint)(path, value)  # a signed encoding gives a signed number
    elif f["form"] == 1:
        out.put(path, f32_lit(value))
    else:
        out.hexb(path, value)


def start_row(cls, kind, held):
    """The row a record starts from, with the registry defaults added, as the codec compares it."""
    return k._full_row(cls, kind, k._start_row(cls, kind, held))


def record_out(out, prefix, rec, cls, kind, start):
    """One record of the codec -> paths. The row lists the fields that differ from the record's start."""
    tag = {"before": "previous"}.get(rec.get("start"), rec.get("start"))  # the codec's "before"
    if kind == 3 and tag == "zero":
        tag = "default"  # an event record starts from its class's default row (the codec says zero)
    out.bits(prefix + "head", rec["head"])
    for key in ("step", "entity", "ref", "cmd"):
        if key in rec:
            out.uint(prefix + key, rec[key])
    if rec["head"] == {0}:
        return
    if rec.get("class") is not None:
        out.uint(prefix + "class", rec["class"])
    if "start" not in rec:
        return
    out.sym(prefix + "start", tag)
    fields = {f["name"]: f for f in cls["fields"] if k._enc_defined(f["form"], f["enc"])}  # unknown: in neither
    for name, wire in rec["sent"].items():
        if name in fields:
            put_value(out, f"{prefix}sent/{name.decode()}", fields[name], wire)
    for name, value in rec["row"].items():
        if name in fields and start.get(name) != value:
            put_value(out, f"{prefix}row/{name.decode()}", fields[name], value)


def snap_decode(name, data, sender, base=None):
    ctx = CTX.codec_ctx(base)
    got = k.decode_body(name, data, ctx, sender)
    out = Out()
    for key in ("level", "number", "base", "tick", "pf"):
        out.uint(key, got[key])
    if "input" in got:
        out.uint("input", got["input"])
    held_rows = ctx.get("base") or {}
    if "player" in got:
        rec = got["player"]
        if rec.get("class") is None:
            out.bits("player/head", rec["head"])
            out.sym("player/start", rec["start"])
        else:
            cls = CTX.classes[rec["class"]]
            held = k._pair(held_rows.get("player")) if rec["start"] == "base" else None
            record_out(out, "player/", rec, cls, 2, start_row(cls, 2, held and held[1]))
        out.hexb("vis", got["vis"])
    for i, rec in enumerate(got["records"]):
        prefix = f"entities/{i}/"
        if "class" not in rec:
            record_out(out, prefix, rec, None, 1, {})
            continue
        cls = CTX.classes[rec["class"]]
        held = None
        if rec["start"] == "base":
            held = k._pair(held_rows.get(rec["entity"]))
        elif rec["start"] == "baseline":
            held = k._pair(CTX.baselines.get(rec["entity"]))
        record_out(out, prefix, rec, cls, 1, start_row(cls, 1, held and held[1]))
    return out


def list_decode(key, kind):
    def decode(name, data, sender):
        got = k.decode_body(name, data, CTX.codec_ctx(), sender)
        out = Out()
        out.uint("level", got["level"])
        for field in ("tick", "after", "snap", "newest", "count"):
            if field in got:
                out.uint(field, got[field])
        previous = None
        for i, rec in enumerate(got[key]):
            cls = CTX.classes[rec["class"]]
            record_out(out, f"{key}/{i}/", rec, cls, kind, start_row(cls, kind, previous))  # a command: the one before
            previous = rec["row"] if kind == 4 else None
        return out

    return decode


def baseline_decode(name, data, sender):
    got = k.decode_body(name, data, CTX.codec_ctx(), sender)
    cls = CTX.classes[got["class"]]
    out = Out()
    out.uint("entity", got["entity"])
    record_out(out, "", {key: v for key, v in got.items() if key != "entity"}, cls, 1, start_row(cls, 1, None))
    return out


def record_in(tree):
    """A record of the request -> the codec's record: head, ref, cmd, step, class, entity and the row."""
    rec = {key: need(tree, key) for key in ("head", "ref", "cmd", "step", "class", "entity") if key in tree}
    rec["row"] = {name.encode(): value_of(v) for name, v in (tree.get("row") or {}).items()}
    return rec


def snap_encode(name, tree):
    value = {key: need(tree, key) for key in ("level", "number", "base", "tick", "pf")}
    for key in ("input", "vis"):
        if key in tree:
            value[key] = need(tree, key)
    if "player" in tree:
        value["player"] = record_in(tree["player"])
    value["records"] = [record_in(r) for r in tree.get("entities", [])]
    return k.encode_body(name, value, CTX.codec_ctx())


def list_encode(key, fields):
    def encode(name, tree):
        value = {f: need(tree, f) for f in fields if f in tree}
        value["commands" if name == "INPUT" else "records"] = [record_in(r) for r in tree.get(key, [])]
        return k.encode_body(name, value, CTX.codec_ctx())

    return encode


def baseline_encode(name, tree):
    return k.encode_body(name, record_in(tree), CTX.codec_ctx())


BODY_DECODE = {
    **{name: simple_decode(fields) for name, fields in SIMPLE.items()},
    "HELLO": hello_decode,
    "PARAM": hello_decode,
    "CLASSDEF": classdef_decode,
    "MANIFEST": manifest_decode,
    "GAMEDATA": gamedata_decode,
    "SNAP": snap_decode,
    "EVENT": list_decode("records", 3),
    "CEVENT": list_decode("records", 5),
    "INPUT": list_decode("commands", 4),
    "BASELINE": baseline_decode,
}
BODY_ENCODE = {
    **{name: simple_encode(fields) for name, fields in SIMPLE.items()},
    "HELLO": hello_encode,
    "PARAM": hello_encode,
    "CLASSDEF": classdef_encode,
    "MANIFEST": manifest_encode,
    "GAMEDATA": gamedata_encode,
    "SNAP": snap_encode,
    "EVENT": list_encode("records", ("level", "tick")),
    "CEVENT": list_encode("records", ("level", "after")),
    "INPUT": list_encode("commands", ("level", "snap", "newest")),
    "BASELINE": baseline_encode,
}


# ---- a record on its own: the codec reads it inside the body that holds it -----------------------------------------


def start_of_record(tree):
    """A record vector's start block (prev, start_class, start/<field>) -> (prev, start class, the start row)."""
    return (opt(tree, "prev", 0), opt(tree, "start_class"), row_of(tree.get("start") or {}))


def strip(out, prefix):
    kept = Out()
    for path, item in out.items:
        if path.startswith(prefix):
            kept.put(path[len(prefix) :], item)
    return kept


def held_rows(key, number, row):
    """The base of a record read on its own: the start rows the vector gives; start_class "none" (or none given: the
    record has a "ref") is a base that does not hold the entity or the player (vectors/README.md)."""
    return {} if number is None else {key: (number, row)}


def before_entity(prev, number):
    """An entity record is read and written by the codec as the first of its part, so that its entity number is its
    step.  The record vector's `prev` (the entity number of the record before it) is given to the codec as a record
    of the part in front of it: a removal of entity `prev`, which the base holds.  -> (that record's bytes, the base
    rows to add, the records to write before); all empty without a `prev` (vectors/README.md, record vectors)."""
    if not prev:
        return b"", {}, []
    classes = [n for n, c in CTX.classes.items() if c["kind"] == 1]
    held = {prev: (number if number is not None else min(classes), {})} if classes else {}
    return k.enc_varint(prev) + k.enc_bits({0}), held, [{"entity": prev, "head": {0}}]


def part_head(level, pf, base=1):
    return b"".join(k.enc_varint(n) for n in (level, 2 if base else 1, base, 0, pf))  # level, number, base, tick, pf


def record_decode(vtype, data, tree):
    prev, number, row = start_of_record(tree)
    level = CTX.level
    if vtype == "baseline":
        return baseline_decode("BASELINE", data, "server")
    if vtype in ("entity", "player"):
        key = k.dec_varint(data, 0)[0] + prev if vtype == "entity" else "player"
        held = held_rows(key, number, row)
        if vtype == "entity":
            lead, rows, _ = before_entity(prev, number)
            held = {**rows, **held}
            body = part_head(level, 3) + lead + data  # part 1, the last: no player record
            prefix = "entities/1/" if lead else "entities/0/"
        else:  # "none" for a player record: a snapshot with no base (vectors/README.md)
            body = part_head(level, 1, 0 if number is None else 1) + k.enc_varint(0) + data + k.enc_varint(0)
            prefix = "player/"
        out = Out()
        for path, item in strip(snap_decode("SNAP", body, "server", held), prefix).items:
            out.put(path, item)
        return out
    if vtype in ("event", "cevent"):
        name, sender = ("EVENT", "server") if vtype == "event" else ("CEVENT", "client")
        body = k.enc_varint(level) + k.enc_varint(0) + data
        return strip(BODY_DECODE[name](name, body, sender), "records/0/")
    if vtype == "command":
        cls = k._input_class(CTX.codec_ctx())
        before, count = b"", 1
        if row and cls is not None:  # the previous command, written as a first command with the start values
            bits, values = k._write_values(cls, 4, {"row": row}, k._start_row(cls, 4, None))
            before, count = k.enc_bits(bits) + values, 2
        body = b"".join(k.enc_varint(n) for n in (level, 0, count, count)) + before + data
        return strip(BODY_DECODE["INPUT"]("INPUT", body, "client"), f"commands/{count - 1}/")
    raise Unsupported(f"record {vtype}")


def record_encode(vtype, tree):
    if vtype == "baseline":
        return baseline_encode("BASELINE", tree)
    prev, number, row = start_of_record(tree)
    level = CTX.level
    ctx = CTX.codec_ctx()
    rec = record_in(tree)
    if vtype in ("entity", "player"):
        key = prev + rec.get("step", 0) if vtype == "entity" else "player"
        lead, rows, before = before_entity(prev, number) if vtype == "entity" else (b"", {}, [])
        ctx = CTX.codec_ctx({**rows, **held_rows(key, number, row)})
        value = {"level": level, "number": 2, "base": 1, "tick": 0, "pf": 3 if vtype == "entity" else 1}
        if vtype == "entity":
            rec = {**rec, "entity": key}
            body = k.encode_body("SNAP", {**value, "records": [*before, rec]}, ctx)
            return body[len(part_head(level, 3)) + len(lead) :]
        if number is None:
            value.update(number=1, base=0)
        body = k.encode_body("SNAP", {**value, "input": 0, "vis": b"", "player": rec, "records": []}, ctx)
        return body[len(part_head(level, 1)) + 1 : -1]
    if vtype in ("event", "cevent"):
        name = "EVENT" if vtype == "event" else "CEVENT"
        body = k.encode_body(name, {"level": level, "tick": 0, "after": 0, "records": [rec]}, ctx)
        return body[len(k.enc_varint(level)) + 1 :]
    if vtype == "command":
        commands = [{"row": row}, rec] if row and k._input_class(ctx) is not None else [rec]
        full = k.encode_body("INPUT", {"level": level, "commands": commands}, ctx)
        if len(commands) == 1:
            return full[len(k.enc_varint(level)) + 3 :]
        return full[len(k.encode_body("INPUT", {"level": level, "commands": commands[:1]}, ctx)) :]
    raise Unsupported(f"record {vtype}")


# ---- the operations ------------------------------------------------------------------------------------------------


class Request:
    def __init__(self, head, params):
        words = head.split(" ")[1:]
        self.op = words[0]
        self.words = [w for w in words[1:] if "=" not in w]
        self.opts = dict(w.split("=", 1) for w in words[1:] if "=" in w)
        self.params = params
        self.tree = unflatten(params)

    @property
    def kind(self):
        return self.words[0] if self.words else None

    @property
    def type(self):
        return self.words[1] if len(self.words) > 1 else None

    def data(self):
        if "bytes" not in self.params:
            raise Malformed("the request has no bytes")
        return self.params["bytes"].val


def do_decode(req):
    data = req.data()
    kind, vtype = req.kind, req.type
    if kind == "value":
        return prim_decode(vtype, data)
    if kind == "datagram":
        conn = req.params.get("conn")
        return datagram_decode(data, conn.val if conn is not None else None, req.opts.get("from"))
    if kind == "message":
        return message_decode(data, req.opts.get("from"), req.opts.get("in"))
    if kind == "connect":
        return connect_decode(vtype, data, req.tree)
    if kind == "stuffed":
        return stuffed_decode(data)
    if kind == "unit":
        return unit_decode(vtype, data)
    if kind == "demo":
        return demo_decode(data)
    if kind == "body":
        if vtype not in BODY_DECODE:
            raise Unsupported(vtype)
        return BODY_DECODE[vtype](vtype, data, req.opts.get("from"))
    if kind == "record":
        return record_decode(vtype, data, req.tree)
    raise Unsupported(f"decode {kind}")


def do_encode(req):
    kind, vtype, tree = req.kind, req.type, req.tree
    if kind == "value":
        return prim_encode(vtype, tree)
    if kind == "datagram":
        return datagram_encode(tree)
    if kind == "message":
        return k.frame(need(tree, "type"), opt(tree, "body", b""))
    if kind == "connect":
        return connect_encode(vtype, tree)
    if kind == "demo":
        return demo_encode(tree)
    if kind == "body":
        if vtype not in BODY_ENCODE:
            raise Unsupported(vtype)
        return BODY_ENCODE[vtype](vtype, tree)
    if kind == "record":
        return record_encode(vtype, tree)
    raise Unsupported(f"encode {kind}")


def do_declare(req):
    if req.kind not in ("CLASSDEF", "TABLEDEF", "TABLESET", "BASELINE"):
        raise Unsupported(req.kind)
    value = k.decode_body(req.kind, req.data(), CTX.codec_ctx(), "server")
    ctx = {"classes": CTX.classes, "tables": CTX.tables, "baselines": CTX.baselines}
    k.ctx_apply(ctx, req.kind, value)


# ---- the pipe ------------------------------------------------------------------------------------------------------


def answer(status, items=()):
    text = status + "\n" + "".join(f"{path} = {vf.format_literal(item)}\n" for path, item in items) + "end\n"
    sys.stdout.buffer.write(text.encode("latin-1"))
    sys.stdout.buffer.flush()  # the driver waits for "end": always flush


def outcome_of(err):
    if isinstance(err, k.Discard):
        return "discard"
    if isinstance(err, k.ProtocolError):
        return f"close {err.reason}"
    return {k.Wait: "wait", k.Ignore: "ignore", k.Skip: "skip"}[type(err)]


def clean(err):
    return re.sub(r"[^ -~]", "?", f"{type(err).__name__}: {err}")


def handle(req):
    """Answers one request."""
    if req.op == "hello":
        return answer("ok", [("testee", vf.Lit(STR, b"kpnp_x09")), ("draft", vf.Lit(STR, DRAFT.encode()))])
    try:
        if req.op == "reset":
            CTX.reset()
        elif req.op == "limits":
            CTX.limits = {path: item.val for path, item in req.params.items()}
        elif req.op == "level":
            CTX.level = req.params["serial"].val
        elif req.op == "start":
            set_start(req.params)
        elif req.op == "declare":
            do_declare(req)
        elif req.op == "decode":
            return answer("ok", do_decode(req).items)
        elif req.op == "encode":
            data = do_encode(req)
            return answer("ok", [] if data is None else [("bytes", vf.Lit(HEX, data))])  # None: nothing is sent
        else:
            return answer("error unknown op")
        return answer("ok")
    except (Unsupported, NotImplementedError):
        return answer("unsupported")
    except OUTCOMES as err:
        return answer(f"error {clean(err)}" if req.op == "encode" else f"reject {outcome_of(err)}")
    except ValueError as err:
        return answer(f"error {clean(err)}" if req.op == "encode" else "unsupported")  # a decoder's ValueError
    except Exception as err:  # anything else is a fault of the adapter or the codec, never pending
        return answer(f"error {clean(err)}")


def serve():
    stdin = sys.stdin.buffer
    while True:
        first = stdin.readline()
        if not first:
            return
        head = first.decode("latin-1").rstrip("\r\n")
        params = {}
        while True:
            line = stdin.readline().decode("latin-1").rstrip("\r\n")
            if line in ("end", ""):
                break
            path, _, text = line.partition(" = ")
            params[path] = vf.parse_literal(text)
        handle(Request(head, params))


if __name__ == "__main__":
    serve()
