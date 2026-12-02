import { test } from "node:test";
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { Md5, md5Hex } from "../js/md5.js";

const enc = new TextEncoder();

test("RFC 1321 test suite", () => {
  const vectors = [
    ["", "d41d8cd98f00b204e9800998ecf8427e"],
    ["a", "0cc175b9c0f1b6a831c399e269772661"],
    ["abc", "900150983cd24fb0d6963f7d28e17f72"],
    ["message digest", "f96b697d7cb7938d525a2f31aaf161d0"],
    ["abcdefghijklmnopqrstuvwxyz", "c3fcd3d76192e4007dfb496cca67e13b"],
    ["ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789", "d174ab98d277d9f5a5611c2c9f419d9f"],
    ["1234567890".repeat(8), "57edf4a22be3c955ac49da2e2107b67a"],
  ];
  for (const [input, digest] of vectors) assert.equal(md5Hex(enc.encode(input)), digest, input);
});

test("lengths around the padding boundary match node:crypto", () => {
  for (let n = 0; n < 200; n++) {
    const data = Uint8Array.from({ length: n }, (_, i) => (i * 31 + n) & 0xff);
    assert.equal(md5Hex(data), createHash("md5").update(data).digest("hex"), `length ${n}`);
  }
});

test("incremental update equals one-shot", () => {
  const data = Uint8Array.from({ length: 100003 }, (_, i) => (i * 131) & 0xff);
  const h = new Md5();
  for (let o = 0; o < data.length; o += 777) h.update(data.subarray(o, o + 777));
  assert.equal(Buffer.from(h.digest()).toString("hex"), createHash("md5").update(data).digest("hex"));
});
