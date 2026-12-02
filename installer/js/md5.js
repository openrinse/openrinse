// MD5 (RFC 1321)

const S = [
  7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
  5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
  4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
  6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21,
];

const K = new Int32Array(64);
for (let i = 0; i < 64; i++)
  K[i] = Math.floor(Math.abs(Math.sin(i + 1)) * 2 ** 32) | 0;

const MSG_INDEX = new Uint8Array(64);
for (let i = 0; i < 64; i++) {
  if (i < 16) MSG_INDEX[i] = i;
  else if (i < 32) MSG_INDEX[i] = (5 * i + 1) % 16;
  else if (i < 48) MSG_INDEX[i] = (3 * i + 5) % 16;
  else MSG_INDEX[i] = (7 * i) % 16;
}

export class Md5 {
  constructor() {
    this.state = new Int32Array([0x67452301, 0xefcdab89 | 0, 0x98badcfe | 0, 0x10325476]);
    this.block = new Uint8Array(64);
    this.blockLen = 0;
    this.total = 0;
    this.words = new Int32Array(16);
  }

  compress(buf, off) {
    const m = this.words;
    for (let i = 0; i < 16; i++, off += 4)
      m[i] = buf[off] | (buf[off + 1] << 8) | (buf[off + 2] << 16) | (buf[off + 3] << 24);
    const st = this.state;
    let a = st[0], b = st[1], c = st[2], d = st[3];
    for (let i = 0; i < 64; i++) {
      let f;
      if (i < 16) f = (b & c) | (~b & d);
      else if (i < 32) f = (d & b) | (~d & c);
      else if (i < 48) f = b ^ c ^ d;
      else f = c ^ (b | ~d);
      const t = (a + f + K[i] + m[MSG_INDEX[i]]) | 0;
      a = d;
      d = c;
      c = b;
      b = (b + ((t << S[i]) | (t >>> (32 - S[i])))) | 0;
    }
    st[0] = (st[0] + a) | 0;
    st[1] = (st[1] + b) | 0;
    st[2] = (st[2] + c) | 0;
    st[3] = (st[3] + d) | 0;
  }

  update(data) {
    let off = 0;
    this.total += data.length;
    if (this.blockLen) {
      const n = Math.min(64 - this.blockLen, data.length);
      this.block.set(data.subarray(0, n), this.blockLen);
      this.blockLen += n;
      off = n;
      if (this.blockLen < 64) return this;
      this.compress(this.block, 0);
      this.blockLen = 0;
    }
    for (; off + 64 <= data.length; off += 64)
      this.compress(data, off);
    this.block.set(data.subarray(off), 0);
    this.blockLen = data.length - off;
    return this;
  }

  digest() {
    const bits = this.total * 8;
    const pad = new Uint8Array((this.blockLen < 56 ? 56 : 120) - this.blockLen + 8);
    pad[0] = 0x80;
    const n = pad.length - 8;
    for (let i = 0; i < 8; i++)
      pad[n + i] = Math.floor(bits / 2 ** (8 * i)) & 0xff;
    this.update(pad);
    const out = new Uint8Array(16);
    for (let i = 0; i < 16; i++)
      out[i] = (this.state[i >> 2] >>> (8 * (i & 3))) & 0xff;
    return out;
  }
}

export function md5(data) {
  return new Md5().update(data).digest();
}

export function toHex(bytes) {
  return Array.from(bytes, (b) => b.toString(16).padStart(2, "0")).join("");
}

export function md5Hex(data) {
  return toHex(md5(data));
}
