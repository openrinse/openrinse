import { test } from "node:test";
import assert from "node:assert/strict";
import { Esp, Reg, ramLoadPlan } from "../js/esp.js";
import { espImage } from "./helpers.mjs";

function fakeEsptool({ chipName = "ESP32" } = {}) {
  const calls = [];
  const regs = new Map([[Reg.IO_MUX_GPIO4, 0x0a00]]);
  class ESPLoader {
    constructor(opts) {
      this.transport = opts.transport;
      this.baudrate = opts.baudrate;
      this.ESP_RAM_BLOCK = 0x1800;
      this.chip = {
        CHIP_NAME: chipName,
        getChipDescription: async () => "ESP32-D0WD (revision v1.0)",
        readMac: async () => "aa:bb:cc:dd:ee:ff",
      };
    }
    async connect(mode) { calls.push(["connect", mode]); }
    async readReg(a) { return regs.get(a) ?? 0; }
    async writeReg(a, v) { regs.set(a, v); calls.push(["writeReg", a, v]); }
    async checkCommand(desc, op, data) { calls.push(["check", op, data.length]); }
    async memBegin(size, blocks, bs, addr) { calls.push(["memBegin", size, blocks, bs, addr]); }
    async memBlock(buf, seq) { calls.push(["memBlock", buf.length, seq]); }
    async memFinish(entry) { calls.push(["memFinish", entry]); throw new Error("timeout"); }
    async detectFlashSize() { return "16MB"; }
    flashSizeBytes() { return 16 << 20; }
  }
  return { calls, regs, esptool: { ESPLoader } };
}

function makeEsp(opts) {
  const f = fakeEsptool(opts);
  const logs = [];
  const serial = { transport: {}, close: async () => {}, opened() {} };
  return { ...f, logs, esp: new Esp(f.esptool, serial, (s) => logs.push(s)) };
}

test("RAM load plan: segments padded to 4 B, split into RAM blocks", () => {
  const img = espImage({
    entry: 0x4008a000,
    segments: [
      { address: 0x3ffb0000, data: new Uint8Array(6).fill(1) },
      { address: 0x40080000, data: new Uint8Array(0x1800 * 2 + 4).fill(2) },
    ],
  });
  const p = ramLoadPlan(img);
  assert.equal(p.entry, 0x4008a000);
  assert.deepEqual(p.segments.map((s) => [s.address, s.size, s.blocks.map((b) => b.length)]), [
    [0x3ffb0000, 8, [8]],
    [0x40080000, 0x3004, [0x1800, 0x1800, 4]],
  ]);
  assert.deepEqual(Array.from(p.segments[0].blocks[0]), [1, 1, 1, 1, 1, 1, 0, 0]);
});

test("RAM download as esptool load_ram; missing MEM_END response tolerated", async () => {
  const { esp, calls, logs } = makeEsp();
  await esp.connectRom();
  const img = espImage({ entry: 0x40080400, segments: [{ address: 0x40080000, data: new Uint8Array(0x2000) }] });
  await esp.loadRam(img);
  assert.deepEqual(calls.slice(1), [
    ["memBegin", 0x2000, 2, 0x1800, 0x40080000],
    ["memBlock", 0x1800, 0],
    ["memBlock", 0x800, 1],
    ["memFinish", 0x40080400],
  ]);
  assert.match(logs.at(-1), /MEM_END/);
  assert.equal(esp.loader, null);
});

test("connect refuses other chips; flash size attaches SPI flash with the 8 B ROM argument", async () => {
  await assert.rejects(makeEsp({ chipName: "ESP32-S3" }).esp.connectRom(), /expected ESP32/);
  const { esp, calls } = makeEsp();
  const info = await esp.connectRom();
  assert.equal(info.mac, "aa:bb:cc:dd:ee:ff");
  assert.equal(await esp.flashSize(), 16 << 20);
  assert.deepEqual(calls.at(-1), ["check", 0x0d, 8]);
});

test("backlight: IO_MUX function GPIO (other bits kept), matrix output, set, enable", async () => {
  const { esp, calls } = makeEsp();
  await esp.connectRom();
  await esp.backlightOn();
  assert.deepEqual(calls.slice(1), [
    ["writeReg", 0x3ff49048, 0x2a00],
    ["writeReg", 0x3ff44540, 0x100],
    ["writeReg", 0x3ff44008, 0x10],
    ["writeReg", 0x3ff44024, 0x10],
  ]);
});
