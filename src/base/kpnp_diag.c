/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The diagnostic table of kpnp/diag.h (kpnp_diag_info_of, kpnp_diag_count) and the statistics helpers of
   kpnp_diag.h. The table is the one place that gives a code its name, section, requirement, result, text and
   kind; its row for code n is at index n - 1. */

#include <string.h>

#include "base/kpnp_count.h"
#include "kpnp_diag.h"

#define TEXT(s) {(const uint8_t *)(s), sizeof(s) - 1u}

/* One row: the enum name gives the name text, the rest is stated. */
#define ROW(code, section, req, result, kind, text) \
	{(uint32_t)sizeof(kpnp_diag_info), (code), TEXT(#code), TEXT(section), TEXT(req), TEXT(text), (result), (kind)}

static const kpnp_diag_info table[] = {
	ROW(KPNP_DIAG_SHORT_HEADER, "5.1", "REQ-HDR-005", KPNP_DISCARDED, KPNP_DIAGK_DISCARD,
	    "a datagram shorter than a header was discarded"),
	ROW(KPNP_DIAG_BAD_FLAGS, "5.1", "REQ-HDR-006", KPNP_DISCARDED, KPNP_DIAGK_DISCARD,
	    "a datagram whose bits 6 and 7 are not as given was discarded"),
	ROW(KPNP_DIAG_SEALED, "5.1", "REQ-HDR-007", KPNP_DISCARDED, KPNP_DIAGK_DISCARD,
	    "a datagram marked sealed was discarded, no sealing extension being active"),
	ROW(KPNP_DIAG_WRONG_CONN, "5.1", "REQ-HDR-008", KPNP_DISCARDED, KPNP_DIAGK_DISCARD,
	    "a datagram with another connection's identifier was discarded"),
	ROW(KPNP_DIAG_BAD_FRAMING, "6.2", "REQ-FRAME-002", KPNP_DISCARDED, KPNP_DIAGK_DISCARD,
	    "a datagram whose messages cannot be read as the framing requires was discarded"),
	ROW(KPNP_DIAG_DUPLICATE, "5.3", "REQ-ACK-002", KPNP_DISCARDED, KPNP_DIAGK_COUNT_ONLY,
	    "a datagram whose sequence was received before was discarded"),
	ROW(KPNP_DIAG_TOO_OLD, "5.3", "REQ-ACK-002", KPNP_DISCARDED, KPNP_DIAGK_COUNT_ONLY,
	    "a datagram whose sequence is too far below the highest received was discarded"),
	ROW(KPNP_DIAG_AFTER_CLOSE, "5.6", "REQ-CLOSE-008", KPNP_DISCARDED, KPNP_DIAGK_COUNT_ONLY,
	    "a datagram of a connection that has closed was discarded"),
	ROW(KPNP_DIAG_DIRECT_EXPIRED, "5.5", "", KPNP_OK, KPNP_DIAGK_COUNT_ONLY,
	    "a direct message was dropped unsent at its expiry"),
	ROW(KPNP_DIAG_ACK_IGNORED, "5.3", "REQ-ACK-003", KPNP_OK, KPNP_DIAGK_SURVIVED,
	    "an acknowledgement of a sequence not sent, or too old, was ignored"),
	ROW(KPNP_DIAG_RTT_NO_SAMPLE, "5.3", "", KPNP_OK, KPNP_DIAGK_SURVIVED,
	    "an acknowledgement gave no round-trip sample"),
	ROW(KPNP_DIAG_STREAM_UNKNOWN, "6.4", "REQ-STREAM-010", KPNP_E_PROTOCOL, KPNP_DIAGK_PROTOCOL,
	    "a STREAM message named a stream that does not exist"),
	ROW(KPNP_DIAG_STREAM_WINDOW, "6.4", "REQ-STREAM-008", KPNP_E_PROTOCOL, KPNP_DIAGK_PROTOCOL,
	    "a STREAM message carried a byte at or beyond the end of the window"),
	ROW(KPNP_DIAG_STREAM_END, "6.4", "REQ-STREAM-013", KPNP_E_PROTOCOL, KPNP_DIAGK_PROTOCOL,
	    "a STREAM message ended beyond the largest stream offset"),
	ROW(KPNP_DIAG_STREAM_MAX_MESSAGE, "6.2", "REQ-FRAME-004", KPNP_E_PROTOCOL, KPNP_DIAGK_PROTOCOL,
	    "a message on a stream was longer than the largest message the receiver accepts"),
	ROW(KPNP_DIAG_STREAM_MALFORMED, "6.1", "REQ-INT-005", KPNP_E_PROTOCOL, KPNP_DIAGK_PROTOCOL,
	    "a message on a stream had a malformed type, length or field"),
	ROW(KPNP_DIAG_WRONG_SIDE, "6.5", "REQ-MSG-004", KPNP_E_PROTOCOL, KPNP_DIAGK_PROTOCOL,
	    "a core message arrived from the wrong side"),
	ROW(KPNP_DIAG_WRONG_PLACE, "6.5", "REQ-MSG-005", KPNP_E_PROTOCOL, KPNP_DIAGK_PROTOCOL,
	    "a core message arrived in the wrong place"),
	ROW(KPNP_DIAG_UNKNOWN_TYPE, "6.3", "REQ-UNKNOWN-002", KPNP_E_PROTOCOL, KPNP_DIAGK_PROTOCOL,
	    "a message of an unknown type that the receiver cannot do without arrived"),
	ROW(KPNP_DIAG_GIVEN_UP_ACKS, "5.3", "REQ-ACK-004", KPNP_E_CLOSED, KPNP_DIAGK_ENDED,
	    "the connection was given up: too many datagrams went unacknowledged"),
	ROW(KPNP_DIAG_GIVEN_UP_SILENCE, "5.6", "REQ-CLOSE-002", KPNP_E_CLOSED, KPNP_DIAGK_ENDED,
	    "the connection was given up: nothing was received for the idle limit"),
	ROW(KPNP_DIAG_CANNOT_HOLD_CLASS, "5.6", "", KPNP_E_CANNOT_HOLD, KPNP_DIAGK_SURVIVED,
	    "a class was declared that the binding cannot hold; its records are stepped over"),
	ROW(KPNP_DIAG_CANNOT_HOLD_VALUE, "5.6", "", KPNP_E_CANNOT_HOLD, KPNP_DIAGK_SURVIVED,
	    "a value did not fit its member; what held it was not delivered"),
};

uint32_t kpnp_diag_count(void)
{
	return (uint32_t)COUNT_OF(table);
}

const kpnp_diag_info *kpnp_diag_info_of(uint32_t diag)
{
	if (diag < 1u || diag > kpnp_diag_count()) {
		return NULL;
	}
	return &table[diag - 1u];
}

bool kpnp_diag_is_event(uint32_t diag)
{
	const kpnp_diag_info *i = kpnp_diag_info_of(diag);

	return i != NULL && i->kind != KPNP_DIAGK_COUNT_ONLY;
}

kpnp_result kpnp_stats_size_ok(uint32_t size, size_t v1, size_t now)
{
	if (size % 8u != 0u) {
		return KPNP_E_STRUCT_SIZE;
	}
	return kpnp_check_size(size, v1, now);
}

kpnp_result kpnp_stats_check(uint32_t size)
{
	return kpnp_stats_size_ok(size, sizeof(kpnp_conn_stats), sizeof(kpnp_conn_stats));
}

kpnp_result kpnp_stats_fill(kpnp_conn_stats *out, const kpnp_conn_stats *src, size_t v1, size_t now)
{
	uint32_t size = out->size;
	kpnp_result r = kpnp_stats_size_ok(size, v1, now);

	if (r != KPNP_OK) {
		return r;
	}
	memcpy(out, src, size);
	out->size = size;
	out->pad = 0u;
	return KPNP_OK;
}
