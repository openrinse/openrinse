#!/usr/bin/env python3
"""Fetch the current UI frame (GET /api/frame) and write it as PNG.

usage: frame.py HOST OUT.png [--bezel] [--scale N]
  password from the environment variable OPENRINSE_PASS (HTTP Basic auth)
  --bezel    darken the edges hidden by the front bezel (rev 2.4 test pattern: 5 px left, right, top; 3 px bottom)
  --scale N  integer upscale, nearest neighbour
"""
import argparse
import base64
import os
import struct
import urllib.request
import zlib

W, H = 320, 240
BEZEL = (5, 5, 5, 3)  # left, right, top, bottom


def request(url, **kw):
    req = urllib.request.Request(url, **kw)
    pw = os.environ.get("OPENRINSE_PASS")
    if pw:
        req.add_header("Authorization", "Basic " + base64.b64encode(f":{pw}".encode()).decode())
    return req


def rgb565_to_rows(raw):
    rows = []
    for y in range(H):
        row = bytearray()
        for (v,) in struct.iter_unpack("<H", raw[y * W * 2:(y + 1) * W * 2]):
            r, g, b = v >> 11, (v >> 5) & 0x3F, v & 0x1F
            row += bytes(((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)))
        rows.append(row)
    return rows


def darken_bezel(rows):
    left, right, top, bottom = BEZEL
    for y, row in enumerate(rows):
        hidden_row = y < top or y >= H - bottom
        for x in range(W):
            if hidden_row or x < left or x >= W - right:
                row[x * 3:x * 3 + 3] = bytes(c // 4 for c in row[x * 3:x * 3 + 3])


def scale(rows, n):
    out = []
    for row in rows:
        wide = bytearray()
        for x in range(W):
            wide += row[x * 3:x * 3 + 3] * n
        out += [wide] * n
    return out


def write_png(path, rows):
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))

    w, h = len(rows[0]) // 3, len(rows)
    raw = b"".join(b"\0" + bytes(r) for r in rows)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)))
        f.write(chunk(b"IDAT", zlib.compress(raw, 9)))
        f.write(chunk(b"IEND", b""))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("host")
    ap.add_argument("out")
    ap.add_argument("--bezel", action="store_true")
    ap.add_argument("--scale", type=int, default=1)
    a = ap.parse_args()

    raw = urllib.request.urlopen(request(f"http://{a.host}/api/frame"), timeout=10).read()
    if len(raw) != W * H * 2:
        raise SystemExit(f"short frame: {len(raw)} bytes")
    rows = rgb565_to_rows(raw)
    if a.bezel:
        darken_bezel(rows)
    if a.scale > 1:
        rows = scale(rows, a.scale)
    write_png(a.out, rows)


if __name__ == "__main__":
    main()
