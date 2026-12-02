import { test } from "node:test";
import assert from "node:assert/strict";
import { CleanError, cleanEsp32 } from "../js/clean.js";
import { STOCK_LAYOUT, flashImage } from "./helpers.mjs";

function filled() {
  const flash = flashImage();
  for (const e of STOCK_LAYOUT) flash.fill(0x42, e.offset, e.offset + e.size);
  return flash;
}

test("erases nvs-subtype partitions and aws_credentials, nothing else", () => {
  const flash = filled();
  const { data, erased } = cleanEsp32(flash);
  assert.deepEqual(erased, ["nvs", "aws_credentials"]);
  for (const e of STOCK_LAYOUT) {
    const part = data.subarray(e.offset, e.offset + e.size);
    const want = erased.includes(e.label) ? 0xff : 0x42;
    assert.ok(part.every((b) => b === want), e.label);
  }
  assert.ok(flash.subarray(0x9000, 0xd000).every((b) => b === 0x42), "input unchanged");
  assert.deepEqual(data.subarray(0x8000, 0x9000), flash.subarray(0x8000, 0x9000));
});

test("aws_credentials with another subtype is erased by name", () => {
  const layout = STOCK_LAYOUT.map((e) => (e.label === "aws_credentials" ? { ...e, subtype: 0x99 } : e));
  const flash = flashImage({ layout });
  flash.fill(0x42, 0xe0000, 0xe3000);
  const { data, erased } = cleanEsp32(flash);
  assert.deepEqual(erased, ["nvs", "aws_credentials"]);
  assert.ok(data.subarray(0xe0000, 0xe3000).every((b) => b === 0xff));
});

test("fails cleanly on a bad or missing table", () => {
  const flash = filled();
  flash[0x8000 + 40] ^= 0xff;
  assert.throws(() => cleanEsp32(flash), CleanError);
  assert.throws(() => cleanEsp32(new Uint8Array(0x20000).fill(0xff)), CleanError);
  const noNvs = STOCK_LAYOUT.filter((e) => e.subtype !== 2);
  assert.throws(() => cleanEsp32(flashImage({ layout: noNvs })), /no NVS/);
  const outside = STOCK_LAYOUT.map((e) => (e.label === "nvs" ? { ...e, offset: 0x200000 } : e));
  assert.throws(() => cleanEsp32(flashImage({ layout: outside })), /outside/);
});
