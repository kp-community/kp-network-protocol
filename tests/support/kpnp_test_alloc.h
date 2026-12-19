/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The test adapter of port K2: an allocator that counts, can fail the Nth call, can enforce a byte budget, and
   notices misuse by its caller (a block released twice, one it never handed out, one released with another size,
   a write before or after a block, a request the port does not allow, a release of NULL). Blocks start filled
   with a pattern, not zeros, so a caller that assumes zeroed memory is found.

   Each block sits between two canaries (bytes of a known pattern), checked when the block is released and when
   kpnp_test_alloc_drain finds it still live. A released block is overwritten and kept (quarantined), not freed.
   A new block takes a slot of the table never used before while there is one, and then the slot released longest
   ago, whose quarantined memory is freed only then; kpnp_test_alloc_drain and kpnp_test_alloc_init free it too.
   So a released block keeps its address to itself for at least the next KPNP_TEST_ALLOC_SLOTS minus live_blocks
   allocations, and a second release of it in that time is always told from the release of a new block.

   The table holds KPNP_TEST_ALLOC_SLOTS blocks (128 KiB or more): put the object in static storage or on the
   heap, not on a small stack. A request when every slot is live sets KPNP_TEST_MISUSE_TABLE_FULL and fails.
   Once every slot has been used, each allocate and each release scans the table: a scenario of many thousands of
   calls is slow under this adapter.

   Single-threaded: one thread at a time uses an adapter object and every allocator it hands out. Not part of the
   library. */

#ifndef KPNP_TEST_ALLOC_H
#define KPNP_TEST_ALLOC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kpnp/ports.h"

#define KPNP_TEST_ALLOC_SLOTS 4096u

/* The bits of kpnp_test_alloc.misuse. */
#define KPNP_TEST_MISUSE_UNKNOWN 0x01u    /* a release of a pointer this adapter did not hand out */
#define KPNP_TEST_MISUSE_SIZE 0x02u       /* a release with a size other than the allocation's */
#define KPNP_TEST_MISUSE_TWICE 0x04u      /* a release of a block already released */
#define KPNP_TEST_MISUSE_TABLE_FULL 0x08u /* more live blocks than the table holds */
#define KPNP_TEST_MISUSE_REQUEST 0x10u    /* bytes of 0, or an align that is not a power of two up to the most */
#define KPNP_TEST_MISUSE_OVERRUN 0x20u    /* the canary after a block was written */
#define KPNP_TEST_MISUSE_NULL 0x40u       /* a release of NULL */
#define KPNP_TEST_MISUSE_UNDERRUN 0x80u   /* the canary before a block was written */

typedef struct kpnp_test_alloc_slot {
	uint8_t *raw;         /* what malloc gave: the block and its canaries; NULL when the slot holds no memory */
	uint8_t *p;           /* what the caller got */
	size_t bytes;         /* what the caller asked for */
	size_t released_at;   /* the adapter's release count when the block was released */
	bool live;            /* handed out and not released; a slot with raw set and live clear is quarantined */
} kpnp_test_alloc_slot;

typedef struct kpnp_test_alloc {
	kpnp_allocator port;   /* hand &a->port to the library */
	size_t calls;          /* allocate calls, failed ones included */
	size_t failed;         /* calls that returned NULL (injected, over budget, too large, or malloc failed) */
	size_t releases;       /* release calls, misused ones included */
	size_t live_blocks;
	size_t live_bytes;
	size_t peak_bytes;
	size_t fail_at;        /* 0: never; N: the Nth call to allocate returns NULL (once) */
	size_t budget;         /* 0: none; else the most bytes live at once: a call that would pass it returns NULL */
	size_t used_slots;     /* slots used since the last init or drain: [0, used_slots) */
	uint32_t misuse;       /* KPNP_TEST_MISUSE_* bits, set by the first and every later misuse */
	kpnp_test_alloc_slot slots[KPNP_TEST_ALLOC_SLOTS];
} kpnp_test_alloc;

/* Starts (or restarts) the adapter with nothing live and no misuse, freeing whatever memory the object still holds
   (live or quarantined blocks) without checking it. The object must be all zero before its first init: static
   storage is, and memset makes it so. */
void kpnp_test_alloc_init(kpnp_test_alloc *a, size_t fail_at, size_t budget);

/* The next call to allocate returns NULL, whatever fail_at was (the hook of the K2 contract suite). */
void kpnp_test_alloc_fail_next(kpnp_test_alloc *a);

/* No live block and no misuse. */
bool kpnp_test_alloc_clean(const kpnp_test_alloc *a);

/* Frees every block still live (a leak), checking its canaries first, and every quarantined block; returns how
   many were live. The counters and misuse stay as they were (with the canary bits a leaked block adds), except
   live_blocks and live_bytes, which go to zero. Call it when an adapter is done with. */
size_t kpnp_test_alloc_drain(kpnp_test_alloc *a);

/* A one-line account of the state ("calls 7, failed 1, live 2 blocks / 96 bytes, misuse 0x00000004") for a test
   message. */
void kpnp_test_alloc_describe(const kpnp_test_alloc *a, char *out, size_t cap);

#endif /* KPNP_TEST_ALLOC_H */
