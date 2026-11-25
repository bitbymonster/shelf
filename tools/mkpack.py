#!/usr/bin/env python3
"""Make the static files a Shelf art server would host, for experiments: mkpack.py OUTDIR [COUNT]
  art.idx  "SAI1", u32 count, then count x (u32 key, u32 offset into art.pak), sorted by key
  art.pak  the pictures, 72x36 bytes of RRRGGGBB each (2592 bytes), in index order
With no real pictures yet it makes COUNT (default 1000) test pictures: picture i starts with its key and then
repeats a byte of i, so that a client can check what it got."""
import os, struct, sys, zlib

out = sys.argv[1]
count = int(sys.argv[2]) if len(sys.argv) > 2 else 1000
os.makedirs(out, exist_ok=True)
keys = sorted({zlib.crc32(b"game %d" % i) for i in range(count * 2)})[:count]
with open(os.path.join(out, "art.idx"), "wb") as idx, open(os.path.join(out, "art.pak"), "wb") as pak:
    idx.write(b"SAI1" + struct.pack("<I", len(keys)))
    for i, k in enumerate(keys):
        idx.write(struct.pack("<II", k, i * 2592))
        pak.write(struct.pack("<I", k) + bytes([i & 255]) * (2592 - 4))
print("%d pictures, art.idx %d bytes, art.pak %d bytes" % (len(keys), 8 + 8 * len(keys), 2592 * len(keys)))
