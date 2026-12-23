# SPDX-License-Identifier: GPL-2.0-or-later
"""Model check for libkpnp: the structure rules R0 to R9 and the licence lines, read from tools/model.json.

    python tools/check_model.py ROOT [--json OUT] [--model FILE]

Per file under the scan roots (lines joined where they end in a backslash, then comments and string literals
removed):

  R0    a .c or .h file that no component of the model lists
  R1    an include that points up a level, or sideways without a listed pair
  R2    a port, hidden allocation, clock, console or file call (also as (f)(...), = f, &f or named in a macro
        body), a header of one of those, or mutable static state (every declarator of a declaration; an extern
        with an initialiser; a non-const static written in a macro body)
  R3    a name from the older protocol's engine code
  R4    an include that is neither a standard header, a public header nor a header under src/; an include whose
        operand is not a literal <...> or "..." (a macro); in a public header, any include but kpnp/... and the
        standard headers
  R6    a public struct (nested named structs too) whose first member is not "uint32_t size" (value types are
        listed in the model); a value type of the model that a header under src/ declares (value types are
        public). A value type no header declares yet is listed, not a finding
  R9    an include whose path is spelled with other upper and lower case than the file on disk (a build on a
        case-insensitive file system finds it, a case-sensitive one does not: no build here may depend on that)
  SPDX  a tracked file whose name ends in an entry of "spdx_scan" (less the prefixes of "spdx_exempt") and whose
        first three lines lack the licence the model gives its path
  R8    an id or term of the private notes in a tracked file (every file "git ls-files" gives under the root,
        less binary files and the paths of "local_refs.exempt"): the patterns are LOCAL_REF_RULES below. A hit
        is a finding at its line. An entry of "local_refs.allowed" (file, text, reason) excuses one text in one
        file; an allowed entry that matches nothing, or an exempt path that is not a tracked file, is an R8
        finding (stale) at the entry's line in the model. R8 checks ids and terms only: local paths and the
        names of private note files are the local commit guard's to refuse, so that this file does not list
        them

Levels: a file's level is its component's, except that a public header's level is the one "public_headers" gives
it; that level governs what the header may include and who may include it. The level of the component that lists
the public headers ("api") is only there for R0. A file maps to a component only by being listed (or matched by
a listed pattern); the model is checked when it is loaded, and a broken one stops the run with a message.

R5 (call sites of a decoder outside the component that defines it, for decoders defined by a codec component or
by one the model marks "r5_definer") and R7 (bare integer parameters outside the components and headers the model
exempts, brace-initialised checked strings) are printed as lists for review and do not change the exit status.
R7 skips the constructors (kpnp_<stem>_of and kpnp_<stem>_of_ms returning the value type whose stem that is; the
stem is the type's name less kpnp_, or the one "value_type_stems" gives) and the model's "r7_reviewed" entries
(function, param, reason), which are printed with their reasons; a reviewed entry that matches nothing is an R7
finding (stale), at the entry's line in the model. A file the model lists but that does not exist yet is not a
finding. Exit status 1 on any finding. Standard library only.

Fragments: every tools/model.d/*.json beside the model (taken in name order) adds to one component the model
already names: {"component": id, "files": [...], "r7_reviewed": [...]}, nothing else. A fragment is named for the
area of work it serves, not for its component, so a component may have several. Levels, components, public headers
and sideways pairs stay in model.json; a fragment that names any other key, or a component the model does not
name, stops the run as a broken model does. The files and entries it adds are checked with the model's own (a file
listed twice, a reviewed pair listed twice), and a stale reviewed entry is reported at its line in its fragment.
"""

import argparse
import fnmatch
import json
import os
import posixpath
import re
import subprocess
import sys
from collections import defaultdict, namedtuple

Finding = namedtuple("Finding", "rule file line message")
Tok = namedtuple("Tok", "text line idx")
Func = namedtuple("Func", "name line idx params ret api")  # ret: the words of the return type; api: KPNP_API
Struct = namedtuple("Struct", "tag typedef line first")
Scan = namedtuple("Scan", "objects funcs structs typedefs")  # objects: (line, message); typedefs: (line, name)
Views = namedtuple("Views", "includes bad_includes defines parse rule")

# fmt: off
HEAP_CALLS = ("malloc", "calloc", "realloc", "free", "aligned_alloc", "_aligned_malloc", "strdup", "_strdup")
SIDE_EFFECT_CALLS = (
    "time", "clock", "gettimeofday", "clock_gettime", "QueryPerformanceCounter", "GetTickCount", "GetTickCount64",
    "timeGetTime", "rand", "srand", "printf", "fprintf", "puts", "fopen", "getenv", "abort", "exit", "longjmp",
    "setjmp",
)
BANNED_INCLUDES = ("time.h", "stdio.h", "setjmp.h", "threads.h", "pthread.h", "windows.h")
CHECKED_STRINGS = ("kpnp_name", "kpnp_ext_name", "kpnp_gamedir", "kpnp_manifest_path", "kpnp_path")
KEYWORDS = frozenset((
    "auto", "break", "case", "char", "const", "continue", "default", "do", "double", "else", "enum", "extern", "float",
    "for", "goto", "if", "inline", "int", "long", "register", "restrict", "return", "short", "signed", "sizeof",
    "static", "struct", "switch", "typedef", "union", "unsigned", "void", "volatile", "while", "_Bool", "_Complex",
    "_Static_assert", "_Thread_local", "_Alignas",
))
INT_WORDS = frozenset((
    "int", "unsigned", "signed", "short", "long", "char", "uint8_t", "uint16_t", "uint32_t", "uint64_t", "int8_t",
    "int16_t", "int32_t", "int64_t",
))
# fmt: on
R3_RE = re.compile(r"\b(?:(?:svc|clc)_\w+|MSG_(?:Read|Write|Begin)\w*|[Nn]etchan\w*|q_shared|qcommon|configstrings?)\b")
_CHECKED = "|".join(CHECKED_STRINGS)
BRACE_INIT_RE = re.compile(r"\b(?:" + _CHECKED + r")\b[^;=(){}]*=\s*\{|\(\s*(?:" + _CHECKED + r")\s*\)\s*\{")
STEM_RE = re.compile(r"[a-z0-9_]+")
R5_NAME_RE = re.compile(r"^kpnp_\w+_(?:decode|parse|read|check|next)$")
INCLUDE_RE = re.compile(r"^\s*#\s*(?:include|include_next|import)\b\s*(.*)$")
INCLUDE_OPERAND_RE = re.compile(r'<([^<>"\n]+)>|"([^"\n]+)"')
DEFINE_RE = re.compile(r"^\s*#\s*define\s+[A-Za-z_]\w*(?:\([^)]*\))?(.*)$")
TOKEN_RE = re.compile(r"\"\"|''|[A-Za-z_]\w*|\d[\w.]*|->|\.\.\.|\S")
LITERAL_RE = re.compile(r"\"(?:\\.|[^\"\\\n])*\"|'(?:\\.|[^'\\\n])*'")
SPDX_RE = re.compile(r"SPDX-License-Identifier:\s*([A-Za-z0-9.+-]+)")
# R8: the ids and terms of the private notes (the commit guard, kept locally, refuses local paths and the names of
# private note files). Each pattern is written whole; this file and its tests are exempt by path in the model.
# Lookarounds keep the ids out of longer words, hex strings, versions and spaced hex dumps ("0xD1", "D1D2", "S-box",
# "S-100", "A7 C2 D1 5E"). S-n and Dn are matched in capitals only: d1 and d2 are common C names, and s-1 is a unit.
# Milestone names (M0 to M9) are not matched: they collide with product and register names.
LOCAL_REF_RULES = (
    ("gap-register id", re.compile(r"\bGAP-\d+\b", re.I)),
    ("gap-register id", re.compile(r"(?<![\w.-])(?<!(?i:\b(?:sha|aes|des) ))S-\d{1,2}(?![\w-]|\.\d)")),
    ("design-decision id", re.compile(r"(?<![\w.-])(?<!\b[0-9A-Fa-f]{2} )D[1-8](?!\w|-\d|\.\d| [0-9A-Fa-f]{2}\b)")),
    ("plan reference", re.compile(r"\bWP[ -]?\d+\.\d+[a-z]?\b", re.I)),
    ("plan reference", re.compile(r"\bwork[ -]packages?\b", re.I)),
    ("plan reference", re.compile(r"\brevision\s+\d+\b", re.I)),
    ("plan reference", re.compile(r"\bplan(?:['\u2019]s)?\s+revision\b|\brevision\s+of\s+the\s+plan\b", re.I)),
    ("stage or pass label", re.compile(r"\bstages?[- ]\d+\b", re.I)),
    ("stage or pass label", re.compile(r"\bblind[- ]\d+\b", re.I)),
    ("stage or pass label", re.compile(r"\bgate[- ]?\d+\.\d+\b", re.I)),
)
TAG_WORDS = ("struct", "union", "enum")
ATTRIBUTES = ("__attribute__", "__declspec", "_Alignas", "alignas")
FUNC_FOLLOWERS = (None, ";", ",", "{", "{}")
NOT_RETURN_TYPE = ("static", "inline", "extern", "const", "KPNP_API")
API_MARK = "KPNP_API"
RULES = ("R0", "R1", "R2", "R3", "R4", "R5", "R6", "R7", "R8", "R9")  # the structure rules this check knows


