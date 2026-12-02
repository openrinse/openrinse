// js/flash.js against the fake stubby: streams, flow control, faults
import { test } from "node:test";
import assert from "node:assert/strict";
import { SECTOR, deflate, flashErase, flashInfo, flashMd5, flashRead, flashWrite } from "../js/flash.js";
import { md5 } from "../js/md5.js";
import { Status, StubbyClient, StubbyError, StubbyTimeout, Type } from "../js/stubby.js";
import { FakeStubby } from "./fake-stubby.mjs";

const MB = 0x100000;
const FAST = { frame: 40, ack: 60, verify: 60 };

function pattern(n, seed = 1) {
  const b = new Uint8Array(n);
  let x = seed;
  for (let i = 0; i < n; i++) {
    x = (Math.imul(x, 1103515245) + 12345) >>> 0;
    b[i] = i % 512 < 384 ? x >>> 24 : i & 0x3f;
  }
  return b;
}

// Data at 0x1000 (28 KB), 0x8000 (3 KB), 0x20000 (200 KB); the rest erased
function image(size = MB) {
  const f = new Uint8Array(size).fill(0xff);
  f.set(pattern(0x7000, 1), 0x1000);
  f.set(pattern(0xc00, 2), 0x8000);
  f.set(pattern(200 * 1024, 3), 0x20000);
  return f;
}

function setup(opts = {}) {
  const fake = new FakeStubby({ espFlash: image(), ...opts });
  const logs = [];
  const client = new StubbyClient(fake, { pollMs: 1, log: (t) => logs.push(t) });
  return { fake, client, logs };
}

const count = (fake, type) => fake.streamFrames.filter((f) => f.type === type).length;

test("flash info, MD5 of a range", async () => {
  const { fake, client } = setup();
  assert.deepEqual(await flashInfo(client), { id: 0x1440c8, size: MB });
  assert.deepEqual(await flashMd5(client, 0x8000, 0xc00), md5(fake.espFlash.subarray(0x8000, 0x8c00)));
  await assert.rejects(flashMd5(client, MB - 16, 32), (e) => e.status === Status.BAD_REQUEST);
});

test("erase: 1 MB per request, progress bar range split over the requests", async () => {
  const { fake, client } = setup({ espFlash: new Uint8Array(4 * MB).fill(0x00) });
  const seen = [];
  await flashErase(client, 0x1000, 2 * MB + 0x3000, { bar: [10, 50], onProgress: (d, t) => seen.push([d, t]) });
  assert.deepEqual(
    fake.erases.map((e) => [e.addr, e.len]),
    [
      [0x1000, MB],
      [MB + 0x1000, MB],
      [2 * MB + 0x1000, 0x3000],
    ],
  );
  assert.deepEqual(fake.erases.map((e) => e.bar), [[10, 29], [29, 49], [49, 50]]);
  assert.deepEqual(seen.at(-1), [2 * MB + 0x3000, 2 * MB + 0x3000]);
  assert.ok(fake.espFlash.subarray(0x1000, 2 * MB + 0x4000).every((b) => b === 0xff));
  assert.equal(fake.espFlash[0xfff], 0);
  assert.equal(fake.espFlash[2 * MB + 0x4000], 0);
  await flashErase(client, 0, SECTOR);
  assert.deepEqual(fake.erases.at(-1).bar, [255, 255]);
});

test("read: data, erased runs, digest per 64 KB block, acknowledges keep the stream going", async () => {
  const { fake, client } = setup();
  const expected = fake.espFlash.slice();
  const seen = [];
  const { data, stats } = await flashRead(client, 0, MB, { bar: [0, 100], onProgress: (d) => seen.push(d) });
  assert.deepEqual(data, expected);
  assert.deepEqual(stats, { data: 0x7000 + 0x1000 + 0x32000, erased: MB - 0x7000 - 0x1000 - 0x32000, retries: 0 });
  assert.equal(seen.length, 16);
  assert.equal(seen.at(-1), MB);
  assert.ok(count(fake, Type.FLASH_ACK) >= 16);
  assert.deepEqual(Array.from(fake.requests.at(-1).payload.subarray(8)), [32, 0, 100]);
});

