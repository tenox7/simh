#!/usr/bin/env python3
# mksparse.py DISK OUT [--zero START:COUNT ...] [--zstd] - make the sparse disk file that
# a SIMH web page loads (web/README.md): only the 4 KB chunks that are not all zeros.
# --zero START:COUNT treats sectors START.. START+COUNT-1 as zeros (a swap area).
# OUT is gzip-compressed (the page unpacks it with DecompressionStream), or with --zstd
# zstd -19 (about 40% smaller; the page needs a zstd decoder such as fzstd).
#
# Format (little-endian): "SIMHSPRS", u32 chunk size, u32 chunk count, u64 disk size,
# then the chunk numbers (u32 each, ascending), then the chunks' bytes.
import gzip, os, struct, subprocess, sys

CH = 4096
args = sys.argv[1:]
if len(args) < 2:
    sys.exit(__doc__ if __doc__ else "usage: mksparse.py DISK OUT [--zero START:COUNT ...]")
disk, out, zero, zstd = args[0], args[1], [], False
i = 2
while i < len(args):
    if args[i] == "--zstd":
        zstd = True; i += 1
    elif args[i] == "--zero":
        s, n = args[i + 1].split(":"); zero.append((int(s) * 512, (int(s) + int(n)) * 512)); i += 2
    else:
        sys.exit("unknown option " + args[i])
size = os.path.getsize(disk)
idx, data = [], []
with open(disk, "rb") as f:
    n = 0
    while True:
        b = f.read(CH)
        if not b:
            break
        if len(b) < CH:
            b = b + bytes(CH - len(b))
        off = n * CH
        if zero:
            b = bytearray(b)
            for zs, ze in zero:
                lo, hi = max(zs, off), min(ze, off + CH)
                if lo < hi:
                    b[lo - off:hi - off] = bytes(hi - lo)
            b = bytes(b)
        if b.count(0) != CH:
            idx.append(n); data.append(b)
        n += 1
raw = [b"SIMHSPRS" + struct.pack("<IIQ", CH, len(idx), size), struct.pack("<%dI" % len(idx), *idx)] + data
if zstd:
    with open(out, "wb") as o:
        z = subprocess.Popen(["zstd", "-19", "-T0", "-q", "-c", "--stream-size=%d" % sum(map(len, raw))],
                             stdin=subprocess.PIPE, stdout=o)  # the size goes in the frame header
        for b in raw:
            z.stdin.write(b)
        z.stdin.close()
        if z.wait():
            sys.exit("zstd failed")
else:
    with gzip.open(out, "wb", compresslevel=9) as g:
        for b in raw:
            g.write(b)
print("%s: %d of %d chunks, %.1f MB data, %d bytes %s" %
      (out, len(idx), (size + CH - 1) // CH, len(idx) * CH / 1e6, os.path.getsize(out), "zstd" if zstd else "gzip"))