class Model:
    """tools/model.json with the lookups the rules need. Validated when loaded (validate_model)."""

    def __init__(self, data, path="model.json", text="", reviewed_in=None):
        self.data = data
        self.path = path
        self.text = text
        self.reviewed_in = reviewed_in or {}  # (function, param) -> (path, text) of the fragment that lists it
        self.levels = {int(k): v for k, v in data["levels"].items()}
        self.components = {c["id"]: c for c in data["components"]}
        self.exact = {}
        self.globs = []
        for comp in data["components"]:
            for path in comp["files"]:
                if is_glob(path):
                    self.globs.append((path, comp["id"]))
                else:
                    self.exact[path] = comp["id"]
        self.public = data["public_headers"]
        self.sideways = {tuple(pair) for pair in data["allowed_sideways"]}
        self.value_types = set(data["value_types"])
        stems = data["value_type_stems"]
        self.constructors = {}  # constructor name -> the value type it returns
        for vt in self.value_types:
            stem = stems.get(vt, default_stem(vt))
            self.constructors[f"kpnp_{stem}_of"] = vt
            self.constructors[f"kpnp_{stem}_of_ms"] = vt
        self.reviewed = {(e["function"], e["param"]): e["reason"] for e in data["r7_reviewed"]}
        self.std_includes = set(data["std_includes"])
        self.r7_exempt_headers = data["r7_exempt_headers"]

    def component_of(self, path):
        if path in self.exact:
            return self.exact[path]
        for pattern, comp in self.globs:
            if fnmatch.fnmatchcase(path, pattern):
                return comp
        return None

    def public_level(self, path):
        for pattern, level in self.public.items():
            if fnmatch.fnmatchcase(path, pattern):
                return level
        return None

    def level_of(self, path):
        if path.startswith("include/"):
            level = self.public_level(path)
            if level is not None:
                return level
        comp = self.component_of(path)
        return self.components[comp]["level"] if comp else None

    def level_name(self, level):
        return f"level {level} ({self.levels[level]})"

    def flag(self, comp, name):
        return bool(comp) and bool(self.components[comp].get(name))

    def is_constructor(self, fn):
        """kpnp_<stem>_of or kpnp_<stem>_of_ms, returning the value type whose stem that is."""
        vt = self.constructors.get(fn.name)
        return vt is not None and fn.ret == (vt,)

    def entry_line(self, **fields):
        """The line of the model's text where the entry (an object) holding every key and value of fields begins
        (an r7_reviewed function and param; a local_refs file and text, or path); 1 when not found."""
        return entry_line_in(self.text, fields)

    def reviewed_at(self, function, param):
        """(path, line) of an r7_reviewed entry: in the fragment that lists it, else in the model."""
        path, text = self.reviewed_in.get((function, param), (self.path, self.text))
        return path, entry_line_in(text, {"function": function, "param": param})

    def r7_exempt(self, path, comp):
        if self.flag(comp, "codec") or self.flag(comp, "r7_exempt"):
            return True
        return any(fnmatch.fnmatchcase(path, pattern) for pattern in self.r7_exempt_headers)


def entry_line_in(text, fields):
    """The line of text where the JSON object holding every key and value of fields begins; 1 when not found."""
    first, *rest = (
        re.compile(re.escape(json.dumps(k)) + r"\s*:\s*" + re.escape(json.dumps(v))) for k, v in fields.items()
    )
    for match in first.finditer(text):
        start = max(text.rfind("{", 0, match.start()), 0)
        end = text.find("}", match.end())
        end = end if end >= 0 else len(text)
        if all(other.search(text, start, end) for other in rest):
            return text.count("\n", 0, match.start()) + 1
    return 1


def is_glob(path):
    return any(ch in path for ch in "*?[")


def default_stem(value_type):
    return value_type.removeprefix("kpnp_")


REQUIRED_KEYS = (
    "levels", "components", "public_headers", "allowed_sideways", "value_types", "value_type_stems", "r7_reviewed",
    "std_includes", "spdx", "spdx_scan", "spdx_exempt", "scan_roots", "r7_exempt_headers", "local_refs",
)  # fmt: skip


