<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# KPNP test vectors

Test vectors for the Kingpin Network Protocol, KP-RFC 0003 (Draft -15): encoded bytes with their meaning, for anyone
who implements the protocol, in any language. A vector says: these bytes, read as this kind of thing, give these
values, or are refused in this way; and, for most, an encoder given these values writes exactly these bytes.

```
vectors/
  README.md          this file
  core/<area>.txt    the source: one strict text format, written and read by people and by simple programs
  json/core/<area>.json
                     the same vectors as JSON, generated from the source; never edited
  delivery/<area>.txt
                     exchange vectors: a script of datagrams in and out, for the delivery layer (see "Exchange vectors")
  delivery/pairs/<name>.txt
                     pair scripts: two implementations talking to each other over a lossy link
  json/delivery/<area>.json
                     the exchange vectors as JSON, generated from the source; never edited
  session/<area>.txt session vectors: a script of datagrams in and out for a whole endpoint, a server or a client,
                     from the accepting answer on (see "Session vectors")
  json/session/<area>.json
                     the session vectors as JSON, generated from the source; never edited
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
It also checks the exchange vectors of `delivery/`, the session vectors of `session/` and their mirrors. Only the Python standard library is needed. A
reader in another language can use either form; the JSON form needs no parser for the text format but is bulkier.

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
  this file name (`-15`). A driver ends the run when the testee names another draft.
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

## Exchange vectors

The vectors above judge bytes. An **exchange vector** drives one side's delivery layer (Sections 5.1, 5.3 to 5.6 and
6.1 to 6.4: the acknowledgement window, the two streams, size and rate) through a script and asserts what it sends and
delivers **by meaning, within time windows**. How a sender cuts stream bytes, when it acknowledges early and what it
sends first are its own policy (Sections 5.3 to 5.5), so a vector names only what the RFC requires. Vectors are in
`delivery/<area>.txt`, their mirror in `json/delivery/<area>.json`; the files are bytes 0x09, 0x0A and 0x20 to 0x7E, as
above, and a blank or comment line ends a vector. One example:

```
vector: ack-owed-by-delay
kind: exchange
rfc: 5.3
req: REQ-ACK-005
origin: hand
why: a STREAM-bearing datagram is acknowledged within the side's declared ack_delay
setup: side = server, conn = 0x5E01C2A7, own/ack_delay = 25, own/window = 4096, peer = none
step: at 0 recv x"40A7C2015E0000" stream 0 0 x"0903010101" -> accept
step: at 0..25000 expect datagram: ack = 0, ack_bits = 0x00000000, flags has 0
end: 1000000
```

(The stream bytes are a whole HELLO: type 9, length 3, "offered" with version 1. The window is 25000 microseconds
because the side's "ack_delay" is 25 milliseconds; it would be so for any `own/ack_delay` here, since the side has not
sent its HELLO and the default holds, Section 5.3.)

**Fields.** `vector` (a name, unique across `core/` and `delivery/`), `kind: exchange`, `rfc` (sections, a comma list with
no spaces), `req` (active requirement ids, a space list; optional), `origin` (`hand`, `agreed` or `a2`), `policy`
(optional: `alike` or `should`, below, or the Appendix B items of `core/`), `why` (one sentence, which may continue on lines that
begin with two spaces), `setup`, one or more `step` lines in time order, and `end`. A number is decimal, or `0x` and
eight upper-case hex digits (the connection identifier and `ack_bits` are written so). Bytes are `x"..."`: pairs of
upper-case hex digits with or without single spaces; `AB*3` repeats a byte (and then the bytes have spaces). A text is a
quoted string as above.

**Units.** Every time in a vector and on the pipe is in microseconds from the start of the run, with two exceptions that
keep the RFC's own unit: `own/ack_delay` and `peer/ack_delay` are **milliseconds, 0 to 100**, as every `own/<name>` and
`peer/<name>` is the HELLO parameter of that name with the unit and range of Section 4.5 (`mtu`, `rate`, `window`,
`max_message`, `ack_delay`); and the predicate `ack_delay` is the header field as sent, in milliseconds (Section 5.3).

**Setup.** `side` (`client` or `server`), `conn` (the identifier as a number), the side's own HELLO values `own/<name>`
(one left out has the default of Section 4.5), and the peer's: `peer/<name>` for each value the peer has declared, or
`peer = none`, when the pre-HELLO values of Section 4.5 hold (mtu 576, no stream byte at offset 4096 or more, an absolute
offset, rate 25000, the peer's ack_delay 25 ms) until a `hello` step. `end` is the time the run stops.

**Steps.** `at <t>` or, for `expect datagram` and `expect no datagram`, `at <a>..<b>` (both ends included), then:

| Step | Meaning |
|---|---|
| `recv x"..." [helper...] -> <outcome>` | a datagram reaches the side; the literal is its first bytes (the header), and each helper appends one framed message: `stream <id> <offset> x"..."`, `close <reason> "text"`, `pad <n>` (a PAD whose body is n zero bytes), `msg <type> x"..."` |
| `send stream <id> <type> x"<body>"` | the session gives the side a message to send on a stream; a side may refuse (answer `error`) one whose body is longer than the peer's max_message, 4096 until its HELLO is read (Sections 4.5 and 6.2), and the message is then taken as not sent, which is an accepted outcome |
| `send direct <type> x"<body>" [until <t>]` | a message for the next datagrams, which may go while the time is not later than t; no vector asserts anything at t itself |
| `hello [<name> = <n>, ...]` | the peer's HELLO values reach the side, by Section 4.5's names and units; one left out has its default |
| `rate <n>` | the peer's rate changes (Section 4.6) |
| `close <reason> "text"` | the session closes the connection |
| `expect datagram: <predicate>, ...` | a datagram sent in the window satisfies every predicate |
| `expect no datagram [: <predicate>, ...]` | no datagram sent in the window satisfies every predicate (any datagram, without predicates) |
| `expect at most <n> datagrams` or `bytes` `[: <predicate>, ...]` | the datagrams sent in the window that satisfy every predicate are at most n, or their sizes (the UDP payload) add up to at most n |
| `expect at least <n> datagrams` or `bytes` `[: <predicate>, ...]` | the same, at least n |
| `expect delivered <id> x"..."` | the bytes of the stream delivered by time t, joined in order, are these |
| `expect message <type> <place> x"<body>"` | a message of that type, place and body was handed up by time t (place is `D`, `S0` or `S1`, Section 6.5's words) |
| `expect ended <cause> <reason>` or `expect ended open` | how the connection stands at time t |

The predicates over a decoded datagram are `ack = n`, `ack_bits = n`, `ack_delay = n` and `ack_delay <= n` (these need
the acknowledgement fields), `flags has <bit>`, `size <= n`, `stream <id> covers <a>..<b>` (the STREAM messages of the
datagram hold every byte from offset a to b - 1), `stream <id> below <n>` (it carries bytes of the stream and none at
offset n or above), `close <reason>`, `no stream` (no STREAM message), `no message` (no message at all), `seq = n` or `seq <= n` (the
sequence of the datagram) and `msg <type>` (the datagram holds a message of that type).

A `recv` or a `send` step may repeat: `at <t> repeat <n> every <dt> <step>` is n copies of the step, the first at t and
each dt microseconds after the one before (n is from 2 to 1048576). In a repeated `recv` the sequence of the datagram
(bytes 5 and 6 of the literal, little-endian) rises by one for each copy, modulo 65536; the other bytes are those of
the literal. The JSON form keeps the repeat as it is written.

**Outcomes of `recv`.** `accept`: the datagram was received (Section 2). **A datagram that carries the peer's CLOSE is
`accept`**; that the connection ended shows in `expect ended peer <reason>`. `discard`: no effect (Sections 5.1, 5.3 and
6.2), and every datagram after the connection has ended. `close 1`: this side found a protocol error in a datagram it
received; no other reason follows `close`. `any`, for a repeated feed that may run on past the end of the connection:
`accept`, or `discard` once the connection has ended. When the peer's CLOSE stands after the fault in the same datagram, the outcome
is `close 1` and the end is `error 1`, and the side closes with reason 1 as for any other protocol error.

**Causes** in `expect ended`: `closed` (this side's `close` step; the reason given there), `peer` (a CLOSE was received;
the reason as Section 5.6 reads it), `error` (this side found a protocol error; reason 1), `timeout` (given up with no
CLOSE: Section 5.3's 16384 datagrams or Section 5.6's silence; **the reason is the word `none`**). A testee may answer
`lost`, `silence` or `abandoned` in place of `timeout`; the driver reads each of the three as `timeout`. `expect ended
open` holds while the connection is open. A side has ended as soon as it closes; its CLOSE datagrams are still polled
after that.

**Delivery vectors do not judge HELLO content.** A delivery testee hands HELLO and PARAM up unread, like every other
message, and takes the peer's values from the `hello` step alone. It tests none of Section 4.5's rules for the body
("offered" present and equal to the connect word, ranges, a repeated parameter) or for the order (a first message of
another type, a second HELLO, a HELLO body over 4096 bytes): the codec vectors test the body, and a HELLO cannot be judged
whole here, since "offered" is compared with a connect word that no delivery setup holds. The rules a delivery testee does
test in a stream are Section 6.2's (a body over the side's own max_message), Section 6.3's and Section 6.5's (type, side,
place). A vector whose stream 0 begins with a message uses the well-formed HELLO of the example, `0903010101`, as that
first message, so that it also passes when the layer runs behind an endpoint that reads HELLO.

**The rules of Section 4.4 are outside.** The client's five seconds without a datagram and the server's removal of a
pending connection belong to the connect exchange. A testee may apply either rule, so a vector that runs five seconds or
longer feeds the side a datagram before 5000000, unless the side has closed by then, and no vector expects an end from
Section 4.4. Silence is counted from `open` until the first datagram is received.

**Bounds.** A conformance vector asserts **upper bounds only**: "a datagram covering these bytes by time t" (Section 5.4
lets a sender treat a datagram as lost earlier, and Section 5.3 lets it acknowledge sooner). A window's lower bound, an
`expect no datagram` or an `expect at most` needs a MUST NOT behind it (the rate of Section 5.5, the 30 seconds of Section
5.6, nothing after CLOSE, nothing over the mtu or the window), cited in `why`; an `expect at least` needs a MUST. A window
may open at the peer's first datagram without a MUST NOT: a datagram sent after one was received has flag bit 0 (Section
5.3), so `flags has 0` tells it from one sent before. Any other lower bound goes in a vector tagged `policy: alike` (the
values Section 5.4 gives "so that behaviour under loss is alike"), and what rests on a SHOULD in a vector tagged `policy:
should` (the keep-alive datagram of Section 5.6, the three CLOSE datagrams); a driver reports both and does not count
them as a failure.

**The liveness convention.** Two upper bounds of 500 milliseconds appear in many vectors, on the first send of a message
the side was given (a client's first datagram "at once", Section 4.4) and on the first datagram that carries a CLOSE
the session asked for. Neither is a number of the RFC: it is the time within which a side that is not stuck sends what it
has, and it is no more than a convention of these vectors. A vector that needs a bound the RFC gives uses that one.

**The driver runs the testee's own schedule for the whole vector.** It opens the connection at time 0, polls at every
step's time and at every wake time the testee reports, up to `end`, and records each datagram with the time it was polled.
At one time it executes the steps in file order, then polls. It evaluates the `expect` steps over that record (a window
selects datagrams by their time). At most 64 polls at one time: a wake that never moves fails the vector. Every recorded
datagram is checked against the **always-on rules**, whatever the vector asserts: its size is within the peer's mtu; no
stream byte lies at U + W or beyond (U from the acknowledgements the vector fed back; 4096, absolute, before the peer's
HELLO); after its CLOSE a side sends only the repeats of that CLOSE, within five seconds of the first; after receiving a
CLOSE it sends nothing; the datagrams it sends with no message are no more than the datagrams it received, and its sequences run from zero and rise by one for each datagram (modulo 65536; Section 5.1). A datagram
that the steps do not feed back with `recv` is lost to the peer. This is deterministic and dictates no policy.

**The reader** in `tools/kpnp_xvec.py` decodes the header, the framing and the STREAM and CLOSE bodies itself: a driver
does not trust the testee to describe its own datagrams.

### Pair scripts

A pair script in `delivery/pairs/<name>.txt` runs two implementations against each other: the driver opens one as the
client and the other as the server (then the reverse), shuttles every datagram between them on a virtual clock with
scripted loss, delay, reordering and duplication, polls each side at its wakes, sends the scripted messages, and checks that
the bytes delivered each way equal the bytes sent, in order, and the always-on rules. A script is lines `key: value`:

```
pair: loss-20
rfc: 5.3,5.4,6.4
why: <one sentence>
conn: 0x5E01C2A7
seed: 7
end: 120000000
own client: window = 65536, rate = 250000
own server: window = 65536, rate = 250000
link c>s: delay = 20000, jitter = 5000, loss = 200
link s>c: delay = 20000, jitter = 5000, loss = 200
send client: at 0 stream 0 type 48 bytes 8000
send server: at 0 stream 1 type 35 bytes 16384
close client: at 3000000 reason 0 text "done"
```

`own` gives a side's HELLO values (the units above). `link` gives a direction's `delay` and `jitter` (microseconds) and
`loss`, `reorder` and `dup` (per thousand): a datagram is lost with the chance `loss`; otherwise it is delayed by
`delay` plus a number from 0 to `jitter`, plus `2 * delay + 20000` with the chance `reorder`, and delivered a second
time `delay / 2 + 1000` later with the chance `dup`. The chances come from SplitMix64 started at `seed`, drawn for each
datagram in the order loss, jitter, reorder, duplication. `send` gives a message on stream 0 of the stated reserved type
(48 to 62 and even, which a receiver skips, Section 6.3) and length, with a body that is a fixed pattern of its
position; on stream 1 the type is FILEDATA (35, the one type of that stream), whose body is serial 1, entry 0, the
offset of its data in the scripted file, status 0, and data of the stated length (at most 16384, Section 12.3), the same
pattern. Each side sends HELLO (type 9, body `010101`) first on stream 0: the client at time 0, the server after the
client's HELLO is delivered. The driver gives each side the peer's declared values (the `hello` step) when the peer's
HELLO is delivered, and a side's scripted messages wait until it has sent its HELLO and read the peer's. `close` (at
most one) makes that side close; the other must end as `peer` with that reason. With no `close` a side stays open or
gives up for silence (`timeout`), not before 30 seconds without a received datagram (Section 5.6; a keep-alive is a
SHOULD, so a give-up after that is no fault).

## The delivery pipe

The pipe of the exchange vectors extends the pipe above: the same framing (`op ... end`, flushed, one request at a time).
A request is `op <name>`, then `path = literal` lines, then `end`; an answer is a status line, `path = literal` lines,
then `end`. The status is `ok`, `discard`, `close 1`, `open`, `unsupported` or `error <text>` (a request the testee cannot
serve, such as a `send` after the end; a vector that gets one fails). Every op but `hello` and `ended` carries `now = <t>`.
Hex bytes are written with or without spaces, and a 32-bit number as `0x` and eight hex digits. The ops, with every path
and word fixed:

| Op | Request paths | Answer |
|---|---|---|
| `hello` | none | `ok`; `testee = "<name>"`, `draft = "<number>"` |
| `open` | `side = client` or `server`; `conn = 0x5E01C2A7`; `own/<name> = <n>`; `peer/<name> = <n>`, or no `peer/` path at all for `peer = none` | `ok` |
| `recv` | `bytes = x"..."` | `ok` (the vector's `accept`; also for a datagram with the peer's CLOSE), `discard`, or `close 1`; then `msg/<i>/type = <n>`, `msg/<i>/place = "D"`, `"S0"` or `"S1"`, `msg/<i>/body = x"..."` for each message handed up, i from 0; and `delivered/<id> = x"..."` |
| `send` | `type = <n>`; `body = x"..."`; and either `stream = <id>`, or `direct = 1` with `expires = <t>` or `expires = none` | `ok` |
| `hello_peer` | `peer/<name> = <n>` | `ok` |
| `rate` | `rate = <n>` | `ok` |
| `close` | `reason = <n>`; `text = "<text>"` | `ok` |
| `poll` | none | `ok`; `bytes = x"..."` or `bytes = none`; `wake = <t>` |
| `ended` | none | `open` with no path; or `ok` with `cause = "<word>"`, `reason = <n>` or `reason = none`, `text = "<text>"` |
| `stats` | none | optional: statistics as `stats/<member> = <n>`; a testee may answer `unsupported` without failing a vector (no conformance vector uses it) |

- **Messages handed up** by `recv`: every message of a type the testee knows, in its place (Section 6.5), but PAD, STREAM
  and CLOSE, which the layer uses itself. HELLO and PARAM are handed up unread. A type skipped by Section 6.3 is not
  handed up. The order of `msg/<i>` is the order the messages are read in (Sections 6.2 and 6.4): a `"D"` message where
  it stands in the datagram, a stream message where the STREAM message that delivers its last byte stands, the
  messages one STREAM message makes whole in their stream's order. The driver compares per place, so no vector
  depends on the order between places.
- **`delivered/<id>` is per datagram:** the bytes of the stream that this datagram made delivered, in order, absent when
  it delivered none. The driver joins them for `expect delivered`. With `close 1` the messages and the bytes before the
  fault are still given (Section 5.6: the receiver acts on what stands before it).
- **`wake` is always a number**, an absolute time in microseconds, never `none`. A wake not later than the `now` of the
  poll means "poll again at this time" (at most 64 polls at one time). A testee with nothing scheduled answers a time
  after anything it could owe (an hour after `now`); the driver polls no wake later than `end`.
- **`cause`** is `"closed"`, `"peer"`, `"error"`, or for a give-up `"timeout"`, `"lost"`, `"silence"` or `"abandoned"`
  (the last three read as `timeout`). **`reason = none`** where no CLOSE gave one, which is every give-up; `closed` has
  the reason of the `close` op, `peer` the reason as Section 5.6 reads it, `error` has 1. `text` is shown as Sections 5.6
  and 6.1 have a text shown, and no vector compares it.
- `unsupported` for any op but `stats` is pending, as in the codec vectors, and a driver told to require an area turns
  it into a failure. `python tools/kpnp_vectors.py xcheck --testee CMD [--require delivery] vectors/delivery` runs the
  exchange vectors, `python tools/kpnp_vectors.py xpair --a CMD --b CMD vectors/delivery/pairs` the pair scripts.

### The JSON form of exchange vectors

`{"schema": 1, "file": "delivery/<area>.txt", "vectors": [...]}`. A vector is `{"name", "rfc": [..], "req": [..], "kind":
"exchange", "origin", "policy": [..], "why", "setup", "steps": [..], "end"}`. Times and other numbers are JSON numbers
(at most 2^53 - 1); bytes are `{"hex": "..."}` and texts `{"str": "..."}` (the bytes, as upper-case hex digits), and a
missing value is `{"none": true}`. `setup` is `{"side", "conn", "own": {name: n}, "peer": {name: n} or {"none": true}}`. A
step is `{"at", "to" (when it is a window), "op", ...}` with `op` one of `recv` (`bytes`, the whole datagram, and
`outcome`), `send_stream` (`stream`, `type`, `body`), `send_direct` (`type`, `body`, `until`), `hello` (`values`), `rate`
(`rate`), `close` (`reason`, `text`), `expect_datagram` and `expect_no_datagram` (`preds`, each `{"pred": "ack" | "ack_bits"
| "ack_delay" | "flags_has" | "size" | "stream_covers" | "stream_below" | "close" | "no_stream" | "no_message" | "seq" | "msg", ...}`), `expect_count` (`mode` `most` or `least`, `n`, `unit` `datagrams` or `bytes`, `preds`), a step that repeats has `"repeat": {"count", "every"}`,
`expect_delivered` (`stream`, `data`), `expect_message` (`type`, `place`, `body`) and `expect_ended` (`cause`, `reason`).

## Session vectors

An exchange vector drives the delivery layer alone. A **session vector** drives a whole endpoint, a server or a
client, through the messages of Sections 4.5, 4.6, 5.6, 6.5, 7.1, 7.2, 8, 9.1, 10, 11 and 12: the order and size of HELLO,
PARAM, the succession of LEVEL serials, READY and ENTER, the messages a side discards by their serial, SNAP, INPUT,
EVENT, the files of a level, and CLOSE. Vectors are in
`session/<area>.txt`, their mirror in `json/session/<area>.json`; a file is laid out as an exchange file, and the names
of all vectors (`core/`, `delivery/` and `session/`) are unique together. One example:

```
vector: level-serial-1-then-3
kind: session
rfc: 7.1
req: REQ-LEVEL-007
origin: hand
why: a LEVEL with serial 3 after serial 1 is not one more than the serial before: a protocol error
setup: side = client, conn = 0x5E01C2A7
step: at 50000 recv x"40A7C2015E0000" stream 0 0 x"09 03 01 01 01 0B 1E 01 ..." -> accept
step: at 150000 recv x"40A7C2015E0100" stream 0 37 x"0B 1E 03 ..." -> close 1
step: at 150000..1050000 expect no event level
step: at 150000..650000 expect datagram: close 1
step: at 1050000 expect ended error 1
end: 1050000
```

**The connection.** The testee opens its connection at time 0, as its engine would after the connect exchange of
Sections 4.1 to 4.3: a server testee accepts a connect request that carries the word `kpnp=1` and answers it with the
setup's identifier (`conn`); a client testee sends the word `kpnp=1` and reads the accept-line `client_connect kpnp=1
cid=<conn>`. The vector plays the peer: its datagrams carry the identifier, and the client the vector plays sends its
first datagram at time 0; the server the vector plays sends nothing before it has received one (Section 4.2), so a
client vector feeds its first datagram after time 0, at 50000. Every vector feeds a datagram well before 5000000 and
runs for less than 30 seconds, so the rules of Sections 4.4 and 5.6 for silence never end it.

**Fields** are those of an exchange vector, with `kind: session`. **Setup**: `side` (`client` or `server`), `conn`, and
`own/<name>` for a HELLO value the testee must state (`mtu`, `rate`, `window`, `max_message`, `ack_delay`, as in an
exchange setup, and for a client `max_entities`, from 1 to 4294967295); a value left out is the testee's own. There is no `peer` in the setup: the peer's values are what
the HELLO in the vector's datagrams says.

**Steps.** `at <t>`, or `at <a>..<b>` for an expect step, then:

| Step | Meaning |
|---|---|
| `recv x"..." [helper...] -> <outcome>` | a datagram from the peer, as in an exchange vector, with the same helpers and outcomes (`accept`, `discard`, `close 1`, `any`); it may repeat |
| `level` | a server's game sends its level to the connection (Sections 7.1 and 11.1): LEVEL, the classes READY needs (one of kind 4 and at least one of kind 2), and READY. The first `level` sends the level the server runs; each later one starts the next level, with the same game directory, and sends it. The serial is the server's (1 for the first, one more for each after it) |
| `enter <serial>` | a client's game has loaded the level of that serial and asks to send ENTER; a client may refuse (it has not read that level's READY, Section 11.1), which is an accepted outcome: the expect steps judge what it sent |
| `tick <n>` | a server's game stores tick n of its current level: the testee's player (the class of kind 2 its level declares, which has no field) and no other entity |
| `snapshot` | a server's game asks a snapshot of the newest tick for the connection (Section 8.1); a server may refuse (before ENTER, Section 11.1), which is an accepted outcome: the expect steps judge what it sent |
| `command` | a client's game gives one movement command, a row of the input class (which has no field, Section 10); a client may refuse (before a level, or before it has sent ENTER), an accepted outcome |
| `manifest path = "<path>", size = <n>, flags = <n>, hash = x"<32 bytes>"` | a server's game lists one file for its level (Section 12.1), before its first `level`; each step is the next entry, numbered from zero |
| `file_bytes serial = <n>, entry = <n>, offset = <n>, bytes = x"..."` | a server's game gives bytes of the file a `file_need` asked for (Section 12.3) |
| `answer <serial> <entry> have\|fetch\|skip [from <n>]` | a client's game answers a `file_want` (Section 12.2); `from` is the bytes it holds, with `fetch` |
| `close <reason> "text"` | the game closes the connection |
| `expect datagram: ...`, `expect no datagram`, `expect at most ...`, `expect at least ...` | as in an exchange vector, with the same predicates and `snap` and `input` (below) |
| `expect event <kind>[: <name> = <value>, ...]` | the side handed its game an event of that kind, with those values |
| `expect no event <kind>[: ...]` | it handed none |
| `expect sent <type> [x"<first bytes of the body>"]` | a message of that type, whose body begins with those bytes, is on the side's stream 0 as its datagrams carried it |
| `expect sent <type> [x"..."] before datagram: <predicate>, ...` | a datagram that satisfies every predicate is sent in the window, and the message is on stream 0 in that datagram or an earlier one (the message may come before the window) |
| `expect not sent <type> [x"..."]` | none is |
| `expect ended <cause> <reason>`, `expect ended open` | as in an exchange vector |

**The predicates `snap` and `input`** read the head of a message directly in the datagram: `snap` holds for a datagram
with a SNAP (Section 8.1), and `input` for one with an INPUT (Section 10), that has every value the predicate names,
written `snap <name> = <n>, <name> = <n> ...`. The names of `snap` are `level`, `number`, `base` (the number of the
base, written as a number, not as the difference the body carries; 0 for no base), `tick`, `part` (the part number,
half of "pf"), `parts` (part + 1, for the part marked last only: a part not marked last has no `parts`) and `input`
(the "input" field, which only part 0 has); those of
`input` are `level`, `snap`, `newest` and `count`. A predicate with no name holds for any such message. A comma after a
value goes on with the same predicate when a name of it and `=` follow, and starts the next predicate otherwise:
`input snap = 1, snap number = 2` is two predicates.

An `expect event`, `no event`, `sent` or `not sent` at one time `t` holds **by** `t` (from the start of the run); with a
window it holds within the window. The times of these expectations, like the 500 milliseconds of the liveness
convention, are generous bounds within which a side that is not stuck has acted; they are not deadlines the RFC sets. An event or a message counts at the time of the poll after which the driver saw
it. A `no event` or `not sent` rests on a MUST: Section 11.1's "MUST ignore" and "MUST NOT send ENTER", for instance.

**Events** are what a side hands its game once it has read a message; a vector names a kind and any of its values:

| Event | When | Values |
|---|---|---|
| `hello` | the peer's HELLO is read (Section 4.5) | none |
| `level` | a LEVEL is read and its level is current (Section 7.1, a client) | `serial`, `flags`, `tick_usec`, `player`, and the texts `game` and `map` |
| `class` | a CLASSDEF is read (Section 7.2, a client) | `class` (its number) and `class_kind` |
| `ready` | a READY of the current level is read (Section 11.1, a client) | `serial` |
| `enter` | an ENTER of the current level is read (Section 11.1, a server) | `serial` |
| `param` | a PARAM is read (Section 4.6) | `rate` and `snap_usec` when the PARAM carries them, as the side reads them: a rate below 2500 is 2500, and a client reads a server's `snap_usec` as whole ticks |
| `snapshot` | a snapshot is complete (Sections 8.1 and 8.4, a client) | `number`, `tick`, and `entities`: how many entities it holds |
| `input` | a command is taken (Section 10, a server): one for each command, in order | `command`, its number |
| `event` | an event record is read (Section 9.1, a client) | `class`, `tick`, and `predicted`: its "cmd" when the client ran that command in prediction, else 0 |
| `file_want` | a MANIFEST entry is read (Section 12.2, a client): the game answers it | `serial`, `entry`, `size`, `flags`, `hash` (hex, 32 bytes), and the text `path` |
| `file_http` | the entry is to be fetched with a GET (Section 12.4, a client) | `serial`, `entry`, `size`, `hash`, and the text `base_url` |
| `file_resume` | an in-band fetch resumes (Section 12.3, a client): the game gives the bytes it holds | `serial`, `entry`, `from` |
| `file_data` | bytes of a FILEDATA are read (Section 12.3, a client) | `serial`, `entry`, `offset`, `data` (hex) |
| `file_done` | the file is whole, with the entry's size and hash (Section 12.5, a client) | `serial`, `entry` |
| `file_failed` | the entry cannot be had (Sections 12.2 to 12.4, a client) | `serial`, `entry`, and the text `why`, a line for a person: no vector names it |
| `file_need` | a FILEREQ is read and stream 1 has room (Section 12.3, a server): the game gives bytes | `serial`, `entry`, `offset`, `max_bytes` (the most bytes `file_bytes` may give) |

A vector can expect `file_http` and `file_resume` but not answer them yet: the grammar has no step for the pipe's
`client_bytes`, `client_done`, `client_fail` and `file_fail`.

**Always-on rules.** Every datagram the testee sends is checked against the always-on rules of the exchange vectors,
with the peer's values taken from the HELLO the vector fed it (576 bytes and the absolute stream bound of 4096 until a
datagram with a whole HELLO is accepted); and the driver reads the testee's stream 0 back from its datagrams (the first
copy of each byte, Section 6.4) and its messages directly in a datagram, and checks: the first message of stream 0 is
HELLO and there is no second (Section 4.5); every core message is one the testee's side sends, in a place Section 6.5
allows; a client's first datagram carries stream 0 from offset 0 unless it carries a CLOSE (Section 4.5). The reader is
`tools/kpnp_xvec.py`, as for the exchange vectors.

### The session pipe

The pipe of the session vectors is the delivery pipe's framing, with these ops (every op but `hello` carries `now`):

| Op | Request paths | Answer |
|---|---|---|
| `hello` | none | `ok`; `testee = "<name>"`, `draft = "<number>"` |
| `open` | `side = client` or `server`; `conn = 0x5E01C2A7`; `own/<name> = <n>` | `ok` once the connection is open as "The connection" says, else `error` |
| `recv` | `bytes = x"..."` | `ok` (the vector's `accept`), `discard` or `close 1`; no path |
| `level` | none | `ok`, or `error` when the server cannot send its level |
| `enter` | `serial = <n>` | `ok`, or `error` for a refusal |
| `tick` | `tick = <n>` | `ok`, or `error` when the server cannot store the tick |
| `snapshot` | none | `ok`, or `error` for a refusal |
| `command` | none | `ok`, or `error` for a refusal |
| `manifest` | `count = <n>` (1 to 16); `entries/<i>/path = "<path>"`, `/size = <n>`, `/flags = <n>`, `/hash = x"<32 bytes>"`, i from 0 | `ok`: the server's game lists those files for its level (Section 12.1), numbered on from the entries of an earlier `manifest`; `error` for a refusal, and for any `manifest` after the first `level`: the manifest goes with the level |
| `file_bytes` | `serial`, `entry`, `offset`; `bytes = x"..."` | `ok`: the server's game gives bytes of the file a `file_need` asked for (Section 12.3); `error` for a refusal |
| `file_fail` | `serial`, `entry` | `ok`: the server's game cannot read that file; `error` for a refusal |
| `answer` | `serial`, `entry`; `answer = have`, `fetch` or `skip`; `from = <n>` (with `fetch`: the bytes the game holds; 0 when left out) | `ok`: the client's game answers a `file_want` (Section 12.2); `error` for a refusal |
| `client_bytes` | `serial`, `entry`, `offset`; `bytes = x"..."` | `ok`: the client's game gives bytes of the entry, answering a `file_resume` or a `file_http`; `discard`: they would pass the entry's size, none is taken and that fetch is over; `error` for a refusal |
| `client_done` | `serial`, `entry` | `ok`: the GET a `file_http` asked for is complete (Section 12.4); `error` for a refusal |
| `client_fail` | `serial`, `entry` | `ok`: that GET failed, or the bytes a `file_resume` asked for cannot be read; `error` for a refusal |
| `close` | `reason = <n>`; `text = "<text>"` | `ok` |
| `poll` | none | as the delivery pipe: `bytes = x"..."` or `bytes = none`; `wake = <t>` |
| `events` | none | `ok`; the events given since the last `events`, in order: `event/<i>/kind = "<kind>"` and `event/<i>/<name> = <value>` for its values (a number; a text for `game`, `map`, `path`, `base_url` and `why`; hex for `hash` and `data`), i from 0. A testee leaves out a kind this table does not name |
| `ended` | none | as the delivery pipe; `cause` is `"closed"`, `"peer"`, `"error"` or a give-up's word, and a testee may give another word for an end no vector expects |

`discard` from `client_bytes` is not the `discard` of a datagram: the bytes are not taken, and the fetch they belonged
to is over. The driver compares the hex values of an event (`hash`, `data`) byte for byte. A
testee may answer `error` to `events` when it was given more events, or more bytes of file events, than it keeps
between two `events` (kpnp-etestee: 256 events, 131072 bytes); a run that gets one fails.

The driver calls `events` and then `ended` after it has polled at each time. `python tools/kpnp_vectors.py xcheck
--testee CMD [--require session] vectors/session` runs the session vectors; `--require session` makes every area of
`session/` required.

### The JSON form of session vectors

As the exchange vectors' form, with `"kind": "session"`, `setup` `{"side", "conn", "own": {name: n}}`, and the step ops
`recv`, `level`, `enter` (`serial`), `tick` (`tick`), `snapshot`, `command`, `manifest` (`path` as `{"str": "..."}`,
`size`, `flags`, `hash` as `{"hex": "..."}`), `file_bytes` (`serial`, `entry`, `offset`, `bytes` as `{"hex": "..."}`),
`answer` (`serial`, `entry`, `answer`, and `from` when the step gives it), `close`, the expect ops of the exchange form
but `expect_delivered` and `expect_message`, `expect_event` and `expect_no_event` (`kind`, `values`: `{name: n}`, a text
as `{"str": "..."}`, bytes as `{"hex": "..."}`), and `expect_sent` and `expect_not_sent` (`type`, `prefix` as `{"hex":
"..."}` when the step gives one, and for `expect_sent` `before`, a list of predicates, when the step gives it). The
predicates `snap` and `input` are `{"pred": "snap", "values": {name: n}}`.

## Adding a vector

1. Write it in the area file it belongs to, after the vectors of the same message, with a name no other file uses.
   Give `section`, `kind`, `outcome` and `origin`; give `req` when an RFC requirement is what the vector shows.
   Write `bytes` by hand from the RFC, not with the code under test; a vector that only repeats what an
   implementation does proves nothing.
2. For a body that depends on declarations, name a setup with `uses`; add a setup if no existing one holds the
   declarations the body needs.
3. Run `python tools/kpnp_vecfmt.py --write vectors`, which checks the sources and writes the JSON, and commit both.
