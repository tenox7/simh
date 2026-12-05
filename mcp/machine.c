/*
 * machine.c - the MCP server's hands in SIMH: the picture of the video
 * window, keys and mouse through sim_video's event queues, SCP commands,
 * and a serial line (a TCP connection to one of the simulator's own
 * console or multiplexer ports).
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "sim_defs.h"
#include "scp.h"
#include "sim_console.h"
#include "sim_timer.h"
#include "sim_video.h"
#include "sim_mcp.h"

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <pthread.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>

#include "mcp.h"
#include "machine.h"

/* ---- start and stop (scp.c) ---- */

// SIMH_HEADLESS=1: no window, but the tools still see the screen
__attribute__((constructor)) static void headless(void)
{
	const char *h = getenv("SIMH_HEADLESS");
	if (h && *h && strcmp(h, "0"))
		setenv("SDL_VIDEODRIVER", "dummy", 0);
}

int sim_mcp_init(const char *name)
{
	return mcp_init(name);
}

void sim_mcp_done(void)
{
	mach_serial_close();
	mcp_done();
}

void sim_mcp_run(int running)
{
	mcp_set_running(running != 0);
}

int sim_mcp_tick(void)
{
	return mcp_tick();
}

int sim_mcp_stopped(void)
{
	return mcp_stopped();
}

/* ---- the picture ---- */

static pthread_mutex_t fb_mu = PTHREAD_MUTEX_INITIALIZER;
static uint32_t *fb;
static int fb_w, fb_h;
static bool fb_dirty;

// from vid_draw: a rectangle of the window changed
void sim_mcp_draw(int vw, int vh, int x, int y, int w, int h, const unsigned int *buf)
{
	if (!mcp_on() || vw <= 0 || vh <= 0 || vw > SCR_MAX || vh > SCR_MAX)
		return;
	pthread_mutex_lock(&fb_mu);
	if (!fb || fb_w != vw || fb_h != vh) {
		free(fb);
		fb = calloc((size_t)vw * vh, sizeof(*fb));
		fb_w = vw;
		fb_h = vh;
		fb_dirty = true;
	}
	if (fb && x >= 0 && y >= 0 && w > 0 && h > 0 && x + w <= vw && y + h <= vh) {
		for (int r = 0; r < h; r++) {
			uint32_t *d = fb + (size_t)(y + r) * vw + x;
			const unsigned int *s = buf + (size_t)r * w;
			for (int i = 0; i < w; i++) {
				uint32_t v = s[i] & 0xffffff;
				if (d[i] != v) {
					d[i] = v;
					fb_dirty = true;
				}
			}
		}
	}
	pthread_mutex_unlock(&fb_mu);
}

void mach_frame(void)
{
	if (!fb_dirty || !mcp_frame_wanted())
		return;
	pthread_mutex_lock(&fb_mu);
	if (fb)
		mcp_frame_submit(fb, fb_w, fb_h);
	fb_dirty = false;
	pthread_mutex_unlock(&fb_mu);
}

void sim_mcp_pointer(int x, int y, int visible)
{
	mcp_pointer_set(x, y, visible != 0);
}

/* ---- keys and mouse ---- */

bool mach_video(void)
{
	return vid_mcp_active() != 0;
}

void mach_key(uint8_t code)
{
	vid_mcp_key(code & 0x7f, !(code & 0x80));
}

bool mach_mouse_rel(int dx, int dy, int buttons)
{
	if (!vid_mcp_active())
		return true;	// nowhere to go: don't hold the queue up
	return vid_mcp_mouse(dx, dy, buttons & MACH_BUTTON_LEFT, buttons & MACH_BUTTON_MIDDLE,
		buttons & MACH_BUTTON_RIGHT) != 0;
}

/* ---- reset, hold ---- */

void mach_reset(void)
{
	const char *dev = getenv("SIMH_MCP_BOOT");
	char msg[256] = "";
	if (!dev || !*dev)
		dev = "CPU";
	if (!sim_mcp_boot(dev, msg, sizeof(msg)))
		sim_printf("MCP: reset: %s\n", msg);
}

void mach_hold(bool hold)
{
	if (hold)
		sim_stop_timer_services();
	else
		sim_start_timer_services();
}

/* ---- vm-info ---- */

