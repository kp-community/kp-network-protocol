/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The system half of the OS random adapter on POSIX systems: read(2) from /dev/urandom, unbuffered, so that no
   random bytes stay behind in a stdio buffer. */

#include "kpnp_os_random_system.h"

#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

bool kpnp_os_random_system(uint8_t *p, size_t n)
{
	size_t done = 0u;
	int fd = open("/dev/urandom", O_RDONLY);

	if (fd < 0) {
		return false;
	}
	while (done < n) {
		ssize_t got = read(fd, p + done, n - done);

		if (got > 0) {
			done += (size_t)got;
		} else if (got == 0 || errno != EINTR) {
			break;
		}
	}
	(void)close(fd);
	return done == n;
}
