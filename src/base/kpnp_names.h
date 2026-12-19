/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Names, extension names, game directory names and manifest paths: the only code that fills the checked-string
   types of kpnp/types.h (parse, don't validate). Level 0: it uses only kpnp/types.h.

   Results: KPNP_OK; KPNP_E_INVALID for a NULL argument, and for a kpnp_manifest_path or kpnp_path whose len is
   beyond its type's largest (KPNP_PATH_MAX), which only a value built by hand can have: it is refused before any
   byte is read or copied; KPNP_E_MALFORMED for a zero byte or anything else the grammar refuses (a zero byte is
   tested first, so it is MALFORMED whatever else is wrong); KPNP_E_RANGE for a length outside the range (the empty
   string included, where the range starts at 1), tested after the zero byte and before the grammar. A refusal
   leaves *out untouched.

   These functions only classify. Whether a refusal is a protocol error, a discard or "treat the entry as content
   that could not be fetched" (12.5) is for the calling codec or state machine. */

#ifndef KPNP_NAMES_H
#define KPNP_NAMES_H

#include "kpnp/types.h"

/* 6.1: 1 to 63 bytes, a letter first, then A-Z, a-z, 0-9, "_" and "." */
kpnp_result kpnp_name_parse(kpnp_span s, kpnp_name *out);

/* The same for a NUL-terminated string. */
kpnp_result kpnp_name_from_cstr(const char *s, kpnp_name *out);

/* 7.4: a name that begins with a lower-case letter is the registry's. */
bool kpnp_name_is_registry_form(const kpnp_name *n);

/* 4.7: the extension name syntax, at most 63 bytes. Sets draft to 1 for a draft name and 0 for a final one, and
   prefix_len to the length of the prefix. */
kpnp_result kpnp_ext_name_parse(kpnp_span s, kpnp_ext_name *out);

/* 7.1, REQ-LEVEL-010: 1 to 63 bytes of A-Z, a-z, 0-9, "_" and "-". */
kpnp_result kpnp_gamedir_parse(kpnp_span s, kpnp_gamedir *out);

/* 12.1, REQ-MANIFEST-002: a string of at most 127 bytes. Any non-zero byte is accepted, and so is the empty
   string: 12.1 gives only an upper bound. */
kpnp_result kpnp_manifest_path_parse(kpnp_span s, kpnp_manifest_path *out);

/* 12.1, REQ-MANIFEST-007, REQ-MANIFEST-009: *equal is whether the two paths are equal when letter case is
   ignored. 12.1: letters are folded for ASCII only (A-Z and a-z); bytes 0x80 and up are compared as they are. */
kpnp_result kpnp_manifest_path_eq_nocase(const kpnp_manifest_path *a, const kpnp_manifest_path *b, bool *equal);

/* 12.5 bullets 1 and 2, REQ-CHECK-001, REQ-CHECK-002: a manifest path that is relative, uses "/" between parts,
   has no part that is empty, "." or ".." or that ends with ".", holds only A-Z, a-z, 0-9, "_", "-", "." and "/",
   and has no part that, up to its first ".", is CON, PRN, AUX or NUL, or COM or LPT followed by a digit, in any
   letter case. The empty path is refused with KPNP_E_RANGE (12.1 gives only an upper bound, and an empty path has
   no part), every other refusal with KPNP_E_MALFORMED.
   12.5, REQ-CHECK-002: "COM or LPT followed by a digit" is read as the RFC's words give it: the part up to its
   first "." is COM or LPT and one digit, 0 included (COM0 is refused). Whether a longer run such as COM10, or a
   stem such as com1x, is also meant is a question the RFC leaves open; this reading lets both pass, and no caller
   or test relies on either answer. The checks of bullets 3 to 5 (content types, the temporary name, the size
   limit) are the store's. */
kpnp_result kpnp_path_check(const kpnp_manifest_path *m, kpnp_path *out);

/* 12.5: *out is the bytes after the last "." of the last part; empty (kpnp_span_of(NULL, 0)) when there is none.
   *out points into p. */
kpnp_result kpnp_path_file_type(const kpnp_path *p, kpnp_span *out);

#endif /* KPNP_NAMES_H */