def validate_reviewed(reviewed):
    """The problems of r7_reviewed: a list of {function, param, reason}, each a non-empty string, no pair twice."""
    if not isinstance(reviewed, list):
        return ["r7_reviewed is not a list"]
    problems, seen = [], set()
    for n, entry in enumerate(reviewed):
        if not isinstance(entry, dict):
            problems.append(f"r7_reviewed entry {n} is not an object")
            continue
        label = f"r7_reviewed entry {n} ({entry.get('function')} / {entry.get('param')})"
        for key in ("function", "param", "reason"):
            value = entry.get(key)
            if not isinstance(value, str) or not value.strip():
                problems.append(f"{label}: needs a {key} (a non-empty string)")
        pair = (entry.get("function"), entry.get("param"))
        if all(isinstance(v, str) for v in pair):
            if pair in seen:
                problems.append(f"{label}: listed twice")
            seen.add(pair)
    return problems


def validate_stems(stems, value_types):
    """The problems of value_type_stems: value types mapped to stems of [a-z0-9_]+, every stem used once."""
    if not isinstance(value_types, list) or not all(isinstance(vt, str) for vt in value_types):
        return ["value_types is not a list of names"]
    if not isinstance(stems, dict):
        return ["value_type_stems is not an object"]
    problems = []
    for vt, stem in stems.items():
        if vt not in value_types:
            problems.append(f"value_type_stems names {vt}, which is not a value type")
        if not isinstance(stem, str) or not STEM_RE.fullmatch(stem):
            problems.append(f"value_type_stems gives {vt} the stem {stem!r}, which does not match [a-z0-9_]+")
    if problems:
        return problems
    users = defaultdict(list)
    for vt in value_types:
        users[stems.get(vt, default_stem(vt))].append(vt)
    for stem, vts in users.items():
        if len(vts) > 1:
            problems.append(f"the stem {stem} is used by {' and '.join(vts)}")
    for vt, stem in stems.items():
        for other in value_types:
            if other != vt and other in stems and default_stem(other) == stem:
                problems.append(f"value_type_stems gives {vt} the stem {stem}, the default stem of {other}")
    return problems


def validate_entries(entries, label, keys, unique):
    """The problems of a list of objects, each with a non-empty string under every key of keys, no two entries
    alike in the keys of unique."""
    if not isinstance(entries, list):
        return [f"{label} is not a list"]
    problems, seen = [], set()
    for n, entry in enumerate(entries):
        if not isinstance(entry, dict) or not all(isinstance(entry.get(k), str) and entry[k].strip() for k in keys):
            problems.append(f"{label} entry {n} lacks a non-empty {', '.join(keys)}")
            continue
        key = tuple(entry[k] for k in unique)
        if key in seen:
            problems.append(f"{label} entry {n} ({' / '.join(key)}) is listed twice")
        seen.add(key)
    return problems


def validate_local_refs(refs):
    """The problems of local_refs: exempt (a list of {path, reason}) and allowed (a list of {file, text, reason}),
    each value a non-empty string, no path and no (file, text) listed twice."""
    if not isinstance(refs, dict) or set(refs) != {"exempt", "allowed"}:
        return ["local_refs is not an object of exempt and allowed"]
    return [
        *validate_entries(refs["exempt"], "local_refs.exempt", ("path", "reason"), ("path",)),
        *validate_entries(refs["allowed"], "local_refs.allowed", ("file", "text", "reason"), ("file", "text")),
    ]


def validate_spdx_scan(names):
    """The problems of spdx_scan: a list of name endings (".c", "CMakeLists.txt"), each a non-empty string."""
    if not isinstance(names, list) or not names or not all(isinstance(n, str) and n for n in names):
        return ["spdx_scan is not a list of name endings"]
    return []


def validate_model(data):
    """The problems of a model, as sentences; an empty list when it is sound."""
    if not isinstance(data, dict):
        return ["the model is not a JSON object"]
    if data.get("schema") != 1:
        return [f"unsupported schema {data.get('schema')!r}"]
    missing = [key for key in REQUIRED_KEYS if key not in data]
    if missing:
        return ["missing key(s): " + ", ".join(missing)]
    problems = []
    levels = set()
    for key in data["levels"]:
        if not key.isdigit():
            problems.append(f"level {key!r} is not a number")
        else:
            levels.add(int(key))
    ids, owner = set(), {}
    for comp in data["components"]:
        cid = comp.get("id")
        if cid in ids:
            problems.append(f"component {cid} is listed twice")
        ids.add(cid)
        if comp.get("level") not in levels:
            problems.append(f"component {cid}: level {comp.get('level')!r} is not in levels")
        for path in comp.get("files", []):
            if path in owner:
                problems.append(f"{path} is listed by {owner[path]} and {cid}")
            owner.setdefault(path, cid)
    for path, cid in owner.items():
        for pattern, other in owner.items():
            if other != cid and is_glob(pattern) and not is_glob(path) and fnmatch.fnmatchcase(path, pattern):
                problems.append(f"{path} is listed by {cid} and, through {pattern}, by {other}")
    for pair in data["allowed_sideways"]:
        for cid in pair:
            if cid not in ids:
                problems.append(f"allowed_sideways names {cid}, which is not a component")
    for path, level in data["public_headers"].items():
        if level not in levels:
            problems.append(f"public header {path}: level {level!r} is not in levels")
    public_files = {path for path in owner if path.startswith("include/")}
    keys = set(data["public_headers"])
    for path in sorted(public_files - keys):
        problems.append(f"{path} is listed by {owner[path]} but has no entry in public_headers")
    for path in sorted(keys - public_files):
        problems.append(f"public_headers names {path}, which no component lists")
    problems += validate_reviewed(data["r7_reviewed"])
    problems += validate_stems(data["value_type_stems"], data["value_types"])
    problems += validate_local_refs(data["local_refs"])
    problems += validate_spdx_scan(data["spdx_scan"])
    if "" not in data["spdx"]:
        problems.append('spdx has no default licence (the "" prefix)')
    return problems


FRAGMENT_KEYS = ("component", "files", "r7_reviewed")


def read_json(path, what):
    """(text, data) of a JSON file; a file that cannot be read or parsed stops the run."""
    try:
        with open(path, encoding="utf-8-sig") as f:
            text = f.read()
        return text, json.loads(text)
    except (OSError, ValueError) as err:
        raise SystemExit(f"check_model: cannot read the {what} {path}: {err}") from None


def fragment_paths(model_path):
    """The fragments of a model: model.d/*.json beside it, in name order; none when the folder is missing."""
    folder = os.path.join(os.path.dirname(os.path.abspath(model_path)), "model.d")
    if not os.path.isdir(folder):
        return []
    return [os.path.join(folder, name) for name in sorted(os.listdir(folder)) if name.endswith(".json")]


def validate_fragment(frag, ids):
    """The problems of one fragment: an object naming a component of ids, adding files (a list of non-empty
    strings), r7_reviewed entries or both, and naming no other key."""
    if not isinstance(frag, dict):
        return ["not a JSON object"]
    problems = [
        f"names {key!r}, which a fragment may not (it adds files and r7_reviewed to a component, no more)"
        for key in frag
        if key not in FRAGMENT_KEYS
    ]
    cid = frag.get("component")
    if not isinstance(cid, str) or cid not in ids:
        problems.append(f"component {cid!r} is not a component of the model")
    files = frag.get("files", [])
    if not isinstance(files, list) or not all(isinstance(p, str) and p.strip() for p in files):
        problems.append("files is not a list of paths")
    if not isinstance(frag.get("r7_reviewed", []), list):
        problems.append("r7_reviewed is not a list")
    if not files and not frag.get("r7_reviewed"):
        problems.append("adds nothing (no files and no r7_reviewed entries)")
    return problems


