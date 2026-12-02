// ZIP archives with stored (uncompressed) entries: PKWARE APPNOTE 6.3.10, sections 4.3 and 4.4

import { crc32le } from "./image.js";

const LOCAL_SIG = 0x04034b50;
const CENTRAL_SIG = 0x02014b50;
const END_SIG = 0x06054b50;
const VERSION = 20;
const UTF8_FLAG = 1 << 11;
const STORED = 0;

function dosTime(date) {
  const time = (date.getHours() << 11) | (date.getMinutes() << 5) | (date.getSeconds() >> 1);
  const day = ((date.getFullYear() - 1980) << 9) | ((date.getMonth() + 1) << 5) | date.getDate();
  return { time, day };
}

// entries: [{ name, data: Uint8Array }]
export function zip(entries, date = new Date()) {
  const enc = new TextEncoder();
  const { time, day } = dosTime(date);
  const files = entries.map((e) => ({ name: enc.encode(e.name), data: e.data, crc: crc32le(0, e.data) }));
  const localSize = files.reduce((n, f) => n + 30 + f.name.length + f.data.length, 0);
  const centralSize = files.reduce((n, f) => n + 46 + f.name.length, 0);
  const out = new Uint8Array(localSize + centralSize + 22);
  const v = new DataView(out.buffer);
  let o = 0;

  const header = (sig, f, central, offset) => {
    v.setUint32(o, sig, true);
    o += 4;
    if (central) {
      v.setUint16(o, VERSION, true);
      o += 2;
    }
    v.setUint16(o, VERSION, true);
    v.setUint16(o + 2, UTF8_FLAG, true);
    v.setUint16(o + 4, STORED, true);
    v.setUint16(o + 6, time, true);
    v.setUint16(o + 8, day, true);
    v.setUint32(o + 10, f.crc, true);
    v.setUint32(o + 14, f.data.length, true);
    v.setUint32(o + 18, f.data.length, true);
    v.setUint16(o + 22, f.name.length, true);
    o += 26;
    if (central) {
      o += 10; // comment length, disk number, internal and external attributes
      v.setUint32(o, offset, true);
      o += 4;
    }
    out.set(f.name, o);
    o += f.name.length;
  };

  const offsets = [];
  for (const f of files) {
    offsets.push(o);
    header(LOCAL_SIG, f, false);
    out.set(f.data, o);
    o += f.data.length;
  }
  const central = o;
  files.forEach((f, i) => header(CENTRAL_SIG, f, true, offsets[i]));
  v.setUint32(o, END_SIG, true);
  v.setUint16(o + 8, files.length, true);
  v.setUint16(o + 10, files.length, true);
  v.setUint32(o + 12, o - central, true);
  v.setUint32(o + 16, central, true);
  return out;
}

// Returns Map name -> Uint8Array; stored entries only, CRC checked
export function unzip(bytes) {
  const v = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const dec = new TextDecoder();
  let end = bytes.length - 22;
  while (end >= 0 && v.getUint32(end, true) !== END_SIG) end--;
  if (end < 0) throw new Error("not a zip file");
  const count = v.getUint16(end + 10, true);
  let o = v.getUint32(end + 16, true);
  const out = new Map();
  for (let i = 0; i < count; i++) {
    if (v.getUint32(o, true) !== CENTRAL_SIG) throw new Error("zip: bad central directory");
    const method = v.getUint16(o + 10, true);
    const crc = v.getUint32(o + 16, true);
    const size = v.getUint32(o + 20, true);
    const nameLen = v.getUint16(o + 28, true);
    const extraLen = v.getUint16(o + 30, true);
    const commentLen = v.getUint16(o + 32, true);
    const local = v.getUint32(o + 42, true);
    const name = dec.decode(bytes.subarray(o + 46, o + 46 + nameLen));
    o += 46 + nameLen + extraLen + commentLen;
    if (name.endsWith("/")) continue;
    if (method !== STORED) throw new Error(`zip: ${name} is compressed; choose the zip as saved by the installer`);
    if (v.getUint32(local, true) !== LOCAL_SIG) throw new Error("zip: bad local header");
    const start = local + 30 + v.getUint16(local + 26, true) + v.getUint16(local + 28, true);
    const data = bytes.slice(start, start + size);
    if (crc32le(0, data) !== crc) throw new Error(`zip: ${name} CRC mismatch`);
    out.set(name.slice(name.lastIndexOf("/") + 1), data);
  }
  return out;
}