test("read of a part: offsets relative to the start", async () => {
  const { fake, client } = setup();
  const { data } = await flashRead(client, 0x20000, 0x23000);
  assert.deepEqual(data, fake.espFlash.slice(0x20000, 0x43000));
});

test("read: a lost stream frame restarts the stream at the last verified block", async () => {
  const { fake, client, logs } = setup();
  const expected = fake.espFlash.slice();
  fake.fault.dropFrame = 150;
  const { data, stats } = await flashRead(client, 0, MB, { bar: [20, 80] });
  assert.deepEqual(data, expected);
  assert.equal(stats.retries, 1);
  const reads = fake.requests.filter((r) => r.type === Type.FLASH_READ);
  assert.equal(reads.length, 2);
  const again = reads[1].payload;
  const start = again[0] | (again[1] << 8) | (again[2] << 16);
  assert.equal(start, 0x30000);
  assert.deepEqual(Array.from(again.subarray(9)), [20 + Math.floor((60 * start) / MB), 80]);
  assert.ok(logs.some((l) => /reading again from 0x30000/.test(l)));
});

test("read: retries count per block, scattered errors over a long read pass", async () => {
  const espFlash = Uint8Array.from({ length: MB }, (_, i) => (i * 7 + (i >> 9)) & 0xff);
  const { fake, client } = setup({ espFlash });
  const pump = fake.pump.bind(fake);
  fake.pump = () => {
    if (fake.requests.filter((r) => r.type === Type.FLASH_READ).length <= 8) fake.fault.dropFrame = 70;
    pump();
  };
  const { data, stats } = await flashRead(client, 0, MB);
  assert.deepEqual(data, espFlash);
  assert.ok(stats.retries >= 8, `retries ${stats.retries}`);
});

test("read: MD5 mismatch of a block restarts at that block", async () => {
  const { fake, client, logs } = setup();
  const expected = fake.espFlash.slice();
  fake.fault.corruptFrame = 40;
  const { data, stats } = await flashRead(client, 0, MB);
  assert.deepEqual(data, expected);
  assert.equal(stats.retries, 1);
  assert.ok(logs.some((l) => /MD5 mismatch in the block at 0x20000/.test(l)));
});

test("read: silent stream times out and is repeated; repeated failure raises", async () => {
  const { fake, client } = setup();
  const expected = fake.espFlash.slice();
  fake.fault.stallFrame = 60;
  const { data, stats } = await flashRead(client, 0, MB, { timeouts: FAST });
  assert.deepEqual(data, expected);
  assert.equal(stats.retries, 1);

  const stuck = setup();
  const pump = stuck.fake.pump.bind(stuck.fake);
  stuck.fake.pump = () => {
    stuck.fake.fault.stallFrame = 3;
    pump();
  };
  await assert.rejects(flashRead(stuck.client, 0, MB, { timeouts: FAST }), /no frame within 40 ms/);
  assert.equal(stuck.fake.requests.filter((r) => r.type === Type.FLASH_READ).length, 4);
});

test("write: deflate stream within the window, sectors of the range erased, MD5 from the flash", async () => {
  const { fake, client } = setup({ espFlash: new Uint8Array(MB).fill(0x00) });
  const data = pattern(300 * 1024 + 100, 7);
  const seen = [];
  const stats = await flashWrite(client, 0x20000, data, { bar: [3, 100], onProgress: (d) => seen.push(d) });
  const end = 0x20000 + data.length;
  assert.deepEqual(fake.espFlash.slice(0x20000, end), data);
  assert.ok(fake.espFlash.subarray(end, 0x6c000).every((b) => b === 0xff));
  assert.equal(fake.espFlash[0x1ffff], 0);
  assert.equal(fake.espFlash[0x6c000], 0);
  assert.equal(stats.compressed, (await deflate(data)).length);
  assert.ok(stats.compressed < data.length && stats.compressed > 16 * 8192);
  assert.equal(stats.resent, 0);
  assert.ok(fake.maxInFlight <= 8192 && fake.maxInFlight > 4096, `in flight ${fake.maxInFlight}`);
  assert.equal(seen.at(-1), data.length);
  const begin = fake.requests.at(-1).payload;
  assert.deepEqual(Array.from(begin.subarray(12)), [3, 100]);
  assert.equal(count(fake, Type.FLASH_END), 1);
});

