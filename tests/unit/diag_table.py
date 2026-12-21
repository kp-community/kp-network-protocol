# SPDX-License-Identifier: GPL-2.0-or-later
"""tools.diag_table: the diagnostic table names only requirements of the specification.

    python diag_table.py <kpnp_diag.c> <diag.h> <rfc-requirements.json>

Reads the rows of the table in src/base/kpnp_diag.c (each ROW(KPNP_DIAG_..., "section", "REQ-...", ...)) and the
KPNP_DIAG_* enum of kpnp/diag.h, and checks that

  - the rows are in the order of the codes, one row for each code, none for a code the header does not give;
  - every requirement id a row names exists in the requirements file and is active;
  - the section of a row is the section of the requirement it names.

Every difference is printed; the exit status is 1 when there is any, 2 when an input cannot be read.
"""

import json
import re
import sys

ROW_RE = re.compile(r'ROW\(\s*(KPNP_DIAG_[A-Z0-9_]+)\s*,\s*"([^"]*)"\s*,\s*"([^"]*)"')
CODE_RE = re.compile(r"\b(KPNP_DIAG_[A-Z0-9_]+)\s*=\s*(\d+)")


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def check(table_text, header_text, requirements):
    problems = []
    rows = ROW_RE.findall(table_text)
    codes = CODE_RE.findall(header_text)
    if [name for name, _ in codes] != [name for name, _, _ in rows]:
        problems.append("the rows of the table are not the codes of the header, in order")
    for number, (name, value) in enumerate(codes, start=1):
        if int(value) != number:
            problems.append(f"{name} is {value}: the codes run from 1 without a gap")
    by_id = {r["id"]: r for r in requirements}
    for name, section, req in rows:
        if req == "":
            continue
        found = by_id.get(req)
        if found is None:
            problems.append(f"{name}: {req} is not in the requirements file")
        elif found["status"] != "active":
            problems.append(f"{name}: {req} is {found['status']}")
        elif found["section"] != section:
            problems.append(f"{name}: section {section}, but {req} is in section {found['section']}")
    return problems


def main(argv):
    if len(argv) != 4:
        print(__doc__)
        return 2
    try:
        table_text = read(argv[1])
        header_text = read(argv[2])
        requirements = json.loads(read(argv[3]))["requirements"]
    except (OSError, ValueError, KeyError) as e:
        print(f"diag_table: {e}")
        return 2
    problems = check(table_text, header_text, requirements)
    for p in problems:
        print(p)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
