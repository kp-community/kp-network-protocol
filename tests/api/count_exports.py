# SPDX-License-Identifier: GPL-2.0-or-later
"""Compares the functions the public headers declare with the functions a shared library exports.

    python tests/api/count_exports.py INCLUDE_DIR LIBRARY

A function is declared when a declaration under INCLUDE_DIR/kpnp (export.h left out) begins with KPNP_API; the
headers are read with the declaration scanner of tools/check_model.py, so comments and preprocessor lines (the
macro definitions among them) are not read. The exports of a DLL are those `dumpbin /exports` lists (dumpbin is
found on PATH, so run this inside the MSVC environment; the DUMPBIN environment variable names another); those of
any other library are the defined global functions `nm -D --defined-only` lists (the NM environment variable
names another nm). Prints both counts and every name that is on one side only; exit status 1 when there is any,
2 when the inputs cannot be read or the tool cannot be run.
"""

import os
import re
import shutil
import subprocess
import sys

TOOLS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tools")
sys.path.insert(0, os.path.abspath(TOOLS))

from check_model import read_text, scan_declarations, split_views, tokenize  # noqa: E402

EXPORT_LINE_RE = re.compile(r"^\s+\d+\s+[0-9A-Fa-f]+\s+[0-9A-Fa-f]{8}\s+(\S+)")
EXPORTS_HEADING = "ordinal hint RVA"
NM_LINE_RE = re.compile(r"^[0-9A-Fa-f]*\s+[TW]\s+(\S+)$")


class InputError(Exception):
    """The inputs cannot be read or the tool cannot be run: exit status 2."""


def declared_names(text):
    """The function names that the declarations beginning with KPNP_API in one header's text give."""
    scan = scan_declarations(tokenize(split_views(text).parse))
    return {fn.name for fn in scan.funcs if fn.api}


def header_paths(include_dir):
    base = os.path.join(include_dir, "kpnp")
    for folder, _dirs, files in os.walk(base):
        for name in files:
            path = os.path.join(folder, name)
            if name.endswith(".h") and os.path.relpath(path, base).replace(os.sep, "/") != "export.h":
                yield path


def declared_in_headers(include_dir):
    names = set()
    for path in sorted(header_paths(include_dir)):
        try:
            names |= declared_names(read_text(path))
        except OSError as err:
            raise InputError(f"cannot read {path}: {err}") from err
    return names


def dumpbin_names(text):
    """The names in the table of `dumpbin /exports` output (the lines after the column heading)."""
    names, in_table = set(), False
    for line in text.splitlines():
        if EXPORTS_HEADING in line:
            in_table = True
            continue
        match = EXPORT_LINE_RE.match(line) if in_table else None
        if match:
            names.add(match.group(1))
        elif in_table and line.strip().lower().startswith("summary"):
            break
    return names


def nm_names(text):
    """The defined global functions of `nm -D --defined-only` output (type T, or W for a weak one)."""
    return {m.group(1).split("@")[0] for m in map(NM_LINE_RE.match, text.splitlines()) if m}


def run_tool(argv, what):
    try:
        done = subprocess.run(argv, capture_output=True, text=True, check=False)
    except OSError as err:
        raise InputError(f"{what} could not be run: {err}") from err
    if done.returncode != 0:
        raise InputError(f"{what} failed:\n{done.stdout}{done.stderr}")
    return done.stdout


def exported_names(library):
    if library.lower().endswith(".dll"):
        tool = os.environ.get("DUMPBIN") or shutil.which("dumpbin")
        if not tool:
            raise InputError("dumpbin was not found: run inside the MSVC environment or set DUMPBIN")
        return dumpbin_names(run_tool([tool, "/exports", library], "dumpbin"))
    tool = os.environ.get("NM") or shutil.which("nm")
    if not tool:
        raise InputError("nm was not found: put it on PATH or set NM")
    return nm_names(run_tool([tool, "-D", "--defined-only", library], "nm"))


def compare(declared, exported):
    """(declared but not exported, exported but not declared), each sorted."""
    return sorted(declared - exported), sorted(exported - declared)


def main(argv):
    if len(argv) != 3:
        print(__doc__)
        return 2
    include_dir, library = argv[1], argv[2]
    try:
        if not os.path.isdir(os.path.join(include_dir, "kpnp")):
            raise InputError(f"{include_dir} has no kpnp folder")
        if not os.path.isfile(library):
            raise InputError(f"{library} does not exist")
        declared = declared_in_headers(include_dir)
        exported = exported_names(library)
    except InputError as err:
        print(f"count_exports: {err}")
        return 2
    missing, extra = compare(declared, exported)
    print(f"declared with KPNP_API: {len(declared)}; exported by {os.path.basename(library)}: {len(exported)}")
    for name in missing:
        print(f"declared but not exported: {name}")
    for name in extra:
        print(f"exported but not declared: {name}")
    return 1 if missing or extra or not declared else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
