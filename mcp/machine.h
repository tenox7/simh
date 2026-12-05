/*
 * machine.h - what the MCP tools reach in SIMH (machine.c)
 *
 * These are the few things the tools do to the simulator. Call them in the
 * simulator's thread only: from the tick (mcp_tick), while the simulation
 * is stopped (mcp_stopped), or through mcp_main_call.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */
#ifndef AMCP_MACHINE_H
#define AMCP_MACHINE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "json.h"

/* mouse button bits */
#define MACH_BUTTON_LEFT	1
#define MACH_BUTTON_MIDDLE	2
#define MACH_BUTTON_RIGHT	4

/// A key event: the SIM_KEY_xxx code (sim_video.h), | 0x80 to release.
void mach_key(uint8_t code);
/// A relative mouse event, with these buttons down (MACH_BUTTON_*).
/// False: the display's queue is full, try again at the next tick.
bool mach_mouse_rel(int dx, int dy, int buttons);
/// Whether a video window with a keyboard and a mouse is open.
bool mach_video(void);

/// Boot the machine again (the simulation is stopped).
void mach_reset(void);
/// The simulation stays stopped for a while (true), or goes on (false).
void mach_hold(bool hold);

/// The picture of the screen for the tools, when it changed.
void mach_frame(void);
/// Each tick: the serial line.
void mach_tick(void);

/// The simulator, for vm-info: its name, the files attached, the PC.
void mach_info(sbuf *out);
/// Run one SCP command (the simulation is stopped) and collect what it
/// prints. False: the command failed.
bool mach_scp(const char *cmd, sbuf *out);

/// Connect the serial tools to a TCP port of this simulator (a console or
/// multiplexer line: SET CONSOLE TELNET=port, ATTACH DZ port, ...).
bool mach_serial_connect(const char *host, int port, char *err, size_t errlen);
void mach_serial_close(void);
/// Where the serial tools are connected ("" when they are not).
void mach_serial_where(char *buf, size_t n);

/* the other way, server.c for machine.c */
/// Whether the server runs.
bool mcp_on(void);
/// Whether a picture is wanted at this tick (all of them while the tools
/// are busy, fewer while idle).
bool mcp_frame_wanted(void);
/// A picture of the screen, 0x00RRGGBB pixels.
void mcp_frame_submit(const uint32_t *px, int w, int h);

#endif
