/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The simulator's only file input and output: whole files read and written with standard C. */

#ifndef SIM_FILE_H
#define SIM_FILE_H

#include <stddef.h>
#include <stdint.h>

/* The whole file with a zero byte after it, its length in *len; NULL when it cannot be read. The caller frees it. */
uint8_t *sim_file_read(const char *path, size_t *len);

/* Writes len bytes as the whole file: 1, or 0 when that fails. */
int sim_file_write(const char *path, const uint8_t *buf, size_t len);

#endif /* SIM_FILE_H */
