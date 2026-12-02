// stubby host protocol: docs/installer.md, section stubby

export const PROTOCOL_VERSION = 2;
export const FLASH_DATA_MAX = 1024;
export const PAYLOAD_MAX = 4 + FLASH_DATA_MAX;
const CRC_LEN = 2;
const HDR_LEN = 2;
const RAW_MAX = HDR_LEN + PAYLOAD_MAX + CRC_LEN;
const COBS_MAX = RAW_MAX + Math.floor(RAW_MAX / 254) + 1;

export const Type = Object.freeze({
  HELLO: 0x01,
  SCREEN: 0x02,
  ESP_RESET: 0x03,
  BAUD: 0x04,
  STM_ENTER: 0x10,
  STM_READ: 0x11,
  STM_WRITE: 0x12,
  STM_ERASE: 0x13,
  STM_OPTIONS: 0x14,
  STM_RUN: 0x15,
  FLASH_INFO: 0x20,
  FLASH_READ: 0x21,
  FLASH_ERASE: 0x22,
  FLASH_WRITE: 0x23,
  FLASH_MD5: 0x24,
  // Stream frames: no response
  FLASH_DATA: 0x30,
  FLASH_ERASED: 0x31,
  FLASH_DIGEST: 0x32,
  FLASH_ACK: 0x33,
  FLASH_END: 0x34,
  READY: 0x7f,
});

export const RESPONSE = 0x80;

export const Status = Object.freeze({
  OK: 0,
  BAD_REQUEST: 1,
  TIMEOUT: 2,
  NACK: 3,
  UNSUPPORTED: 4,
  FLASH: 5,
  DATA: 6,
});

const STATUS_NAMES = ["OK", "BAD_REQUEST", "TIMEOUT", "NACK", "UNSUPPORTED", "FLASH", "DATA"];

export function statusName(status) {
  return STATUS_NAMES[status] ?? `status ${status}`;
}

export const BAUD_RATES = Object.freeze([115200, 230400, 460800, 921600]);

export const TIMEOUT_MS = Object.freeze({
  [Type.HELLO]: 1000,
  [Type.SCREEN]: 1000,
  [Type.ESP_RESET]: 1000,
  [Type.BAUD]: 1000,
  [Type.STM_ENTER]: 3000,
  [Type.STM_READ]: 2000,
  [Type.STM_WRITE]: 2000,
  [Type.STM_ERASE]: 30000,
  [Type.STM_OPTIONS]: 5000,
  [Type.STM_RUN]: 1000,
  [Type.FLASH_INFO]: 2000,
  [Type.FLASH_READ]: 2000,
  [Type.FLASH_ERASE]: 60000,
  [Type.FLASH_WRITE]: 5000,
  [Type.FLASH_MD5]: 120000,
});

export const Style = Object.freeze({ NORMAL: 0, DONE: 1, ERROR: 2 });
export const NO_PROGRESS = 255;

export class StubbyError extends Error {
  constructor(message, status) {
    super(message);
    this.name = "StubbyError";
    this.status = status;
  }
}

export class StubbyTimeout extends StubbyError {
  constructor(message) {
    super(message);
    this.name = "StubbyTimeout";
  }
}

export function crc16(data, crc = 0xffff) {
  for (const byte of data) {
    crc ^= byte << 8;
    for (let i = 0; i < 8; i++)
      crc = crc & 0x8000 ? ((crc << 1) ^ 0x1021) & 0xffff : (crc << 1) & 0xffff;
  }
  return crc;
}

export function cobsEncode(data) {
  const out = new Uint8Array(data.length + Math.floor(data.length / 254) + 1);
  let codePos = 0;
  let o = 1;
  let code = 1;
  for (const byte of data) {
    if (byte === 0) {
      out[codePos] = code;
      codePos = o++;
      code = 1;
      continue;
    }
    out[o++] = byte;
    if (++code === 0xff) {
      out[codePos] = code;
      codePos = o++;
      code = 1;
    }
  }
  out[codePos] = code;
  return out.subarray(0, o);
}

