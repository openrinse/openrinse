#!/usr/bin/env python3
"""Sets length and CRC-32 of the image record (firmware/common/link/link_image.h) in a flash image.

Usage: image_record.py <image.bin> <record.bin>
Patches <image.bin> in place and writes the 24-byte record to <record.bin> (for objcopy --update-section).
"""
import struct
import sys
import zlib

OFFSET = 0xC0
MAGIC = 0x5249524F
FORMAT = 1
SIZE = 24
LENGTH_AT = OFFSET + 16
CRC_AT = OFFSET + 20
FLASH_SIZE = 65536


def main():
    image_path, record_path = sys.argv[1:3]
    img = bytearray(open(image_path, 'rb').read())
    if len(img) < OFFSET + SIZE or len(img) > FLASH_SIZE:
        sys.exit(f'{image_path}: size {len(img)} B out of range')
    magic, fmt = struct.unpack_from('<IB', img, OFFSET)
    if magic != MAGIC or fmt != FORMAT:
        sys.exit(f'{image_path}: no image record at 0x{OFFSET:x}')
    struct.pack_into('<II', img, LENGTH_AT, len(img), 0)
    struct.pack_into('<I', img, CRC_AT, zlib.crc32(img))
    open(image_path, 'wb').write(img)
    open(record_path, 'wb').write(img[OFFSET:OFFSET + SIZE])


if __name__ == '__main__':
    main()
