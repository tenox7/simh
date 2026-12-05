/*
 * server.c - SIMH's MCP server on its private socket.
 *
 * Threads: one accepts connections, one reads each connection, and each
 * tool call runs in a thread of its own, so a long wait does not hold up a
 * screenshot. The simulator's thread owns the machine: tool threads see it
 * through mcp (the latest picture of the video window and some state,
 * updated at a 60 Hz tick under mcp_mu) and change it through queues the
 * simulator's thread empties at the tick (keys, mouse packets) or through
 * mcp_main_call, which runs while the simulation is stopped between two
 * instructions.
 *
 * Ported from the MCP server of Hatari.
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
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>
#include <libgen.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>

#include "mcp.h"
#include "machine.h"

pthread_mutex_t mcp_mu = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t mcp_cv;
mcp_state mcp;
char *mcp_vm_name;
char *mcp_vm_dir;

static bool started;
static bool stop_asked;		// mcp_tick asked sim_instr to return (the simulator's thread)
static char *sim_title;
static int listen_fd = -1;
static char sock_path[512], reg_path[512];

void mcp_wait_until(double until)
{
	// mcp_cv runs on CLOCK_MONOTONIC where the OS lets us choose (Linux);
	// macOS has pthread_cond_timedwait_relative_np instead
	double left = until - wall_now();
	if (left <= 0)
		return;
	if (left > 0.25)
		left = 0.25;
#ifdef __APPLE__
	struct timespec ts = { (time_t)left, (long)((left - (time_t)left) * 1e9) };
	pthread_cond_timedwait_relative_np(&mcp_cv, &mcp_mu, &ts);
#else
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	ts.tv_sec += (time_t)left;
	ts.tv_nsec += (long)((left - (time_t)left) * 1e9);
	if (ts.tv_nsec >= 1000000000L) {
		ts.tv_sec++;
		ts.tv_nsec -= 1000000000L;
	}
	pthread_cond_timedwait(&mcp_cv, &mcp_mu, &ts);
#endif
}

bool mcp_on(void)
{
	return started;
}

/* ---- main thread calls ---- */

typedef struct main_call {
	void (*fn)(void *);
	void *arg;
	bool done;
	struct main_call *next;
} main_call;

static main_call *mc_head, *mc_tail;
static volatile bool main_wanted;	// a call waits for the simulation to stop

void mcp_main_call(void (*fn)(void *), void *arg)
{
	main_call m = { fn, arg, false, NULL };
	pthread_mutex_lock(&mcp_mu);
	if (mcp.quitting) {
		pthread_mutex_unlock(&mcp_mu);
		return;
	}
	if (!mcp.sim_running) {
		// at the sim> prompt (or in a command file): nothing runs the
		// machine, so the call runs here
		static pthread_mutex_t idle_mu = PTHREAD_MUTEX_INITIALIZER;
		pthread_mutex_unlock(&mcp_mu);
		pthread_mutex_lock(&idle_mu);
		fn(arg);
		pthread_mutex_unlock(&idle_mu);
		return;
	}
	main_wanted = true;
	if (mc_tail)
		mc_tail->next = &m;
	else
		mc_head = &m;
	mc_tail = &m;
	while (!m.done && !mcp.quitting)
		mcp_wait_until(wall_now() + 1);
	if (!m.done) {
		// unlink: the main loop has ended and will not run it
		main_call **pp = &mc_head;
		mc_tail = NULL;
		while (*pp) {
			if (*pp == &m) {
				*pp = m.next;
				continue;
			}
			mc_tail = *pp;
			pp = &(*pp)->next;
		}
	}
	pthread_mutex_unlock(&mcp_mu);
}

