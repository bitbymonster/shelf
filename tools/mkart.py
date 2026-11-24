#!/usr/bin/env python3
"""Build shelf.art: a thumbnail for each .nex file, taken from its loading screen.

    mkart.py GAMES_DIR [-o shelf.art]

Walks GAMES_DIR for .nex files, reads each one's loading screen (Layer 2 256x192, ULA, or LoRes),
crops the middle 2:1 band, scales it to 72x36 and quantises it to the Next's RRRGGGBB colours with
ordered dithering. Files without a loading screen simply get no thumbnail (Shelf draws a tint).

File format (all little-endian), shared with Shelf, which also appends to it when it imports .bmp files:
    0      "SAR3"  u16 count  u8 width(72)  u8 height(36)
    8      1024 titles of 32 bytes: file name without ".nex", at most 30 characters, NUL padded
    32776  1024 stamps of 4 bytes (time, date of the .bmp a picture came from; 0 here)
    36872  1024 pictures of 72*36 bytes, row by row, each byte RRRGGGBB, which is also the palette index Shelf uses
  (only the first `count` of each are meaningful; the tables are always full size)
Titles are matched case-insensitively and without the folder, so two games with the same name in
different folders share a thumbnail.
"""
import os, struct, sys

W, H = 72, 36
MAX_RECORDS = 1024
BAYER = [[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]]


def rgb333(b0, b1):
    """A Next palette entry: RRRGGGBB then a byte whose bit 0 is blue's low bit."""
    r, g, b = b0 >> 5, (b0 >> 2) & 7, ((b0 & 3) << 1) | (b1 & 1)
    return (r * 255 // 7, g * 255 // 7, b * 255 // 7)


SPEC = [(0, 0, 0), (0, 0, 197), (197, 0, 0), (197, 0, 197), (0, 197, 0), (0, 197, 197), (197, 197, 0), (197, 197, 197)]
SPEC_BRIGHT = [(0, 0, 0), (0, 0, 255), (255, 0, 0), (255, 0, 255), (0, 255, 0), (0, 255, 255), (255, 255, 0), (255, 255, 255)]


def loading_screen(path):
    """Return (width, height, rows of (r,g,b)) or None."""
    with open(path, 'rb') as f:
        head = f.read(512)
        if len(head) < 512 or head[:4] != b'Next':
            return None
        flags = head[10]
        has_pal = bool(flags & 0x01 or flags & 0x04) and not flags & 0x80
        pal = None
        if has_pal:
            raw = f.read(512)
            pal = [rgb333(raw[i * 2], raw[i * 2 + 1]) for i in range(256)]
        elif flags & 0x05:                       # no palette in the file: the default one
            pal = [rgb333(i, 1 if i & 3 else 0) for i in range(256)]
        if flags & 0x01:                         # Layer 2 256x192, row by row
            data = f.read(49152)
            if len(data) < 49152:
                return None
            return 256, 192, [[pal[data[y * 256 + x]] for x in range(256)] for y in range(192)]
        if flags & 0x02:                         # ULA
            data = f.read(6912)
            if len(data) < 6912:
                return None
            rows = []
            for y in range(192):
                base = ((y & 0xC0) << 5) | ((y & 7) << 8) | ((y & 0x38) << 2)
                row = []
                for x in range(256):
                    bit = (data[base + (x >> 3)] >> (7 - (x & 7))) & 1
                    a = data[6144 + (y >> 3) * 32 + (x >> 3)]
                    col = SPEC_BRIGHT if a & 0x40 else SPEC
                    row.append(col[(a & 7) if bit else ((a >> 3) & 7)])
                rows.append(row)
            return 256, 192, rows
        if flags & 0x04:                         # LoRes 128x96, 8 bits per pixel
            data = f.read(12288)
            if len(data) < 12288:
                return None
            return 128, 96, [[pal[data[y * 128 + x]] for x in range(128)] for y in range(96)]
    return None


def thumbnail(w, h, rows):
    """Crop the middle w x w/2 band, box-filter to W x H, dither to RRRGGGBB. Row-major bytes."""
    ch = min(h, w // 2)
    y0 = (h - ch) // 2
    out = bytearray()
    for ty in range(H):
        for tx in range(W):
            sx0, sx1 = tx * w // W, max(tx * w // W + 1, (tx + 1) * w // W)
            sy0 = y0 + ty * ch // H
            sy1 = max(sy0 + 1, y0 + (ty + 1) * ch // H)
            n = (sx1 - sx0) * (sy1 - sy0)
            r = g = b = 0
            for sy in range(sy0, sy1):
                row = rows[sy]
                for sx in range(sx0, sx1):
                    p = row[sx]
                    r += p[0]; g += p[1]; b += p[2]
            r, g, b = r / n, g / n, b / n
            t = (BAYER[ty & 3][tx & 3] + 0.5) / 16
            r3 = min(7, int(r * 7 / 255 + t))
            g3 = min(7, int(g * 7 / 255 + t))
            b2 = min(3, int(b * 3 / 255 + t))
            v = (r3 << 5) | (g3 << 2) | b2
            out.append(0xE7 if v == 0xE3 else v)   # 0xE3 is Layer 2's transparent colour
    return bytes(out)


def main():
    args = sys.argv[1:]
    out_path = 'shelf.art'
    if '-o' in args:
        i = args.index('-o')
        out_path = args[i + 1]
        del args[i:i + 2]
    if len(args) != 1:
        sys.exit(__doc__)
    found = {}
    for dirpath, dirs, files in os.walk(args[0]):
        dirs.sort()
        for name in sorted(files):
            if not name.lower().endswith('.nex'):
                continue
            title = name[:-4][:30]
            if title.lower() == 'shelf' or title.lower() in found:
                continue
            ls = loading_screen(os.path.join(dirpath, name))
            if ls is None:
                print('  no loading screen:', name)
                continue
            found[title.lower()] = (title, thumbnail(*ls))
            print('  thumbnail:', name)
    recs = list(found.values())[:MAX_RECORDS]
    with open(out_path, 'wb') as f:
        f.write(b'SAR3' + struct.pack('<HBB', len(recs), W, H))
        for i in range(MAX_RECORDS):
            f.write((recs[i][0].encode('latin-1', 'replace')[:30] if i < len(recs) else b'').ljust(32, b'\0'))
        f.write(bytes(4 * MAX_RECORDS))            # stamps
        for _, px in recs:
            f.write(px)
    print('%s: %d thumbnails, %d bytes' % (out_path, len(recs), os.path.getsize(out_path)))


main()