test("write: erased image compresses to a few frames", async () => {
  const { fake, client } = setup({ espFlash: new Uint8Array(MB).fill(0x00) });
  const stats = await flashWrite(client, 0, image());
  assert.deepEqual(fake.espFlash, image());
  assert.ok(stats.compressed < 300 * 1024);
});

test("write: a lost data frame is sent again after the resend acknowledge", async () => {
  const { fake, client } = setup();
  const data = pattern(200 * 1024, 9);
  fake.fault.dropData = 20;
  const stats = await flashWrite(client, 0x40000, data);
  assert.deepEqual(fake.espFlash.slice(0x40000, 0x40000 + data.length), data);
  assert.ok(stats.resent >= 1024 && stats.resent <= 8192, `resent ${stats.resent}`);
});

test("write: lost end frame is repeated after an idle acknowledge", async () => {
  const { fake, client } = setup();
  const data = pattern(20000, 4);
  fake.dropEnd = 1;
  await flashWrite(client, 0x1000, data);
  assert.deepEqual(fake.espFlash.slice(0x1000, 0x1000 + data.length), data);
  assert.equal(count(fake, Type.FLASH_END), 2);
});

test("write: MD5 of the flash differing from the data raises", async () => {
  const { fake, client } = setup();
  fake.badWrite = true;
  await assert.rejects(flashWrite(client, 0x1000, pattern(5000)), /MD5 of the flash differs/);
});

test("write: status from stubby raises with the status", async () => {
  const { fake, client } = setup();
  const finish = fake.finishWrite.bind(fake);
  fake.finishWrite = (w) => finish({ ...w, len: w.len + 1 });
  await assert.rejects(
    flashWrite(client, 0x1000, pattern(5000)),
    (e) => e instanceof StubbyError && e.status === Status.DATA && /flash write at 0x1000: DATA/.test(e.message),
  );
  await assert.rejects(flashWrite(client, 0x1001, pattern(16)), (e) => e.status === Status.BAD_REQUEST);
});

test("interrupted write: range left erased, the repeated write completes", async () => {
  const { fake, client } = setup();
  const data = pattern(200 * 1024, 5);
  fake.fault.silentData = 30;
  await assert.rejects(flashWrite(client, 0x20000, data, { timeouts: FAST }), StubbyTimeout);
  fake.fault.silentData = -1;
  await flashWrite(client, 0x20000, data, { timeouts: FAST });
  assert.deepEqual(fake.espFlash.slice(0x20000, 0x20000 + data.length), data);
  assert.deepEqual(fake.espFlash.slice(0, 0x20000), image().slice(0, 0x20000));
});

test("a request during a read stream ends the stream; its late frames are not taken as the response", async () => {
  const { fake, client } = setup();
  await client.request(Type.FLASH_READ, [0, 0, 0, 0, 0, 0, 0x10, 0, 32, 255, 255]);
  assert.equal((await client.nextFrame(20)).type, Type.FLASH_ERASED);
  assert.equal((await client.hello()).protocol, 2);
  assert.equal(await client.nextFrame(20), null);
  assert.equal(fake.rd, null);
});

test("16 MB image: restore write and backup read (timing in the diagnostics)", async (t) => {
  const size = 16 * MB;
  const img = new Uint8Array(size).fill(0xff);
  img.set(pattern(0x7000, 1), 0x1000);
  img.set(pattern(1500 * 1024, 2), 0x20000);
  img.set(pattern(300 * 1024, 3), 0xc00000);
  const { fake, client } = setup({ espFlash: new Uint8Array(size).fill(0x00) });
  let start = Date.now();
  const w = await flashWrite(client, 0, img);
  t.diagnostic(`write: ${Date.now() - start} ms, ${w.compressed} B compressed`);
  assert.deepEqual(fake.espFlash, img);
  start = Date.now();
  const r = await flashRead(client, 0, size);
  t.diagnostic(`read: ${Date.now() - start} ms, ${r.stats.data} B in data frames`);
  assert.deepEqual(r.data, img);
  assert.equal(r.stats.data + r.stats.erased, size);
});
