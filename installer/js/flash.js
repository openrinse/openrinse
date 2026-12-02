// ESP32 flash through stubby: docs/installer.md, section stubby, Flash streams

import { md5 } from "./md5.js";
import { FLASH_DATA_MAX, Status, StubbyError, StubbyTimeout, Type, statusName } from "./stubby.js";

export const SECTOR = 0x1000;
export const NO_BAR = Object.freeze([255, 255]);
const ERASE_CHUNK = 0x100000;
const READ_WINDOW = 32;
const READ_RETRIES = 3;
const ACK_RESEND = 0x01;

export const STREAM_TIMEOUT_MS = Object.freeze({ frame: 3000, ack: 60000, verify: 120000 });

class StreamError extends StubbyError {}

const u32 = (b, o) => (b[o] | (b[o + 1] << 8) | (b[o + 2] << 16) | (b[o + 3] << 24)) >>> 0;
const u32le = (v) => [v & 0xff, (v >>> 8) & 0xff, (v >>> 16) & 0xff, (v >>> 24) & 0xff];
const hex = (v) => `0x${v.toString(16)}`;
const same = (a, b) => a.length === b.length && a.every((v, i) => v === b[i]);

// Part [done, done + n) of `total` on the bar range
function barPart(bar, done, n, total) {
  if (bar[0] === 255) return NO_BAR;
  const at = (x) => bar[0] + Math.floor(((bar[1] - bar[0]) * x) / total);
  return [at(done), at(done + n)];
}

// zlib format, as tinfl with TINFL_FLAG_PARSE_ZLIB_HEADER expects
export async function deflate(data) {
  const stream = new Blob([data]).stream().pipeThrough(new CompressionStream("deflate"));
  return new Uint8Array(await new Response(stream).arrayBuffer());
}

export async function flashInfo(client) {
  const p = await client.request(Type.FLASH_INFO);
  if (p.length !== 8) throw new StubbyError("stubby: FLASH_INFO: wrong length");
  return { id: u32(p, 0), size: u32(p, 4) };
}

export async function flashMd5(client, address, length) {
  const p = await client.request(Type.FLASH_MD5, [...u32le(address), ...u32le(length)]);
  if (p.length !== 16) throw new StubbyError("stubby: FLASH_MD5: wrong length");
  return p;
}

export async function flashErase(client, address, length, { onProgress = () => {}, bar = NO_BAR } = {}) {
  for (let off = 0; off < length; off += ERASE_CHUNK) {
    const n = Math.min(ERASE_CHUNK, length - off);
    await client.request(Type.FLASH_ERASE, [...u32le(address + off), ...u32le(n), ...barPart(bar, off, n, length)]);
    onProgress(off + n, length);
  }
}

// One stream from `start`. Returns the end of the last block whose digest matched; errors carry it as .verified
async function readStream(client, out, base, start, end, { bar, stats, onProgress, timeouts }) {
  let verified = start;
  let pos = start;
  let frames = 0;
  const fail = (text) => Object.assign(new StreamError(`flash read: ${text}`), { verified });
  await client.request(Type.FLASH_READ, [
    ...u32le(start),
    ...u32le(end - start),
    READ_WINDOW,
    ...barPart(bar, start - base, end - start, end - base),
  ]);
  for (;;) {
    const f = await client.nextFrame(timeouts.frame);
    if (!f) throw fail(`no frame within ${timeouts.frame} ms`);
    const p = f.payload;
    if (f.type === Type.FLASH_END) {
      if (p[0] !== Status.OK) throw fail(`ended at ${hex(pos)}: ${statusName(p[0])}`);
      if (verified !== end) throw fail(`ended at ${hex(verified)}`);
      return verified;
    }
    if (f.type !== Type.FLASH_DATA && f.type !== Type.FLASH_ERASED && f.type !== Type.FLASH_DIGEST) continue;
    if (f.seq !== (frames & 0xff)) throw fail(`frame ${f.seq} instead of ${frames & 0xff}`);
    frames++;
    if (frames % (READ_WINDOW / 4) === 0) await client.send(Type.FLASH_ACK, u32le(frames));
    const off = u32(p, 0);
    if (f.type === Type.FLASH_DIGEST) {
      if (off !== verified || off + u32(p, 4) !== pos) throw fail(`digest out of place at ${hex(off)}`);
      if (!same(md5(out.subarray(off - base, pos - base)), p.subarray(8)))
        throw fail(`MD5 mismatch in the block at ${hex(off)}`);
      verified = pos;
      onProgress(verified - base, end - base);
      continue;
    }
    const n = f.type === Type.FLASH_ERASED ? u32(p, 4) : p.length - 4;
    if (off !== pos || n === 0 || n > end - pos) throw fail(`${hex(off)}+${hex(n)} instead of ${hex(pos)}`);
    if (f.type === Type.FLASH_ERASED) out.fill(0xff, pos - base, pos - base + n);
    else out.set(p.subarray(4), pos - base);
    stats[f.type === Type.FLASH_ERASED ? "erased" : "data"] += n;
    pos += n;
  }
}

