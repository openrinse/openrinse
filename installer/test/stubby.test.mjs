import { test } from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import {
  FrameReceiver,
  PAYLOAD_MAX,
  cobsDecode,
  cobsEncode,
  crc16,
  decodeFrame,
  encodeFrame,
} from "../js/stubby.js";

const vectors = JSON.parse(readFileSync(new URL("vectors/link.json", import.meta.url)));
const bytes = (h) => Uint8Array.from(Buffer.from(h, "hex"));
const hex = (b) => Buffer.from(b).toString("hex");

test("CRC-16/CCITT-FALSE check value", () => {
  assert.equal(crc16(new TextEncoder().encode("123456789")), 0x29b1);
});

test("COBS and CRC match firmware/common/link/link.c", () => {
  for (const v of vectors.cobs) {
    const data = bytes(v.data);
    assert.equal(hex(cobsEncode(data)), v.cobs, `encode ${data.length} B`);
    assert.equal(crc16(data), v.crc, `crc ${data.length} B`);
    assert.equal(hex(cobsDecode(bytes(v.cobs))), v.data, `decode ${data.length} B`);
  }
});

test("frames match the C encoder and decode back", () => {
  for (const v of vectors.frames) {
    const wire = encodeFrame(v.type, v.seq, bytes(v.payload));
    assert.equal(hex(wire), v.wire);
    const f = decodeFrame(wire.subarray(1, wire.length - 1));
    assert.deepEqual([f.type, f.seq, hex(f.payload)], [v.type, v.seq, v.payload]);
  }
});

test("malformed COBS and frames are rejected", () => {
  assert.equal(cobsDecode(Uint8Array.from([0x03, 0x01])), null);
  assert.equal(cobsDecode(Uint8Array.from([0x02, 0x00])), null);
  assert.equal(cobsDecode(Uint8Array.from([0x05, 1, 2, 3, 4]), 3), null);
  assert.equal(decodeFrame(Uint8Array.from([0x02, 0x01])).error, "short");
  const wire = encodeFrame(0x81, 3, Uint8Array.from([0, 1, 2]));
  wire[3] ^= 0x40;
  assert.equal(decodeFrame(wire.subarray(1, wire.length - 1)).error, "crc");
  assert.throws(() => encodeFrame(1, 1, new Uint8Array(PAYLOAD_MAX + 1)), RangeError);
  const full = encodeFrame(0x30, 7, new Uint8Array(PAYLOAD_MAX).fill(0xa5));
  assert.equal(decodeFrame(full.subarray(1, full.length - 1)).payload.length, PAYLOAD_MAX);
});

test("receiver splits frames across chunks and skips garbage", () => {
  const a = encodeFrame(0x81, 1, Uint8Array.from([0, 9]));
  const b = encodeFrame(0x7f, 0, new TextEncoder().encode("\x01v1"));
  const stream = Uint8Array.from([0xc0, 0x01, 0x08, ...a, ...b]);
  const rx = new FrameReceiver();
  const out = [];
  for (let i = 0; i < stream.length; i += 3) out.push(...rx.push(stream.subarray(i, i + 3)));
  const good = out.filter((f) => !f.error);
  assert.deepEqual(good.map((f) => [f.type, f.seq]), [[0x81, 1], [0x7f, 0]]);
  assert.equal(out.filter((f) => f.error).length, 1);
});

test("receiver drops an overlong frame up to the next delimiter", () => {
  const rx = new FrameReceiver();
  const out = rx.push(new Uint8Array(PAYLOAD_MAX + 100).fill(1));
  assert.equal(out.length, 0);
  assert.deepEqual(rx.push([0]), [{ error: "long" }]);
  const f = rx.push(encodeFrame(0x82, 5, Uint8Array.from([0])));
  assert.equal(f[0].type, 0x82);
});
