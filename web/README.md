# SIMH in a web browser

SIMH built with emscripten runs in a web page. The page is the console
(xterm.js), and the disk is held in the page's memory.

- `build.sh OUTDIR [vax780]` builds `simh.js` and `simh.wasm` in the Docker
  image `emscripten/emsdk`. Only vax780 so far.
- `mksparse.py DISK OUT [--zero START:COUNT]` makes the disk file the page
  loads: a gzip of only the 4 KB chunks that hold data.
- `pre.js` (built in) makes the files and the sparse disks before `main()`.

The build uses ASYNCIFY: SIMH sleeps with `emscripten_sleep`, so the browser
runs while the guest idles, and the console poll gives the browser a turn
every 40 ms while the guest is busy. No threads, so no COOP/COEP headers.

## The page

`simh.js` defines `SIMH(Module)`. The page passes:

| Module field | |
|---|---|
| `arguments` | SIMH's command line, e.g. `['vax.ini']` |
| `simhFiles` | `{path: Uint8Array}`: small files (the .ini, boot code) |
| `simhDisks` | `[{path, size, chunk, chunks}]`: `chunks` maps chunk number to bytes; a missing chunk reads as zeros |
| `simhGetc()` | the next key, or -1 |
| `simhKbhit()` | true if a key waits |
| `simhPutc(c)` | console output, one byte |
| `simhStdout(c)` | SIMH's own messages, one byte (LF ends a line) |
| `onExit` | SIMH ended (EXIT, or the guest halted) |

The sim> prompt reads its line from `simhGetc` too. Writes to a disk stay in
the page: a reload starts from the clean disk.

Sparse file format (little-endian): `SIMHSPRS`, u32 chunk size, u32 chunk
count, u64 disk size, the chunk numbers (u32 each, ascending), the chunks.

Example: the ULTRIX-32 V1.1 VAX-11/780 page,
https://osarchive.ftp.sh/os/ultrix/virt/vax780-ultrix11-simh-web/.
