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
| `vectors/` | Test vectors for implementers: encoded messages with their decoded meaning (to come). |
| `include/kpnp/` | libkpnp's interface headers (MIT). |
| `src/` | libkpnp's implementation (GPL-2.0-or-later). |
| `tests/` | libkpnp's tests: unit tests, header checks and the subjects each test covers. |
| `cmake/` | The build's CMake modules: compiler flags, source and test registration. |
| `fuzz/` | Fuzz targets for libkpnp's decoders (to come). |

## Implementation

libkpnp, the protocol's library, lives here, written in C11. The implementation is under GPL-2.0-or-later. The
interface headers in `include/kpnp/` are under the MIT licence, so that any engine or tool can use them. The library
is built with CMake presets (`CMakePresets.json`): for example `cmake --workflow --preset gcc` configures, builds
and tests.

## Status

KP-RFC 0003 is a draft. It is not a published specification yet, and it may change in any way until it is. The draft
number is in the document's header, and its last appendix records what each draft changed.

The protocol's first implementation is being written in Community Kingpin's client and server. Other projects are
welcome to follow the drafts and to raise anything the text leaves unclear or unimplementable: that is what the drafts
are for.

## Related documents

- KP-RFC 0001, "Building on the Engine", in kp-community/Kingpin: how other projects build on Community Kingpin's
  source. This protocol is separate from it: a program implements the protocol without using that source.