def merge_fragments(data, model_path):
    """Adds the fragments of model.d to data, in place. Returns (problems, reviewed_in): the problems as sentences,
    each naming its fragment, and for every r7_reviewed pair a fragment added, that fragment's (path, text)."""
    if not isinstance(data, dict) or not isinstance(data.get("components"), list):
        return [], {}  # the model's own problems are found by validate_model
    comps = {c.get("id"): c for c in data["components"] if isinstance(c, dict)}
    problems, reviewed_in = [], {}
    for path in fragment_paths(model_path):
        text, frag = read_json(path, "model fragment")
        found = validate_fragment(frag, comps)
        if found:
            name = "model.d/" + os.path.basename(path)
            problems += [f"fragment {name}: {problem}" for problem in found]
            continue
        comps[frag["component"]].setdefault("files", []).extend(frag.get("files", []))
        entries = frag.get("r7_reviewed", [])
        if isinstance(data.get("r7_reviewed"), list):
            data["r7_reviewed"].extend(entries)
        for entry in entries:
            if isinstance(entry, dict):
                reviewed_in.setdefault((entry.get("function"), entry.get("param")), (path, text))
    return problems, reviewed_in


def load_model(path):
    """The model at path with its fragments (model.d/*.json beside it) added, validated; a broken one stops the
    run with every problem listed."""
    text, data = read_json(path, "model")
    problems, reviewed_in = merge_fragments(data, path)
    problems += validate_model(data)
    if problems:
        listed = "".join("\n  " + problem for problem in problems)
        raise SystemExit(f"check_model: the model {path} is broken:{listed}")
    return Model(data, path, text, reviewed_in)


# ---------------------------------------------------------------------------------------------------------------
# Text: lines joined, comments and strings out, includes and directives set apart


def splice_lines(text):
    """The file's lines with backslash continuations joined: a joined line stands at its first line's number and
    the lines it took in are left empty, so line numbers stay those of the file. Carriage returns are dropped."""
    out, pending, taken = [], None, 0
    for line in text.split("\n"):
        line = line.removesuffix("\r")
        cur = line if pending is None else pending + line
        stripped = cur.rstrip(" \t")
        if stripped.endswith("\\"):
            pending, taken = stripped[:-1], taken + 1
            continue
        out.append(cur)
        out.extend([""] * taken)
        pending, taken = None, 0
    if pending is not None:
        out.append(pending)
        out.extend([""] * (taken - 1))
    return out


def strip_comments(text):
    """Comments become spaces (newlines stay); string and character literals are kept as they are."""
    out = []
    i, n, state = 0, len(text), None
    while i < n:
        c, pair = text[i], text[i : i + 2]
        if state is None:
            if pair in ("//", "/*"):
                state = "line" if pair == "//" else "block"
                out.append("  ")
                i += 2
                continue
            if c in "\"'":
                state = c
            out.append(c)
        elif state == "line":
            out.append(c if c == "\n" else " ")
            state = None if c == "\n" else state
        elif state == "block":
            if pair == "*/":
                state = None
                out.append("  ")
                i += 2
                continue
            out.append("\n" if c == "\n" else " ")
        else:
            if c == "\\" and i + 1 < n:
                out.append(pair)
                i += 2
                continue
            out.append(c)
            if c in (state, "\n"):
                state = None
        i += 1
    return "".join(out)


def blank_strings(line):
    """String and character literals emptied, in one left-to-right pass (a '"' character is not a string)."""
    return LITERAL_RE.sub(lambda m: '""' if m.group(0)[0] == '"' else "''", line)


def split_views(text):
    """The views of one file (Views): the includes as (line, bracket, path); the includes whose operand is not a
    literal, as (line, operand); the macro bodies as (line, body); the code without any preprocessor line (parse);
    the code with macro bodies, without include lines (rule). Line numbers are those of the file."""
    lines = strip_comments("\n".join(splice_lines(text))).split("\n")
    views = Views([], [], [], [], [])
    for number, line in enumerate(lines, 1):
        if not line.lstrip().startswith("#"):
            blank = blank_strings(line)
            views.parse.append(blank)
            views.rule.append(blank)
            continue
        views.parse.append("")
        include = INCLUDE_RE.match(line)
        if include:
            views.rule.append("")
            operand = include.group(1).strip()
            literal = INCLUDE_OPERAND_RE.match(operand)
            if literal:
                bracket = "<" if literal.group(1) is not None else '"'
                views.includes.append((number, bracket, (literal.group(1) or literal.group(2)).strip()))
            else:
                views.bad_includes.append((number, operand))
            continue
        blank = blank_strings(line)
        views.rule.append(blank)
        define = DEFINE_RE.match(blank)
        if define:
            views.defines.append((number, define.group(1)))
    return views


def tokenize(view, first_line=1):
    toks = []
    for number, line in enumerate(view, first_line):
        for match in TOKEN_RE.finditer(line):
            toks.append(Tok(match.group(0), number, len(toks)))
    return toks


# ---------------------------------------------------------------------------------------------------------------
# A small declaration scanner: file-scope declarations, function declarations and bodies, struct bodies


def is_name(text):
    return bool(re.match(r"[A-Za-z_]\w*$", text)) and text not in KEYWORDS


def skip_braces(toks, i):
    """Index just after the brace that closes the one at toks[i]."""
    depth = 0
    while i < len(toks):
        if toks[i].text == "{":
            depth += 1
        elif toks[i].text == "}":
            depth -= 1
            if depth == 0:
                return i + 1
        i += 1
    return i


def closing(texts, k):
    """Index of the bracket that closes the one at texts[k] (the last index when it is never closed)."""
    opener = texts[k]
    closer = {"(": ")", "[": "]"}[opener]
    level = 0
    for j in range(k, len(texts)):
        level += (texts[j] == opener) - (texts[j] == closer)
        if level == 0:
            return j
    return len(texts) - 1


def drop_attributes(toks):
    out, i = [], 0
    while i < len(toks):
        if toks[i].text in ATTRIBUTES and i + 1 < len(toks) and toks[i + 1].text == "(":
            i = closing([t.text for t in toks], i + 1) + 1
            continue
        out.append(toks[i])
        i += 1
    return out


