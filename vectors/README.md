<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# KPNP test vectors

Test vectors for the Kingpin Network Protocol, KP-RFC 0003 (Draft -11): encoded bytes with their meaning, for anyone
who implements the protocol, in any language. A vector says: these bytes, read as this kind of thing, give these
values, or are refused in this way; and, for most, an encoder given these values writes exactly these bytes.

```
vectors/
  README.md          this file
  core/<area>.txt    the source: one strict text format, written and read by people and by simple programs
  json/core/<area>.json
                     the same vectors as JSON, generated from the source; never edited
```

The areas of `core/` are `prim` (varints, zigzag integers, bit strings, strings), `header` (the datagram header),
`frame` (messages and framing), `connect` (the connect word and its answers), `stuffed` (stuffed text), `control`
(HELLO, PARAM, CLOSE, COMMAND), `decl-level` (LEVEL, MANIFEST), `decl-class` (CLASSDEF, TABLEDEF, TABLESET,
BASELINE, and the contexts the other vectors use), `record` (records on their own), `payload` (SNAP, EVENT, INPUT,
CEVENT), `payload-misc` (LEGACY, GAMEDATA, FILEREQ) and `demo`. Every vector with origin `a2` is a
vector of Appendix A.2 of the RFC, with the bytes the RFC elides written out.

`core/by-hand.txt` is the by-hand set: an independent derivation, from the text of the RFC alone, of vectors for a person to
check byte by byte, each with a `layout` block. It reads in its own setup, `by-hand` (a table, eighteen classes and a
baseline; the names use the prefix `TST`). Where it repeats a rule that an area file tests, that is a second, independent
derivation on purpose: a disagreement between the two shows a misreading of the RFC. No vector shows B.38 (no word of the
registry restricts its further words).

`tools/kpnp_vecfmt.py` is the reference parser. `python tools/kpnp_vecfmt.py --check vectors` parses every source
file, applies the rules below and compares the JSON files with what the sources give; `--write vectors` writes them.
Only the Python standard library is needed. A reader in another language can use either form; the JSON form needs no
parser for the text format but is bulkier.

## The source format

A file is bytes 0x09, 0x0A and 0x20 to 0x7E only: no carriage return, no byte 0x80 or above. Lines end with a line
feed, the last one too. In ABNF (RFC 5234, with its core rules ALPHA, DIGIT, DQUOTE, SP, WSP, VCHAR and LF; HEXDIG
here is upper case only, `%x30-39 / %x41-46`, so one byte has one spelling):