static void run_main_calls(void)
{
	pthread_mutex_lock(&mcp_mu);
	main_wanted = false;
	while (mc_head) {
		main_call *m = mc_head;
		mc_head = m->next;
		if (!mc_head)
			mc_tail = NULL;
		pthread_mutex_unlock(&mcp_mu);
		m->fn(m->arg);
		pthread_mutex_lock(&mcp_mu);
		m->done = true;
	}
	pthread_cond_broadcast(&mcp_cv);
	pthread_mutex_unlock(&mcp_mu);
}

/* ---- frames ---- */

#define HIST 8
static frame_t *hist[HIST];
static uint64_t hist_count;

frame_t *frame_get(uint64_t *at)
{
	pthread_mutex_lock(&mcp_mu);
	frame_t *f = mcp.frame;
	if (f)
		f->refs++;
	if (at)
		*at = mcp.ticks;
	pthread_mutex_unlock(&mcp_mu);
	return f;
}

// mcp_mu held
static void frame_put_locked(frame_t *f)
{
	if (f && --f->refs == 0)
		free(f);
}

void frame_put(frame_t *f)
{
	if (!f)
		return;
	pthread_mutex_lock(&mcp_mu);
	frame_put_locked(f);
	pthread_mutex_unlock(&mcp_mu);
}

int frame_history(uint64_t max_seq, uint64_t min_tick, frame_t **out, int max)
{
	int n = 0;
	pthread_mutex_lock(&mcp_mu);
	uint64_t first = hist_count > HIST ? hist_count - HIST : 0;
	for (uint64_t i = first; i < hist_count && n < max; i++) {
		frame_t *f = hist[i % HIST];
		if (f && f->seq <= max_seq && f->tick >= min_tick) {
			f->refs++;
			out[n++] = f;
		}
	}
	pthread_mutex_unlock(&mcp_mu);
	return n;
}

// pictures at every VBL while a call runs or ran in the last 10 s, else 5 a second
static double last_call_wall = -1e9;
static unsigned frame_skip;

bool mcp_frame_wanted(void)
{
	if (!started)
		return false;
	pthread_mutex_lock(&mcp_mu);
	bool busy = mcp.calls_running > 0 || wall_now() - last_call_wall < 10 || !mcp.frame;
	pthread_mutex_unlock(&mcp_mu);
	if (busy) {
		frame_skip = 0;
		return true;
	}
	return frame_skip++ % 10 == 0;
}

// the main thread: a picture of the window in 0x00RRGGBB
void mcp_frame_submit(const uint32_t *px, int w, int h)
{
	if (!started || w <= 0 || h <= 0 || w > SCR_MAX || h > SCR_MAX)
		return;
	size_t bytes = (size_t)w * h * 4;
	pthread_mutex_lock(&mcp_mu);
	frame_t *cur = mcp.frame;
	bool same = cur && cur->w == w && cur->h == h && memcmp(cur->px, px, bytes) == 0;
	pthread_mutex_unlock(&mcp_mu);
	if (same)
		return;
	frame_t *f = malloc(sizeof(frame_t) + bytes);
	if (!f)
		return;
	memcpy(f->px, px, bytes);
	f->w = w;
	f->h = h;
	pthread_mutex_lock(&mcp_mu);
	f->refs = 2;	// mcp.frame and the history
	f->seq = cur ? cur->seq + 1 : 1;
	f->tick = mcp.ticks;
	frame_put_locked(mcp.frame);
	mcp.frame = f;
	mcp.change_wall = wall_now();
	frame_put_locked(hist[hist_count % HIST]);
	hist[hist_count % HIST] = f;
	hist_count++;
	pthread_cond_broadcast(&mcp_cv);
	pthread_mutex_unlock(&mcp_mu);
}

/* ---- mouse ---- */

typedef struct { bool abs; int dx, dy, buttons, wait; } mouse_pkt;
#define MQ 4096
static mouse_pkt mq[MQ];
static int mq_head, mq_count, mq_wait;
static uint64_t mq_pushed, mq_done;

