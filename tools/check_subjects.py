# SPDX-License-Identifier: GPL-2.0-or-later
"""Checks the triangle subjects of libkpnp: the fragments in tests/subjects (see tests/subjects/README.md).

    python tools/check_subjects.py [DIR] [--root ROOT] [--build BUILD_DIR ...] [--not-run TEST,TEST,...]

DIR is the folder of fragments (default: tests/subjects under ROOT); ROOT is the repository (default: the one this
script is in). Every *.json file of DIR is a fragment. The check fails (exit status 1) when:

  - a fragment is not valid JSON, has another schema than the number 1, lists no subject, or a subject lacks a
    field, has an unknown one, or has a value of the wrong kind (level not L1, L2, L2x or L3; L3 without a
    reference; a reference checked by someone other than the owner, NIST, the IETF or an independent reader (the
    last only for test vectors.c with a case); a date that is not a date or
    is in the future; a preset that is not in CMakePresets.json, or is named twice);
  - a subject covers a REQ- id that is not in tests/data/rfc-requirements.json, or one that is retired;
  - a subject covers an axis item that does not exist: the prefix must be one of the axes below, the name an item
    of it. Each list has one source: messages, parameters, close reasons, encodings and record shapes (the class
    kinds, plus "baseline") from tests/data/rfc-tables.json; types (typedefs) and functions (declarations marked
    KPNP_API) from the public headers, read with the scanner of tools/check_model.py; rules from
    tools/check_model.py; tools from the scripts in tools/; the other axes are the short lists named in this file;
  - the same test, case and level is listed twice (in one fragment or across fragments);
  - with --build, a subject whose presets include the tree's preset (the tree is build/<preset>-<host>) names a
    test the tree does not register, or a case that is not in the tree's junit/<test>.xml (so the tests must have
    run there). The registered tests are read from the CTestTestfile files (what "ctest -N" lists), so that nothing
    is run and no earlier test log is overwritten. The tests named by --not-run (those a quick check leaves out)
    must still be registered, but their cases need no junit file.

Axis prefixes: msg param close enc record tb port negotiation primitive type rule api tool. An id never carries an
"axis:" prefix. Exit status 2 when a folder or a data file cannot be read. Standard library only.
"""

import argparse
import datetime
import json
import os
import re
import sys
import xml.etree.ElementTree as ET

import check
import check_model

TOOLS = os.path.dirname(os.path.abspath(__file__))
DEFAULT_ROOT = os.path.dirname(TOOLS)

LEVELS = ("L1", "L2", "L2x", "L3")
SUBJECT_KEYS = {"test", "case", "level", "covers", "presets", "reference"}
REFERENCE_KEYS = {"what", "checked_by", "date"}
# Who can make a claim L3: the owner, the publisher of a published reference, or a reader who derived the vector
# independently (only for the cases of the vector driver's test).
CHECKED_BY = ("owner", "NIST", "IETF", "independent")
INDEPENDENT_TEST = "vectors.c"
REQ_RE = re.compile(r"^REQ-[A-Z]+-\d{3}$")
TEST_RE = re.compile(r"^[A-Za-z0-9_]+(?:\.[A-Za-z0-9_]+)+$")
CASE_RE = re.compile(r"^[A-Za-z0-9_-]+$")  # a vector name is a case of vectors.c, and has hyphens

# The axes whose items no data file or header lists. They are the item lists of the test triangle.
TRUST_BOUNDARIES = ["TB1", "TB2", "TB3", "TB4", "TB5", "TB6", "TB7"]
PORTS = ["K2", "K3", "files", "http"]
NEGOTIATIONS = ["accept", "fallback", "refusal", "abandon", "544"]
PRIMITIVES = ["varint", "zigzag", "bits", "string", "text", "run"]  # the wire primitives of RFC 6.1
RECORD_EXTRA = {"baseline": "a class's baseline record (BASELINE)"}  # a record shape that is not a class kind


class DataError(Exception):
    """A file or folder that cannot be read; the message says which."""


def read_json(path):
    try:
        with open(path, encoding="utf-8") as f:
            return json.load(f)
    except OSError as err:
        raise DataError(f"cannot read {path}: {err.strerror}") from None
    except ValueError as err:
        raise DataError(f"{path} is not valid JSON: {err}") from None


