# Kingpin Network Protocol

The Kingpin Network Protocol (KPNP) is a second network protocol for Kingpin: Life of Crime clients and servers,
offered beside the protocol of Kingpin 1.21 (protocol 32). This repository holds its specification, so that any
client or server can implement it from the text alone: Community Kingpin's own client and server
([kp-community/Kingpin](https://github.com/kp-community/Kingpin)), and any other engine, server, tool or library that
wants to talk to them.

## What the protocol is

- **Opt-in, beside protocol 32.** A client asks for it with one extra word on its protocol 32 connect request, and a
  server that speaks it answers. Clients and servers that do not ask for it, Kingpin 1.21, kpded2 and the community
  patch among them, see protocol 32 exactly as before; a server with the protocol turned on adds one key to its
  server information.
- **Built for change.** Datagrams carry per-datagram acknowledgement, reliable byte streams and messages that each
  carry a type and a length. The server declares every replicated field, resource table and file at the start of a
  level, so entity types, fields and features can be added later as named extensions, without a new protocol
  version.
- **One specification, many implementations.** The specification is written so that two programs built separately,
  from different source trees, agree on every byte. Nothing in it depends on Community Kingpin's source.

## What is here

| Path | What |
|---|---|
| `rfcs/` | The specification: KP-RFC 0003, "Kingpin Network Protocol, Version 1", in RFC form (plain text). |
| `vectors/` | Test vectors for implementers: encoded messages with their decoded meaning. |
| `include/kpnp/` | libkpnp's interface headers (MIT). |
| `src/` | libkpnp's implementation (GPL-2.0-or-later). |
| `tests/` | libkpnp's tests: unit tests, header checks and the subjects each test covers. |
| `cmake/` | The build's CMake modules: compiler flags, source and test registration. |
| `fuzz/` | Fuzz targets for libkpnp's decoders and endpoints, with their seed corpora. |

## Implementation

libkpnp, the protocol's library, lives here, written in C11. The implementation is under GPL-2.0-or-later. The
interface headers in `include/kpnp/` are under the MIT licence, so that any engine or tool can use them. The library
is built with CMake presets (`CMakePresets.json`): for example `cmake --workflow --preset gcc` configures, builds
and tests.

A server's `conn_arena_budget` of 0 selects the default connection memory, which keeps up to four file pieces in
flight on stream 1. An explicit budget, however large, keeps one: a file then fetches at about a quarter of the
default's speed. It is never refused for that, so pass 0 unless a smaller ceiling is needed.

## Interface stability

libkpnp's interface is API v1, frozen since the commit that added `tests/api/api_v1.lock.txt`. It is the headers engine
code includes: `kpnp/kpnp.h`, `kpnp/types.h`, `kpnp/ports.h`, `kpnp/diag.h`, `kpnp/version.h`, `kpnp/export.h`,
`kpnp/codec/negotiate.h` and `kpnp/codec/gamebytes.h`.

- **Frozen means additions only.** A later revision may add a function, a constant, a result code, a cause, a flag
  bit, a diagnostic code or an event kind, each at the end of its list and never reusing a number; a member at the end
  of a struct that starts with `size` (zero meaning what the struct meant before); a meaning for a `pad` (zero
  meaning as before); or accept a call it used to refuse. Each addition raises `KPNP_API_REVISION`. Anything else,
  such as a member moved, retyped or removed, a value given another meaning, a diagnostic's kind changed or a call
  refused that was accepted, is incompatible: it raises `KPNP_API_VERSION` and needs the maintainer's approval.
- **Check both numbers once at start-up.** A caller checks that `kpnp_api_version()` equals the `KPNP_API_VERSION` it
  was built with and that `kpnp_api_revision()` is at least the `KPNP_API_REVISION` it was built with.
  `kpnp_api_compatible(kpnp_api_version(), kpnp_api_revision())` in `kpnp/kpnp.h` makes that check.
- **Provisional parts.** The demo calls, `kpnp_demo_player_config` and `kpnp_demo_rec_stats`, and the HTTP fetch
  (`KPNP_CEV_FILE_HTTP`, `kpnp_client_file_done` and what the `url` members mean) are marked provisional: they may
  change with a revision until the engine uses them. The numbers they use and the places of the members they use stay
  as they are.
- **Not covered.** The tools headers (`kpnp/codec.h` and the rest of `kpnp/codec/`, `kpnp/registry.h`, `kpnp/arena.h`)
  are for tools, which build against the library they ship with.
- **Pin a release or a commit.** A consumer pins a release tag (the current is `v0.4.3`, after `v0.4.2`, `v0.4.1`,
  `v0.4.0`, `v0.3.1`, `v0.3.0`, `v0.2.0` and the first, `v0.1.0`; all are pre-releases while the specification is a
  draft) or a commit of this repository. `v0.4.0` is the first release at `KPNP_API_REVISION 3`, which adds the messages
  of an extension's block (`kpnp_server_ext_send`, `kpnp_client_ext_send`, the `EXT_MESSAGE` events and the demo
  player's list of extensions), the mark of a row whose fresh fields changed (`kpnp_rows.afresh`), and the list of the
  calls that change the connections due and the wake time.

The test `api.frozen` holds the headers to the lock (`tools/gen_api_lock.py`): every function (exported with
`KPNP_API`, or `static inline` with its body), typedef, struct member, constant and preprocessor line, members and
enum constants in their order, with each addition recorded under the revision that made it. It also enforces "at the
end of its list" (a new constant only after an enum's locked ones, never with a number the enum uses) and "a struct
that starts with `size`" (no other struct, and no value type, gains a member). The behaviour half of the promise (what
a value means, which calls are accepted, a diagnostic's kind) is held by the unit tests and `api.stats`, not by the
lock. The library's own version (0.4.3) is separate and says nothing about the interface.

## Status

KP-RFC 0003 is a draft. It is not a published specification yet, and it may change in any way until it is. The draft
number is in the document's header, and its last appendix records what each draft changed.

The protocol's first implementation is being written in Community Kingpin's client and server. Other projects are
welcome to follow the drafts and to raise anything the text leaves unclear or unimplementable: that is what the drafts
are for.

## Related documents

- KP-RFC 0001, "Building on the Engine", in kp-community/Kingpin: how other projects build on Community Kingpin's
  source. This protocol is separate from it: a program implements the protocol without using that source.