uint64_t mcp_mouse_push(bool abs, int dx, int dy, int buttons, int wait_ticks)
{
	uint64_t s = 0;
	pthread_mutex_lock(&mcp_mu);
	if (mq_count < MQ) {
		mouse_pkt p = { abs, dx, dy, buttons, wait_ticks };
		mq[(mq_head + mq_count) % MQ] = p;
		mq_count++;
		s = ++mq_pushed;
	}
	pthread_mutex_unlock(&mcp_mu);
	return s;
}

uint64_t mcp_mouse_done(void)
{
	pthread_mutex_lock(&mcp_mu);
	uint64_t s = mq_done;
	pthread_mutex_unlock(&mcp_mu);
	return s;
}

// main thread: one packet a tick, then its wait
static void mouse_tick(void)
{
	pthread_mutex_lock(&mcp_mu);
	if (mq_wait > 0) {
		mq_wait--;
		pthread_mutex_unlock(&mcp_mu);
		return;
	}
	if (!mq_count) {
		pthread_mutex_unlock(&mcp_mu);
		return;
	}
	mouse_pkt p = mq[mq_head];
	pthread_mutex_unlock(&mcp_mu);

	// no room in the display's queue: the packet waits for the next tick
	if (!mach_mouse_rel(p.abs ? 0 : p.dx, p.abs ? 0 : p.dy, p.buttons))
		return;

	pthread_mutex_lock(&mcp_mu);
	mq_head = (mq_head + 1) % MQ;
	mq_count--;
	mq_wait = p.wait;
	mq_done++;
	pthread_mutex_unlock(&mcp_mu);
}

/* ---- serial ---- */

static char *ser_ring;
static uint64_t ser_total;
uint64_t mcp_serial_cursor;

#define RXQ (1 << 16)
static char rxq[RXQ];
static size_t rxq_head, rxq_count;

void mcp_serial_tx(uint8_t b)
{
	if (!started)
		return;
	pthread_mutex_lock(&mcp_mu);
	ser_ring[ser_total % SER_RING] = b;
	ser_total++;
	pthread_cond_broadcast(&mcp_cv);
	pthread_mutex_unlock(&mcp_mu);
}

size_t mcp_serial_take(char *out, size_t max)
{
	size_t n = 0;
	pthread_mutex_lock(&mcp_mu);
	while (n < max && rxq_count) {
		out[n++] = rxq[rxq_head];
		rxq_head = (rxq_head + 1) % RXQ;
		rxq_count--;
	}
	if (n)
		pthread_cond_broadcast(&mcp_cv);
	pthread_mutex_unlock(&mcp_mu);
	return n;
}

void mcp_serial_drop(void)
{
	pthread_mutex_lock(&mcp_mu);
	rxq_count = 0;
	pthread_cond_broadcast(&mcp_cv);
	pthread_mutex_unlock(&mcp_mu);
}

size_t mcp_serial_get(uint64_t pos, char *out, size_t max, uint64_t *start)
{
	pthread_mutex_lock(&mcp_mu);
	uint64_t oldest = ser_total > SER_RING ? ser_total - SER_RING : 0;
	if (pos < oldest)
		pos = oldest;
	if (pos > ser_total)
		pos = ser_total;
	size_t n = ser_total - pos;
	if (n > max)
		n = max;
	for (size_t i = 0; i < n; i++)
		out[i] = ser_ring[(pos + i) % SER_RING];
	if (start)
		*start = pos;
	pthread_mutex_unlock(&mcp_mu);
	return n;
}

uint64_t mcp_serial_total(void)
{
	pthread_mutex_lock(&mcp_mu);
	uint64_t t = ser_total;
	pthread_mutex_unlock(&mcp_mu);
	return t;
}

bool mcp_serial_put(const char *data, size_t n)
{
	pthread_mutex_lock(&mcp_mu);
	bool ok = rxq_count + n <= RXQ;
	if (ok) {
		for (size_t i = 0; i < n; i++) {
			rxq[(rxq_head + rxq_count) % RXQ] = data[i];
			rxq_count++;
		}
	}
	pthread_mutex_unlock(&mcp_mu);
	return ok;
}