// address and length: multiples of SECTOR. Erased sectors are not transferred. A failed stream is repeated from
// the last verified block.
export async function flashRead(
  client,
  address,
  length,
  { onProgress = () => {}, bar = NO_BAR, timeouts = STREAM_TIMEOUT_MS } = {},
) {
  const out = new Uint8Array(length);
  const stats = { data: 0, erased: 0, retries: 0 };
  const end = address + length;
  let pos = address;
  let failures = 0;
  while (pos < end) {
    try {
      pos = await readStream(client, out, address, pos, end, { bar, stats, onProgress, timeouts });
    } catch (e) {
      if (!(e instanceof StreamError)) throw e;
      failures = e.verified > pos ? 1 : failures + 1;
      stats.retries++;
      if (failures > READ_RETRIES) throw e;
      client.log(`${e.message}; reading again from ${hex(e.verified)}`);
      pos = e.verified;
    }
  }
  return { data: out, stats };
}

// Erases the sectors of the range, writes, verifies by the MD5 that stubby reads back from the flash.
// address: multiple of SECTOR.
export async function flashWrite(
  client,
  address,
  data,
  { onProgress = () => {}, bar = NO_BAR, timeouts = STREAM_TIMEOUT_MS } = {},
) {
  const z = await deflate(data);
  const resp = await client.request(Type.FLASH_WRITE, [
    ...u32le(address),
    ...u32le(data.length),
    ...u32le(z.length),
    ...bar,
  ]);
  const window = resp[0] | (resp[1] << 8);
  const stats = { compressed: z.length, resent: 0 };
  let sent = 0;
  let acked = 0;
  let ended = false;
  let timeout = timeouts.ack;
  for (;;) {
    while (sent < z.length && sent - acked + Math.min(FLASH_DATA_MAX, z.length - sent) <= window) {
      const chunk = z.subarray(sent, sent + FLASH_DATA_MAX);
      await client.send(Type.FLASH_DATA, [...u32le(sent), ...chunk]);
      sent += chunk.length;
    }
    if (acked === z.length && !ended) {
      await client.send(Type.FLASH_END);
      ended = true;
      timeout = timeouts.verify;
    }
    let f = await client.nextFrame(timeout);
    if (!f) throw new StubbyTimeout(`flash write at ${hex(address)}: no answer within ${timeout} ms`);
    // All frames received so far before the next data frame: an acknowledge can be a window old
    for (; f; f = await client.nextFrame(0)) {
      const p = f.payload;
      if (f.type === Type.FLASH_ACK && p.length === 5) {
        const off = u32(p, 0);
        if (off > acked && off <= z.length) {
          acked = off;
          sent = Math.max(sent, off);
          onProgress(Math.floor((data.length * acked) / z.length), data.length);
        }
        if (!(p[4] & ACK_RESEND)) continue;
        if (off >= acked && off < sent) {
          stats.resent += sent - off;
          sent = off;
        } else if (ended) {
          await client.send(Type.FLASH_END);
        }
      } else if (f.type === Type.FLASH_END) {
        if (p[0] !== Status.OK)
          throw new StubbyError(`flash write at ${hex(address)}: ${statusName(p[0])}`, p[0]);
        if (!same(md5(data), p.subarray(1)))
          throw new StubbyError(`flash write at ${hex(address)}: MD5 of the flash differs from the data`);
        return stats;
      }
    }
  }
}
