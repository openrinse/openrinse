import { test } from "node:test";
import assert from "node:assert/strict";
import * as stm32 from "../js/stm32.js";
import { StubbyClient, Type } from "../js/stubby.js";
import { FakeStubby } from "./fake-stubby.mjs";

const image = (n) => Uint8Array.from({ length: n }, (_, i) => (i * 7 + 1) & 0xff);

test("write plan: 256 B blocks, vectors block last, last block padded to 4 B with 0xff", () => {
  const p = stm32.planWrite(image(0x2a3));
  assert.deepEqual(p.pages, [0]);
  assert.equal(p.vectors.address, 0x08000000);
  assert.deepEqual(p.body.map((b) => [b.address, b.data.length]), [
    [0x08000100, 256],
    [0x08000200, 0xa4],
  ]);
  assert.deepEqual(Array.from(p.body[1].data.subarray(0xa3)), [0xff]);
  assert.equal(stm32.planWrite(image(0x401)).pages.length, 2);
  assert.deepEqual(stm32.planWrite(image(16)).body, []);
  assert.throws(() => stm32.planWrite(new Uint8Array(0)), RangeError);
  assert.throws(() => stm32.planWrite(new Uint8Array(0x10001)), RangeError);
});

test("write order: erase, body writes, body verifies, vectors write, vectors verify", async () => {
  const fake = new FakeStubby();
  fake.flash.fill(0);
  const c = new StubbyClient(fake, { pollMs: 1 });
  const img = image(0x500);
  const steps = [];
  await stm32.writeImage(c, img, { onProgress: (what, d, t) => steps.push([what, d, t]) });
  const seq = fake.requests.filter((r) => r.type !== Type.READY).map((r) => {
    const a = r.payload[0] | (r.payload[1] << 8) | (r.payload[2] << 16) | (r.payload[3] << 24);
    return `${r.type.toString(16)}@${r.type === Type.STM_ERASE ? r.payload.length : (a >>> 0).toString(16)}`;
  });
  assert.equal(seq[0], "13@6");
  assert.deepEqual(seq.slice(1, 5), ["12@8000100", "12@8000200", "12@8000300", "12@8000400"]);
  assert.deepEqual(seq.slice(5, 9), ["11@8000100", "11@8000200", "11@8000300", "11@8000400"]);
  assert.deepEqual(seq.slice(9), ["12@8000000", "11@8000000"]);
  assert.deepEqual(fake.flash.subarray(0, 0x500), img);
  assert.ok(fake.flash.subarray(0x500, 0x800).every((b) => b === 0xff));
  assert.deepEqual(steps.at(-1), ["verify", 10, 10]);
});

test("all pages erased on request; verify mismatch raises", async () => {
  const fake = new FakeStubby();
  fake.flash.fill(0);
  const c = new StubbyClient(fake, { pollMs: 1 });
  await stm32.writeImage(c, image(0x100), { erasePages: stm32.allPages() });
  assert.ok(fake.flash.subarray(0x100).every((b) => b === 0xff));
  const stuck = new FakeStubby();
  stuck.flash.fill(0);
  stuck.handle = ((orig) => (f) => (f.type === Type.STM_ERASE ? [0] : orig.call(stuck, f)))(stuck.handle);
  const c2 = new StubbyClient(stuck, { pollMs: 1 });
  await assert.rejects(stm32.writeImage(c2, image(0x200)), /verify mismatch at 0x8000100/);
});

test("backup reads 64 KB and the option bytes", async () => {
  const fake = new FakeStubby();
  fake.flash.set(image(0x3000));
  const c = new StubbyClient(fake, { pollMs: 1 });
  const info = await c.stmEnter();
  stm32.checkBootloader(info);
  const flash = await stm32.readFlash(c);
  assert.deepEqual(flash, fake.flash);
  const opt = await stm32.readOptions(c);
  assert.ok(stm32.optionsValid(opt));
  assert.deepEqual(opt, stm32.DEFAULT_OPTIONS);
});

test("bootloader checks", () => {
  assert.throws(() => stm32.checkBootloader({ productId: 0x444, commands: [0x11, 0x31, 0x44] }), /product id/);
  assert.throws(() => stm32.checkBootloader({ productId: 0x440, commands: [0x11, 0x31, 0x43] }), /EXT_ERASE/);
});

test("option bytes written only when different", async () => {
  const fake = new FakeStubby();
  const c = new StubbyClient(fake, { pollMs: 1 });
  assert.equal(await stm32.ensureOptions(c, stm32.DEFAULT_OPTIONS), false);
  const wanted = stm32.DEFAULT_OPTIONS.slice();
  wanted[4] = 0x12;
  wanted[5] = 0xed;
  assert.equal(await stm32.ensureOptions(c, wanted), true);
  assert.deepEqual(fake.options, wanted);
  assert.equal(await stm32.ensureOptions(c, stm32.OPENRINSE_OPTIONS), true);
  assert.equal(fake.options[2], 0xfe);
  assert.ok(stm32.optionsValid(stm32.OPENRINSE_OPTIONS));
  const bad = wanted.slice();
  bad[5] = 0;
  await assert.rejects(stm32.ensureOptions(c, bad), /inconsistent/);
});

test("option byte guard: RDP level 0 required, write protection refused in the preflight", async () => {
  assert.equal(stm32.optionsProblem(stm32.OPENRINSE_OPTIONS), null);
  const level1 = stm32.DEFAULT_OPTIONS.slice();
  level1[0] = 0xbb;
  level1[1] = 0x44;
  assert.match(stm32.optionsProblem(level1), /read protection active \(RDP 0xbb\)/);
  const level2 = stm32.DEFAULT_OPTIONS.slice();
  level2[0] = 0xcc;
  level2[1] = 0x33;
  assert.match(stm32.optionsProblem(level2), /read protection/);
  assert.match(stm32.optionsProblem(Uint8Array.from(stm32.DEFAULT_OPTIONS).fill(0xff)), /pairs/);
  stm32.checkWritable(stm32.DEFAULT_OPTIONS);
  const wrp = stm32.DEFAULT_OPTIONS.slice();
  wrp[8] = 0xfe;
  wrp[9] = 0x01;
  assert.throws(() => stm32.checkWritable(wrp), /write protection/);
  assert.throws(() => stm32.checkWritable(level1), /read protection/);
  const fake = new FakeStubby();
  const c = new StubbyClient(fake, { pollMs: 1 });
  await assert.rejects(stm32.ensureOptions(c, level2), /not written: read protection/);
  assert.ok(!fake.requests.some((r) => r.type === Type.STM_OPTIONS));
});