def load_model(root):
    """ROOT/tools/model.json, read and validated by check_model."""
    try:
        return check_model.load_model(os.path.join(root, "tools", "model.json"))
    except SystemExit as err:
        raise DataError(str(err)) from None


def item_name(name):
    """An axis item name from a name of the RFC data ("client event" becomes client_event)."""
    return name.replace(" ", "_")


def plain(names):
    return {name: "" for name in names}


def axis_items(root):
    """Every axis prefix with its items, as {prefix: {item: label}}; the label is a short description."""
    tables = read_json(os.path.join(root, "tests", "data", "rfc-tables.json"))
    model = load_model(root)
    functions, types = check_model.public_declarations(root)
    records = {item_name(k["name"]): f"class kind {k['value']}, section {k['section']}" for k in tables["class_kinds"]}
    records.update(RECORD_EXTRA)
    tools = sorted(n[:-3] for n in os.listdir(os.path.join(root, "tools")) if n.endswith(".py"))
    return {
        "msg": {m["name"]: f"type {m['type']}, section {m['section']}" for m in tables["messages"]},
        "param": {p["name"]: f"id {p['id']}, section {p['section']}" for p in tables["hello_params"]},
        "close": {str(c["value"]): c["meaning"] for c in tables["close_reasons"]},
        "enc": {f"{e['form']}/{e['enc']}": e["meaning"] for e in tables["encodings"]},
        "record": records,
        "tb": plain(TRUST_BOUNDARIES),
        "port": plain(PORTS),
        "negotiation": plain(NEGOTIATIONS),
        "primitive": plain(PRIMITIVES),
        "type": {t: "value type" if t in model.value_types else "" for t in sorted(types)},
        "rule": plain(check_model.RULES),
        "api": plain(sorted(functions)),
        "tool": {name: f"tools/{name}.py" for name in tools},
    }


def requirement_status(root):
    """{REQ id: status} from tests/data/rfc-requirements.json."""
    data = read_json(os.path.join(root, "tests", "data", "rfc-requirements.json"))
    return {r["id"]: r["status"] for r in data["requirements"]}


def preset_names(root):
    """The presets of CMakePresets.json (read by check.py's reader), or None when the file is missing."""
    path = os.path.join(root, "CMakePresets.json")
    if not os.path.isfile(path):
        return None
    try:
        return {p.name for p in check.load_presets(path)}
    except (OSError, ValueError, KeyError, StopIteration) as err:
        raise DataError(f"cannot read the presets of {path}: {err}") from None


def build_preset(build):
    """The preset a build tree was configured with: its folder is ${presetName}-${hostSystemName}."""
    return os.path.basename(os.path.normpath(build)).rsplit("-", 1)[0]


def preset_applies(presets, name):
    return presets == "all" or (isinstance(presets, list) and name in presets)


def load_fragments(directory):
    """[(file name, data or None, error or None)] for every *.json file of DIRECTORY, sorted by name."""
    if not os.path.isdir(directory):
        raise DataError(f"{directory} is not a folder")
    result = []
    for name in sorted(os.listdir(directory)):
        if not name.endswith(".json"):
            continue
        try:
            result.append((name, read_json(os.path.join(directory, name)), None))
        except DataError as err:
            result.append((name, None, str(err)))
    return result


def parse_date(text):
    """The date written YYYY-MM-DD, or None."""
    if not isinstance(text, str) or not re.fullmatch(r"\d{4}-\d{2}-\d{2}", text):
        return None
    try:
        return datetime.date.fromisoformat(text)
    except ValueError:
        return None


def check_reference(subject, add):
    ref = subject["reference"]
    if ref is None:
        if subject["level"] == "L3":
            add("level L3 needs a reference: {what, checked_by, date}")
        return
    if not isinstance(ref, dict) or set(ref) != REFERENCE_KEYS:
        add("reference must be null or an object with exactly what, checked_by and date")
        return
    if not isinstance(ref["what"], str) or not ref["what"].strip():
        add("reference.what must be a non-empty string")
    if ref["checked_by"] not in CHECKED_BY:
        add(f"reference.checked_by must be one of {', '.join(CHECKED_BY)} (a person or a published reference)")
    date = parse_date(ref["date"])
    if date is None:
        add("reference.date must be a date written YYYY-MM-DD")
    elif date > datetime.date.today():
        add(f"reference.date {ref['date']} is in the future")
    if ref["checked_by"] == "independent" and (subject["test"] != INDEPENDENT_TEST or subject["case"] is None):
        add(f'reference.checked_by "independent" is for test {INDEPENDENT_TEST} with a case (a vector)')


