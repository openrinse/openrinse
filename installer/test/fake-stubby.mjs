// In-memory stubby with a simulated STM32F030 bootloader and ESP32 flash, behind the StubbyClient io interface

import { inflateSync } from "node:zlib";
import { md5 } from "../js/md5.js";
import { FLASH_DATA_MAX, FrameReceiver, RESPONSE, Status, Type, encodeFrame } from "../js/stubby.js";

const FLASH_BASE = 0x08000000;
const OPTIONS_ADDR = 0x1ffff800;
const u32 = (b, o) => (b[o] | (b[o + 1] << 8) | (b[o + 2] << 16) | (b[o + 3] << 24)) >>> 0;
const u16 = (b, o) => b[o] | (b[o + 1] << 8);
const le32 = (v) => [v & 0xff, (v >>> 8) & 0xff, (v >>> 16) & 0xff, (v >>> 24) & 0xff];

const SECTOR = 0x1000;
const BLOCK = 0x10000;
const WRITE_WINDOW = 8192;
const IDLE_POLLS = 20;
const ACK_RESEND = 0x01;
const isStream = (type) => type >= Type.FLASH_DATA && type <= Type.FLASH_END;

export class FakeStubby {
  constructor({ version = "0.5.0", protocol = 2, sendReady = true, flash, espFlash } = {}) {
    this.rx = new FrameReceiver();
    this.out = [];
    this.version = version;
    this.protocol = protocol;
    this.flash = flash ?? new Uint8Array(0x10000).fill(0xff);
    this.options = Uint8Array.from([0xaa, 0x55, 0xff, 0, 0xff, 0, 0xff, 0, 0xff, 0, 0xff, 0, 0xff, 0, 0xff, 0]);
    this.requests = [];
    this.screens = [];
    this.dropNext = 0;
    this.corruptNext = 0;
    this.entered = false;
    this.espFlash = espFlash ?? new Uint8Array(0x100000).fill(0xff);
    this.baud = 115200;
    this.rd = null;
    this.wr = null;
    this.idle = 0;
    this.streamFrames = [];
    this.pending = [];
    this.erases = [];
    // Faults, each applied once: index of a read stream frame, or of a received data frame
    this.fault = { dropFrame: -1, corruptFrame: -1, stallFrame: -1, dropData: -1, silentData: -1 };
    this.dropEnd = 0;
    this.badWrite = false;
    this.maxInFlight = 0;
    if (sendReady) this.send(Type.READY, 0, this.versionPayload());
  }

  versionPayload() {
    return [this.protocol, ...new TextEncoder().encode(this.version)];
  }

  send(type, seq, payload) {
    const wire = encodeFrame(type, seq, Uint8Array.from(payload));
    if (this.corruptNext > 0) {
      this.corruptNext--;
      wire[2] ^= 0x01;
    }
    this.out.push(...wire);
  }

  // stubby sends an acknowledge with the resend flag when the write stream is idle for 500 ms
  read() {
    this.processPending();
    if (this.wr && !this.wr.silent && !this.out.length && ++this.idle >= IDLE_POLLS) {
      this.idle = 0;
      this.send(Type.FLASH_ACK, 0, [...le32(this.wr.received), ACK_RESEND]);
    }
    const b = Uint8Array.from(this.out);
    this.out = [];
    return b;
  }

  async write(bytes) {
    this.idle = 0;
    for (const f of this.rx.push(bytes)) {
      if (f.error) continue;
      if (isStream(f.type)) {
        this.streamFrames.push(f);
        this.pending.push(f);
        if (this.wr && f.type === Type.FLASH_DATA)
          this.maxInFlight = Math.max(this.maxInFlight, u32(f.payload, 0) + f.payload.length - 4 - this.wr.received);
        continue;
      }
      this.processPending();
      this.requests.push(f);
      if (this.dropNext > 0) {
        this.dropNext--;
        continue;
      }
      this.abortStreams();
      const [status, ...data] = this.handle(f);
      this.send(f.type | RESPONSE, f.seq, [status, ...data]);
      this.pump();
    }
  }

  // Stream frames are handled at the next read(): as on the wire, the host sends ahead of the acknowledges
  processPending() {
    for (const f of this.pending.splice(0)) this.stream(f);
  }