// Returns null on malformed input, like link_cobs_decode() returning 0
export function cobsDecode(data, max = Infinity) {
  const out = [];
  let i = 0;
  while (i < data.length) {
    const code = data[i++];
    if (code === 0) return null;
    for (let k = 1; k < code; k++) {
      if (i >= data.length || data[i] === 0 || out.length >= max) return null;
      out.push(data[i++]);
    }
    if (code !== 0xff && i < data.length) {
      if (out.length >= max) return null;
      out.push(0);
    }
  }
  return Uint8Array.from(out);
}

export function encodeFrame(type, seq, payload = new Uint8Array(0)) {
  if (payload.length > PAYLOAD_MAX) throw new RangeError(`payload ${payload.length} B > ${PAYLOAD_MAX} B`);
  const raw = new Uint8Array(HDR_LEN + payload.length + CRC_LEN);
  raw[0] = type;
  raw[1] = seq;
  raw.set(payload, HDR_LEN);
  const crc = crc16(raw.subarray(0, HDR_LEN + payload.length));
  raw[raw.length - 2] = crc & 0xff;
  raw[raw.length - 1] = crc >> 8;
  const cobs = cobsEncode(raw);
  const wire = new Uint8Array(cobs.length + 2);
  wire.set(cobs, 1);
  return wire;
}

// cobs: one encoded frame without delimiters. Returns {type, seq, payload} or {error}.
export function decodeFrame(cobs) {
  if (cobs.length > COBS_MAX) return { error: "long" };
  const raw = cobsDecode(cobs, RAW_MAX + 1);
  if (raw === null || raw.length === 0) return { error: "cobs" };
  if (raw.length < HDR_LEN + CRC_LEN) return { error: "short" };
  if (raw.length > RAW_MAX) return { error: "long" };
  const n = raw.length - CRC_LEN;
  if (crc16(raw.subarray(0, n)) !== (raw[n] | (raw[n + 1] << 8))) return { error: "crc" };
  return { type: raw[0], seq: raw[1], payload: raw.slice(HDR_LEN, n) };
}

export class FrameReceiver {
  constructor() {
    this.buf = new Uint8Array(COBS_MAX);
    this.len = 0;
    this.overflow = false;
  }

  // Returns decoded frames and errors in arrival order
  push(bytes) {
    const out = [];
    for (const byte of bytes) {
      if (byte !== 0) {
        if (this.len < this.buf.length) this.buf[this.len++] = byte;
        else this.overflow = true;
        continue;
      }
      if (this.overflow) out.push({ error: "long" });
      else if (this.len > 0) out.push(decodeFrame(this.buf.subarray(0, this.len)));
      this.len = 0;
      this.overflow = false;
    }
    return out;
  }
}

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
const latin1 = new TextDecoder("latin1");
const ascii = new TextEncoder();

function u32le(v) {
  return [v & 0xff, (v >>> 8) & 0xff, (v >>> 16) & 0xff, (v >>> 24) & 0xff];
}

function u16le(v) {
  return [v & 0xff, (v >> 8) & 0xff];
}

function parseVersion(payload) {
  return { protocol: payload[0], version: latin1.decode(payload.subarray(1)).replace(/\0.*$/s, "") };
}

// io: { write(Uint8Array): Promise, read(): Uint8Array } (read returns the bytes received since the last call)
export class StubbyClient {
  constructor(io, { log = () => {}, pollMs = 5, now = () => Date.now() } = {}) {
    this.io = io;
    this.log = log;
    this.pollMs = pollMs;
    this.now = now;
    this.rx = new FrameReceiver();
    this.frames = [];
    this.seq = 0;
    this.ready = null;
  }

  poll() {
    const bytes = this.io.read();
    if (!bytes.length) return;
    for (const f of this.rx.push(bytes)) {
      if (f.error) this.log(`stubby: frame dropped (${f.error})`);
      else if (f.type === Type.READY) this.ready = parseVersion(f.payload);
      else this.frames.push(f);
    }
  }

  // READY after start; HELLO if the READY frame was lost (port reopened for the baud change, or consumed while
  // esptool-js waited for the MEM_END response)
  async waitReady(timeoutMs = 3000, helloAttempts = 3) {
    const end = this.now() + timeoutMs;
    while (this.now() < end) {
      this.poll();
      if (this.ready) break;
      await sleep(this.pollMs);
    }
    let info = this.ready;
    for (let i = 0; !info && i < helloAttempts; i++) {
      try {
        info = await this.hello();
      } catch (e) {
        if (!(e instanceof StubbyTimeout)) throw e;
      }
    }
    if (!info) throw new StubbyTimeout("stubby: no READY and no HELLO response");
    if (info.protocol !== PROTOCOL_VERSION)
      throw new StubbyError(`stubby protocol ${info.protocol}, page expects ${PROTOCOL_VERSION}`);
    return info;
  }