size_t mcp_serial_queued(void)
{
	pthread_mutex_lock(&mcp_mu);
	size_t n = rxq_count;
	pthread_mutex_unlock(&mcp_mu);
	return n;
}

/* ---- the simulator thread's side ---- */

bool mcp_cpu_running_locked(void)
{
	return mcp.sim_running && !mcp.paused_user;
}

void mcp_set_running(bool running)
{
	if (!started)
		return;
	pthread_mutex_lock(&mcp_mu);
	mcp.sim_running = running;
	pthread_cond_broadcast(&mcp_cv);
	pthread_mutex_unlock(&mcp_mu);
	if (!running)
		run_main_calls();	// none stays waiting for a stop that has come
}

void mcp_pointer_set(int x, int y, bool known)
{
	if (!started)
		return;
	pthread_mutex_lock(&mcp_mu);
	mcp.pointer_known = known;
	mcp.pointer_x = x;
	mcp.pointer_y = y;
	pthread_mutex_unlock(&mcp_mu);
}

// The tick, 60 times a second while the simulation runs: the picture and
// the input. True: something waits for the simulation to stop.
bool mcp_tick(void)
{
	if (!started)
		return false;
	mach_frame();
	pthread_mutex_lock(&mcp_mu);
	mcp.ticks++;
	bool stop = main_wanted || mcp.paused_user || mcp.quit || mcp.reset;
	pthread_mutex_unlock(&mcp_mu);
	keys_tick();
	mouse_tick();
	mach_tick();
	pthread_mutex_lock(&mcp_mu);
	pthread_cond_broadcast(&mcp_cv);
	pthread_mutex_unlock(&mcp_mu);
	if (stop)
		stop_asked = true;
	return stop;
}

// The simulation stopped between two instructions (sim_instr returned).
// Run what waited for that; stay while paused.
int mcp_stopped(void)
{
	if (!started || !stop_asked)
		return 0;
	stop_asked = false;
	bool held = false;
	for (;;) {
		run_main_calls();
		pthread_mutex_lock(&mcp_mu);
		bool quit = mcp.quit, paused = mcp.paused_user;
		int reset = mcp.reset;
		mcp.reset = 0;
		pthread_mutex_unlock(&mcp_mu);
		if (quit) {
			if (held)
				mach_hold(false);
			return 2;
		}
		if (reset) {
			keys_clear();
			mach_reset();
		}
		if (!paused)
			break;
		if (!held) {
			mach_hold(true);
			held = true;
		}
		mach_frame();
		usleep(5000);
	}
	if (held)
		mach_hold(false);
	pthread_mutex_lock(&mcp_mu);
	pthread_cond_broadcast(&mcp_cv);
	pthread_mutex_unlock(&mcp_mu);
	return 1;
}

/* ---- calls ---- */

struct conn {
	int fd;
	pthread_mutex_t wlock;
	int refs;
	bool closed;
	call *calls;
};

static pthread_mutex_t conn_mu = PTHREAD_MUTEX_INITIALIZER;

static void conn_unref(conn *cn)
{
	pthread_mutex_lock(&conn_mu);
	bool last = --cn->refs == 0;
	pthread_mutex_unlock(&conn_mu);
	if (last) {
		close(cn->fd);
		pthread_mutex_destroy(&cn->wlock);
		free(cn);
	}
}

static void conn_send(conn *cn, sbuf *msg)
{
	sb_putc(msg, '\n');
	pthread_mutex_lock(&cn->wlock);
	size_t off = 0;
	while (off < msg->len) {
		ssize_t w = write(cn->fd, msg->s + off, msg->len - off);
		if (w > 0) {
			off += w;
		} else if (w < 0 && errno == EINTR) {
			continue;
		} else {
			break;
		}
	}
	pthread_mutex_unlock(&cn->wlock);
}