  // An interrupted write leaves its range erased
  abortStreams() {
    const w = this.wr;
    if (w?.received) this.espFlash.fill(0xff, w.addr, w.addr + Math.ceil(w.len / SECTOR) * SECTOR);
    this.rd = null;
    this.wr = null;
  }

  flashRange(p, align) {
    const addr = u32(p, 0);
    const len = u32(p, 4);
    const ok = len > 0 && addr % align === 0 && len % align === 0 && addr + len <= this.espFlash.length;
    return ok ? { addr, len } : null;
  }

  *readFrames(addr, end) {
    let run = 0;
    let digestFrom = addr;
    for (let pos = addr; pos < end; ) {
      const sector = this.espFlash.subarray(pos, pos + SECTOR);
      const flush = () => {
        const f = run ? [{ type: Type.FLASH_ERASED, payload: [...le32(pos - run), ...le32(run)] }] : [];
        run = 0;
        return f;
      };
      if (sector.every((b) => b === 0xff)) {
        run += SECTOR;
        pos += SECTOR;
      } else {
        yield* flush();
        for (let o = 0; o < SECTOR; o += FLASH_DATA_MAX)
          yield { type: Type.FLASH_DATA, payload: [...le32(pos + o), ...sector.subarray(o, o + FLASH_DATA_MAX)] };
        pos += SECTOR;
      }
      if (pos % BLOCK && pos !== end) continue;
      yield* flush();
      const digest = md5(this.espFlash.subarray(digestFrom, pos));
      yield { type: Type.FLASH_DIGEST, payload: [...le32(digestFrom), ...le32(pos - digestFrom), ...digest] };
      digestFrom = pos;
    }
  }

  pump() {
    const r = this.rd;
    while (this.rd && r.sent - r.acked < r.window) {
      const next = r.frames.next();
      if (next.done) {
        this.send(Type.FLASH_END, r.sent & 0xff, [Status.OK]);
        this.rd = null;
        return;
      }
      const { type, payload } = next.value;
      const n = r.sent++;
      const once = (name) => this.fault[name] === n && ((this.fault[name] = -1), true);
      if (once("stallFrame")) this.rd = null;
      else if (once("dropFrame")) continue;
      else if (once("corruptFrame")) this.send(type, n & 0xff, payload.with(payload.length - 1, payload.at(-1) ^ 1));
      else this.send(type, n & 0xff, payload);
    }
  }

  stream({ type, payload: p }) {
    const w = this.wr;
    if (this.rd && type === Type.FLASH_ACK) {
      this.rd.acked = u32(p, 0);
      this.pump();
    } else if (w && type === Type.FLASH_DATA) {
      const n = w.dataFrames++;
      if (this.fault.silentData === n) w.silent = true;
      if (w.silent) return;
      if (this.fault.dropData === n) {
        this.fault.dropData = -1;
        return;
      }
      const data = p.subarray(4);
      if (u32(p, 0) !== w.received) {
        if (!w.gap) this.send(Type.FLASH_ACK, 0, [...le32(w.received), ACK_RESEND]);
        w.gap = true;
        return;
      }
      w.gap = false;
      w.chunks.push(data);
      w.received += data.length;
      this.send(Type.FLASH_ACK, 0, [...le32(w.received), 0]);
    } else if (w && !w.silent && type === Type.FLASH_END) {
      if (this.dropEnd > 0) {
        this.dropEnd--;
        return;
      }
      this.wr = null;
      this.send(Type.FLASH_END, 0, this.finishWrite(w));
    }
  }

  finishWrite(w) {
    let data;
    try {
      data = inflateSync(Buffer.concat(w.chunks));
    } catch {
      return [Status.DATA];
    }
    if (w.received !== w.compressed || data.length !== w.len) return [Status.DATA];
    this.espFlash.fill(0xff, w.addr, w.addr + Math.ceil(w.len / SECTOR) * SECTOR);
    this.espFlash.set(data, w.addr);
    if (this.badWrite) this.espFlash[w.addr] ^= 0x10;
    return [Status.OK, ...md5(this.espFlash.subarray(w.addr, w.addr + w.len))];
  }

