# SPDX-License-Identifier: GPL-2.0-or-later
"""fuzz.reader.seeds: every primitive vector of KP-RFC 0003's Appendix A.2 is a seed of the reader's fuzz target.

    python check_seeds.py <kp-rfc-0003 text> <seeds.txt>

The vectors are read from the specification's own text. Where A.2 is a table of value and bytes (Varints, Zigzag
integers, Bit strings) every row is parsed; where it is prose or a block after a sentence (the malformed varints,
the string "abc", the HELLO message, the header datagram, the CLOSE message and the bodies made of varints, runs
and strings), the sentence is asserted and the bytes are taken from it or from the block after it. A vector is
found when its bytes are the data of a seed line (the hex before the first '|'). Each seed line with two '|' must
also give the number of its operation bytes as its last byte. Every difference is printed; the exit status is 1
when there is any.
"""

import re
import sys

HEX_TOKEN = re.compile(r"^[0-9A-F]{2}$")
HEX_RUN = re.compile(r"^[0-9A-F]{2}(?: [0-9A-F]{2})*$")
# the tables of A.2: (the line that opens it, the line that follows it)
TABLES = (
    ("Varints:", "Malformed varints:"),
    ("Zigzag integers:", "Bit strings:"),
    ("Bit strings:", 'The string "abc" is'),
)
# a row of a table that is not plain hex, and the bytes it stands for
IRREGULAR = {"bit 258": "80 " * 36 + "40"}
# blocks of bytes after a sentence: (what, the sentence's start)
BLOCKS = (
    ("a client's HELLO body", "A client's HELLO body: offered 1, mtu 1200"),
    ("the header datagram", "A datagram with no message, sequence 7"),
    ("a PARAM body", "A PARAM body, rate 50000"),
    ("a CLOSE message", 'A CLOSE message, reason 6, text "map change"'),
    ("a LEVEL body", "A LEVEL body: serial 1"),
    ("a COMMAND body", 'A COMMAND body: issued after command 12, text "say hi"'),
)
MALFORMED_SENTENCE = "Malformed varints: 80 00 (not the shortest form); eleven bytes; ten"
# the malformed varints the sentence names, as patterns over a seed's data in lower-case hex
MALFORMED = (
    ("80 00", re.compile(r"(?:^| )80 00(?: |$)")),
    ("eleven bytes", re.compile(r"(?:^| )(?:[89a-f][0-9a-f] ){10}[0-9a-f]{2}(?: |$)")),
    ("ten bytes of which the last is 02", re.compile(r"(?:^| )(?:[89a-f][0-9a-f] ){9}02(?: |$)")),
)
STRING = re.compile(r'The string "(\w+)" is ((?:[0-9A-F]{2} ?)+)\.')
MESSAGE = "As a message it is 09 2D followed by those 45 bytes."


def appendix_a2(text):
    """The lines of A.2, up to the next section or appendix."""
    lines = text.splitlines()
    start = next(i for i, line in enumerate(lines) if line.startswith("A.2.  "))
    end = next(i for i in range(start + 1, len(lines)) if re.match(r"^(?:[A-Z]\.\d+\.|Appendix [A-Z]\.)  ", lines[i]))
    return lines[start:end]


def table_rows(lines, opener, closer, problems):
    """(label, bytes) of every row of the table between `opener` and `closer`."""
    first = next(i for i, line in enumerate(lines) if line.strip() == opener)
    last = next(i for i in range(first + 1, len(lines)) if lines[i].strip().startswith(closer))
    rows = []
    for line in lines[first + 1 : last]:
        cells = re.split(r"\s{2,}", line.strip())
        if cells == [""]:
            continue
        if len(cells) % 2:
            problems.append(f"{opener} a row that is not label and bytes: {line.strip()}")
            continue
        for label, value in zip(cells[0::2], cells[1::2], strict=True):
            if label in IRREGULAR:
                if not value.startswith(IRREGULAR[label].split()[0].upper()):
                    problems.append(f"{opener} {label}: the row no longer reads as expected: {value}")
                value = IRREGULAR[label]
            elif not HEX_RUN.match(value):
                problems.append(f"{opener} {label}: not hex: {value}")
                continue
            rows.append((f"{opener[:-1]} {label}", value.lower()))
    if not rows:
        problems.append(f"{opener} no rows found")
    return rows


def block_after(lines, sentence, problems):
    """The bytes of the indented block of hex lines that follows the paragraph starting with `sentence`."""
    at = next((i for i, line in enumerate(lines) if line.strip().startswith(sentence)), None)
    if at is None:
        problems.append(f"sentence not found: {sentence}")
        return None
    i = at
    while i < len(lines) and lines[i].strip():
        i += 1
    while i < len(lines) and not lines[i].strip():
        i += 1
    tokens = []
    while i < len(lines) and lines[i].strip():
        tokens += lines[i].split()
        i += 1
    if not tokens or not all(HEX_TOKEN.match(t) for t in tokens):
        problems.append(f"no block of hex after: {sentence}")
        return None
    return " ".join(tokens).lower()


def seed_lines(path, problems):
    """The data of every seed line, in lower-case hex; and the count check of lines with two '|'."""
    data = []
    with open(path, encoding="utf-8") as f:
        for number, raw in enumerate(f, 1):
            line = raw.split("#", 1)[0].strip()
            if not line or line == "-":
                continue
            parts = [" ".join(p.split()).lower() for p in line.split("|")]
            data.append(parts[0])
            if len(parts) == 3:
                ops, count = parts[1].split(), parts[2].split()
                if len(count) != 1 or int(count[0], 16) != len(ops):
                    problems.append(f"{path}:{number}: the count is not the number of operation bytes")
    return data


def main(argv):
    if len(argv) != 3:
        print("usage: check_seeds.py <kp-rfc-0003 text> <seeds.txt>")
        return 2
    with open(argv[1], encoding="utf-8") as f:
        a2 = appendix_a2(f.read())
    problems = []
    vectors = []
    for opener, closer in TABLES:
        vectors += table_rows(a2, opener, closer, problems)
    text = " ".join(line.strip() for line in a2)
    if MALFORMED_SENTENCE not in text:
        problems.append(f"sentence not found: {MALFORMED_SENTENCE}")
    match = STRING.search(text)
    if not match:
        problems.append('sentence not found: The string "abc" is ...')
    else:
        word, value = match.group(1), match.group(2).lower().strip()
        if value != " ".join(f"{b:02x}" for b in [len(word), *word.encode()]):
            problems.append(f'the string "{word}" is not its length and bytes: {value}')
        vectors.append((f'the string "{word}"', value))
    blocks = {}
    for what, sentence in BLOCKS:
        value = block_after(a2, sentence, problems)
        if value:
            blocks[what] = value
            vectors.append((what, value))
    if MESSAGE not in text:
        problems.append(f"sentence not found: {MESSAGE}")
    elif "a client's HELLO body" in blocks:
        vectors.append(("the client's HELLO as a message", "09 2d " + blocks["a client's HELLO body"]))

    seeds = set(seed_lines(argv[2], problems))
    for what, value in vectors:
        if value not in seeds:
            problems.append(f"A.2 {what}: {value} is not the data of a seed")
    for what, pattern in MALFORMED:
        if not any(pattern.search(s) for s in seeds):
            problems.append(f"A.2 malformed varint, {what}: no seed holds one")
    for p in problems:
        print(p)
    print(f"{len(vectors) + len(MALFORMED)} vectors of A.2 checked, {len(problems)} problem(s)")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
