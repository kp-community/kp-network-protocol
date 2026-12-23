/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The contract of the files adapter (kpnp/kpnp.h, 12.2 to 12.5): checks of what the library leaves to the engine
   that uses it. The library fetches in-band bytes and checks the size and SHA-256 of every fetch; the store, the
   HTTP route and its five rules, the list of content types, the temporary name, the total size and the user's own
   files are the adapter's. The suite gives an adapter (kpnp_fileport, support/kpnp_test_fileport.h) the events of a
   client, a connector that is a table of fake sites and a file system in memory, and looks at what it did: the
   calls it made on the client, the requests it sent and the address each went to, the files it wrote. No socket,
   no disk. A file the user installed for the path P is the file named "game/P" in the given file system.

   An adapter that fetches over several frames has a step (kpnp_fileport.step): after each event the suite calls it,
   a round at a time, until the adapter reports that nothing is pending (with a client, one step each round after
   the round's events), and then looks at what it did. The cases pass on the memory adapter in both modes.

   Each case names the requirement it shows. The cases run on the reference adapter here, and on one that is
   broken in the way the case looks for, where a check of the rule must fail (kpnp_fc_found). The engine's own adapter passes the
   same cases: until it exists (the engine's integration) the ids are shown on the reference adapter only, so the
   claims are of a contract, open until then. The cases:

   - store_by_hash (REQ-STORE-001, the answer only): an entry is answered HAVE only for content in the store with
     its hash and its size, never for a file that merely has its path; the port has no open, so the content the
     engine uses when it opens the path for the level is the engine integration's own test;
   - user_files_kept (REQ-STORE-002): fetching an entry whose path is a file the user installed writes, renames and
     removes nothing of that file;
   - http_url_form (REQ-HTTP-002): the GET is for the base URL and the 64 lower-case hex digits of the hash;
   - http_address_class (REQ-HTTP-003): no connection to a loopback, link-local, private or otherwise not globally
     reachable address unless the game server is at one of that kind, for the base URL and for every redirection;
     the class tested is that of the address connected to, and a URL's host is what follows its user information;
   - http_redirects (REQ-HTTP-004): five redirections are followed, a sixth is not, and only to "http://" and
     "https://" URLs;
   - http_stops_over_size (REQ-HTTP-005): a response longer than the entry's size is not read on past one read and
     the fetch is failed;
   - http_sends_nothing (REQ-HTTP-006): the header lines of every request, redirections included, are a host, the
     program's name, what it takes and how it holds the connection (Accept-Encoding, Connection), and hold neither
     the player's name nor the game server's address: no cookie, no credentials, no referring address;
   - type_list (REQ-CHECK-003): an entry whose file type is not on the list is skipped, one that is on it is
     fetched;
   - no_code_types (REQ-CHECK-004): no program, library, script or configuration type is on the list, in any
     letter case;
   - archive_names (REQ-CHECK-005): the archive types the adapter opens are on the list and the names inside an
     archive are held to the same list (nothing more to show when it opens none);
   - temp_then_store (REQ-CHECK-006): bytes are written under a temporary name; the store has the file by its hash
     only after done, and only when its length and SHA-256 are the entry's; a failed fetch leaves nothing;
   - total_size (REQ-CHECK-007): entries that would take the total past the limit are skipped, up to the limit
     itself and across the server's levels; one that is held already takes nothing of it;
   - unlisted_not_stored (REQ-CHECK-008): bytes of an entry the manifest did not list are not stored, in-band or
     by a GET;
   - url_given_back (kpnp_client_file_bytes, _done and _fail): every call for a GET names the url of its event, and
     bytes the client discards end the fetch with neither done nor fail;
   - with_client (REQ-HTTP-007, REQ-CHECK-006): the adapter and a real client over a real server, one base URL
     "http://" and the other "https://": wrong bytes at the first are refused by the library, the second's are
     taken, and the file enters the store.

   Passing a case shows the adapter keeps the rule in the situations the case builds; the engine's integration
   shows it on its own connector and file system. */

#ifndef KPNP_FILES_CONTRACT_H
#define KPNP_FILES_CONTRACT_H

#include <stdbool.h>

#include "kpnp_test_check.h"
#include "kpnp_test_fileport.h"

typedef void (*kpnp_fc_case)(const kpnp_fileport *port, kpnp_test_check *c);

/* Whether a case run into c found what it looks for: a check failed, and the first that failed is a check of the
   rule, not of what the case set up. */
bool kpnp_fc_found(const kpnp_test_check *c);

/* Each case counts into *c (which the caller initialises). */
void kpnp_fc_store_by_hash(const kpnp_fileport *port, kpnp_test_check *c);
void kpnp_fc_user_files_kept(const kpnp_fileport *port, kpnp_test_check *c);
void kpnp_fc_http_url_form(const kpnp_fileport *port, kpnp_test_check *c);
void kpnp_fc_http_address_class(const kpnp_fileport *port, kpnp_test_check *c);
void kpnp_fc_http_redirects(const kpnp_fileport *port, kpnp_test_check *c);
void kpnp_fc_http_stops_over_size(const kpnp_fileport *port, kpnp_test_check *c);
void kpnp_fc_http_sends_nothing(const kpnp_fileport *port, kpnp_test_check *c);
void kpnp_fc_type_list(const kpnp_fileport *port, kpnp_test_check *c);
void kpnp_fc_no_code_types(const kpnp_fileport *port, kpnp_test_check *c);
void kpnp_fc_archive_names(const kpnp_fileport *port, kpnp_test_check *c);
void kpnp_fc_temp_then_store(const kpnp_fileport *port, kpnp_test_check *c);
void kpnp_fc_total_size(const kpnp_fileport *port, kpnp_test_check *c);
void kpnp_fc_unlisted_not_stored(const kpnp_fileport *port, kpnp_test_check *c);
void kpnp_fc_url_given_back(const kpnp_fileport *port, kpnp_test_check *c);
void kpnp_fc_with_client(const kpnp_fileport *port, kpnp_test_check *c);

#endif /* KPNP_FILES_CONTRACT_H */
