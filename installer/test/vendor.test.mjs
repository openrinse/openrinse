import { test } from "node:test";
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { readFileSync } from "node:fs";

const BUNDLE = new URL("../vendor/esptool-js/bundle.js", import.meta.url);
const BUNDLE_SHA256 = "d6a4b0b7c9b747a7370cfa976164a962f56332d5faa7c3b45cdb95a2a8b1d456";

test("vendored esptool-js 0.7.1 bundle unchanged", () => {
  assert.equal(createHash("sha256").update(readFileSync(BUNDLE)).digest("hex"), BUNDLE_SHA256);
});

test("esptool-js API used by js/esp.js and js/serial.js", async () => {
  const { ESPLoader, Transport } = await import(BUNDLE);
  const loaderApi = [
    "connect", "readReg", "writeReg", "command", "checkCommand", "memBegin", "memBlock", "memFinish", "runStub",
    "changeBaud", "readFlash", "flashMd5sum", "eraseFlash", "writeFlash", "detectFlashSize", "flashSizeBytes",
  ];
  for (const m of loaderApi) assert.equal(typeof ESPLoader.prototype[m], "function", m);
  for (const m of ["connect", "disconnect", "readLoop", "changeBaudrate", "flushInput", "read"])
    assert.equal(typeof Transport.prototype[m], "function", m);
  const terminal = { clean() {}, write() {}, writeLine() {} };
  const loader = new ESPLoader({ transport: new Transport({ getInfo: () => ({}) }), baudrate: 115200, terminal });
  assert.equal(loader.ESP_RAM_BLOCK, 0x1800);
  assert.equal(typeof loader.CHIP_ERASE_TIMEOUT, "number");
});