void mach_info(sbuf *out)
{
	DEVICE *dptr;
	sb_printf(out, "Simulator: %s\n", sim_name);
	if (sim_PC)
		sb_printf(out, "PC: %llx\n", (unsigned long long)get_rval(sim_PC, 0));
	for (int i = 0; (dptr = sim_devices[i]) != NULL; i++) {
		if (dptr->flags & DEV_DIS)
			continue;
		for (uint32 j = 0; j < dptr->numunits; j++) {
			UNIT *uptr = dptr->units + j;
			if ((uptr->flags & UNIT_ATT) && uptr->filename)
				sb_printf(out, "%s: %s%s\n", sim_uname(uptr), uptr->filename,
					(uptr->flags & UNIT_RO) ? " (read only)" : "");
		}
	}
}

/* ---- SCP commands ---- */

bool mach_scp(const char *line, sbuf *out)
{
	char cbuf[4 * CBUFSIZE], gbuf[CBUFSIZE], path[600];
	const char *cptr;
	CTAB *cmdp;
	t_stat stat;
	int32 saved_switches = sim_switches, saved_quiet = sim_quiet;
	bool capture = sim_log == NULL;	// the user's own log stays as it is

	while (isspace((unsigned char)*line))
		line++;
	snprintf(cbuf, sizeof(cbuf), "%s", line);
	cptr = get_glyph(cbuf, gbuf, 0);
	cmdp = find_cmd(gbuf);
	if (!cmdp) {
		sb_printf(out, "Unknown command: %s\n", gbuf);
		return false;
	}
	if (sim_mcp_is_run_cmd(gbuf)) {
		sb_printf(out, "%s starts the simulation, which runs already: use vm-power (reset boots"
			" again, pause and resume hold it)\n", gbuf);
		return false;
	}
	if (sim_mcp_is_exit_cmd(gbuf)) {
		sb_printf(out, "use vm-power quit\n");
		return false;
	}
	snprintf(path, sizeof(path), "%s/%d.scp", mcp_registry_dir(), (int)getpid());
	sim_quiet = 1;
	sim_switches = 0;
	if (capture) {
		char q[640];
		snprintf(q, sizeof(q), "%s", path);
		capture = sim_set_logon(0, q) == SCPE_OK;
	}
	sim_quiet = saved_quiet;
	sim_switches = 0;
	sim_mcp_in_scp = 1;		// whatever the command is (a DO file too), it starts no RUN
	stat = cmdp->action(cmdp->arg, cptr);
	sim_mcp_in_scp = 0;
	if (SCPE_BARE_STATUS(stat) >= SCPE_BASE && !(stat & SCPE_NOMESSAGE))
		sim_printf("%s\n", sim_error_text(stat));
	sim_quiet = 1;
	if (capture) {
		sim_set_logoff(0, NULL);
		FILE *f = fopen(path, "r");
		if (f) {
			char buf[4096];
			size_t n;
			sbuf all;
			sb_init(&all);
			while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
				sb_add(&all, buf, n);
			fclose(f);
			sb_putc(&all, 0);
			// without the log's own first and last lines
			char *s = all.s, *e;
			if (strncmp(s, "Logging to file", 15) == 0 && (e = strchr(s, '\n')) != NULL)
				s = e + 1;
			size_t len = strlen(s);
			static const char closed[] = "Log file closed\n";
			if (len >= sizeof(closed) - 1 && strcmp(s + len - (sizeof(closed) - 1), closed) == 0)
				len -= sizeof(closed) - 1;
			sb_add(out, s, len);
			sb_free(&all);
		}
		unlink(path);
	} else {
		sb_printf(out, "(a log file is open with SET LOG: the output went there)\n");
	}
	sim_quiet = saved_quiet;
	sim_switches = saved_switches;
	return SCPE_BARE_STATUS(stat) == SCPE_OK;
}

/* ---- the serial line ---- */

static pthread_mutex_t ser_mu = PTHREAD_MUTEX_INITIALIZER;
static int ser_fd = -1;
static int ser_gen;			// counts connections, for the reader threads
static char ser_where[300];

static void ser_write(int fd, const unsigned char *p, size_t n)
{
	while (n) {
		ssize_t w = send(fd, p, n, 0);
		if (w > 0) {
			p += w;
			n -= w;
		} else if (w < 0 && (errno == EINTR || errno == EAGAIN)) {
			usleep(1000);
		} else {
			break;
		}
	}
}