static void send_result(conn *cn, const char *id, const char *result)
{
	sbuf m;
	sb_init(&m);
	sb_printf(&m, "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":%s}", id, result);
	conn_send(cn, &m);
	sb_free(&m);
}

static void send_error(conn *cn, const char *id, int code, const char *text)
{
	sbuf m;
	sb_init(&m);
	sb_printf(&m, "{\"jsonrpc\":\"2.0\",\"id\":%s,\"error\":{\"code\":%d,\"message\":", id ? id : "null", code);
	sb_jstr(&m, text);
	sb_puts(&m, "}}");
	conn_send(cn, &m);
	sb_free(&m);
}

void call_printf(call *c, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	sb_vprintf(&c->text, fmt, ap);
	va_end(ap);
}

void call_error(call *c, const char *fmt, ...)
{
	va_list ap;
	if (c->text.len && c->text.s[c->text.len - 1] != '\n')
		sb_putc(&c->text, '\n');
	va_start(ap, fmt);
	sb_vprintf(&c->text, fmt, ap);
	va_end(ap);
	c->is_error = true;
}

bool call_stopped(call *c)
{
	if (call_cancelled(c))
		return true;
	pthread_mutex_lock(&mcp_mu);
	bool q = mcp.quitting;
	pthread_mutex_unlock(&mcp_mu);
	return q;
}

void call_progress(call *c, const char *what)
{
	double now = wall_now();
	if (!c->token || now - c->last_progress < 5)
		return;
	c->last_progress = now;
	sbuf m;
	sb_init(&m);
	sb_printf(&m, "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/progress\","
		"\"params\":{\"progressToken\":%s,\"progress\":%d,\"message\":", c->token, ++c->progress);
	sbuf t;
	sb_init(&t);
	sb_printf(&t, "%s (%.0f s)", what, now - c->started);
	sb_jstr(&m, t.s);
	sb_free(&t);
	sb_puts(&m, "}}");
	conn_send(c->cn, &m);
	sb_free(&m);
}

typedef struct {
	call *c;
	char *name;
	json *args;
} work;

static void *call_worker(void *p)
{
	work *w = p;
	call *c = w->c;

	pthread_mutex_lock(&mcp_mu);
	mcp.calls_running++;
	last_call_wall = wall_now();
	pthread_cond_broadcast(&mcp_cv);
	pthread_mutex_unlock(&mcp_mu);

	tool_fn fn = tool_find(w->name);
	if (!fn)
		call_error(c, "unknown tool '%s'", w->name);
	else if (!w->args || w->args->type != JSON_OBJECT)
		call_error(c, "the arguments must be an object");
	else
		fn(c, w->args);

	pthread_mutex_lock(&mcp_mu);
	mcp.calls_running--;
	last_call_wall = wall_now();
	pthread_cond_broadcast(&mcp_cv);
	pthread_mutex_unlock(&mcp_mu);

	if (!c->cancelled) {
		sbuf r;
		sb_init(&r);
		sb_puts(&r, "{\"content\":[{\"type\":\"text\",\"text\":");
		sb_jstr(&r, c->text.len ? c->text.s : "done");
		sb_putc(&r, '}');
		if (c->image) {
			sb_puts(&r, ",{\"type\":\"image\",\"mimeType\":\"image/png\",\"data\":\"");
			sb_puts(&r, c->image);
			sb_puts(&r, "\"}");
		}
		sb_printf(&r, "],\"isError\":%s}", c->is_error ? "true" : "false");
		send_result(c->cn, c->id, r.s);
		sb_free(&r);
	}

	pthread_mutex_lock(&conn_mu);
	for (call **pp = &c->cn->calls; *pp; pp = &(*pp)->next) {
		if (*pp == c) {
			*pp = c->next;
			break;
		}
	}
	pthread_mutex_unlock(&conn_mu);
	conn_unref(c->cn);
	free(c->id);
	free(c->token);
	free(c->image);
	sb_free(&c->text);
	free(c);
	free(w->name);
	json_free(w->args);
	free(w);
	return NULL;
}

