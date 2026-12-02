import { test } from "node:test";
import assert from "node:assert/strict";
import {
  APP_PROJECT,
  OFFSETS,
  Role,
  checkRelease,
  checkStm32Image,
  classifyLocal,
  localRelease,
  parseManifest,
  stm32ImageVersion,
} from "../js/firmware.js";
import { crc32le } from "../js/image.js";
import { app, espImage, partitionTable } from "./helpers.mjs";

const OPENRINSE_LAYOUT = [
  { label: "nvs", type: 1, subtype: 0x02, offset: 0x9000, size: 0x10000 },
  { label: "otadata", type: 1, subtype: 0x00, offset: 0x19000, size: 0x2000 },
  { label: "ota_0", type: 0, subtype: 0x10, offset: 0x20000, size: 0x400000 },
  { label: "ota_1", type: 0, subtype: 0x11, offset: 0x420000, size: 0x400000 },
];

function stm32Image(major, minor, patch, fill = 0x33) {
  const img = new Uint8Array(0x400).fill(fill);
  img.set([0x4f, 0x52, 0x49, 0x52, 1, major, minor, patch], 0xc0);
  const view = new DataView(img.buffer);
  view.setUint32(0xc0 + 16, img.length, true);
  view.setUint32(0xc0 + 20, 0, true);
  view.setUint32(0xc0 + 20, crc32le(0, img), true);
  return img;
}

const STM32 = stm32Image(0, 5, 0);
const openrinseApp = (stm32 = STM32) => app("0.5.0", 0x3000, { projectName: APP_PROJECT, embed: stm32 });

const files = () => [
  { name: "bootloader.bin", data: espImage({ segments: [{ address: 0x3fff0000, data: new Uint8Array(16) }] }) },
  { name: "partition-table.bin", data: partitionTable(OPENRINSE_LAYOUT) },
  { name: "ota_data_initial.bin", data: new Uint8Array(0x2000).fill(0xff) },
  { name: "openrinse_esp32.bin", data: openrinseApp() },
  { name: "openrinse.bin", data: STM32 },
  { name: "stubby.bin", data: espImage({ segments: [{ address: 0x40080000, data: new Uint8Array(64) }] }) },
];

const sha = "ab".repeat(32);
const manifest = () => ({
  format: 1,
  version: "0.5.0",
  files: [
    { role: Role.BOOTLOADER, name: "bootloader.bin", offset: 0x1000, sha256: sha },
    { role: Role.PARTITIONS, name: "partition-table.bin", offset: 0x8000, sha256: sha },
    { role: Role.OTADATA, name: "ota_data_initial.bin", offset: 0x19000, sha256: sha },
    { role: Role.APP, name: "openrinse_esp32.bin", offset: 0x20000, sha256: sha, version: "0.5.0" },
    { role: Role.STM32, name: "openrinse_stm32.bin", sha256: sha, version: "0.5.0" },
    { role: Role.STUBBY, name: "stubby.bin", sha256: sha, version: "0.5.0" },
  ],
});

test("manifest: valid, wrong offset, missing role, path in name", () => {
  const m = parseManifest(manifest());
  assert.equal(m.files[Role.APP].offset, OFFSETS[Role.APP]);
  const wrong = manifest();
  wrong.files[3].offset = 0x10000;
  assert.throws(() => parseManifest(wrong), /offset/);
  const missing = manifest();
  missing.files.pop();
  assert.throws(() => parseManifest(missing), /missing stubby/);
  const path = manifest();
  path.files[0].name = "../x.bin";
  assert.throws(() => parseManifest(path), /bad entry/);
});

test("local build outputs: classified, versions read from the images", () => {
  const r = localRelease(files());
  assert.deepEqual(Object.keys(r.files).sort(), Object.values(Role).sort());
  assert.equal(r.files[Role.APP].version, "0.5.0");
  assert.equal(r.files[Role.STM32].version, "0.5.0");
  assert.equal(stm32ImageVersion(stm32Image(1, 2, 3)), "1.2.3");
  assert.equal(classifyLocal("notes.bin", new Uint8Array(300)), null);
  assert.equal(Object.keys(localRelease(files().slice(5)).files).length, 1);
});

test("release check: partition table must match the fixed offsets", () => {
  const list = files();
  list[1].data = partitionTable(OPENRINSE_LAYOUT.map((e) => (e.label === "ota_0" ? { ...e, offset: 0x30000 } : e)));
  assert.throws(() => localRelease(list), /ota_0/);
  const r = { files: { [Role.STM32]: { data: new Uint8Array(0x400) } } };
  assert.throws(() => checkRelease(r), /image record/);
});

test("STM32 image record: format, length and CRC checked", () => {
  checkStm32Image(STM32);
  const crc = STM32.slice();
  crc[0x300] ^= 1;
  assert.throws(() => checkStm32Image(crc), /CRC mismatch/);
  const len = STM32.slice();
  len[0xc0 + 16] ^= 4;
  assert.throws(() => checkStm32Image(len), /record length/);
  const fmt = STM32.slice();
  fmt[0xc0 + 4] = 2;
  assert.throws(() => checkStm32Image(fmt), /record format 2/);
});

test("release check: app project name and embedded STM32 image", () => {
  const foreign = files();
  foreign[3].data = app("0.5.0", 0x3000, { projectName: "stock", embed: STM32 });
  assert.throws(() => localRelease(foreign), /project stock, expected openrinse_esp32/);
  const pair = files();
  pair[4].data = stm32Image(0, 5, 1, 0x44);
  assert.throws(() => localRelease(pair), /different builds/);
  assert.equal(localRelease(files()).files[Role.STM32].version, "0.5.0");
});
