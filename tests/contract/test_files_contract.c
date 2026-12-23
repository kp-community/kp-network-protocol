/* SPDX-License-Identifier: GPL-2.0-or-later */
/* contract.files: the cases of the files adapter contract (files_contract.h) on the memory adapter, where every
   check must pass, and on the same adapter broken in the way each case looks for, where some check must fail. The
   engine's adapter passes the same cases when it is integrated; until then the ids named here are shown on the
   memory adapter only (a contract, open until the engine's adapter runs it). */

#include <stdbool.h>
#include <stddef.h>

#include "acutest.h"
#include "base/kpnp_count.h"
#include "files_contract.h"

/* One case: it passes on the memory adapter, and finds each fault listed (kpnp_fc_found). */
static void shows(kpnp_fc_case fn, const kpnp_fp_fault *faults, size_t n)
{
	static kpnp_fp_ref ref;
	kpnp_test_check c;
	size_t i;

	kpnp_fp_ref_init(&ref, KPNP_FP_FAULT_NONE);
	kpnp_test_check_init(&c);
	fn(&ref.port, &c);
	TEST_CHECK(c.checks > 0u);
	TEST_CHECK_(c.failed == 0u, "failed %d of %d checks, the first: %s", (int)c.failed, (int)c.checks, c.first);
	for (i = 0u; i < n; i++) {
		kpnp_fp_ref_init(&ref, faults[i]);
		kpnp_test_check_init(&c);
		fn(&ref.port, &c);
		TEST_CHECK_(kpnp_fc_found(&c), "fault %d is not found (%s)", (int)faults[i], c.first);
	}
}

#define SHOWS(fn, ...)                                                                                              \
	do {                                                                                                        \
		static const kpnp_fp_fault f_[] = {__VA_ARGS__};                                                    \
		shows(fn, f_, COUNT_OF(f_));                                                                        \
	} while (0)

/* 12.2, REQ-STORE-001: the answer HAVE only (the port has no open) */
static void store_by_hash(void)
{
	SHOWS(kpnp_fc_store_by_hash, KPNP_FP_FAULT_HAVE_BY_PATH);
}

/* 12.2, REQ-STORE-002 */
static void user_files_kept(void)
{
	SHOWS(kpnp_fc_user_files_kept, KPNP_FP_FAULT_USER_WRITE);
}

/* 12.4, REQ-HTTP-002 */
static void http_url_form(void)
{
	SHOWS(kpnp_fc_http_url_form, KPNP_FP_FAULT_URL_UPPER);
}

/* 12.4, REQ-HTTP-003 */
static void http_address_class(void)
{
	SHOWS(kpnp_fc_http_address_class, KPNP_FP_FAULT_NO_CLASS, KPNP_FP_FAULT_NO_REDIRECT_CLASS,
	      KPNP_FP_FAULT_DENY_LIST, KPNP_FP_FAULT_RESOLVE_TWICE);
}

/* 12.4, REQ-HTTP-004 */
static void http_redirects(void)
{
	SHOWS(kpnp_fc_http_redirects, KPNP_FP_FAULT_REDIRECT_UNLIMITED, KPNP_FP_FAULT_REDIRECT_SCHEME);
}

/* 12.4, REQ-HTTP-005 */
static void http_stops_over_size(void)
{
	SHOWS(kpnp_fc_http_stops_over_size, KPNP_FP_FAULT_READ_ALL);
}

/* 12.4, REQ-HTTP-006 */
static void http_sends_nothing(void)
{
	SHOWS(kpnp_fc_http_sends_nothing, KPNP_FP_FAULT_COOKIE, KPNP_FP_FAULT_REFERER);
}

/* 12.5, REQ-CHECK-003 */
static void type_list(void)
{
	SHOWS(kpnp_fc_type_list, KPNP_FP_FAULT_ANY_TYPE);
}

/* 12.5, REQ-CHECK-004 */
static void no_code_types(void)
{
	SHOWS(kpnp_fc_no_code_types, KPNP_FP_FAULT_CODE_TYPES, KPNP_FP_FAULT_ANY_TYPE);
}

/* 12.5, REQ-CHECK-005 */
static void archive_names(void)
{
	SHOWS(kpnp_fc_archive_names, KPNP_FP_FAULT_ARCHIVE_ALL);
}

/* 12.5, REQ-CHECK-006 */
static void temp_then_store(void)
{
	SHOWS(kpnp_fc_temp_then_store, KPNP_FP_FAULT_STORE_DIRECT, KPNP_FP_FAULT_NO_VERIFY);
}

/* 12.5, REQ-CHECK-007 */
static void total_size(void)
{
	SHOWS(kpnp_fc_total_size, KPNP_FP_FAULT_NO_TOTAL);
}

/* 12.5, REQ-CHECK-008 */
static void unlisted_not_stored(void)
{
	SHOWS(kpnp_fc_unlisted_not_stored, KPNP_FP_FAULT_STORE_UNLISTED);
}

