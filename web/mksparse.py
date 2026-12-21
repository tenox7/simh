#!/usr/bin/env python3
# mksparse.py DISK OUT [--zero START:COUNT ...] - make the sparse disk file that a
# SIMH web page loads (web/README.md): only the 4 KB chunks that are not all zeros.
# --zero START:COUNT treats sectors START.. START+COUNT-1 as zeros (a swap area).
# OUT is gzip-compressed; the page unpacks it with DecompressionStream.
#
# Format (little-endian): "SIMHSPRS", u32 chunk size, u32 chunk count, u64 disk size,
# then the chunk numbers (u32 each, ascending), then the chunks' bytes.
import gzip, os, struct, sys

CH = 4096
args = sys.argv[1:]
if len(args) < 2:
    sys.exit(__doc__ if __doc__ else "usage: mksparse.py DISK OUT [--zero START:COUNT ...]")
disk, out, zero = args[0], args[1], []
i = 2
while i < len(args):
    if args[i] == "--zero":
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
with gzip.open(out, "wb", compresslevel=9) as g:
    g.write(b"SIMHSPRS" + struct.pack("<IIQ", CH, len(idx), size))
    g.write(struct.pack("<%dI" % len(idx), *idx))
    for b in data:
        g.write(b)
print("%s: %d of %d chunks, %.1f MB data, %d bytes gzip" %
      (out, len(idx), (size + CH - 1) // CH, len(idx) * CH / 1e6, os.path.getsize(out)))
