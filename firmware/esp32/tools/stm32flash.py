#!/usr/bin/env python3
"""Write an STM32 image through the ESP32 firmware devtools: HTTP POST /stm32 (firmware/esp32/README.md).
Password from the environment variable OPENRINSE_PASS (HTTP Basic auth)."""
import argparse
import base64
import os
import struct
import sys
import urllib.error
import urllib.request
import zlib

RECORD_OFFSET = 0xC0
RECORD = struct.Struct("<IBBBBIIII")
MAGIC = 0x5249524F


def check_image(data):
    if len(data) < RECORD_OFFSET + RECORD.size:
        return "image too short"
    magic, fmt, major, minor, patch, build, flags, length, crc = RECORD.unpack_from(data, RECORD_OFFSET)
    if magic != MAGIC:
        return "no image record at offset 0xc0"
    if length != len(data):
        return f"record length {length} B, file {len(data)} B"
    crc_at = RECORD_OFFSET + RECORD.size - 4
    if zlib.crc32(data[:crc_at] + bytes(4) + data[crc_at + 4:]) != crc:
        return "CRC mismatch"
    print(f"image {major}.{minor}.{patch} build=0x{build:08x}{'-dirty' if flags & 1 else ''} size={length}")
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("host")
    ap.add_argument("file")
    ap.add_argument("--timeout", type=float, default=120, help="seconds, default 120")
    args = ap.parse_args()

    with open(args.file, "rb") as f:
        data = f.read()
    err = check_image(data)
    if err:
        sys.exit(f"{args.file}: {err}")
    req = urllib.request.Request(f"http://{args.host}/stm32", data=data, method="POST",
                                 headers={"Content-Type": "application/octet-stream"})
    if os.environ.get("OPENRINSE_PASS"):
        req.add_header("Authorization", "Basic " + base64.b64encode(f":{os.environ['OPENRINSE_PASS']}".encode()).decode())
    try:
        with urllib.request.urlopen(req, timeout=args.timeout) as r:
            print(r.read().decode(errors="replace").strip())
    except urllib.error.HTTPError as e:
        print(f"HTTP {e.code}: {e.read().decode(errors='replace').strip()}")
        sys.exit(1)
    except (urllib.error.URLError, OSError) as e:
        sys.exit(f"{args.host}: {e}")


if __name__ == "__main__":
    main()
