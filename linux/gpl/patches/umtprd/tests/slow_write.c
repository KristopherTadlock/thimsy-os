// SPDX-License-Identifier: GPL-3.0-or-later
/* LD_PRELOAD for the harness: every write() to a regular file takes SLOW_WRITE_MS, as a card's flush does. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

ssize_t write(int fd, const void * buf, size_t count)
{
	static ssize_t (*real)(int, const void *, size_t);
	const char * ms = getenv("SLOW_WRITE_MS");
	struct stat st;

	if (!real)
		real = (ssize_t (*)(int, const void *, size_t))dlsym(RTLD_NEXT, "write");
	if (ms && !fstat(fd, &st) && S_ISREG(st.st_mode))
		usleep(atoi(ms) * 1000);
	return real(fd, buf, count);
}