```
file        = *(blank / comment) *(item *(blank / comment))
blank       = *WSP LF
comment     = "#" *(VCHAR / WSP) LF
item        = vector / setup
vector      = "vector:" 1*SP vname LF 1*vfield *vblock
setup       = "setup:" 1*SP vname LF 1*sfield                 ; a named context of declarations and limits
vfield      = (cvkey ":" 1*SP text LF *cont) / (vkey ":" 1*SP text LF)
sfield      = ("apply" ":" 1*SP text LF *cont) / (skey ":" 1*SP text LF)
cont        = 2SP text LF                                     ; continues the field above; bytes, why and apply only
text        = 1*(VCHAR / SP)
cvkey       = "bytes" / "why"
vkey        = "section" / "req" / "kind" / "type" / "from" / "in" / "conn" / "uses" / "base"
            / "encode" / "outcome" / "policy" / "origin"
skey        = "section" / "limits" / "level"
vblock      = value-block / start-block / layout-block
value-block = "value:" LF 1*(2SP assign LF)
start-block = "start:" LF 1*(2SP assign LF)
layout-block= "layout:" LF 1*(2SP hexrun 2*SP [text] LF)       ; bytes, then a note
assign      = path 1*SP "=" 1*SP literal
outcome     = "accept" / "discard" / "close" SP uint / "wait" / "skip" / "ignore"   ; the value of "outcome:"
vname       = LC *(LC / DIGIT / "-")                          ; unique across vectors/ (vectors and setups)
LC          = %x61-7A
path        = name *("/" (index / name))                      ; the first segment is a name
index       = "0" / %x31-39 *DIGIT                            ; a list index, no leading zero
name        = *DIGIT name-start *name-char                    ; at least one character that is not a digit
name-start  = ALPHA / "_" / "."                               ; field names keep their dots: sent/origin.x
name-char   = name-start / DIGIT
literal     = none / uint / sint / hex / str / f32 / set / sym
none        = %s"none"                                        ; no value (a word not found); never a sym
uint        = "0" / %x31-39 *DIGIT                            ; 0 to 2^64 - 1
sint        = ("+" / "-") uint                                ; -2^63 to 2^63 - 1; the sign is required
hex         = "x" DQUOTE [hexrun] DQUOTE
hexrun      = hexbyte *(SP hexbyte)
hexbyte     = 2HEXDIG ["*" repeat]                            ; "80*36": the byte 80 thirty-six times
repeat      = %x32-39 / %x31-39 1*DIGIT                       ; 2 or more
str         = DQUOTE *(%x20-21 / %x23-5B / %x5D-7E / escape) DQUOTE
escape      = "\" (DQUOTE / "\")                              ; the bytes 22 and 5C
            / "\" %s"x" ((%x30-31 / %x38-39 / %x41-46) HEXDIG / %s"7F")   ; the bytes 00-1F and 7F-FF
f32         = "f32:" 8HEXDIG                                  ; binary32 bits, most significant first
set         = "{" [uint *("," uint)] "}"                      ; bit numbers, strictly ascending
sym         = LC *(LC / DIGIT / "-")                          ; any word but "none"
```

Rules that the grammar does not state, and the parser enforces:

- A blank or comment line ends the item before it; a field line after one is an error. The fields of a vector come
  first, its blocks after them, each block at most once.
- A line that begins with two spaces continues the field above it, and only `bytes`, `why` and `apply` can be
  continued: the two spaces are removed and the rest is joined to the field after one space.
- One spelling for each thing. `-0` is not a number: zero is written `+0`. A repeat count is 2 or more. A `str` is
  bytes: printable ASCII as itself, except that the bytes 22 and 5C are `\"` and `\\`, and every other byte (0x00 to
  0x1F, 0x7F, 0x80 to 0xFF) only as `\xHH`; a UTF-8 text is written byte by byte that way, and `\x41` is refused. A
  value that is the default of its field is not written: `in: D`, `encode: none` and a setup's `level: 1` are errors.
- A run of bytes expands to at most 1048576 bytes. The members of a set are at most 2^53 - 1 (they are plain numbers
  in the JSON form).
- A signed field's value is always written with its sign (`+0`, `-102`); an unsigned one never has one, so a value's
  type is visible in the file. A `value` path a vector does not list is absent, not zero, except in `row/` and
  `start/` (below).
- A path starts with a name. Its all-digit segments index a list, have no leading zero and must run 0, 1, 2 in
  order; every other segment is a name. A path cannot be both a value and the parent of other paths.
- Names are unique across all files. `uses` names a setup. `apply` names accepted bodies of types CLASSDEF,
  TABLEDEF, TABLESET and BASELINE. `base` names an accepted SNAP vector that uses the same setup. Every `req` is an
  active requirement id of `tests/data/rfc-requirements.json`.
- A `layout` block's bytes, put one after the other, are the vector's `bytes`.
- `outcome: accept` needs a `value` block; any other outcome needs `why` and has no `encode: exact`. A `start`
  block belongs to kind `record` only.

## Fields

`section` RFC sections, a comma list without spaces (`7.2,7.3`; `A.2` is Appendix A.2). `req` requirement ids, a
space list. `kind` and `type`:

| kind | type | what the bytes are |
|---|---|---|
| `value` | `varint`, `zigzag`, `bits`, `run`, `string`, `name` | one primitive of Section 6.1 |
| `datagram` | - | a whole datagram, header and messages (Section 5) |
| `message` | a core message name | one message: type, length and body (Section 6.2) |
| `body` | a core message name | the body of one message |
| `record` | `entity`, `player`, `event`, `cevent`, `command`, `baseline` | one record on its own (Sections 8.2, 8.5, 9.1, 9.5, 10) |
| `connect` | `request`, `split`, `answer`, `refusal` | the text of Section 4 (see below) |
| `stuffed` | - | the text of one message 13 (Section 9.4) |
| `unit` | `legacy`, `gamedata` | the bytes of one send call of the game (Section 9.2) |
| `demo` | - | a whole demo file (Section 13) |

`from` is `client` or `server`, the side that sent the bytes. `in` is `S0` or `S1` (in
stream 0 or 1); the default, not written, is `D` (directly in a datagram). `conn` is a datagram vector's connection identifier as eight lower-case hex
digits. It is the receiver's connection identifier, which the bytes need not carry. `uses` is the name of the setup the vector is read in (below). `base` is the name of a SNAP vector whose
resulting snapshot is the base of this one. `bytes` is a hexrun, the encoded bytes; it can continue on lines that
begin with two spaces. `encode: exact` says that an encoder given the vector's input paths must produce exactly
`bytes`; without it (the default, never written) it need not. `outcome` is what a receiver does with the bytes:

| outcome | meaning |
|---|---|
| `accept` | the bytes are read; the `value` block says what they hold |
| `discard` | a datagram that is discarded and has no effect at all (Section 5.1) |
| `close 1` | a protocol error: the connection is closed with reason 1; a number other than 1 names another reason; a datagram vector whose message is refused has this outcome |
| `wait` | a stream that is cut short, so the receiver waits for more bytes |
| `skip` | a message of a type that is skipped by its length |
| `ignore` | a body that is discarded without error: its level serial is not the current one (Section 6.5; READY, ENTER and FILEREQ too, 11.1 and 12.3), or a SNAP's base is one the client does not hold (8.3) |

A `message` vector is read by the rule of Section 6.3 for its type, its sender and its place (`in`): a message that is
skipped is `skip`, one that must be refused is `close 1`, and a message that is read is read as the body of its type, so
that a fault in the body is the vector's outcome. A body that carries a level serial (SNAP, EVENT, LEGACY, GAMEDATA, INPUT,
CEVENT, READY, ENTER, FILEREQ) whose serial is not the current level's is `ignore`, and so is a SNAP whose base the client
does not hold.

A body vector is judged on its bytes, its setup and the current level serial alone. The checks that compare a body
with the state of a session are not made: the order of LEVEL serials (Section 7.1), the classes a READY needs
(Sections 7.2 and 11.1), the manifest entry and size a FILEREQ names (Section 12.3), and a stream's window and
delivered offset (Section 6.4). Two session checks are made: the level serial of the bodies that carry one, and the
base of a SNAP, which the setup and `base` give; each gives `ignore` (Sections 6.5 and 8.3).

A unit vector's outcome is `accept`; what the server does with the unit is the derived `verdict`. A demo file that a
reader refuses (Section 13) has the outcome `close 1`, which stands for the refusal; no connection is involved. A value
vector that breaks Section 6.1 is `close 1`, the protocol error it is inside a message. A CLOSE body that is read is
`accept`: the outcome says how the body reads; the CLOSE itself ends the connection. A PAD message is `accept`; its
body is not read (Section 6.3).

`policy` names the items of Appendix B, B.32 to B.49, that the vector's expected result
rests on (a comma list): a vector tagged `policy: B.34` changes if the RFC's answer to B.34 does. `why` is one
sentence; it is needed when the outcome is not `accept`. `origin` is `a2` (a vector of Appendix A.2), `hand`
(derived by hand from the RFC text) or `agreed` (bytes on which two independent implementations agree).