  // Frames received before the response are dropped: they belong to a stream ended by this request
  async request(type, payload = [], timeoutMs = TIMEOUT_MS[type]) {
    this.seq = (this.seq % 255) + 1;
    const seq = this.seq;
    this.poll();
    this.frames.length = 0;
    await this.send(type, payload, seq);
    const isResponse = (f) => f.type === (type | RESPONSE) && f.seq === seq;
    const name = Object.keys(Type).find((k) => Type[k] === type);
    const end = this.now() + timeoutMs;
    let resp;
    while (!resp) {
      this.poll();
      const i = this.frames.findIndex(isResponse);
      if (i >= 0) [resp] = this.frames.splice(0, i + 1).slice(-1);
      else if (this.now() >= end) throw new StubbyTimeout(`stubby: ${name}: no response within ${timeoutMs} ms`);
      else await sleep(this.pollMs);
    }
    if (resp.payload.length < 1) throw new StubbyError(`stubby: ${name}: empty response`);
    const status = resp.payload[0];
    if (status !== Status.OK) throw new StubbyError(`stubby: ${name}: ${statusName(status)}`, status);
    return resp.payload.subarray(1);
  }

  async send(type, payload = [], seq = 0) {
    await this.io.write(encodeFrame(type, seq, Uint8Array.from(payload)));
  }

  // Next frame in arrival order, null after timeoutMs (0: only frames already received)
  async nextFrame(timeoutMs) {
    const end = this.now() + timeoutMs;
    for (;;) {
      this.poll();
      if (this.frames.length) return this.frames.shift();
      if (this.now() >= end) return null;
      await sleep(this.pollMs);
    }
  }

  // The caller changes the port to the new rate after this returns, then sends HELLO
  async baud(rate) {
    await this.request(Type.BAUD, u32le(rate));
  }

  async hello() {
    return parseVersion(await this.request(Type.HELLO));
  }

  async screen(text, { style = Style.NORMAL, progress = NO_PROGRESS } = {}) {
    const bytes = ascii.encode(text.replace(/[^\x20-\x7e\n]/g, "?"));
    await this.request(Type.SCREEN, [style, progress, ...bytes.subarray(0, PAYLOAD_MAX - 2)]);
  }

  async espReset() {
    await this.request(Type.ESP_RESET);
  }

  async stmEnter() {
    const p = await this.request(Type.STM_ENTER);
    if (p.length < 3) throw new StubbyError("stubby: STM_ENTER: short response");
    return { bootloader: p[0], productId: p[1] | (p[2] << 8), commands: Array.from(p.subarray(3)) };
  }

  async stmRead(address, length) {
    if (length < 1 || length > 256) throw new RangeError("STM_READ length 1..256");
    const data = await this.request(Type.STM_READ, [...u32le(address), ...u16le(length)]);
    if (data.length !== length) throw new StubbyError(`stubby: STM_READ: ${data.length} B instead of ${length} B`);
    return data;
  }

  async stmWrite(address, data) {
    if (data.length < 1 || data.length > 256 || data.length % 4)
      throw new RangeError("STM_WRITE data 1..256 B, multiple of 4");
    await this.request(Type.STM_WRITE, [...u32le(address), ...data]);
  }

  // pages: array of page numbers, or "mass"
  async stmErase(pages) {
    if (pages === "mass") {
      await this.request(Type.STM_ERASE, u16le(0xffff));
      return;
    }
    if (!pages.length || pages.length > 64) throw new RangeError("STM_ERASE 1..64 pages");
    await this.request(Type.STM_ERASE, [...u16le(pages.length), ...pages.flatMap(u16le)]);
  }

  async stmOptions(bytes) {
    if (bytes.length !== 16) throw new RangeError("STM_OPTIONS needs 16 B");
    await this.request(Type.STM_OPTIONS, bytes);
  }

  async stmRun() {
    await this.request(Type.STM_RUN);
  }
}
