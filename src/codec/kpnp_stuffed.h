/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Private helper shared by the stuffed-text splitter and the client console check (10, 16 "cmd"). */

#ifndef KPNP_STUFFED_PRIV_H
#define KPNP_STUFFED_PRIV_H

#include <stdbool.h>

#include "kpnp/types.h"

/* 10, 16 "cmd", REQ-REG-015, REQ-INPUT-016: whether the first word of text by the argument split of 4.1.1 (exact
   case) is one of the 8 protocol 32 sign-on or download commands ("new", "configstrings", "baselines", "begin",
   "download", "nextdl", "download5", "nextdl2"). */
bool kpnp_cmd_is_p32_signon(kpnp_span text);

#endif /* KPNP_STUFFED_PRIV_H */
