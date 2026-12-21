/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Whole files for the simulator (sim_file.h). */

#include "sim_file.h"

#include <stdio.h>
#include <stdlib.h>

uint8_t *sim_file_read(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	uint8_t *buf;
	long size;

	if (f == NULL) {
		return NULL;
	}
	if (fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0) {
		fclose(f);
		return NULL;
	}
	buf = malloc((size_t)size + 1u);
	if (buf == NULL || fread(buf, 1u, (size_t)size, f) != (size_t)size) {
		free(buf);
		fclose(f);
		return NULL;
	}
	fclose(f);
	buf[size] = '\0';
	*len = (size_t)size;
	return buf;
}

int sim_file_write(const char *path, const uint8_t *buf, size_t len)
{
	FILE *f = fopen(path, "wb");
	int ok;

	if (f == NULL) {
		return 0;
	}
	ok = fwrite(buf, 1u, len, f) == len;
	return fclose(f) == 0 && ok;
}