static void handle_message(conn *cn, json *msg)
{
	const char *method = json_get_str(msg, "method");
	json *idv = json_get(msg, "id");
	json *params = json_get(msg, "params");
	if (!method)
		return;		// a response; we send no requests
	sbuf idb;
	sb_init(&idb);
	if (idv)
		json_dump(&idb, idv);
	const char *id = idv ? idb.s : NULL;

	if (!idv) {
		if (strcmp(method, "notifications/cancelled") == 0) {
			json *rid = json_get(params, "requestId");
			if (rid) {
				sbuf r;
				sb_init(&r);
				json_dump(&r, rid);
				pthread_mutex_lock(&conn_mu);
				for (call *c = cn->calls; c; c = c->next)
					if (strcmp(c->id, r.s) == 0)
						c->cancelled = true;
				pthread_mutex_unlock(&conn_mu);
				pthread_mutex_lock(&mcp_mu);
				pthread_cond_broadcast(&mcp_cv);
				pthread_mutex_unlock(&mcp_mu);
				sb_free(&r);
			}
		}
	} else if (strcmp(method, "initialize") == 0) {
		const char *asked = json_get_str(params, "protocolVersion");
		sbuf r;
		sb_init(&r);
		sb_puts(&r, "{\"protocolVersion\":");
		sb_jstr(&r, asked && mcp_protocol_supported(asked) ? asked : MCP_PROTOCOL_LATEST);
		sb_puts(&r, ",\"capabilities\":{\"tools\":{\"listChanged\":false}},"
			"\"serverInfo\":{\"name\":\"simh\",\"version\":\"1.0\"},\"instructions\":");
		sb_jstr(&r, mcp_instructions());
		sb_putc(&r, '}');
		send_result(cn, id, r.s);
		sb_free(&r);
	} else if (strcmp(method, "ping") == 0) {
		send_result(cn, id, "{}");
	} else if (strcmp(method, "tools/list") == 0) {
		sbuf r;
		sb_init(&r);
		sb_printf(&r, "{\"tools\":%s}", mcp_tools_json());
		send_result(cn, id, r.s);
		sb_free(&r);
	} else if (strcmp(method, "tools/call") == 0) {
		const char *name = json_get_str(params, "name");
		if (!name) {
			send_error(cn, id, -32602, "tools/call needs a name");
			goto out;
		}
		call *c = calloc(1, sizeof(*c));
		work *w = calloc(1, sizeof(*w));
		c->cn = cn;
		c->id = strdup(id);
		c->started = c->last_progress = wall_now();
		sb_init(&c->text);
		json *meta = json_get(params, "_meta");
		json *tok = json_get(meta, "progressToken");
		if (tok) {
			sbuf t;
			sb_init(&t);
			json_dump(&t, tok);
			c->token = sb_take(&t);
		}
		w->c = c;
		w->name = strdup(name);
		// take the arguments out of the message
		json *args = NULL;
		for (int i = 0; params && i < params->n; i++) {
			if (strcmp(params->keys[i], "arguments") == 0) {
				args = params->items[i];
				params->items[i] = NULL;
				break;
			}
		}
		if (!args)
			args = json_parse("{}", 2, NULL);
		w->args = args;
		pthread_mutex_lock(&conn_mu);
		cn->refs++;
		c->next = cn->calls;
		cn->calls = c;
		pthread_mutex_unlock(&conn_mu);
		pthread_t th;
		pthread_attr_t at;
		pthread_attr_init(&at);
		pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
		pthread_attr_setstacksize(&at, 1 << 20);
		if (pthread_create(&th, &at, call_worker, w) != 0) {
			send_error(cn, id, -32603, "cannot start a thread");
			pthread_mutex_lock(&conn_mu);
			cn->calls = c->next;
			cn->refs--;
			pthread_mutex_unlock(&conn_mu);
			free(c->id);
			free(c->token);
			free(c);
			free(w->name);
			json_free(w->args);
			free(w);
		}
		pthread_attr_destroy(&at);
	} else {
		sbuf t;
		sb_init(&t);
		sb_printf(&t, "unknown method '%s'", method);
		send_error(cn, id, -32601, t.s);
		sb_free(&t);
	}
out:
	sb_free(&idb);
}

