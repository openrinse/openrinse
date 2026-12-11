import { test } from "node:test";
import assert from "node:assert/strict";
import { codeEnd, identify, identifyEsp32, identifyStm32, sha256, validateSupported } from "../js/identify.js";
import { app, flashImage, otadataSector } from "./helpers.mjs";

const factory = app("v1.0-stock");
const update = app("v1.1-stock", 0x5000);
const stmImage = Uint8Array.from({ length: 0x1234 }, (_, i) => (i * 13) & 0x7f);

async function supported() {
  return validateSupported({
    format: 1,
    esp32: [{ version: "v1.0-stock", length: factory.length, sha256: await sha256(factory), note: "" }],
    stm32: [
      { version: "s1", length: 0x1234, sha256: await sha256(stmImage), note: "" },
      { version: "other", length: 0x1000, sha256: "0".repeat(64), note: "" },
    ],
  });
}

function stmFlash(image = stmImage) {
  const f = new Uint8Array(0x10000).fill(0xff);
  f.set(image);
  return f;
}

test("codeEnd trims trailing 0xff and rounds to 4 B", () => {
  const f = new Uint8Array(64).fill(0xff);
  assert.equal(codeEnd(f), 0);
  f[4] = 0;
  assert.equal(codeEnd(f), 8);
  f[63] = 1;
  assert.equal(codeEnd(f), 64);
});

test("supported list validation", () => {
  assert.throws(() => validateSupported({ format: 2, esp32: [], stm32: [] }));
  assert.throws(() => validateSupported({ format: 1, esp32: [{ version: "x", length: 1, sha256: "zz" }], stm32: [] }));
});

test("listed running app and STM32 image: supported", async () => {
  const r = await identify({
    esp32Flash: flashImage({ apps: { factory } }),
    stm32Flash: stmFlash(),
    supported: await supported(),
    boardRevision: "V2.4",
  });
  assert.equal(r.supported, true);
  assert.equal(r.esp32.match.version, "v1.0-stock");
  assert.equal(r.esp32.running.label, "factory");
  assert.equal(r.stm32.match.version, "s1");
  assert.deepEqual(r.esp32.apps.map((a) => [a.label, a.version ?? a.error]), [
    ["factory", "v1.0-stock"],
    ["ota_0", "erased"],
    ["ota_1", "erased"],
  ]);
  assert.ok(!JSON.stringify(r).includes("mac"));
});

test("otadata selects an unlisted OTA app: not supported", async () => {
  const flash = flashImage({ apps: { factory, ota_0: update }, otadata: [otadataSector(1), null] });
  const r = await identifyEsp32(flash, await supported());
  assert.equal(r.running.label, "ota_0");
  assert.equal(r.match, null);
});

test("STM32 image with data after the listed length: not listed", async () => {
  const f = stmFlash();
  f[0x8000] = 0;
  const r = await identifyStm32(f, await supported());
  assert.equal(r.match, null);
  assert.equal(r.codeEnd, "0x8004");
});

test("bad partition table: reported, no match", async () => {
  const flash = new Uint8Array(0x20000).fill(0xff);
  const r = await identifyEsp32(flash, await supported());
  assert.match(r.error, /no entries/);
  assert.equal(r.match, null);
});

test("running openrinse app: reported for reinstall, not listed", async () => {
  const ob = app("0.4.1", 0x3000, { projectName: "openrinse_esp32" });
  const flash = flashImage({ apps: { factory, ota_0: ob }, otadata: [otadataSector(1), null] });
  const r = await identify({ esp32Flash: flash, stm32Flash: stmFlash(), supported: await supported() });
  assert.equal(r.openrinse, "0.4.1");
  assert.equal(r.supported, false);
  const stock = await identify({
    esp32Flash: flashImage({ apps: { factory } }),
    stm32Flash: stmFlash(),
    supported: await supported(),
  });
  assert.equal(stock.openrinse, null);
});

test("STM32 not read: ESP32 identified, not supported", async () => {
  const esp32Flash = flashImage({ apps: { factory } });
  const r = await identify({ esp32Flash, stm32Flash: null, supported: await supported() });
  assert.equal(r.stm32.error, "not read");
  assert.equal(r.stm32.match, null);
  assert.equal(r.supported, false);
  assert.ok(r.esp32.apps.length);
});