def check_presets(subject, presets, add):
    value = subject["presets"]
    if value == "all":
        return
    if not isinstance(value, list) or not value or not all(isinstance(p, str) for p in value):
        add('presets must be "all" or a non-empty list of preset names')
        return
    if len(set(value)) != len(value):
        add("presets names a preset twice")
    if presets is not None:
        for name in sorted(set(value) - presets):
            add(f"presets names {name}, which is not a preset of CMakePresets.json")


def check_covers(subject, context, add):
    covers = subject["covers"]
    if not isinstance(covers, list) or not covers or not all(isinstance(c, str) for c in covers):
        add("covers must be a non-empty list of ids")
        return
    if len(set(covers)) != len(covers):
        add("covers lists an id twice")
    for item in covers:
        problem = id_problem(item, context)
        if problem:
            add(f"{item}: {problem}")


def id_problem(item, context):
    """What is wrong with the id ITEM, or None."""
    if item.startswith("REQ-"):
        status = context["requirements"].get(item) if REQ_RE.match(item) else None
        if status is None:
            return "not a requirement id of tests/data/rfc-requirements.json"
        return None if status == "active" else f"requirement is {status}, not active"
    if item.startswith("axis:"):
        return 'an id never carries an "axis:" prefix'
    prefix, colon, name = item.partition(":")
    if not colon:
        return "neither a REQ- id nor an axis id (axis:item written prefix:name)"
    items = context["axes"].get(prefix)
    if items is None:
        return f"unknown axis {prefix}; the axes are {', '.join(sorted(context['axes']))}"
    if name not in items:
        return f"not an item of the {prefix} axis"
    return None


def check_builds(subject, builds, add, not_run=frozenset()):
    """With --build: the test is registered, and the case is in junit/<test>.xml, in every tree it applies to; a
    test in NOT_RUN was left out of this run, so its junit file is not looked for."""
    test, case = subject["test"], subject["case"]
    for build in builds:
        if not preset_applies(subject["presets"], build["preset"]):
            continue
        if test not in build["tests"]:
            add(f"test {test} is not registered by the build tree {build['path']}")
            continue
        if case is None or test in not_run:
            continue
        cases = junit_cases(build["path"], test)
        if cases is None:
            add(f"{build['path']}: junit/{test}.xml is missing or unreadable (run the test there first)")
        elif case not in cases:
            add(f"case {case} is not in {build['path']}/junit/{test}.xml")


def check_subject(subject, context, add):
    if not isinstance(subject, dict):
        add("a subject must be an object")
        return
    missing, extra = SUBJECT_KEYS - set(subject), set(subject) - SUBJECT_KEYS
    if missing:
        add("missing " + ", ".join(sorted(missing)))
    if extra:
        add("unknown " + ", ".join(sorted(extra)))
    if missing or extra:
        return
    test, case = subject["test"], subject["case"]
    good_test = isinstance(test, str) and TEST_RE.match(test)
    good_case = case is None or (isinstance(case, str) and CASE_RE.match(case))
    if not good_test:
        add("test must be a ctest name such as unit.bytes")
    if not good_case:
        add("case must be null or a test case name")
    if not isinstance(subject["level"], str) or subject["level"] not in LEVELS:
        add("level must be one of " + ", ".join(LEVELS))
    check_covers(subject, context, add)
    check_presets(subject, context["presets"], add)
    check_reference(subject, add)
    if good_test and good_case:
        check_builds(subject, context["builds"], add, context["not_run"])


def duplicate_key(subject):
    """(test, case, level) when each is a string (case: or None), else None: only those can repeat."""
    if not isinstance(subject, dict) or not set(subject) >= SUBJECT_KEYS:
        return None
    key = (subject["test"], subject["case"], subject["level"])
    if not isinstance(key[0], str) or not isinstance(key[2], str) or not isinstance(key[1], (str, type(None))):
        return None
    return key