static void *conn_reader(void *p)
{
	conn *cn = p;
	sbuf in;
	sb_init(&in);
	char buf[65536];
	for (;;) {
		ssize_t n = read(cn->fd, buf, sizeof(buf));
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		sb_add(&in, buf, n);
		char *nl;
		while (in.len && (nl = memchr(in.s, '\n', in.len)) != NULL) {
			size_t len = nl - in.s;
			const char *err = NULL;
			bool blank = strspn(in.s, " \t\r") >= len;
			json *msg = blank ? NULL : json_parse(in.s, len, &err);
			if (msg && msg->type == JSON_OBJECT)
				handle_message(cn, msg);
			else if (!blank)
				send_error(cn, NULL, -32700, err ? err : "a message must be a JSON object");
			json_free(msg);
			memmove(in.s, nl + 1, in.len - len - 1);
			in.len -= len + 1;
		}
	}
	sb_free(&in);
	pthread_mutex_lock(&conn_mu);
	cn->closed = true;
	for (call *c = cn->calls; c; c = c->next)
		c->cancelled = true;
	pthread_mutex_unlock(&conn_mu);
	pthread_mutex_lock(&mcp_mu);
	pthread_cond_broadcast(&mcp_cv);
	pthread_mutex_unlock(&mcp_mu);
	conn_unref(cn);
	return NULL;
}

static void *acceptor(void *p)
{
	(void)p;
	for (;;) {
		int fd = accept(listen_fd, NULL, NULL);
		if (fd < 0) {
			if (errno == EINTR || errno == ECONNABORTED)
				continue;
			if (listen_fd < 0)
				return NULL;
			usleep(100000);
			continue;
		}
		conn *cn = calloc(1, sizeof(*cn));
		cn->fd = fd;
		cn->refs = 1;
		pthread_mutex_init(&cn->wlock, NULL);
		pthread_t th;
		pthread_attr_t at;
		pthread_attr_init(&at);
		pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
		if (pthread_create(&th, &at, conn_reader, cn) != 0) {
			close(fd);
			free(cn);
		}
		pthread_attr_destroy(&at);
	}
	return NULL;
}

/* ---- registry ---- */

static void write_registry(void)
{
	char tmp[600];
	sbuf j;
	sb_init(&j);
	char when[64];
	time_t t = time(NULL);
	strftime(when, sizeof(when), "%Y-%m-%dT%H:%M:%S%z", localtime(&t));
	const char *agent = getenv("CLAUDECODE");
	bool by_agent = (agent && *agent && strcmp(agent, "0")) ||
		getenv("CLAUDE_CODE_SESSION_ID") || getenv("CLAUDE_CODE_ENTRYPOINT");
	sb_printf(&j, "{\"pid\":%d,\"name\":", (int)getpid());
	sb_jstr(&j, mcp_vm_name);
	sb_puts(&j, ",\"sim\":");
	sb_jstr(&j, sim_title ? sim_title : "");
	sb_puts(&j, ",\"dir\":");
	sb_jstr(&j, mcp_vm_dir);
	sb_puts(&j, ",\"socket\":");
	sb_jstr(&j, sock_path);
	sb_puts(&j, ",\"started\":");
	sb_jstr(&j, when);
	sb_printf(&j, ",\"by-agent\":%s}\n", by_agent ? "true" : "false");
	snprintf(tmp, sizeof(tmp), "%s.tmp", reg_path);
	FILE *f = fopen(tmp, "w");
	if (f) {
		fputs(j.s, f);
		if (fclose(f) == 0)
			rename(tmp, reg_path);
		else
			unlink(tmp);
	}
	sb_free(&j);
}