def find_function(texts):
    """(name index, open index, close index) of a function's parameter list, else None. A parameter list is only
    looked for before a top-level '=' and outside [...]; its ')' is followed by ';', ',', '{' or the end. Any other
    NAME(...) (a macro in the specifiers) is passed over."""
    k = 0
    while k < len(texts):
        t = texts[k]
        if t == "=":
            return None
        if t == "[":
            k = closing(texts, k) + 1
            continue
        if t == "(":
            close = closing(texts, k)
            after = texts[close + 1] if close + 1 < len(texts) else None
            star = k + 1 < len(texts) and texts[k + 1] == "*"
            if k > 0 and is_name(texts[k - 1]) and not star and after in FUNC_FOLLOWERS:
                return k - 1, k, close
            k = close + 1
            continue
        k += 1
    return None


def split_top(texts, sep):
    """The tokens split at each top-level sep (outside (), [] and {})."""
    parts, cur, depth = [], [], 0
    for t in texts:
        if t == sep and depth == 0:
            parts.append(cur)
            cur = []
            continue
        depth += (t in "([{") - (t in ")]}")
        cur.append(t)
    parts.append(cur)
    return parts


def strip_groups(texts):
    """The tokens without [...] groups and without NAME(...) groups that are not declarator parentheses."""
    out, k = [], 0
    while k < len(texts):
        t = texts[k]
        if t == "[" or (t == "(" and out and is_name(out[-1]) and texts[k + 1 : k + 2] != ["*"]):
            k = closing(texts, k) + 1
            if t == "(":
                out.pop()  # the macro's name
            continue
        out.append(t)
        k += 1
    return out


def declarator_object(pre, base_const):
    """(name, const) of the object one declarator (its initialiser cut off) declares, or None when it declares
    no object (a function, a tag alone). base_const: the specifiers before the first declarator say const."""
    if "(" in pre:  # declarator parentheses: (*name), (*const name)(...), (*name)[n]
        k = pre.index("(")
        group = pre[k + 1 : closing(pre, k)]
        if "*" not in group:
            return None
        names = [j for j, t in enumerate(group) if is_name(t)]
        if not names:
            return None
        j = names[0]
        if j + 1 < len(group) and group[j + 1] == "(":
            return None  # a function returning a pointer to function
        stars = [i for i in range(j) if group[i] == "*"]
        return group[j], "const" in group[stars[-1] : j]
    if not pre or not is_name(pre[-1]) or (len(pre) > 1 and pre[-2] in TAG_WORDS):
        return None
    if "*" in pre:
        last = len(pre) - 1 - pre[::-1].index("*")
        return pre[-1], "const" in pre[last:]
    return pre[-1], base_const


def mutable_objects(texts):
    """The names of the non-const objects a declaration declares, one per declarator."""
    names = []
    parts = split_top(texts, ",")
    function = find_function(parts[0])
    if function:  # the specifiers end where the function's name begins
        head = strip_groups(parts[0][: function[0]])
    else:
        head = strip_groups(split_top(parts[0], "=")[0])
        if len(head) < 2:
            return names
        if "(" in head:
            head = head[: head.index("(")]
        elif "*" in head:
            head = head[: head.index("*")]
        else:
            head = head[:-1]
    base_const = "const" in head
    for n, part in enumerate(parts):
        if find_function(part if n else parts[0]):
            continue
        pre = strip_groups(split_top(part, "=")[0])
        if n:
            pre = head + pre
        found = declarator_object(pre, base_const)
        if found and not found[1]:
            names.append(found[0])
    return names


def param_lists(toks, open_idx, close_idx):
    params, cur, depth = [], [], 0
    for t in toks[open_idx + 1 : close_idx]:
        depth += (t.text in "([") - (t.text in ")]")
        if t.text == "," and depth == 0:
            params.append(cur)
            cur = []
        else:
            cur.append(t.text)
    if cur:
        params.append(cur)
    return params


def classify_open_brace(texts):
    """What the brace after these declaration tokens opens."""
    depth = 0
    for t in texts:
        if t == "=" and depth == 0:
            return "init"
        depth += (t in "([") - (t in ")]")
    if find_function(texts):
        return "func"
    if any(t in TAG_WORDS for t in texts):
        return "type"
    return "block"  # extern "C" { and the like


def first_member(body):
    """The tokens of a struct body's first member, up to its ';' or its first top-level ','."""
    first, depth = [], 0
    for t in body:
        if t.text in (";", ",") and depth == 0:
            break
        depth += (t.text in "([{") - (t.text in ")]}")
        first.append(t.text)
    return first


def record_function(scan, d):
    found = find_function([t.text for t in d])
    if found:
        name, open_idx, close_idx = found
        head = [t.text for t in d[:name]]
        ret = tuple(t for t in head if t not in NOT_RETURN_TYPE)
        params = param_lists(d, open_idx, close_idx)
        scan.funcs.append(Func(d[name].text, d[name].line, d[name].idx, params, ret, API_MARK in head))
    return found


def finish_declaration(scan, d, struct_info, block_scope, kind=None):
    d = drop_attributes(d)
    texts = [t.text for t in d]
    if not texts or texts[0] in ("_Static_assert", "static_assert"):
        return
    if struct_info:
        typedef = texts[-1] if "typedef" in texts and is_name(texts[-1]) else None
        scan.structs.append(Struct(struct_info[0], typedef, struct_info[1], struct_info[2]))
    record_function(scan, d)
    if "typedef" in texts:
        if not block_scope:
            scan.typedefs.extend((d[0].line, name) for name in typedef_names(texts))
        return
    if "extern" in texts and "=" not in texts:
        return  # a declaration; with an initialiser it is a definition and is checked
    if block_scope and "static" not in texts:
        return
    kind = kind or ("block-scope static" if block_scope else "mutable file-scope object")
    for name in mutable_objects(texts):
        scan.objects.append((d[0].line, f"{kind} {name}"))


def typedef_names(texts):
    """The names a typedef declares: one per declarator, function-pointer and function types too."""
    names = []
    for n, part in enumerate(split_top([t for t in texts if t != "typedef"], ",")):
        function = find_function(part)
        if function:
            names.append(part[function[0]])
            continue
        pre = strip_groups(split_top(part, "=")[0])
        found = declarator_object(["int", *pre] if n else pre, False)
        if found:
            names.append(found[0])
    return names


def scan_statics(scan, body, kind=None):
    """Every declaration that begins with 'static' in a function body or a macro body."""
    i = 0
    while i < len(body):
        if body[i].text != "static":
            i += 1
            continue
        seg, depth = [], 0
        while i < len(body):
            t = body[i].text
            if t == "{":
                seg.append(Tok("{}", body[i].line, -1))
                i = skip_braces(body, i)
                continue
            depth += (t in "([") - (t in ")]")
            if t == ";" and depth == 0:
                break
            seg.append(body[i])
            i += 1
        finish_declaration(scan, seg, None, True, kind)


def nested_structs(scan, body):
    """Named struct definitions inside a struct or union body (C gives them file scope)."""
    for k in range(len(body) - 2):
        if body[k].text == "struct" and is_name(body[k + 1].text) and body[k + 2].text == "{":
            end = skip_braces(body, k + 2)
            scan.structs.append(Struct(body[k + 1].text, None, body[k].line, first_member(body[k + 3 : end - 1])))


