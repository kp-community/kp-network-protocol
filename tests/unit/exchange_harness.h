/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The connect exchange (4.1-4.3) between a harness client (client_harness.h) and a harness server
   (server_harness.h) joined in memory: the request the client's engine sends with the client's word, the server's
   answer, and the answer given to the client as its engine reads it; and the bytes of the hash-fetch extension
   (12.4) a server offers. For the tests that join a real client to a real server. Not part of the library. */

#ifndef KPNP_EXCHANGE_HARNESS_H
#define KPNP_EXCHANGE_HARNESS_H

#include <stddef.h>
#include <stdint.h>

#include "client_harness.h"
#include "kpnp/kpnp.h"
#include "server_harness.h"

#define XH_REQUEST_MAX 160u

/* A connect request: its bytes and the call's argument, which points into them and at from. */
typedef struct xh_request {
	uint8_t b[XH_REQUEST_MAX];
	kpnp_connect_req q;
} xh_request;

/* The client's word for the request (ch_word), and the request with it from `from` (which outlives r). */
kpnp_result xh_request_make(ch *c, const kpnp_addr *from, xh_request *r);

/* The server's answer given to the client: KPNP_E_STATE unless it accepts and the client's engine is to use KPNP;
   *cid the connection. */
kpnp_result xh_answer_take(ch *c, const kpnp_connect_ans *ans, kpnp_conn_id *cid);

/* The whole exchange at the server's time: the request made, kpnp_server_connect, the answer taken. */
kpnp_result xh_connect(sh *s, ch *c, const kpnp_addr *from, kpnp_conn_id *cid);

/* The bytes after the hash-fetch extension's name: the count and the n base URLs (each under 256 bytes), into out,
   which has room for them; the bytes written. */
size_t xh_url_list(uint8_t *out, const char *const *urls, size_t n);

#endif /* KPNP_EXCHANGE_HARNESS_H */