def check_fragment(name, data, context, seen):
    """The findings of one fragment, as strings."""
    findings = []
    if not isinstance(data, dict) or type(data.get("schema")) is not int or data["schema"] != 1:
        return [f"{name}: schema must be the number 1"]
    subjects = data.get("subjects")
    if not isinstance(subjects, list) or set(data) != {"schema", "subjects"}:
        return [f"{name}: a fragment has exactly schema and subjects (a list)"]
    if not subjects:
        return [f"{name}: subjects is empty: a fragment lists at least one subject"]
    for number, subject in enumerate(subjects):
        label = f"{name}: subjects[{number}]"
        if isinstance(subject, dict):
            label += f" ({subject.get('test')}/{subject.get('case')})"

        def add(msg, label=label):
            findings.append(f"{label}: {msg}")

        check_subject(subject, context, add)
        key = duplicate_key(subject)
        if key is not None:
            if key in seen:
                add(f"the same test, case and level is already listed in {seen[key]}")
            seen.setdefault(key, name)
    return findings


def build_tests(build):
    """The test names a build tree registers, read from its CTestTestfile.cmake files; None when it has none."""
    top = os.path.join(build, "CTestTestfile.cmake")
    if not os.path.isfile(top):
        return None
    names, pending = set(), [build]
    while pending:
        folder = pending.pop()
        with open(os.path.join(folder, "CTestTestfile.cmake"), encoding="utf-8", errors="replace") as f:
            text = f.read()
        for match in re.finditer(r'^\s*add_test\(\s*(?:"([^"]+)"|\[=*\[(.+?)\]=*\])', text, re.MULTILINE):
            names.add(match.group(1) or match.group(2))
        for sub in re.findall(r'^\s*subdirs\("([^"]+)"\)', text, re.MULTILINE):
            if os.path.isfile(os.path.join(folder, sub, "CTestTestfile.cmake")):
                pending.append(os.path.join(folder, sub))
    return names


def junit_cases(build, test):
    """{case name: passed} from BUILD/junit/<TEST>.xml (acutest's report), or None when it is missing or broken."""
    try:
        suite = ET.parse(os.path.join(build, "junit", test + ".xml")).getroot()
    except (ET.ParseError, OSError):
        return None
    cases = {}
    for case in suite.iter("testcase"):
        cases[case.get("name")] = not any(child.tag in ("failure", "error", "skipped") for child in case)
    return cases


def validate(directory, root=DEFAULT_ROOT, builds=(), not_run=frozenset()):
    """(findings, number of subjects) for the fragments of DIRECTORY; the findings are strings, none when good."""
    findings, trees = [], []
    for build in builds:
        found = build_tests(build)
        if found is None:
            findings.append(f"{build}: no CTestTestfile.cmake: not a configured build tree")
        else:
            trees.append({"path": build, "preset": build_preset(build), "tests": found})
    context = {
        "axes": axis_items(root),
        "requirements": requirement_status(root),
        "presets": preset_names(root),
        "builds": trees,
        "not_run": frozenset(not_run),
    }
    seen, count = {}, 0
    for name, data, error in load_fragments(directory):
        if error:
            findings.append(f"{name}: {error}")
            continue
        findings.extend(check_fragment(name, data, context, seen))
        if isinstance(data, dict) and isinstance(data.get("subjects"), list):
            count += len(data["subjects"])
    return findings, count


def main(argv=None):
    parser = argparse.ArgumentParser(description="Check the triangle subjects of libkpnp.")
    parser.add_argument("directory", nargs="?", help="the folder of fragments (default: tests/subjects under ROOT)")
    parser.add_argument("--root", default=DEFAULT_ROOT, help="the repository (default: the one this script is in)")
    parser.add_argument("--build", action="append", default=[], help="a build tree whose tests must exist (repeatable)")
    parser.add_argument(
        "--not-run",
        default="",
        metavar="TEST,TEST,...",
        help="tests this run of the tests left out (a comma-separated list): no junit file is needed for their cases",
    )
    args = parser.parse_args(argv)
    not_run = {name for name in args.not_run.split(",") if name}
    directory = args.directory or os.path.join(args.root, "tests", "subjects")
    try:
        findings, count = validate(directory, args.root, args.build, not_run)
    except DataError as err:
        print(f"check_subjects: {err}", file=sys.stderr)
        return 2
    for line in findings:
        print(line)
    print(f"check_subjects: {count} subjects, {len(findings)} findings")
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main())