static void remove_registry(void)
{
	if (reg_path[0])
		unlink(reg_path);
	if (sock_path[0])
		unlink(sock_path);
}

bool mcp_init(const char *sim_name)
{
	const char *env = getenv("SIMH_MCP");
	if (env && (strcmp(env, "0") == 0 || strcmp(env, "off") == 0 || strcmp(env, "no") == 0))
		return false;

	pthread_condattr_t ca;
	pthread_condattr_init(&ca);
#ifndef __APPLE__
	pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
#endif
	pthread_cond_init(&mcp_cv, &ca);
	pthread_condattr_destroy(&ca);

	char cwd[1024];
	if (!getcwd(cwd, sizeof(cwd)))
		strcpy(cwd, ".");
	mcp_vm_dir = strdup(cwd);
	sim_title = strdup(sim_name ? sim_name : "");
	const char *name = getenv("SIMH_NAME");
	if (!name || !*name) {
		char tmp[1024];
		strcpy(tmp, cwd);
		mcp_vm_name = strdup(basename(tmp));
	} else {
		mcp_vm_name = strdup(name);
	}

	ser_ring = calloc(1, SER_RING);
	if (!ser_ring)
		return false;

	const char *dir = mcp_registry_dir();
	if (!mcp_registry_ok(dir, true)) {
		fprintf(stderr, "MCP: %s is not a private directory of ours; no MCP server\n", dir);
		return false;
	}
	snprintf(sock_path, sizeof(sock_path), "%s/%d.sock", dir, (int)getpid());
	snprintf(reg_path, sizeof(reg_path), "%s/%d.json", dir, (int)getpid());

	struct sockaddr_un sa;
	memset(&sa, 0, sizeof(sa));
	sa.sun_family = AF_UNIX;
	if (strlen(sock_path) >= sizeof(sa.sun_path))
		return false;
	strcpy(sa.sun_path, sock_path);
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0)
		return false;
	unlink(sock_path);
	if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0 || listen(fd, 8) < 0) {
		fprintf(stderr, "MCP: cannot listen on %s: %s\n", sock_path, strerror(errno));
		close(fd);
		return false;
	}
	chmod(sock_path, 0600);
	fcntl(fd, F_SETFD, FD_CLOEXEC);
	listen_fd = fd;
	signal(SIGPIPE, SIG_IGN);

	mcp.change_wall = wall_now();
	started = true;

	pthread_t th;
	pthread_attr_t at;
	pthread_attr_init(&at);
	pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
	if (pthread_create(&th, &at, acceptor, NULL) != 0) {
		pthread_attr_destroy(&at);
		started = false;
		close(fd);
		unlink(sock_path);
		return false;
	}
	pthread_attr_destroy(&at);
	write_registry();
	atexit(remove_registry);
	if (!getenv("SIMH_MCP_QUIET"))
		printf("MCP server for '%s' on %s\n", mcp_vm_name, sock_path);
	return true;
}

void mcp_done(void)
{
	if (!started)
		return;
	pthread_mutex_lock(&mcp_mu);
	mcp.quitting = true;
	pthread_cond_broadcast(&mcp_cv);
	pthread_mutex_unlock(&mcp_mu);
	// the registry entry stays until the process ends (atexit): "gone" then
	// means the disks are closed
	int fd = listen_fd;
	listen_fd = -1;
	if (fd >= 0) {
		shutdown(fd, SHUT_RDWR);
		close(fd);
	}
	// let calls that were waiting send their answers
	usleep(100000);
}
