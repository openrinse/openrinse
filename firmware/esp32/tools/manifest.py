#!/usr/bin/env python3
"""Writes openrinse-manifest.json for an ESP32 application image (docs/firmware-design.md 6.10).

Usage: manifest.py <openrinse_esp32.bin> <build_id.h> <stm32 openrinse.bin> <out.json> [--notes TEXT]
                   [--version X.Y.Z] [--allow-dirty]

<build_id.h> is build/build_id/build_id.h of the ESP32 build. --version: fail unless the image version matches.
"""
import argparse
import hashlib
import json
import os
import re
import struct
import sys

APP_DESC_OFFSET = 32            # esp_image_header_t (24 B) + esp_image_segment_header_t (8 B)
APP_DESC_MAGIC = 0xABCD5432
STM32_RECORD_OFFSET = 0xC0      # firmware/common/link/link_image.h
STM32_RECORD_MAGIC = 0x5249524F
STM32_DIRTY = 1


def cstr(b):
    return b.split(b'\0', 1)[0].decode()


def esp_app_desc(img):
    magic, = struct.unpack_from('<I', img, APP_DESC_OFFSET)
    if img[0] != 0xE9 or magic != APP_DESC_MAGIC:
        sys.exit('not an ESP32 application image')
    version = cstr(img[APP_DESC_OFFSET + 16:APP_DESC_OFFSET + 48])
    project = cstr(img[APP_DESC_OFFSET + 48:APP_DESC_OFFSET + 80])
    return version, project


def build_id(header):
    text = open(header).read()
    build = re.search(r'OPENRINSE_BUILD_ID\s+(0x[0-9a-fA-F]+|0)u', text)
    dirty = re.search(r'OPENRINSE_BUILD_DIRTY\s+(\d)', text)
    if not build or not dirty:
        sys.exit(f'{header}: no build id')
    return int(build.group(1), 0), dirty.group(1) == '1'


def stm32_record(img):
    magic, fmt, major, minor, patch, build, flags = struct.unpack_from('<IBBBBII', img, STM32_RECORD_OFFSET)
    if magic != STM32_RECORD_MAGIC:
        sys.exit('STM32 image: no image record')
    return {'version': f'{major}.{minor}.{patch}', 'build': f'0x{build:08x}',
            'dirty': bool(flags & STM32_DIRTY)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('esp')
    ap.add_argument('build_id_h')
    ap.add_argument('stm32')
    ap.add_argument('out')
    ap.add_argument('--notes', default='')
    ap.add_argument('--version')
    ap.add_argument('--allow-dirty', action='store_true')
    a = ap.parse_args()

    img = open(a.esp, 'rb').read()
    version, project = esp_app_desc(img)
    if project != 'openrinse_esp32':
        sys.exit(f'project {project}, expected openrinse_esp32')
    if a.version and version != a.version:
        sys.exit(f'image version {version}, expected {a.version}')
    build, dirty = build_id(a.build_id_h)
    stm32_img = open(a.stm32, 'rb').read()
    stm32 = stm32_record(stm32_img)
    if (dirty or stm32['dirty']) and not a.allow_dirty:
        sys.exit('dirty build')
    if stm32['version'] != version:
        sys.exit(f'STM32 version {stm32["version"]}, ESP32 version {version}')
    if stm32_img not in img:
        sys.exit('STM32 image is not the one embedded in the ESP32 image')

    manifest = {
        'version': version,
        'build': f'0x{build:08x}',
        'image': os.path.basename(a.esp),
        'size': len(img),
        'sha256': hashlib.sha256(img).hexdigest(),
        'stm32': stm32,
        'notes': a.notes,
    }
    with open(a.out, 'w') as f:
        json.dump(manifest, f, indent=2)
        f.write('\n')


if __name__ == '__main__':
    main()
