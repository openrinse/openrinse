// Private dumps (not in the repository): OPENRINSE_DUMPS=<folder> node --test. Every *.bin in the folder is
// classified by content: ESP32 flash (partition table parses) or STM32 flash (64 KB). Prints versions only.
import { test } from "node:test";
import assert from "node:assert/strict";
import { readdirSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { cleanEsp32 } from "../js/clean.js";
import { identify, identifyEsp32, identifyStm32, validateSupported } from "../js/identify.js";
import { DataSubtype, PartType, parsePartitionTable } from "../js/image.js";

const DIR = process.env.OPENRINSE_DUMPS;
const STM32_FLASH = 0x10000;
const supported = validateSupported(JSON.parse(readFileSync(new URL("../supported.json", import.meta.url))));

function load() {
  const esp32 = [];
  const stm32 = [];
  for (const name of readdirSync(DIR).filter((n) => n.endsWith(".bin")).sort()) {
    const data = new Uint8Array(readFileSync(join(DIR, name)));
    if (data.length === STM32_FLASH) {
      stm32.push({ name, data });
      continue;
    }
    try {
      esp32.push({ name, data, table: parsePartitionTable(data).entries });
    } catch {
      // neither flash image
    }
  }
  return { esp32, stm32 };
}

const dumps = DIR ? load() : { esp32: [], stm32: [] };
const skip = !DIR ? "OPENRINSE_DUMPS not set" : !dumps.esp32.length && !dumps.stm32.length ? "no dumps found" : false;

function stm32Partition(esp) {
  const part = esp.table.find((e) => e.label === "stm32_factory");
  if (!part || esp.data.subarray(part.offset, part.offset + part.size).every((x) => x === 0xff)) return null;
  const flash = new Uint8Array(STM32_FLASH).fill(0xff);
  flash.set(esp.data.subarray(part.offset, part.offset + Math.min(part.size, STM32_FLASH)));
  return flash;
}

test("ESP32 dumps: stock listed, boot partition parseable, stm32_factory listed", { skip }, async (t) => {
  for (const esp of dumps.esp32) {
    const r = await identifyEsp32(esp.data, supported);
    const app = r.apps.find((a) => a.label === r.running?.label);
    assert.ok(app, `${esp.name}: no boot partition (${r.error})`);
    if (/otadata sequence/.test(r.running.reason)) assert.ok(app.sha256, `${esp.name}: ${app.label} ${app.error}`);
    if (r.match) {
      const factory = stm32Partition(esp);
      if (factory) assert.ok((await identifyStm32(factory, supported)).match, `${esp.name}: stm32_factory not listed`);
    }
    const kind = r.match ? "stock, listed" : r.openrinse !== null ? "openrinse" : "not listed";
    t.diagnostic(`${esp.name}: ${kind}, ${app.label} ${app.version ?? app.error} (${r.running.reason})`);
  }
});

test("ESP32 dumps: cleaning erases the nvs partitions and aws_credentials, nothing else", { skip }, (t) => {
  for (const esp of dumps.esp32) {
    const { data, erased } = cleanEsp32(esp.data);
    const ranges = esp.table.filter((e) => erased.includes(e.label)).map((e) => [e.offset, e.offset + e.size]);
    for (const e of esp.table.filter((x) => x.type === PartType.DATA && x.subtype === DataSubtype.NVS))
      assert.ok(erased.includes(e.label), `${esp.name}: ${e.label} kept`);
    for (const [a, b] of ranges)
      assert.ok(data.subarray(a, b).every((x) => x === 0xff), `${esp.name} 0x${a.toString(16)}`);
    let outside = 0;
    for (let i = 0; i < data.length; i++)
      if (data[i] !== esp.data[i] && !ranges.some(([a, b]) => i >= a && i < b)) outside++;
    assert.equal(outside, 0, esp.name);
    t.diagnostic(`${esp.name}: erased ${erased.join(", ")}`);
  }
});

test("STM32 dumps and stock pair", { skip }, async (t) => {
  let listed = null;
  for (const stm of dumps.stm32) {
    const r = await identifyStm32(stm.data, supported);
    if (r.match) listed ??= stm;
    t.diagnostic(`${stm.name}: ${r.match?.version ?? "not listed"}, data up to ${r.codeEnd}`);
  }
  const stock = [];
  for (const esp of dumps.esp32) if ((await identifyEsp32(esp.data, supported)).match) stock.push(esp);
  if (!listed || !stock.length) return t.skip("no listed STM32 dump and stock ESP32 dump");
  const r = await identify({ esp32Flash: stock[0].data, stm32Flash: listed.data, supported, boardRevision: "V2.4" });
  assert.equal(r.supported, true);
});