// reads the line, without the Telnet negotiation (it refuses every option
// but the other side's echo and suppress-go-ahead)
static void *ser_reader(void *p)
{
	int gen = (int)(intptr_t)p;
	pthread_mutex_lock(&ser_mu);
	int fd = ser_gen == gen ? ser_fd : -1;
	pthread_mutex_unlock(&ser_mu);
	int state = 0;
	unsigned char cmd = 0, buf[4096];
	while (fd >= 0) {
		ssize_t n = recv(fd, buf, sizeof(buf), 0);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		for (ssize_t i = 0; i < n; i++) {
			unsigned char ch = buf[i];
			switch (state) {
			case 0:
				if (ch == 255)
					state = 1;
				else
					mcp_serial_tx(ch);
				break;
			case 1:		// after IAC
				if (ch == 255) {
					mcp_serial_tx(ch);
					state = 0;
				} else if (ch >= 251 && ch <= 254) {
					cmd = ch;
					state = 2;
				} else if (ch == 250) {
					state = 3;
				} else {
					state = 0;
				}
				break;
			case 2: {	// the option of WILL, WONT, DO, DONT
				unsigned char r[3] = { 255, 0, ch };
				if (cmd == 251)			// WILL: echo and SGA are welcome
					r[1] = (ch == 1 || ch == 3) ? 253 : 254;
				else if (cmd == 253)	// DO: we do nothing
					r[1] = 252;
				if (r[1])
					ser_write(fd, r, 3);
				state = 0;
				break;
			}
			case 3:		// subnegotiation, to IAC SE
				if (ch == 255)
					state = 4;
				break;
			case 4:
				state = ch == 240 ? 0 : 3;
				break;
			}
		}
	}
	pthread_mutex_lock(&ser_mu);
	if (ser_gen == gen && ser_fd >= 0) {
		close(ser_fd);
		ser_fd = -1;
		ser_where[0] = 0;
	}
	pthread_mutex_unlock(&ser_mu);
	return NULL;
}

void mach_serial_close(void)
{
	pthread_mutex_lock(&ser_mu);
	if (ser_fd >= 0) {
		shutdown(ser_fd, SHUT_RDWR);
		close(ser_fd);
		ser_fd = -1;
	}
	ser_gen++;
	ser_where[0] = 0;
	pthread_mutex_unlock(&ser_mu);
	mcp_serial_drop();
}

bool mach_serial_connect(const char *host, int port, char *err, size_t errlen)
{
	char ports[16];
	struct addrinfo hints, *res = NULL, *ai;
	int fd = -1;
	mach_serial_close();
	memset(&hints, 0, sizeof(hints));
	hints.ai_socktype = SOCK_STREAM;
	snprintf(ports, sizeof(ports), "%d", port);
	int e = getaddrinfo(host, ports, &hints, &res);
	if (e) {
		snprintf(err, errlen, "%s: %s", host, gai_strerror(e));
		return false;
	}
	for (ai = res; ai && fd < 0; ai = ai->ai_next) {
		fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
		if (fd >= 0 && connect(fd, ai->ai_addr, ai->ai_addrlen) < 0) {
			snprintf(err, errlen, "%s port %d: %s", host, port, strerror(errno));
			close(fd);
			fd = -1;
		}
	}
	freeaddrinfo(res);
	if (fd < 0) {
		if (!err[0])
			snprintf(err, errlen, "%s port %d: no connection", host, port);
		return false;
	}
	int one = 1;
	setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
	fcntl(fd, F_SETFD, FD_CLOEXEC);
	pthread_mutex_lock(&ser_mu);
	ser_fd = fd;
	int gen = ++ser_gen;
	snprintf(ser_where, sizeof(ser_where), "%s port %d", host, port);
	pthread_mutex_unlock(&ser_mu);
	pthread_t th;
	pthread_attr_t at;
	pthread_attr_init(&at);
	pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
	if (pthread_create(&th, &at, ser_reader, (void *)(intptr_t)gen) != 0) {
		pthread_attr_destroy(&at);
		mach_serial_close();
		snprintf(err, errlen, "cannot start a thread");
		return false;
	}
	pthread_attr_destroy(&at);
	return true;
}

void mach_serial_where(char *buf, size_t n)
{
	pthread_mutex_lock(&ser_mu);
	snprintf(buf, n, "%s", ser_where);
	pthread_mutex_unlock(&ser_mu);
}

// each tick: what the tools typed goes to the line, a little at a time
// (old systems lose typed-ahead text that comes too fast)
void mach_tick(void)
{
	char buf[16];
	unsigned char out[32];
	pthread_mutex_lock(&ser_mu);
	int fd = ser_fd;
	pthread_mutex_unlock(&ser_mu);
	if (fd < 0)
		return;
	size_t n = mcp_serial_take(buf, sizeof(buf)), o = 0;
	for (size_t i = 0; i < n; i++) {
		out[o++] = (unsigned char)buf[i];
		if ((unsigned char)buf[i] == 255)
			out[o++] = 255;
	}
	if (o)
		ser_write(fd, out, o);
}