def scan_declarations(toks):
    scan = Scan([], [], [], [])
    d, struct_info, paren, i = [], None, 0, 0
    while i < len(toks):
        tk = toks[i]
        paren += (tk.text in "([") - (tk.text in ")]")
        paren = max(paren, 0)
        if paren == 0 and tk.text == ";":
            finish_declaration(scan, d, struct_info, False)
            d, struct_info = [], None
        elif paren == 0 and tk.text == "}":
            d, struct_info = [], None
        elif paren == 0 and tk.text == "{":
            end = skip_braces(toks, i)
            d, struct_info, i = open_brace(scan, toks, d, struct_info, i, end)
            continue
        else:
            d.append(tk)
        i += 1
    return scan


def open_brace(scan, toks, d, struct_info, i, end):
    """Handle the brace at toks[i] (closing before index end). Returns the new (d, struct_info, next index)."""
    body = toks[i + 1 : end - 1]
    texts = [t.text for t in drop_attributes(d)]
    kind = classify_open_brace(texts)
    if kind == "func":
        record_function(scan, drop_attributes(d))
        scan_statics(scan, body)
        return [], None, end
    if kind == "block":
        return [], None, i + 1
    if kind == "type" and ("struct" in texts or "union" in texts):
        nested_structs(scan, body)
    if kind == "type" and "struct" in texts:
        at = len(texts) - 1 - texts[::-1].index("struct")
        tag = texts[at + 1] if at + 1 < len(texts) and is_name(texts[at + 1]) else None
        struct_info = (tag, d[0].line, first_member(body))
    return [*d, Tok("{}", toks[i].line, -1)], struct_info, end


def scan_macro_statics(defines):
    """Non-const statics written in macro bodies, as (line, message)."""
    scan = Scan([], [], [], [])
    for line, body in defines:
        scan_statics(scan, tokenize([body], line), "static in a macro body:")
    return scan.objects


# ---------------------------------------------------------------------------------------------------------------
# Per-file rules


class Checker:
    def __init__(self, model, root):
        self.model = model
        self.root = root
        self.findings = []
        self.listings = {}  # folder -> its entries, for disk_path
        self.r5_calls = []  # (name, file, line, caller component)
        self.r7 = []
        self.r7_reviewed_used = set()
        self.definers = defaultdict(set)  # function name -> components declaring it
        self.typedef_files = defaultdict(set)  # typedef name -> the files declaring it
        self.undeclared_value_types = []

    def add(self, rule, path, line, message):
        self.findings.append(Finding(rule, path, line, message))

    def disk_path(self, rel):
        """REL as the file system spells it (the case of every folder and file name), found without regard to case;
        None when there is no such file. The folder listings are kept: a tree has a few hundred includes."""
        current, spelled = self.root, []
        for part in rel.split("/"):
            if current not in self.listings:
                try:
                    self.listings[current] = os.listdir(current)
                except OSError:
                    return None
            names = self.listings[current]
            found = part if part in names else next((n for n in names if n.lower() == part.lower()), None)
            if found is None:
                return None
            spelled.append(found)
            current = os.path.join(current, found)
        return "/".join(spelled) if os.path.isfile(current) else None

    def exists(self, rel):
        return self.disk_path(rel) is not None

    def check_include_case(self, path, line, inc):
        """R9: the include's path as the file system spells it, for the first place the include can name."""
        if inc.startswith("kpnp/"):
            candidates = [posixpath.normpath("include/" + inc)]
        else:
            candidates = [
                posixpath.normpath(posixpath.join(posixpath.dirname(path), inc)),
                posixpath.normpath("src/" + inc),
            ]
        for cand in candidates:
            actual = self.disk_path(cand)
            if actual is not None:
                if actual != cand:
                    self.add("R9", path, line, f"include of {inc}: the file is {actual}, spelled with other case")
                return

    # R1, R2 (headers), R4 ------------------------------------------------------------------------------------
    def check_includes(self, path, level, comp, views):
        public = path.startswith("include/")
        for line, operand in views.bad_includes:
            self.add("R4", path, line, f'include of {operand}: the operand is not a literal <...> or "..."')
        for line, bracket, inc in views.includes:
            if inc not in BANNED_INCLUDES and inc not in self.model.std_includes:
                self.check_include_case(path, line, inc)
            if inc in BANNED_INCLUDES:
                self.add("R2", path, line, f"include of {inc}")
            elif inc.startswith("kpnp/"):
                self.check_public_include(path, level, line, inc)
            elif inc in self.model.std_includes:
                continue
            elif public:
                self.add(
                    "R4", path, line, f"include of {inc}: a public header includes only kpnp/... and standard headers"
                )
            elif bracket == "<":
                self.add("R4", path, line, f"include of <{inc}>: not a standard header")
            else:
                self.check_src_include(path, level, comp, line, inc)

    def check_public_include(self, path, level, line, inc):
        target = posixpath.normpath("include/" + inc)
        tlevel = self.model.public_level(target) if target.startswith("include/kpnp/") else None
        if tlevel is None:
            self.add("R4", path, line, f"include of {inc}: not a public header of the model")
        elif target == "include/kpnp/ports.h" and level is not None and level <= 3:
            self.add("R2", path, line, "include of kpnp/ports.h below the endpoints")
        elif level is not None and tlevel > level:
            self.add(
                "R1",
                path,
                line,
                f"include of {inc} ({self.model.level_name(tlevel)}) from {self.model.level_name(level)}",
            )

    def resolve_src(self, path, inc):
        candidates = [
            posixpath.normpath(posixpath.join(posixpath.dirname(path), inc)),
            posixpath.normpath("src/" + inc),
        ]
        for cand in candidates:
            if self.exists(cand):
                return cand
        for cand in candidates:
            if self.model.component_of(cand):
                return cand
        return None

    def check_src_include(self, path, level, comp, line, inc):
        target = self.resolve_src(path, inc)
        if target is not None and target.startswith("include/kpnp/"):
            self.check_public_include(path, level, line, target[len("include/") :])  # a public header by its path
            return
        if target is None or not target.startswith("src/"):
            self.add("R4", path, line, f'include of "{inc}": not a header under src/ or a public header')
            return
        tcomp = self.model.component_of(target)
        if tcomp is None or level is None or tcomp == comp:
            return  # an unlisted target is an R0 finding of its own
        tlevel = self.model.components[tcomp]["level"]
        if tlevel >= level and (comp, tcomp) not in self.model.sideways:
            how = "up" if tlevel > level else "sideways"
            target_level, own_level = self.model.level_name(tlevel), self.model.level_name(level)
            message = f"include of {inc} ({tcomp}, {target_level}) from {comp} ({own_level}): {how}"
            self.add("R1", path, line, message)

    # R2 calls and static state, R3 -----------------------------------------------------------------------------
    def check_calls(self, path, level, views):
        """R2 calls: f(...), (f)(...), the function taken as a value (= f; &f), and any mention in a macro body (an
        alias); R3 identifiers."""
        low = level is not None and level <= 3
        names = "|".join(SIDE_EFFECT_CALLS + (HEAP_CALLS if low else ()))
        call_re = re.compile(
            rf"(?<![\w.>])({names})\s*\(|\(\s*({names})\s*\)\s*\("  # f(...), (f)(...)
            rf"|(?<![=!<>])=(?!=)\s*&?\s*({names})\s*[;,)]|&\s*({names})\b"  # = f; and &f
        )
        macro_re = re.compile(rf"(?<![\w.>])({names})\b(?!\s*\.)")  # (?!.): not the name of time.h
        for number, line in enumerate(views.rule, 1):
            for match in call_re.finditer(line):
                self.add("R2", path, number, f"call to {next(g for g in match.groups() if g)}")
            for match in R3_RE.finditer(line):
                self.add("R3", path, number, f"protocol 32 identifier {match.group(0)}")
        for number, body in views.defines:
            if call_re.search(body):
                continue  # reported as a call from the rule view
            for match in macro_re.finditer(body):
                self.add("R2", path, number, f"macro body names {match.group(1)}")

    def check_state(self, path, scan, views):
        for line, message in scan.objects + scan_macro_statics(views.defines):
            self.add("R2", path, line, message)

    # R6 -----------------------------------------------------------------------------------------------------------
    def check_structs(self, path, scan):
        if not path.startswith("include/kpnp/") or not path.endswith(".h"):
            return
        for st in scan.structs:
            names = [n for n in (st.tag, st.typedef) if n]
            if not names or any(n in self.model.value_types for n in names):
                continue
            if st.first != ["uint32_t", "size"]:
                self.add("R6", path, st.line, f"struct {names[-1]}: first member is not uint32_t size")

    # R5, R7 lists ---------------------------------------------------------------------------------------------------
    def collect_lists(self, path, comp, scan, toks):
        for fn in scan.funcs:
            self.definers[fn.name].add(comp)
        declared = {fn.idx for fn in scan.funcs}
        for k, tk in enumerate(toks[:-1]):
            member = k > 0 and toks[k - 1].text in (".", "->")
            if R5_NAME_RE.match(tk.text) and toks[k + 1].text == "(" and tk.idx not in declared and not member:
                self.r5_calls.append((tk.text, path, tk.line, comp))
        if path.endswith(".h") and not self.model.r7_exempt(path, comp):
            for fn in scan.funcs:
                if self.model.is_constructor(fn):
                    continue
                for param in fn.params:
                    if bare_integer(param):
                        key = (fn.name, split_param(param)[1])
                        if key in self.model.reviewed:
                            self.r7_reviewed_used.add(key)
                            continue
                        self.r7.append(f"{path}:{fn.line} parameter '{' '.join(param)}' of {fn.name}")

    def check_file(self, path, text):
        views = split_views(text)
        comp = self.model.component_of(path)
        level = self.model.level_of(path)
        if comp is None:
            self.add("R0", path, 1, "file is not listed by any component of the model")
        toks = tokenize(views.parse)
        scan = scan_declarations(toks)
        self.check_includes(path, level, comp, views)
        self.check_calls(path, level, views)
        self.check_state(path, scan, views)
        self.check_structs(path, scan)
        self.collect_lists(path, comp, scan, toks)
        for _, name in scan.typedefs:
            self.typedef_files[name].add(path)
        if comp != "names":
            for number, line in enumerate(views.rule, 1):
                if BRACE_INIT_RE.search(line):
                    self.r7.append(f"{path}:{number} brace initialiser of a checked string type")

    def check_value_types(self):
        """R6: value types are public, so a value type declared under src/ is a finding; one that no header
        declares yet is listed (the component that declares it has not landed)."""
        for vt in sorted(self.model.value_types):
            files = self.typedef_files.get(vt)
            if not files:
                self.undeclared_value_types.append(vt)
                continue
            for path in sorted(f for f in files if not f.startswith("include/kpnp/")):
                self.add("R6", path, 1, f"value type {vt} is declared outside the public headers")

    def decoder(self, name):
        """Whether a codec component, or one the model marks r5_definer, defines the function."""
        return any(self.model.flag(c, "codec") or self.model.flag(c, "r5_definer") for c in self.definers[name])

    def r5_list(self):
        groups = defaultdict(list)
        for name, path, line, comp in self.r5_calls:
            if name in self.definers and comp not in self.definers[name] and self.decoder(name):
                groups[name].append(f"{path}:{line} ({comp})")
        return {name: sorted(sites) for name, sites in sorted(groups.items())}


