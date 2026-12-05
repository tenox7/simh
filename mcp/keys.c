/*
 * keys.c - key names, the US layout and the key queue of the MCP tools.
 *
 * The keys go to the display's keyboard as SIM_KEY_xxx events (sim_video.h),
 * one step a tick: press the modifiers and the key, hold, let go in
 * reverse, then a gap. The names and the layout are those of the DEC LK201
 * keyboard of the VAXstations, which is what SIMH's displays have.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>

#include "sim_video.h"
#include "mcp.h"
#include "machine.h"

#define SC_LSHIFT	SIM_KEY_SHIFT_L
#define SC_RSHIFT	SIM_KEY_SHIFT_R
#define SC_CTRL		SIM_KEY_CTRL_L
#define SC_ALT		SIM_KEY_ALT_L

static const struct { const char *name; uint8_t code; } names[] = {
	{ "esc", SIM_KEY_ESC }, { "escape", SIM_KEY_ESC },
	{ "backspace", SIM_KEY_BACKSPACE }, { "bs", SIM_KEY_BACKSPACE }, { "delete", SIM_KEY_BACKSPACE },
	{ "tab", SIM_KEY_TAB },
	{ "return", SIM_KEY_ENTER }, { "ret", SIM_KEY_ENTER }, { "enter", SIM_KEY_ENTER },
	{ "ctrl", SC_CTRL }, { "control", SC_CTRL },
	{ "shift", SC_LSHIFT }, { "lshift", SC_LSHIFT }, { "rshift", SC_RSHIFT },
	{ "alt", SC_ALT }, { "compose", SC_ALT }, { "meta", SC_ALT },
	{ "space", SIM_KEY_SPACE }, { "spc", SIM_KEY_SPACE },
	{ "capslock", SIM_KEY_CAPS_LOCK }, { "caps", SIM_KEY_CAPS_LOCK }, { "lock", SIM_KEY_CAPS_LOCK },
	{ "f1", SIM_KEY_F1 }, { "f2", SIM_KEY_F2 }, { "f3", SIM_KEY_F3 }, { "f4", SIM_KEY_F4 },
	{ "f5", SIM_KEY_F5 }, { "f6", SIM_KEY_F6 }, { "f7", SIM_KEY_F7 }, { "f8", SIM_KEY_F8 },
	{ "f9", SIM_KEY_F9 }, { "f10", SIM_KEY_F10 }, { "f11", SIM_KEY_F11 }, { "f12", SIM_KEY_F12 },
	{ "f13", SIM_KEY_F13 }, { "f14", SIM_KEY_F14 }, { "f15", SIM_KEY_F15 }, { "f16", SIM_KEY_F16 },
	{ "f17", SIM_KEY_F17 }, { "f18", SIM_KEY_F18 }, { "f19", SIM_KEY_F19 }, { "f20", SIM_KEY_F20 },
	{ "help", SIM_KEY_F15 }, { "do", SIM_KEY_F16 },
	{ "up", SIM_KEY_UP }, { "down", SIM_KEY_DOWN }, { "left", SIM_KEY_LEFT }, { "right", SIM_KEY_RIGHT },
	// the six editing keys, by their LK201 names and by the PC keys in their places
	{ "find", SIM_KEY_INSERT }, { "insert-here", SIM_KEY_HOME }, { "remove", SIM_KEY_PAGE_UP },
	{ "select", SIM_KEY_DELETE }, { "prev-screen", SIM_KEY_END }, { "next-screen", SIM_KEY_PAGE_DOWN },
	{ "prev", SIM_KEY_END }, { "next", SIM_KEY_PAGE_DOWN },
	{ "insert", SIM_KEY_INSERT }, { "ins", SIM_KEY_INSERT }, { "home", SIM_KEY_HOME },
	{ "pageup", SIM_KEY_PAGE_UP }, { "pgup", SIM_KEY_PAGE_UP }, { "del", SIM_KEY_DELETE },
	{ "end", SIM_KEY_END }, { "pagedown", SIM_KEY_PAGE_DOWN }, { "pgdn", SIM_KEY_PAGE_DOWN },
	{ "pf1", SIM_KEY_KP_PF1 }, { "pf2", SIM_KEY_KP_PF2 }, { "pf3", SIM_KEY_KP_PF3 },
	{ "pf4", SIM_KEY_KP_PF4 },
	{ "kp-0", SIM_KEY_KP_INSERT }, { "kp-1", SIM_KEY_KP_END }, { "kp-2", SIM_KEY_KP_DOWN },
	{ "kp-3", SIM_KEY_KP_PAGE_DOWN }, { "kp-4", SIM_KEY_KP_LEFT }, { "kp-5", SIM_KEY_KP_5 },
	{ "kp-6", SIM_KEY_KP_RIGHT }, { "kp-7", SIM_KEY_KP_HOME }, { "kp-8", SIM_KEY_KP_UP },
	{ "kp-9", SIM_KEY_KP_PAGE_UP }, { "kp-.", SIM_KEY_KP_DELETE }, { "kp-enter", SIM_KEY_KP_ENTER },
	{ "kp-,", SIM_KEY_KP_COMMA }, { "kp-comma", SIM_KEY_KP_COMMA },
	{ "kp--", SIM_KEY_KP_MINUS }, { "kp-minus", SIM_KEY_KP_MINUS },
	{ "minus", SIM_KEY_MINUS }, { "equal", SIM_KEY_EQUALS }, { "grave", SIM_KEY_BACKQUOTE },
	{ "backslash", SIM_KEY_BACKSLASH }, { "semicolon", SIM_KEY_SEMICOLON },
	{ "apostrophe", SIM_KEY_SINGLE_QUOTE }, { "comma", SIM_KEY_COMMA }, { "dot", SIM_KEY_PERIOD },
	{ "slash", SIM_KEY_SLASH }, { "bracketleft", SIM_KEY_LEFT_BRACKET },
	{ "bracketright", SIM_KEY_RIGHT_BRACKET }, { "angle", SIM_KEY_LEFT_BACKSLASH },
	{ NULL, 0 }
};

// the US LK201 layout: the key of each character, plain and with shift
// (0: none). The LK201 has < and > on a key of their own, left of Z.
static const struct { uint8_t code; char plain, shifted; } rows[] = {
	{ SIM_KEY_1, '1', '!' }, { SIM_KEY_2, '2', '@' }, { SIM_KEY_3, '3', '#' },
	{ SIM_KEY_4, '4', '$' }, { SIM_KEY_5, '5', '%' }, { SIM_KEY_6, '6', '^' },
	{ SIM_KEY_7, '7', '&' }, { SIM_KEY_8, '8', '*' }, { SIM_KEY_9, '9', '(' },
	{ SIM_KEY_0, '0', ')' }, { SIM_KEY_MINUS, '-', '_' }, { SIM_KEY_EQUALS, '=', '+' },
	{ SIM_KEY_Q, 'q', 'Q' }, { SIM_KEY_W, 'w', 'W' }, { SIM_KEY_E, 'e', 'E' },
	{ SIM_KEY_R, 'r', 'R' }, { SIM_KEY_T, 't', 'T' }, { SIM_KEY_Y, 'y', 'Y' },
	{ SIM_KEY_U, 'u', 'U' }, { SIM_KEY_I, 'i', 'I' }, { SIM_KEY_O, 'o', 'O' },
	{ SIM_KEY_P, 'p', 'P' }, { SIM_KEY_LEFT_BRACKET, '[', '{' }, { SIM_KEY_RIGHT_BRACKET, ']', '}' },
	{ SIM_KEY_A, 'a', 'A' }, { SIM_KEY_S, 's', 'S' }, { SIM_KEY_D, 'd', 'D' },
	{ SIM_KEY_F, 'f', 'F' }, { SIM_KEY_G, 'g', 'G' }, { SIM_KEY_H, 'h', 'H' },
	{ SIM_KEY_J, 'j', 'J' }, { SIM_KEY_K, 'k', 'K' }, { SIM_KEY_L, 'l', 'L' },
	{ SIM_KEY_SEMICOLON, ';', ':' }, { SIM_KEY_SINGLE_QUOTE, '\'', '"' },
	{ SIM_KEY_BACKQUOTE, '`', '~' }, { SIM_KEY_BACKSLASH, '\\', '|' },
	{ SIM_KEY_Z, 'z', 'Z' }, { SIM_KEY_X, 'x', 'X' }, { SIM_KEY_C, 'c', 'C' },
	{ SIM_KEY_V, 'v', 'V' }, { SIM_KEY_B, 'b', 'B' }, { SIM_KEY_N, 'n', 'N' },
	{ SIM_KEY_M, 'm', 'M' }, { SIM_KEY_COMMA, ',', 0 }, { SIM_KEY_PERIOD, '.', 0 },
	{ SIM_KEY_SLASH, '/', '?' }, { SIM_KEY_LEFT_BACKSLASH, '<', '>' },
	{ 0, 0, 0 }
};

static bool char_code(unsigned char ch, uint8_t *code, bool *shift)
{
	for (int i = 0; rows[i].plain; i++) {
		if ((unsigned char)rows[i].plain == ch || (rows[i].shifted && (unsigned char)rows[i].shifted == ch)) {
			*code = rows[i].code;
			*shift = (unsigned char)rows[i].plain != ch;
			return true;
		}
	}
	return false;
}

bool keys_from_char(key_chord *k, unsigned char ch)
{
	uint8_t code = 0;
	bool shift = false;
	memset(k, 0, sizeof(*k));
	if (ch == '\n' || ch == '\r') {
		k->code[k->n++] = SIM_KEY_ENTER;
	} else if (ch == '\t') {
		k->code[k->n++] = SIM_KEY_TAB;
	} else if (ch == ' ') {
		k->code[k->n++] = SIM_KEY_SPACE;
	} else if (ch == 0x1b) {
		k->code[k->n++] = SIM_KEY_ESC;
	} else if (ch == 0x08 || ch == 0x7f) {
		k->code[k->n++] = SIM_KEY_BACKSPACE;
	} else if (ch >= 1 && ch <= 26) {
		// a control character: ctrl and the letter
		char_code('a' + ch - 1, &code, &shift);
		k->code[k->n++] = SC_CTRL;
		k->code[k->n++] = code;
	} else if (char_code(ch, &code, &shift)) {
		if (shift)
			k->code[k->n++] = SC_LSHIFT;
		k->code[k->n++] = code;
	} else {
		return false;
	}
	return true;
}

static bool one_key(const char *s, uint8_t *code, bool *shift)
{
	*shift = false;
	for (int i = 0; names[i].name; i++) {
		if (strcasecmp(names[i].name, s) == 0) {
			*code = names[i].code;
			return true;
		}
	}
	if (strlen(s) == 1) {
		if (char_code((unsigned char)s[0], code, shift))
			return true;
	}
	return false;
}

bool keys_parse_combo(key_chord *k, const char *spec)
{
	memset(k, 0, sizeof(*k));
	char buf[64];
	snprintf(buf, sizeof(buf), "%s", spec);
	// split at + or - between parts, but "-" alone, "kp--", "kp-,", "insert-here",
	// "prev-screen" and "next-screen" are keys
	char *parts[6];
	int np = 0;
	char *p = buf;
	while (*p && np < 6) {
		char *start = p;
		if (strncasecmp(p, "kp-", 3) == 0)
			p += 3;
		else if (strncasecmp(p, "insert-here", 11) == 0)
			p += 10;
		else if (strncasecmp(p, "prev-screen", 11) == 0 || strncasecmp(p, "next-screen", 11) == 0)
			p += 10;
		p++;	// a part has at least one character ('+' or '-' too)
		while (*p && *p != '+' && *p != '-')
			p++;
		parts[np++] = start;
		if (*p) {
			*p++ = 0;
			if (!*p)
				return false;
		}
	}
	if (*p || np == 0)
		return false;
	bool any_shift = false;
	for (int i = 0; i < np; i++) {
		uint8_t code;
		bool shift;
		if (!one_key(parts[i], &code, &shift))
			return false;
		if (shift && !any_shift) {
			k->code[k->n++] = SC_LSHIFT;
			any_shift = true;
		}
		if (code == SC_LSHIFT) {
			if (any_shift)
				continue;
			any_shift = true;
		}
		if (k->n >= 6)
			return false;
		k->code[k->n++] = code;
	}
	return k->n > 0;
}

const char *keys_name_list(void)
{
	return "return, backspace (the LK201's delete key), tab, space, esc (F11 on the LK201), ctrl,"
		" shift, compose (alt), lock, f1-f20, help, do, up, down, left, right, find,"
		" insert-here, remove, select, prev-screen, next-screen, pf1-pf4, kp-0..kp-9, kp-.,"
		" kp-, kp-- and kp-enter, and single characters (US layout): a, A, 1, !, <, ...";
}

/* ---- the queue ---- */

