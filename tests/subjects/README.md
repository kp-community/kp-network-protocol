<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Test subjects

Every test of libkpnp says what it proves. A component keeps its claims in its own fragment here,
`tests/subjects/<name>.json`, so that components built in parallel never edit one file. `tools/check_subjects.py`
checks the fragments.

## The fragment

```json
{"schema": 1,
 "subjects": [
  {"test": "unit.bytes", "case": "varint_accept_a2", "level": "L2",
   "covers": ["REQ-INT-001", "primitive:varint"], "presets": "all",
   "reference": null}]}
```

| Field | Meaning |
|---|---|
| `test` | The ctest name, as `ctest -N` lists it (`unit.bytes`, `nocompile.int_as_tick`, `tools.model`). |
| `case` | The name of one acutest case, or `null` for the whole program. |
| `level` | How much the test proves: `L1` did not crash (hostile input, no sanitizer report), `L2` did something (an observable effect is asserted), `L2x` two implementations agree, `L3` matches a reference that a person verified, that a publisher checked, or that a reader derived independently. |
| `covers` | The requirement ids and axis items the test is evidence for. At least one. |
| `presets` | `"all"`, or a list of presets of `CMakePresets.json` the claim holds for (`["gcc", "clang"]`), each named once. A build tree `build/<preset>-<host>` belongs to the preset before its last `-`. |
| `reference` | `null`, or for `L3` (required there) `{"what": "...", "checked_by": "owner", "date": "YYYY-MM-DD"}`. `checked_by` is `"owner"` (the owner verified it) `"NIST"` or `"IETF"` (a published reference, checked by its publisher: a NIST example or an RFC test vector), or `"independent"` (a reader derived the vector's bytes and outcome from its values and the RFC alone, never having seen the vector's bytes, the other vectors or either codec, and the derivation matched; allowed only for test `vectors.c` with a case, which is a vector); nothing else makes a claim `L3`. The date is not in the future. |

A subject is a claim about one test and one level. A test that proves several things at several levels has several
subjects. The same test, case and level may be listed only once across all fragments, and a fragment lists at
least one subject.

## What `covers` may name

A requirement id, `REQ-<AREA>-<nnn>`: it must be in `tests/data/rfc-requirements.json` and active. Or an axis item,
written `<axis>:<item>` (the id never starts with `axis:`):

| Axis | Items | Where the list comes from |
|---|---|---|
| `msg` | `msg:<NAME>`, a core message type | `tests/data/rfc-tables.json`, messages |
| `param` | `param:<name>`, a HELLO parameter | the same file, hello_params |
| `close` | `close:<n>`, a close reason | the same file, close_reasons |
| `enc` | `enc:<form>/<enc>`, a field form and encoding | the same file, encodings |
| `record` | `record:entity`, `player`, `event`, `input`, `client_event`, and `baseline` | the class kinds of `tests/data/rfc-tables.json` (a space in a name becomes `_`), plus `baseline`, the one record shape that is not a class kind |
| `tb` | `tb:TB1` to `tb:TB7`, the trust boundaries | the checker |
| `port` | `port:K2`, `port:K3`, `port:files`, `port:http` | the checker |
| `negotiation` | `negotiation:accept`, `fallback`, `refusal`, `abandon`, `544` (the 544-byte rule) | the checker |
| `primitive` | `primitive:varint`, `zigzag`, `bits`, `string`, `text`, `run` (RFC Section 6.1) | the checker |
| `type` | `type:<kpnp type>`, a type of the public interface | the typedefs of `include/kpnp/` |
| `rule` | `rule:R0` to `rule:R7`, the structure rules of the model check | `tools/check_model.py` |
| `api` | `api:<function>`, a public library function | the `KPNP_API` declarations of `include/kpnp/` |
| `tool` | `tool:<script>`, a script of `tools/` (`tool:check_model`) | the `*.py` files of `tools/` |

The record shapes use the RFC's names: the class kind that carries a client's commands is `input`, as in the RFC.
The headers are read with the declaration scanner of `tools/check_model.py`, so the two scripts never read a header
differently; that check also makes sure that the value types of `tools/model.json` are declared in public headers.

An item that is not in its list is refused, so a mistyped name or a function that was renamed shows up at once.

## Checking

```
python tools/check_subjects.py                              # every fragment of tests/subjects
python tools/check_subjects.py --build build/gcc-Windows    # and: against that build tree
python tools/check.py --quick                               # the model check and this one
```

With `--build`, every subject whose presets include the tree's preset must name a test the tree registers, and a
subject with a case must name a case of the tree's `junit/<test>.xml` (the report acutest writes), so the tests
must have run there. The registered tests are read from the tree's `CTestTestfile.cmake` files, which is the list
`ctest -N` prints; nothing is run. `tools/check.py` runs the check after each preset that passed, on that preset's
tree. The ctest test `tools.subjects` runs the checker against good and bad fixture fragments
(`tools/tests/fixtures/subjects/`) and against the fragments here, with `--build` on its own build tree.

## Adding a fragment

Name the file after the component, list its tests, and run the checker. A test that no fragment
mentions is not wrong, but it claims nothing.
