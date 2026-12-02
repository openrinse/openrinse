// ESP32 flash structures: partition table, app image, app description, otadata (ESP-IDF formats)

import { md5 } from "./md5.js";

export const PARTITION_TABLE_OFFSET = 0x8000;
const PARTITION_TABLE_MAX = 0xc00;
const ENTRY_LEN = 32;
const ENTRY_MAGIC = 0x50aa;
const MD5_MAGIC = 0xebeb;

export const PartType = Object.freeze({ APP: 0x00, DATA: 0x01 });
export const DataSubtype = Object.freeze({ OTA: 0x00, PHY: 0x01, NVS: 0x02, COREDUMP: 0x03, NVS_KEYS: 0x04 });
export const AppSubtype = Object.freeze({ FACTORY: 0x00, OTA_0: 0x10, OTA_MAX: 0x1f, TEST: 0x20 });

const IMAGE_MAGIC = 0xe9;
const IMAGE_HEADER_LEN = 24;
const SEGMENT_HEADER_LEN = 8;
const SEGMENT_MAX = 16;
const APP_DESC_OFFSET = 0x20;
const APP_DESC_MAGIC = 0xabcd5432;

export class FormatError extends Error {
  constructor(message) {
    super(message);
    this.name = "FormatError";
  }
}

const u16 = (b, o) => b[o] | (b[o + 1] << 8);
const u32 = (b, o) => (b[o] | (b[o + 1] << 8) | (b[o + 2] << 16) | (b[o + 3] << 24)) >>> 0;
const latin1 = new TextDecoder("latin1");

function cString(bytes) {
  const end = bytes.indexOf(0);
  return latin1.decode(end < 0 ? bytes : bytes.subarray(0, end));
}

export function hex(v, width = 0) {
  return "0x" + v.toString(16).padStart(width, "0");
}

// flash: full dump, or the table area alone with base = PARTITION_TABLE_OFFSET
export function parsePartitionTable(flash, base = 0) {
  const at = PARTITION_TABLE_OFFSET - base;
  if (flash.length < at + ENTRY_LEN) throw new FormatError("partition table: image too short");
  const entries = [];
  let md5ok = null;
  for (let o = at; o < at + PARTITION_TABLE_MAX && o + ENTRY_LEN <= flash.length; o += ENTRY_LEN) {
    const magic = u16(flash, o);
    if (magic === ENTRY_MAGIC) {
      entries.push({
        type: flash[o + 2],
        subtype: flash[o + 3],
        offset: u32(flash, o + 4),
        size: u32(flash, o + 8),
        label: cString(flash.subarray(o + 12, o + 28)),
        flags: u32(flash, o + 28),
      });
      continue;
    }
    if (magic === MD5_MAGIC) {
      const expected = flash.subarray(o + 16, o + 32);
      const actual = md5(flash.subarray(at, o));
      md5ok = expected.every((b, i) => b === actual[i]);
      continue;
    }
    if (magic === 0xffff) break;
    throw new FormatError(`partition table: bad entry magic ${hex(magic, 4)} at ${hex(o + base)}`);
  }
  if (!entries.length) throw new FormatError("partition table: no entries");
  if (md5ok === false) throw new FormatError("partition table: MD5 mismatch");
  for (const e of entries)
    if (e.size === 0 || e.offset % 0x1000) throw new FormatError(`partition table: bad entry ${e.label}`);
  return { entries, md5ok };
}

export function isOtaApp(e) {
  return e.type === PartType.APP && e.subtype >= AppSubtype.OTA_0 && e.subtype <= AppSubtype.OTA_MAX;
}