#define KQ 8192
static key_chord kq[KQ];
static int kq_head, kq_count;
static uint64_t kq_pushed, kq_done;
// the chord in progress: idle, down, held, then the gap after it
static int k_phase, k_wait;

uint64_t keys_push(const key_chord *k)
{
	uint64_t s = 0;
	pthread_mutex_lock(&mcp_mu);
	if (kq_count < KQ) {
		kq[(kq_head + kq_count) % KQ] = *k;
		kq_count++;
		s = ++kq_pushed;
	}
	pthread_mutex_unlock(&mcp_mu);
	return s;
}

uint64_t keys_done(void)
{
	pthread_mutex_lock(&mcp_mu);
	uint64_t s = kq_done;
	pthread_mutex_unlock(&mcp_mu);
	return s;
}

int keys_pending(void)
{
	pthread_mutex_lock(&mcp_mu);
	int n = kq_count;
	pthread_mutex_unlock(&mcp_mu);
	return n;
}

enum { K_IDLE, K_DOWN, K_HOLD, K_UP, K_GAP };

void keys_clear(void)
{
	pthread_mutex_lock(&mcp_mu);
	// a chord whose keys are down stays, so they are let go
	int keep = kq_count && k_phase == K_HOLD ? 1 : 0;
	kq_done += kq_count - keep;
	kq_count = keep;
	if (!keep) {
		k_phase = K_IDLE;
		k_wait = 0;
	}
	pthread_mutex_unlock(&mcp_mu);
}

