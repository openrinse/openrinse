import { test } from "node:test";
import assert from "node:assert/strict";
import {
  FormatError,
  crc32le,
  parseAppDesc,
  parseImage,
  parseOtadata,
  parsePartitionTable,
  selectBootPartition,
} from "../js/image.js";
import { STOCK_LAYOUT, app, appDesc, espImage, flashImage, otadataSector, partitionTable } from "./helpers.mjs";

test("CRC-32 matches esp_rom_crc32_le semantics", () => {
  assert.equal(crc32le(0, new TextEncoder().encode("123456789")), 0xcbf43926);
  assert.equal(crc32le(0xffffffff, Uint8Array.from([1, 0, 0, 0])), 0x4743989a);
});

test("partition table with MD5 entry", () => {
  const t = parsePartitionTable(flashImage());
  assert.equal(t.md5ok, true);
  assert.deepEqual(t.entries.map((e) => e.label), STOCK_LAYOUT.map((e) => e.label));
  const aws = { label: "aws_credentials", type: 1, subtype: 2, offset: 0xe0000, size: 0x3000, flags: 0 };
  assert.deepEqual(t.entries[7], aws);
});

test("partition table without MD5 entry (stock tables)", () => {
  assert.equal(parsePartitionTable(flashImage({ withMd5: false })).md5ok, null);
});

test("partition table area alone", () => {
  const t = parsePartitionTable(partitionTable(STOCK_LAYOUT), 0x8000);
  assert.equal(t.entries.length, STOCK_LAYOUT.length);
});

test("bad partition tables are rejected", () => {
  const flash = flashImage();
  flash[0x8000 + 32 * 2 + 12] ^= 1;
  assert.throws(() => parsePartitionTable(flash), /MD5 mismatch/);
  const blank = new Uint8Array(0x10000).fill(0xff);
  assert.throws(() => parsePartitionTable(blank), /no entries/);
  const junk = flashImage();
  junk[0x8000 + 32] = 0x12;
  assert.throws(() => parsePartitionTable(junk), FormatError);
  assert.throws(() => parsePartitionTable(new Uint8Array(0x100)), /too short/);
});

test("app image length: segments, checksum at 16 B boundary, appended SHA-256", () => {
  for (const n of [1, 7, 8, 9, 15, 16, 17]) {
    const segments = [{ address: 0x3f400020, data: new Uint8Array(n) }];
    const plain = espImage({ segments });
    assert.equal(parseImage(plain).length, plain.length);
    assert.equal(plain.length % 16, 0);
    const hashed = espImage({ segments, hashAppended: true });
    const r = parseImage(hashed);
    assert.equal(r.length, hashed.length);
    assert.equal(r.hashAppended, true);
  }
});

test("app image with data for the RAM download", () => {
  const segs = [
    { address: 0x3ffb0000, data: Uint8Array.from([1, 2, 3, 4]) },
    { address: 0x40080000, data: new Uint8Array(0x2000).fill(7) },
  ];
  const r = parseImage(espImage({ entry: 0x40080400, segments: segs }), 0, { withData: true });
  assert.equal(r.entry, 0x40080400);
  assert.deepEqual(r.segments.map((s) => [s.address, s.length, s.data.length]), [
    [0x3ffb0000, 4, 4],
    [0x40080000, 0x2000, 0x2000],
  ]);
});

test("truncated and foreign images are rejected", () => {
  const img = app("1.0");
  assert.throws(() => parseImage(img.subarray(0, img.length - 40)), /truncated|exceeds/);
  assert.throws(() => parseImage(new Uint8Array(64)), /no image header/);
  const zero = espImage({ segments: [{ address: 0, data: new Uint8Array(4) }] });
  zero[1] = 0;
  assert.throws(() => parseImage(zero), /0 segments/);
});

test("app description", () => {
  const img = app("v8.0.3-3-gtest");
  const d = parseAppDesc(img);
  assert.equal(d.version, "v8.0.3-3-gtest");
  assert.equal(d.projectName, "test");
  assert.equal(d.idfVersion, "v6.0.1");
  assert.equal(parseAppDesc(espImage({ segments: [{ address: 0, data: new Uint8Array(200) }] })), null);
  assert.equal(appDesc().length, 256);
});

test("otadata parsing: erased, valid, bad CRC, invalid state", () => {
  const bytes = new Uint8Array(0x2000).fill(0xff);
  assert.deepEqual(parseOtadata(bytes).map((s) => s.valid), [false, false]);
  bytes.set(otadataSector(3), 0);
  const bad = otadataSector(4);
  bad[28] ^= 1;
  bytes.set(bad, 0x1000);
  assert.deepEqual(parseOtadata(bytes).map((s) => s.valid), [true, false]);
  bytes.set(otadataSector(4, 3), 0x1000);
  assert.deepEqual(parseOtadata(bytes).map((s) => s.valid), [true, false]);
});

test("boot partition selection", () => {
  const apps = { factory: app("f"), ota_0: app("a"), ota_1: app("b") };
  const pick = (otadata) => selectBootPartition(STOCK_LAYOUT, flashImage({ apps, otadata })).partition.label;
  assert.equal(pick(null), "factory");
  assert.equal(pick([otadataSector(1), null]), "ota_0");
  assert.equal(pick([otadataSector(1), otadataSector(2)]), "ota_1");
  assert.equal(pick([otadataSector(5), otadataSector(2)]), "ota_0");
  assert.equal(pick([otadataSector(1, 4), otadataSector(2, 3)]), "factory");
  const noFactory = STOCK_LAYOUT.filter((e) => e.label !== "factory");
  const r = selectBootPartition(noFactory, flashImage({ layout: noFactory }));
  assert.equal(r.partition.label, "ota_0");
});
