# SIMH in a web browser

SIMH built with emscripten runs in a web page. The console is a terminal in
the page (xterm.js), a graphics display is a `<canvas>`, and the disk is held
in the page's memory.

- `build.sh OUTDIR [vax780|vaxstation3100m38]` builds `simh.js` and
  `simh.wasm` in the Docker image `emscripten/emsdk`. vax780 has a serial
  console; vaxstation3100m38 has the GPX colour screen, the LK201 keyboard and
  the mouse. `WEBENV=web,node` makes a build that also runs in Node (tests);
  `LDEXTRA=--profiling-funcs` keeps function names for a debugger.
- `mksparse.py DISK OUT [--zero START:COUNT] [--zstd]` makes the disk file the
  page loads: only the 4 KB chunks that hold data, gzip or zstd.
- `pre.js` (built in) makes the files and the sparse disks before `main()`.

The build uses ASYNCIFY: SIMH sleeps with `emscripten_sleep`, so the browser
runs while the guest idles. While the guest is busy, the console poll, the
display poll and each clock tick give the browser a turn every 40 ms. No
threads, so no COOP/COEP headers. It uses the makefile's `-O2
-fno-strict-overflow`: with `-O3` alone the VAX's CVTLF of -2^31 never ends.

## The page

`simh.js` defines `SIMH(Module)`. The page passes:

| Module field | |
|---|---|
| `arguments` | SIMH's command line, e.g. `['vax.ini']` |
| `simhFiles` | `{path: Uint8Array}`: small files (the .ini, boot code, NVRAM) |
| `simhDisks` | `[{path, size, chunk, chunks}]`: `chunks` maps chunk number to bytes; a missing chunk reads as zeros |
| `simhGetc()` | the next key, or -1 |
| `simhKbhit()` | true if a key waits |
| `simhPutc(c)` | console output, one byte |
| `simhStdout(c)` | SIMH's own messages, one byte (LF ends a line) |
| `onExit` | SIMH ended (EXIT, or the guest halted) |

The display (simulators with `USE_SIM_VIDEO`; the build defines `HAVE_LIBSDL`
for the devices, but sim_video.c draws on the page, not with SDL):

| Module field | |
|---|---|
| `simhVideoOpen(w, h, captured)` | the display opens: make the canvas w x h |
| `simhVideoDraw(rgba, w, y0, y1)` | lines y0 to y1-1 changed: `rgba` has them, 4 bytes a pixel (ImageData order) |
| `simhVideoKey()` | the next key event: a SIM_KEY code (sim_video.h), plus state << 16 (0 down, 1 up, 2 repeat); -1 if none |
| `simhVideoMouse()` | the next mouse event: `[dx, dy, buttons]` (1 left, 2 middle, 4 right), or null |
| `simhVideoBeep()` | the bell |
| `simhVideoClose()` | the display closes |

Mouse motion is relative: the guest draws its own pointer (`set va capture`),
so the page uses the pointer lock.

The sim> prompt reads its line from `simhGetc` too. Writes to a disk stay in
the page: a reload starts from the clean disk.

Sparse file format (little-endian): `SIMHSPRS`, u32 chunk size, u32 chunk
count, u64 disk size, the chunk numbers (u32 each, ascending), the chunks.

Examples: ULTRIX-32 V1.1 on a VAX-11/780,
https://osarchive.ftp.sh/os/ultrix/virt/vax780-ultrix11-simh-web/, and
ULTRIX V4.5 with DECwindows on a VAXstation 3100,
https://osarchive.ftp.sh/os/ultrix/virt/vaxstation3100-ultrix45-simh-web/.