void keys_tick(void)
{
	uint8_t send[6];
	int ns = 0;
	pthread_mutex_lock(&mcp_mu);
	if (k_wait > 0) {
		k_wait--;
		pthread_mutex_unlock(&mcp_mu);
		return;
	}
	if (!kq_count) {
		k_phase = K_IDLE;
		pthread_mutex_unlock(&mcp_mu);
		return;
	}
	key_chord *k = &kq[kq_head];
	switch (k_phase) {
	case K_IDLE:
		k_phase = K_DOWN;
		/* fall through */
	case K_DOWN:
		// all keys of the chord at once: the modifiers come first
		for (int i = 0; i < k->n; i++)
			send[ns++] = k->code[i];
		k_phase = K_HOLD;
		k_wait = k->hold > 1 ? k->hold - 1 : 0;
		break;
	case K_HOLD:
	case K_UP:
		for (int i = k->n - 1; i >= 0; i--)
			send[ns++] = k->code[i] | 0x80;
		k_phase = K_GAP;
		k_wait = k->gap > 1 ? k->gap - 1 : 0;
		break;
	case K_GAP:
		kq_head = (kq_head + 1) % KQ;
		kq_count--;
		kq_done++;
		k_phase = K_IDLE;
		break;
	}
	pthread_mutex_unlock(&mcp_mu);
	for (int i = 0; i < ns; i++)
		mach_key(send[i]);
}