// Image layout: header, segments, padding, checksum byte at a 16 B boundary, optional SHA-256.
// withData: segment data is returned (RAM download of stubby).
export function parseImage(bytes, offset = 0, { withData = false, limit = bytes.length - offset } = {}) {
  const end = offset + limit;
  if (limit < IMAGE_HEADER_LEN || bytes[offset] !== IMAGE_MAGIC)
    throw new FormatError(`image at ${hex(offset)}: no image header`);
  const count = bytes[offset + 1];
  if (count === 0 || count > SEGMENT_MAX) throw new FormatError(`image at ${hex(offset)}: ${count} segments`);
  const entry = u32(bytes, offset + 4);
  const hashAppended = bytes[offset + 23] === 1;
  const segments = [];
  let pos = offset + IMAGE_HEADER_LEN;
  for (let i = 0; i < count; i++) {
    if (pos + SEGMENT_HEADER_LEN > end) throw new FormatError(`image at ${hex(offset)}: truncated`);
    const address = u32(bytes, pos);
    const length = u32(bytes, pos + 4);
    pos += SEGMENT_HEADER_LEN;
    if (pos + length > end) throw new FormatError(`image at ${hex(offset)}: segment ${i} exceeds image`);
    const seg = { address, length, fileOffset: pos - offset };
    if (withData) seg.data = bytes.slice(pos, pos + length);
    segments.push(seg);
    pos += length;
  }
  pos += 16 - ((pos - offset) % 16);
  let length = pos - offset;
  if (hashAppended) length += 32;
  if (length > limit) throw new FormatError(`image at ${hex(offset)}: truncated`);
  return { entry, segments, hashAppended, length };
}

export function parseAppDesc(bytes, offset = 0) {
  const o = offset + APP_DESC_OFFSET;
  if (o + 144 > bytes.length || u32(bytes, o) !== APP_DESC_MAGIC) return null;
  return {
    version: cString(bytes.subarray(o + 16, o + 48)),
    projectName: cString(bytes.subarray(o + 48, o + 80)),
    time: cString(bytes.subarray(o + 80, o + 96)),
    date: cString(bytes.subarray(o + 96, o + 112)),
    idfVersion: cString(bytes.subarray(o + 112, o + 144)),
  };
}

// CRC-32 as esp_rom_crc32_le(): init is the CRC register value before inversion
const CRC32_TABLE = new Uint32Array(256);
for (let n = 0; n < 256; n++) {
  let c = n;
  for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
  CRC32_TABLE[n] = c >>> 0;
}

export function crc32le(init, data) {
  let crc = ~init >>> 0;
  for (const b of data) crc = CRC32_TABLE[(crc ^ b) & 0xff] ^ (crc >>> 8);
  return ~crc >>> 0;
}

const OTA_SECTOR = 0x1000;
const OtaState = Object.freeze({ INVALID: 3, ABORTED: 4 });

export function parseOtadata(bytes) {
  const slots = [];
  for (let i = 0; i < 2; i++) {
    const o = i * OTA_SECTOR;
    if (o + 32 > bytes.length) break;
    const seq = u32(bytes, o);
    const state = u32(bytes, o + 24);
    const crc = u32(bytes, o + 28);
    const valid =
      seq !== 0xffffffff &&
      crc === crc32le(0xffffffff, bytes.subarray(o, o + 4)) &&
      state !== OtaState.INVALID &&
      state !== OtaState.ABORTED;
    slots.push({ seq, state, crc, valid });
  }
  return slots;
}

// Partition the bootloader starts (bootloader_utility_get_selected_boot_partition)
export function selectBootPartition(entries, flash) {
  const otaApps = entries.filter(isOtaApp).sort((a, b) => a.subtype - b.subtype);
  const factory = entries.find((e) => e.type === PartType.APP && e.subtype === AppSubtype.FACTORY);
  const otadata = entries.find((e) => e.type === PartType.DATA && e.subtype === DataSubtype.OTA);
  const fallback = factory ?? otaApps[0] ?? null;
  if (!otadata || !otaApps.length) return { partition: fallback, reason: "no otadata" };
  const slots = parseOtadata(flash.subarray(otadata.offset, otadata.offset + 2 * OTA_SECTOR));
  const valid = slots.filter((s) => s.valid);
  if (!valid.length) return { partition: fallback, reason: "otadata erased or invalid", slots };
  const seq = Math.max(...valid.map((s) => s.seq));
  const partition = otaApps[(seq - 1) % otaApps.length];
  return { partition, reason: `otadata sequence ${seq}`, slots };
}
