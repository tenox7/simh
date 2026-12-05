/*
 * common.c - what a simulator's MCP server and the bridge (simh-mcp) share:
 * the clock and the registry of running simulators.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <stdio.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "mcp.h"

double wall_now(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

const char *mcp_registry_dir(void)
{
	static char dir[256];
	if (!dir[0])
		snprintf(dir, sizeof(dir), "/tmp/simh-%u", (unsigned)getuid());
	return dir;
}

bool mcp_registry_ok(const char *dir, bool create)
{
	struct stat st;
	if (create)
		mkdir(dir, 0700);
	if (lstat(dir, &st) != 0)
		return false;
	// ours, a directory, and nobody else's to look into
	return S_ISDIR(st.st_mode) && st.st_uid == getuid() && (st.st_mode & 077) == 0;
}
