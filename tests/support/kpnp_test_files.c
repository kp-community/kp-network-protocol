/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "kpnp_test_files.h"

#include <stdio.h>
#include <string.h>

#include "base/kpnp_sha256.h"

/* A byte of the file: a splitmix64 step over the key of the file and the 8 byte word the offset lies in. */
static uint64_t mix(uint32_t seed, uint32_t entry, uint64_t word)
{
	uint64_t z = ((uint64_t)seed << 32 | entry) + (word + 1u) * UINT64_C(0x9E3779B97F4A7C15);

	z = (z ^ (z >> 30)) * UINT64_C(0xBF58476D1CE4E5B9);
	z = (z ^ (z >> 27)) * UINT64_C(0x94D049BB133111EB);
	return z ^ (z >> 31);
}

void kpnp_test_file_bytes(uint32_t seed, uint32_t entry, uint64_t offset, uint8_t *out, size_t n)
{
	size_t i;

	for (i = 0u; i < n; i++) {
		uint64_t at = offset + i;

		out[i] = (uint8_t)(mix(seed, entry, at >> 3) >> ((at & 7u) * 8u));
	}
}

kpnp_sha256 kpnp_test_file_hash(uint32_t seed, uint32_t entry, uint64_t size)
{
	kpnp_sha256_ctx c;
	uint8_t buf[4096];
	uint64_t at = 0u;

	kpnp_sha256_init(&c);
	while (at < size) {
		size_t n = size - at < sizeof buf ? (size_t)(size - at) : sizeof buf;

		kpnp_test_file_bytes(seed, entry, at, buf, n);
		kpnp_sha256_update(&c, kpnp_span_of(buf, n));
		at += n;
	}
	return kpnp_sha256_final(&c);
}

static kpnp_result path_text(uint32_t seed, uint32_t entry, const char *path, char *text)
{
	size_t n;

	if (path == NULL) {
		(void)snprintf(text, KPNP_PATH_MAX + 1u, "files/s%u-e%u.dat", (unsigned)seed, (unsigned)entry);
		return KPNP_OK;
	}
	n = strlen(path);
	if (n > KPNP_PATH_MAX) {
		return KPNP_E_INVALID;
	}
	memcpy(text, path, n + 1u);
	return KPNP_OK;
}

kpnp_result kpnp_test_file_item(const kpnp_test_file *f, kpnp_manifest_item *out)
{
	char text[KPNP_PATH_MAX + 1u];
	kpnp_result r = path_text(f->seed, f->entry, f->path, text);

	if (r != KPNP_OK) {
		return r;
	}
	memset(out, 0, sizeof *out);
	out->size = (uint32_t)sizeof *out;
	out->file_size = f->size;
	out->flags = f->flags;
	out->hash = kpnp_test_file_hash(f->seed, f->entry, f->size);
	out->path.len = (uint8_t)strlen(text);
	memcpy(out->path.text, text, (size_t)out->path.len + 1u);
	return KPNP_OK;
}

kpnp_result kpnp_test_file_entry(const kpnp_test_file *f, char *text, kpnp_manifest_entry *out)
{
	kpnp_result r = path_text(f->seed, f->entry, f->path, text);

	if (r != KPNP_OK) {
		return r;
	}
	memset(out, 0, sizeof *out);
	out->size = (uint32_t)sizeof *out;
	out->flags = f->flags;
	out->file_size = f->size;
	out->path = f->path != NULL ? f->path : text;
	out->hash = kpnp_test_file_hash(f->seed, f->entry, f->size);
	return KPNP_OK;
}

kpnp_result kpnp_test_manifest_body(const kpnp_manifest_item *items, size_t n, kpnp_mspan out, size_t *len)
{
	return kpnp_manifest_write(items, n, out, len);
}
