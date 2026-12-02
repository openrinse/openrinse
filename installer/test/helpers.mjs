// Synthetic ESP32 images for the tests

import { md5 } from "../js/md5.js";
import { crc32le } from "../js/image.js";

const enc = new TextEncoder();

function putU32(b, o, v) {
  b[o] = v & 0xff;
  b[o + 1] = (v >>> 8) & 0xff;
  b[o + 2] = (v >>> 16) & 0xff;
  b[o + 3] = (v >>> 24) & 0xff;
}

export function partitionTable(entries, { withMd5 = true, size = 0xc00 } = {}) {
  const t = new Uint8Array(size).fill(0xff);
  let o = 0;
  for (const e of entries) {
    t[o] = 0xaa;
    t[o + 1] = 0x50;
    t[o + 2] = e.type;
    t[o + 3] = e.subtype;
    putU32(t, o + 4, e.offset);
    putU32(t, o + 8, e.size);
    t.fill(0, o + 12, o + 28);
    t.set(enc.encode(e.label).subarray(0, 16), o + 12);
    putU32(t, o + 28, e.flags ?? 0);
    o += 32;
  }
  if (withMd5) {
    t[o] = 0xeb;
    t[o + 1] = 0xeb;
    t.set(md5(t.subarray(0, o)), o + 16);
  }
  return t;
}

export function appDesc({
  version = "1.0.0",
  projectName = "test",
  time = "12:00:00",
  date = "Jan  1 2026",
  idf = "v6.0.1",
} = {}) {
  const d = new Uint8Array(256);
  putU32(d, 0, 0xabcd5432);
  d.set(enc.encode(version), 16);
  d.set(enc.encode(projectName), 48);
  d.set(enc.encode(time), 80);
  d.set(enc.encode(date), 96);
  d.set(enc.encode(idf), 112);
  return d;
}

// segments: [{ address, data }]
export function espImage({ entry = 0x40080000, segments, hashAppended = false }) {
  const parts = [];
  const header = new Uint8Array(24);
  header[0] = 0xe9;
  header[1] = segments.length;
  header[2] = 2;
  header[3] = 0x40;
  putU32(header, 4, entry);
  header[23] = hashAppended ? 1 : 0;
  parts.push(header);
  let checksum = 0xef;
  for (const s of segments) {
    const h = new Uint8Array(8);
    putU32(h, 0, s.address);
    putU32(h, 4, s.data.length);
    parts.push(h, s.data);
    for (const b of s.data) checksum ^= b;
  }
  let len = parts.reduce((n, p) => n + p.length, 0);
  const pad = new Uint8Array(16 - (len % 16));
  pad[pad.length - 1] = checksum;
  parts.push(pad);
  if (hashAppended) parts.push(new Uint8Array(32).fill(0x5a));
  len = parts.reduce((n, p) => n + p.length, 0);
  const out = new Uint8Array(len);
  let o = 0;
  for (const p of parts) {
    out.set(p, o);
    o += p.length;
  }
  return out;
}

export function otadataSector(seq, state = 2) {
  const s = new Uint8Array(0x1000).fill(0xff);
  putU32(s, 0, seq);
  s.fill(0, 4, 24);
  putU32(s, 24, state);
  putU32(s, 28, crc32le(0xffffffff, s.subarray(0, 4)));
  return s;
}

// Stock-like layout: nvs, otadata, phy, factory, ota_0, ota_1, storage, aws_credentials
export const STOCK_LAYOUT = [
  { label: "nvs", type: 1, subtype: 0x02, offset: 0x9000, size: 0x4000 },
  { label: "otadata", type: 1, subtype: 0x00, offset: 0xd000, size: 0x2000 },
  { label: "phy_init", type: 1, subtype: 0x01, offset: 0xf000, size: 0x1000 },
  { label: "factory", type: 0, subtype: 0x00, offset: 0x10000, size: 0x40000 },
  { label: "ota_0", type: 0, subtype: 0x10, offset: 0x50000, size: 0x40000 },
  { label: "ota_1", type: 0, subtype: 0x11, offset: 0x90000, size: 0x40000 },
  { label: "storage", type: 1, subtype: 0x82, offset: 0xd0000, size: 0x10000 },
  { label: "aws_credentials", type: 1, subtype: 0x02, offset: 0xe0000, size: 0x3000 },
  { label: "certs", type: 1, subtype: 0x99, offset: 0xe3000, size: 0x1000 },
];

export function flashImage({ layout = STOCK_LAYOUT, apps = {}, otadata = null, size = 0x100000, withMd5 = true } = {}) {
  const flash = new Uint8Array(size).fill(0xff);
  flash.set(partitionTable(layout, { withMd5 }), 0x8000);
  for (const [label, image] of Object.entries(apps)) flash.set(image, layout.find((e) => e.label === label).offset);
  if (otadata) {
    const o = layout.find((e) => e.label === "otadata").offset;
    otadata.forEach((sector, i) => sector && flash.set(sector, o + i * 0x1000));
  }
  return flash;
}

// embed: bytes placed in the DROM segment after the descriptor, as EMBED_FILES data
export function app(version, size = 0x3000, { projectName = "test", embed = new Uint8Array(0) } = {}) {
  const body = new Uint8Array(size);
  for (let i = 0; i < size; i++) body[i] = (i * 7 + version.length) & 0xff;
  body.set(embed, 16);
  const drom = new Uint8Array(256 + body.length);
  drom.set(appDesc({ version, projectName }));
  drom.set(body, 256);
  return espImage({
    segments: [
      { address: 0x3f400020, data: drom },
      { address: 0x40080000, data: new Uint8Array(0x104).fill(0x11) },
    ],
    hashAppended: true,
  });
}
