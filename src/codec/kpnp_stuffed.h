/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Private helpers shared by the stuffed-text splitter, the client console check and the server's sign-on check (10,
   16 "cmd"). */

#ifndef KPNP_STUFFED_PRIV_H
#define KPNP_STUFFED_PRIV_H

#include <stdbool.h>

#include "kpnp/types.h"

/* 10, 16 "cmd", REQ-REG-015, REQ-INPUT-016: whether the first word of text, found with every byte from 0x80
   on separating as well (before the word and at its end, not inside double quotes), letter case included, is one
   of the 8 protocol 32 sign-on or download commands ("new", "configstrings", "baselines", "begin", "download",
   "nextdl", "download5", "nextdl2"). */
bool kpnp_cmd_is_p32_signon(kpnp_span text);

/* 16 "cmd", REQ-REG-008 to REQ-REG-010: the text of a whole command after its first word (quoted or not), as the
   splitter takes it for a "cmd": quotes kept, the separators at both ends removed, nothing when no further word
   follows or command has no word. A discarded "cmd" is a sign-on text when kpnp_cmd_is_p32_signon holds for it. */
kpnp_span kpnp_stuffed_cmd_text(kpnp_span command);

#endif /* KPNP_STUFFED_PRIV_H */