def split_param(param):
    """(type words, name) of a parameter given as words, without its qualifiers; the name is None when the
    parameter is unnamed."""
    words = [w for w in param if w not in ("const", "volatile", "register")]
    if len(words) > 1 and words[-1] not in INT_WORDS and is_name(words[-1]):
        return words[:-1], words[-1]
    return words, None


def bare_integer(param):
    type_words = split_param(param)[0]
    return bool(type_words) and all(w in INT_WORDS for w in type_words)


# ---------------------------------------------------------------------------------------------------------------
# Walking the tree, the licence lines, output


def rel(root, folder, name):
    return os.path.relpath(os.path.join(folder, name), root).replace(os.sep, "/")


def source_files(root, scan_roots):
    found = []
    for top in scan_roots:
        for folder, dirs, files in os.walk(os.path.join(root, top)):
            dirs.sort()
            found += [rel(root, folder, name) for name in files if name.endswith((".c", ".h"))]
    return sorted(found)


def git_env(root):
    """The environment for git in ROOT, or None for the process's own. KPNP_GIT_DIR and KPNP_GIT_WORK_TREE name a
    checkout's git directory and work tree when git cannot find the directory from the folder (a linked worktree
    seen from WSL: its .git file names a Windows path); they apply to that checkout only, so that the git commands
    of a test's own fixture repositories are left alone."""
    git_dir, work_tree = os.environ.get("KPNP_GIT_DIR"), os.environ.get("KPNP_GIT_WORK_TREE")
    if git_dir and work_tree and os.path.realpath(work_tree) == os.path.realpath(root):
        return {**os.environ, "GIT_DIR": git_dir, "GIT_WORK_TREE": work_tree}
    return None


def run_git(root, *args):
    """The output of a git command in the root, as text; stops the run when git cannot be run or fails."""
    try:
        proc = subprocess.run(["git", "-C", root, *args], capture_output=True, check=False, env=git_env(root))
    except OSError as err:
        raise SystemExit(f"check_model: cannot run git: {err}") from None
    if proc.returncode != 0:
        reason = proc.stderr.decode("utf-8", errors="replace").strip()
        raise SystemExit(f"check_model: git {args[0]} failed in {root}: {reason}")
    return proc.stdout.decode("utf-8", errors="replace")