/* kpnp/kpnp.h: a call for a GET names the url of its event */
static void url_given_back(void)
{
	SHOWS(kpnp_fc_url_given_back, KPNP_FP_FAULT_URL_ZERO);
}

/* 12.4, 12.5, REQ-HTTP-007, REQ-CHECK-006: the adapter and a real client over a real server */
static void with_client(void)
{
	SHOWS(kpnp_fc_with_client, KPNP_FP_FAULT_URL_ZERO);
}

/* Every fault on every case: each is found by the cases the table names, and every other case passes whole on it,
   so that no fault breaks more than its rule and no case fails for a reason beside its own. */
static void suite_finds_faults(void)
{
	static const kpnp_fc_case cases[] = {
		kpnp_fc_store_by_hash,        kpnp_fc_user_files_kept,    kpnp_fc_http_url_form,
		kpnp_fc_http_address_class,   kpnp_fc_http_redirects,     kpnp_fc_http_stops_over_size,
		kpnp_fc_http_sends_nothing,   kpnp_fc_type_list,          kpnp_fc_no_code_types,
		kpnp_fc_archive_names,        kpnp_fc_temp_then_store,    kpnp_fc_total_size,
		kpnp_fc_unlisted_not_stored,  kpnp_fc_url_given_back,     kpnp_fc_with_client,
	};
	enum {
		STORE = 1u << 0, USER = 1u << 1, URL_FORM = 1u << 2, CLASS = 1u << 3, REDIRECTS = 1u << 4,
		OVER_SIZE = 1u << 5, SENDS = 1u << 6, TYPES = 1u << 7, CODE = 1u << 8, ARCHIVE = 1u << 9,
		TEMP = 1u << 10, TOTAL = 1u << 11, UNLISTED = 1u << 12, URL_BACK = 1u << 13, CLIENT = 1u << 14
	};
	/* the cases each fault is found by, in the order of kpnp_fp_fault; more than one only where it is inherent:
	   every type listed is also a code type and an archive name, a code type is also an archive name, a file at
	   the path taken for the content is also the user's, and a url not given back fails the real client too */
	static const uint32_t found_by[KPNP_FP_FAULT_LAST] = {
		0u,                      /* none */
		STORE | USER,            /* HAVE_BY_PATH */
		USER,                    /* USER_WRITE */
		URL_FORM,                /* URL_UPPER */
		CLASS,                   /* NO_CLASS */
		CLASS,                   /* NO_REDIRECT_CLASS */
		REDIRECTS,               /* REDIRECT_UNLIMITED */
		REDIRECTS,               /* REDIRECT_SCHEME */
		OVER_SIZE,               /* READ_ALL */
		SENDS,                   /* COOKIE */
		SENDS,                   /* REFERER */
		TYPES | CODE | ARCHIVE,  /* ANY_TYPE */
		CODE | ARCHIVE,          /* CODE_TYPES */
		ARCHIVE,                 /* ARCHIVE_ALL */
		TEMP,                    /* STORE_DIRECT */
		TEMP,                    /* NO_VERIFY */
		TOTAL,                   /* NO_TOTAL */
		UNLISTED,                /* STORE_UNLISTED */
		URL_BACK | CLIENT,       /* URL_ZERO */
		CLASS,                   /* DENY_LIST */
		CLASS,                   /* RESOLVE_TWICE */
	};
	static kpnp_fp_ref ref;
	int fault;

	for (fault = (int)KPNP_FP_FAULT_NONE + 1; fault < (int)KPNP_FP_FAULT_LAST; fault++) {
		size_t i;

		for (i = 0u; i < COUNT_OF(cases); i++) {
			bool expected = (found_by[fault] & (1u << i)) != 0u;
			kpnp_test_check c;

			kpnp_fp_ref_init(&ref, (kpnp_fp_fault)fault);
			kpnp_test_check_init(&c);
			cases[i](&ref.port, &c);
			if (expected) {
				TEST_CHECK_(kpnp_fc_found(&c), "fault %d is not found by case %d (%s)", fault, (int)i, c.first);
			} else {
				TEST_CHECK_(c.failed == 0u, "fault %d fails case %d (%s)", fault, (int)i, c.first);
			}
		}
	}
}

TEST_LIST = {
	{"store_by_hash", store_by_hash},
	{"user_files_kept", user_files_kept},
	{"http_url_form", http_url_form},
	{"http_address_class", http_address_class},
	{"http_redirects", http_redirects},
	{"http_stops_over_size", http_stops_over_size},
	{"http_sends_nothing", http_sends_nothing},
	{"type_list", type_list},
	{"no_code_types", no_code_types},
	{"archive_names", archive_names},
	{"temp_then_store", temp_then_store},
	{"total_size", total_size},
	{"unlisted_not_stored", unlisted_not_stored},
	{"url_given_back", url_given_back},
	{"with_client", with_client},
	{"suite_finds_faults", suite_finds_faults},
	{NULL, NULL}
};