A **setup** is a named context of declarations and limits, so that records and snapshots can be read: `limits` is a
space list of `name=number` pairs of the client limits of Section 4.5 (`max_entities=2048`; the defaults of the RFC
otherwise); `level` is the serial of the current level (default 1, then not written); `apply` is the names of vectors, in order, whose
bodies are applied to an empty context (CLASSDEF, TABLEDEF, TABLESET and BASELINE bodies). A vector that is applied
is applied as it stands; its own `uses` matters only when it is read on its own. The setups of the vectors of
Appendix A.2 are `a2-tables` (its two tables), `a2-classes` (its tables and five classes), `a2` (those and the
baseline of entity 5) and `a2-entity7` (those and the class of the last example, which A.2 describes in words).

## Values

The `value` block lists paths and literals. An encoder reads only the **input** paths; a decoder gives the inputs
and the **derived** paths, and a driver compares both. Names are those of the RFC's body tables. Lists are
`<name>/<i>`. Form 1 values are `f32:` literals; form 2 values and byte runs are `x"..."`; texts, names and file
paths are `"..."`.
A decoder gives a value as it is on the wire, before any rule of the RFC that reads it differently (a "rate" below
2500 is read as 2500, the base of a client's "ext" is ignored), and lists a parameter that the receiver ignores as it
was sent. A value the wire does not hold in a well-formed way is given as the RFC reads it: a CLOSE whose body holds
no well-formed reason has `reason = 1` and an empty text (Section 5.6).

| kind / type | input paths | derived paths (decode only) |
|---|---|---|
| value/* | `value` | - |
| datagram | `header/flags`, `header/conn` (the identifier as a number), `header/seq`, `header/ack`, `header/ack_bits`, `header/ack_delay` (the last three only when flags bit 0 is set); `messages/<i>/type`, `messages/<i>/body` | `messages/<i>/rule` (`read`, `skip`); a datagram that holds a message that must be refused is `close 1` |
| message | `type`, `body` | - |
| body/HELLO, PARAM | `params/<i>/id` and its value: `value` (a number), `values/<j>` (offered), `text` (software), `base`, `name`, `data` (ext), `raw` (an id the receiver ignores), in body order; exactly the ids listed are written | `present` (set of ids), `params/<i>/name_ok` (ext: 1 or 0) |
| body/CLOSE, COMMAND, USERINFO | `reason`, `after`, `text` | - |
| body/STREAM | `stream`, `offset`, `data` | - |
| body/LEVEL | `serial`, `flags`, `tick_usec`, `player`, `game`, `map`, `title`, `movement`, `move_id` | - |
| body/CLASSDEF | `class`, `kind`, `name`, `rate`, `fields/<i>/name`, `/form`, `/enc`, `/param`, `/flags` | `max_record` (for kinds 3 and 5 only: Sections 9.1 and 9.5 state it; `none` where Section 9.1 gives no bound: the class has a field of form 2 and of an encoding the reader does not know) |
| body/TABLEDEF; TABLESET | `table`, `name`, `entries`, `length`; `table`, `index`, `value` | - |
| body/MANIFEST | `entries/<i>/path`, `/size`, `/hash`, `/flags` | `count` (the number of entries, so that an empty manifest has a path) |
| body/READY, ENTER | `serial` | - |
| body/FILEREQ, FILEDATA | `serial`, `entry`, `offset`, `status`, `data` | - |
| body/SNAP | `level`, `number`, `base`, `tick`, `pf`, `input`, `vis`; `player/...`, `entities/<i>/...` as records | - |
| body/EVENT, CEVENT, INPUT | `level`; `tick` / `after` / `snap`, `newest`; `records/<i>/...` or `commands/<i>/...` as records | INPUT `count` |
| records (body/BASELINE, record/*, and inside SNAP, EVENT, CEVENT, INPUT) | `head` (set of head bits), `ref` (entity, player), `cmd` (event), `step` (entity), `class` (event, client event, baseline, and every record with a "ref"), `entity` (baseline), `row/<field>` | `entity` (entity records, from the step), `class` (records without "ref"), `start` (`zero`, `default`, `base`, `baseline`, `previous`), `sent/<field>` |
| body/LEGACY; GAMEDATA | `level`, `messages` (hex; the rest is not interpreted: checking the protocol 32 messages it holds is the engine's, REQ-LEGACY-004); `level`, `items/<i>/kind`, `items/<i>/value` (signed number for kinds 1 to 3, f32 for 4, str for 5, unsigned number for the raw byte of kinds 7 and 8) or `items/<i>/pos/<j>` (signed numbers, kind 6) | - |
| connect/request | - (the vector's bytes are the whole payload) | `word` (str, or `none`: also when the word does not match the grammar of Section 4.1, which the server treats as no word), `versions/<j>`; bytes that do not begin with the four bytes of all ones are no connect request: the outcome is `discard` |
| connect/split | - (the bytes are the line after the command name and the separator that ends it) | `args/<i>` (hex) |
| connect/answer | `sent/<j>` (the versions the client sent); the bytes are the line | `kind` (`p32`, `kpnp`, `abandon`, `other`), `version` and `conn` (only when `kind` is `kpnp`) |
| connect/refusal | `text`, `request_len`, `versions/<j>` | - (encode only: it is never sent to a decoder; no `bytes` field when the server sends no answer) |
| stuffed | - (the vector's bytes are the text; it is never encoded) | `commands/<i>/action` (`play`, `cmd`, `disconnect`, `discarded`), `/command`, `/arg` (the raw text after the first word, as hex with a repeat count when it is long; `none` when the command sends nothing, and for a discarded command), `/sounds/<j>` (a `play` command: the sound names, with `.wav` added where a name has no `.`, Sections 12.5 and 16) |
| unit/* | - (the vector's bytes are the unit; it is never encoded) | `verdict` (`send`, `close-0`, `close-6`, `never`) |
| demo | `records/<i>/kind`, `/time`, `/body` | `end` (`end`, `cut`, `broken`) |

A GAMEDATA body is read at item level: the layouts of protocol 32 are not part of the RFC, so its items need not make up one real
message.

In a record, `row/<field>` is the value of a field after the record is read, for each field of the class whose value
differs from the record's start; the fields it does not list hold their start. The value of a field is the integer or
bytes the class says (an angle or a difference already added to its start, a default already added to an event's).
A signed encoding (1, 2 and 3 of form 0) gives a signed number, form 1 an `f32:` literal, form 2 a `x"..."`
literal, the others a number without a sign. `sent/<field>` lists exactly the fields whose head bit is set, with
what the wire carried for each (the difference for encodings 2 and 3, and for an event the value less its default). A field of an encoding the reader does not know appears in neither row nor sent.
The start of a record is zero (a client event, the first command, a record whose "ref" is even, a baseline), the
entity's record in the base (no "ref"), its baseline (odd "ref"), the previous command, or, for an event, the
class's default row. A SNAP vector with `base:` gets its start rows from the base's resulting snapshot, which the
reader assembles (the base's own base, then its records: a removal deletes, a record replaces); baselines come from
the setup.

A **record vector**'s `start` block gives what a record without "ref" starts from: `prev` (the entity number of the
record before it in its part), `start_class` (the class the base holds for the entity) and `start/<field>` (the
base's values; the others are zero). A removal record (head bit 0) has no start and no class.
`start_class = none`: the base does not hold the entity (or the player; for a player record this means a snapshot with
no base, RFC 8.1/8.2). A vector whose record has no "ref", a removal included, always gives `start_class`.

## The JSON form

One object per file; `schema` is the version of the mirror's layout: `{"schema": 1, "file": "core/<area>.txt", "setups": [...], "vectors": [...]}`. A vector is
`{"name", "section": [..], "req": [..], "kind", "type", "from", "in", "conn", "uses", "base", "bytes": "hex",
"encode", "outcome", "policy": [..], "why", "origin", "value": {tree}, "start": {tree},
"layout": [{"bytes": "hex", "note": "..."}]}`, with the keys a vector does not have left out; `bytes` are upper-case
hex digits with no spaces and the layout's runs are expanded. A setup is `{"name", "section", "limits": {"name":
literal}, "level": literal, "apply": [..]}`. **Every literal is a tagged object**, so that no reader guesses a type
and none loses 64-bit precision:

| source | JSON |
|---|---|
| `300` | `{"u": "300"}` |
| `-102` | `{"s": "-102"}` (`+12` is `{"s": "12"}`) |
| `x"01 AB"` | `{"hex": "01AB"}` |
| `"abc"` | `{"str": "616263"}` (the bytes, as hex) |
| `f32:3FC00000` | `{"f32": "3FC00000"}` |
| `{2,8}` | `{"set": [2, 8]}` |
| `word-or-sym` | `{"sym": "word-or-sym"}` (never `none`) |
| `none` | `{"none": true}` |

A tree is a JSON object whose keys are the path segments; a segment that is a list index makes a JSON array.

## The pipe protocol

A driver that runs vectors against an implementation (the testee) starts the testee once per run and talks to it over
its standard input and output, one request at a time, with line feeds as line ends (the driver also accepts CRLF from
the testee). **The testee flushes its output after every response**; the driver waits for `end`, and a testee that
buffers hangs the run.

```
request    = "op" SP op *(SP opword) LF *(param LF) "end" LF
opword     = 1*(VCHAR)                                        ; a kind, a type, "from=<side>", "in=<place>"
param      = path SP "=" SP literal                            ; the literals of this format; "bytes" is a path too
response   = status LF *(param LF) "end" LF
status     = "ok" / "reject" SP outcome / "unsupported" / "error" SP text
op         = "hello" / "reset" / "limits" / "level" / "declare" / "start" / "decode" / "encode"
```

- Every answer holds exactly the paths listed for it here and in the table of values, no others. `hello` answers
  `testee = "<name>"` and `draft = "<number>"`, both strings: the draft number of the RFC that the first lines of
  this file name (`-11`). A driver ends the run when the testee names another draft.
- `reset` forgets the context. `limits` sets the client limits (`max_entities = 2048` and the others of Section 4.5).
  `level` sets the current serial (`serial = 1`). A LEVEL body is read as the first LEVEL of a connection: its
  serial is read as it stands and is not compared with the current serial.
- `declare <TYPE>` applies one CLASSDEF, TABLEDEF, TABLESET or BASELINE body (`bytes = x"..."`) to the context; the
  answer is `ok` or `reject <outcome>`.
- `start` gives start rows: `entity/<n>/class`, `entity/<n>/<field>`, `player/class`, `player/<field>`.
- `decode <kind> [type] [from=<side>] [in=<place>]` with `bytes` (and `conn`, an unsigned number, `prev`, `start_class`,
  `start/<field>` when the vector has them) answers `ok` and the input and derived paths of the vector's kind, or `reject <outcome>`.
  A `connect/answer` request also carries `sent/<j>`, the versions the client sent, which the answer repeats.
- `encode <kind> [type] [from=<side>]` with the input paths, and `prev`, `start_class` and `start/<field>` when the vector
  has them, answers `ok` and `bytes = x"..."`, or `error`. A kind with nothing to encode (stuffed, unit) answers
  `error`. A refusal
  that the server does not send is `ok` with no `bytes` line. A connect/refusal vector is only ever encoded.
- `unsupported` says the testee does not implement the operation yet. It is pending, never a pass.

## Adding a vector

1. Write it in the area file it belongs to, after the vectors of the same message, with a name no other file uses.
   Give `section`, `kind`, `outcome` and `origin`; give `req` when an RFC requirement is what the vector shows.
   Write `bytes` by hand from the RFC, not with the code under test; a vector that only repeats what an
   implementation does proves nothing.
2. For a body that depends on declarations, name a setup with `uses`; add a setup if no existing one holds the
   declarations the body needs.
3. Run `python tools/kpnp_vecfmt.py --write vectors`, which checks the sources and writes the JSON, and commit both.