def tracked_files(root):
    """Every file git tracks under the root ("git ls-files"), as paths relative to it with forward slashes, sorted;
    a path git lists that is not a file on disk (deleted, or a submodule) is left out. The one list of the files
    the tree-wide checks (SPDX, R8) read: a tracked file is public. Stops the run when git cannot list them, and
    when the root is not the top of its own git tree (a folder inside another repository would otherwise be read
    as that repository)."""
    top = run_git(root, "rev-parse", "--show-toplevel").strip()
    if os.path.normcase(os.path.realpath(top)) != os.path.normcase(os.path.realpath(root)):
        raise SystemExit(f"check_model: {root} is not the top of a git tree (git finds {top})")
    paths = run_git(root, "ls-files", "-z").split("\0")
    return sorted(path for path in paths if path and os.path.isfile(os.path.join(root, path)))


def spdx_files(tracked, model):
    """The tracked files whose names end in an entry of spdx_scan, less the prefixes of spdx_exempt."""
    names = tuple(model.data["spdx_scan"])
    exempt = tuple(model.data["spdx_exempt"])
    return [path for path in tracked if path.endswith(names) and not path.startswith(exempt)]


def expected_licence(model, path):
    best = max((prefix for prefix in model.data["spdx"] if path.startswith(prefix)), key=len)
    return model.data["spdx"][best]


def read_text(path):
    with open(path, encoding="utf-8-sig", errors="replace") as f:
        return f.read()


def check_spdx(checker, root, tracked):
    for path in spdx_files(tracked, checker.model):
        head = "\n".join(read_text(os.path.join(root, path)).split("\n")[:3])
        match = SPDX_RE.search(head)
        want = expected_licence(checker.model, path)
        if not match:
            checker.add("SPDX", path, 1, f"no SPDX-License-Identifier in the first three lines (want {want})")
        elif match.group(1) != want:
            checker.add("SPDX", path, 1, f"licence {match.group(1)}, the model gives {want}")


def read_if_text(path):
    """The file's text, or None when it is binary (a NUL byte in its first 8000 bytes, as git judges)."""
    with open(path, "rb") as f:
        data = f.read()
    return None if b"\0" in data[:8000] else data.decode("utf-8-sig", errors="replace")


def check_local_refs(checker, root, tracked, label):
    """R8 over the tracked text files less the exempt paths; then the stale allowed and exempt entries."""
    refs = checker.model.data["local_refs"]
    exempt = {entry["path"] for entry in refs["exempt"]}
    allowed = {(entry["file"], entry["text"]) for entry in refs["allowed"]}
    used = set()
    for path in tracked:
        text = None if path in exempt else read_if_text(os.path.join(root, path))
        for number, line in enumerate((text or "").splitlines(), 1):
            for kind, pattern in LOCAL_REF_RULES:
                for match in pattern.finditer(line):
                    if (path, match.group(0)) in allowed:
                        used.add((path, match.group(0)))
                    else:
                        checker.add("R8", path, number, f"local reference '{match.group(0)}' ({kind})")
    for file, text in sorted(allowed - used):
        stale = f"local_refs.allowed entry {file} / {text} matches nothing (stale)"
        checker.add("R8", label, checker.model.entry_line(file=file, text=text), stale)
    for path in sorted(exempt - set(tracked)):
        stale = f"local_refs.exempt names {path}, which is not a tracked file (stale)"
        checker.add("R8", label, checker.model.entry_line(path=path), stale)


def model_label(root, path):
    """The model's path relative to the root when it lies under it (tools/model.json), else the path as given."""
    try:
        relative = os.path.relpath(os.path.abspath(path), root)
    except ValueError:  # another drive
        return path
    return path if relative.startswith("..") else relative.replace(os.sep, "/")


def run(root, model):
    checker = Checker(model, root)
    for path in source_files(root, model.data["scan_roots"]):
        checker.check_file(path, read_text(os.path.join(root, path)))
    label = model_label(root, model.path)
    tracked = tracked_files(root)
    check_spdx(checker, root, tracked)
    check_local_refs(checker, root, tracked, label)
    checker.check_value_types()
    for function, param in sorted(set(model.reviewed) - checker.r7_reviewed_used):
        stale = f"r7_reviewed entry {function} / {param} matches no bare-integer parameter (stale)"
        path, line = model.reviewed_at(function, param)
        checker.add("R7", model_label(root, path), line, stale)
    checker.findings.sort(key=lambda f: (f.file, f.line, f.rule, f.message))
    return checker


def public_declarations(root):
    """(functions marked KPNP_API, typedef names) of the public headers ROOT/include/kpnp/**/*.h, read with this
    check's scanner (comments and strings removed; function-pointer typedefs too). Used by check_subjects.py."""
    functions, types = set(), set()
    for path in source_files(root, ["include"]):
        if path.startswith("include/kpnp/") and path.endswith(".h"):
            views = split_views(read_text(os.path.join(root, path)))
            scan = scan_declarations(tokenize(views.parse))
            functions.update(fn.name for fn in scan.funcs if fn.api)
            types.update(name for _, name in scan.typedefs)
    return functions, types


def main(argv=None):
    parser = argparse.ArgumentParser(description="libkpnp model check (rules R0 to R9, licence lines)")
    parser.add_argument("root", help="the repository root (or a tree shaped like it)")
    parser.add_argument("--json", metavar="OUT", help="also write the findings and lists as JSON")
    parser.add_argument("--model", metavar="FILE", help="the model file (default: model.json beside this script)")
    args = parser.parse_args(argv)
    here = os.path.dirname(os.path.abspath(__file__))
    model = load_model(args.model or os.path.join(here, "model.json"))
    checker = run(os.path.abspath(args.root), model)
    for f in checker.findings:
        print(f"{f.rule} {f.file}:{f.line} {f.message}")
    r5 = checker.r5_list()
    print(f"R5: {sum(len(v) for v in r5.values())} decoder call site(s) outside their component")
    for name, sites in r5.items():
        print(f"  {name}: {', '.join(sites)}")
    print(f"R7: {len(checker.r7)} bare-integer parameter(s) or brace-initialised checked string(s)")
    for item in sorted(checker.r7):
        print("  " + item)
    print(f"  reviewed (not listed): {len(checker.r7_reviewed_used)}")
    for function, param in sorted(checker.r7_reviewed_used):
        print(f"    {function} / {param}: {model.reviewed[(function, param)]}")
    print(f"value types no header declares yet: {len(checker.undeclared_value_types)}")
    if checker.undeclared_value_types:
        print("  " + ", ".join(checker.undeclared_value_types))
    print(f"check_model: {len(checker.findings)} finding(s)")
    if args.json:
        os.makedirs(os.path.dirname(os.path.abspath(args.json)), exist_ok=True)
        with open(args.json, "w", encoding="utf-8") as out:
            data = {"findings": [f._asdict() for f in checker.findings], "r5": r5, "r7": sorted(checker.r7)}
            json.dump(data, out, indent=2)
    return 1 if checker.findings else 0


if __name__ == "__main__":
    sys.exit(main())