  handle({ type, payload: p }) {
    switch (type) {
      case Type.HELLO:
        return [Status.OK, ...this.versionPayload()];
      case Type.SCREEN:
        this.screens.push({ style: p[0], progress: p[1], text: new TextDecoder().decode(p.subarray(2)) });
        return [Status.OK];
      case Type.ESP_RESET:
        return [Status.OK];
      case Type.BAUD:
        if (p.length !== 4) return [Status.BAD_REQUEST];
        this.baud = u32(p, 0);
        return [Status.OK];
      case Type.FLASH_INFO:
        return [Status.OK, 0xc8, 0x40, Math.log2(this.espFlash.length), 0, ...le32(this.espFlash.length)];
      case Type.FLASH_READ: {
        const r = p.length === 11 && this.flashRange(p, SECTOR);
        if (!r) return [Status.BAD_REQUEST];
        this.rd = { frames: this.readFrames(r.addr, r.addr + r.len), sent: 0, acked: 0, window: p[8] };
        return [Status.OK];
      }
      case Type.FLASH_ERASE: {
        const r = p.length === 10 && this.flashRange(p, SECTOR);
        if (!r) return [Status.BAD_REQUEST];
        this.erases.push({ ...r, bar: [p[8], p[9]] });
        this.espFlash.fill(0xff, r.addr, r.addr + r.len);
        return [Status.OK];
      }
      case Type.FLASH_WRITE: {
        const r = p.length === 14 && u32(p, 0) % SECTOR === 0 && this.flashRange(p, 1);
        if (!r) return [Status.BAD_REQUEST];
        this.wr = { ...r, compressed: u32(p, 8), received: 0, chunks: [], dataFrames: 0, gap: false, silent: false };
        return [Status.OK, WRITE_WINDOW & 0xff, WRITE_WINDOW >> 8];
      }
      case Type.FLASH_MD5: {
        const r = p.length === 8 && this.flashRange(p, 1);
        if (!r) return [Status.BAD_REQUEST];
        return [Status.OK, ...md5(this.espFlash.subarray(r.addr, r.addr + r.len))];
      }
      case Type.STM_ENTER:
        this.entered = true;
        return [Status.OK, 0x31, 0x40, 0x04, 0x00, 0x01, 0x02, 0x11, 0x21, 0x31, 0x44, 0x63, 0x73, 0x82, 0x92];
      case Type.STM_READ: {
        if (p.length !== 6) return [Status.BAD_REQUEST];
        const a = u32(p, 0);
        const n = u16(p, 4);
        const mem = this.memory(a, n);
        return mem ? [Status.OK, ...mem] : [Status.NACK];
      }
      case Type.STM_WRITE: {
        const a = u32(p, 0);
        const data = p.subarray(4);
        if (!data.length || data.length % 4 || a < FLASH_BASE || a + data.length > FLASH_BASE + this.flash.length)
          return [Status.BAD_REQUEST];
        const o = a - FLASH_BASE;
        for (let i = 0; i < data.length; i++) this.flash[o + i] &= data[i];
        return [Status.OK];
      }
      case Type.STM_ERASE: {
        const count = u16(p, 0);
        if (count === 0xffff) this.flash.fill(0xff);
        else
          for (let i = 0; i < count; i++) {
            const page = u16(p, 2 + 2 * i);
            this.flash.fill(0xff, page * 1024, (page + 1) * 1024);
          }
        return [Status.OK];
      }
      case Type.STM_OPTIONS:
        if (p.length !== 16) return [Status.BAD_REQUEST];
        this.options = p.slice();
        return [Status.OK];
      case Type.STM_RUN:
        this.entered = false;
        return [Status.OK];
      default:
        return [Status.BAD_REQUEST];
    }
  }

  memory(a, n) {
    const inside = (base, size) => a >= base && a + n <= base + size;
    if (inside(FLASH_BASE, this.flash.length)) return this.flash.slice(a - FLASH_BASE, a - FLASH_BASE + n);
    if (inside(OPTIONS_ADDR, 16)) return this.options.slice(a - OPTIONS_ADDR, a - OPTIONS_ADDR + n);
    return null;
  }
}
