import { test } from "node:test";
import assert from "node:assert/strict";
import { Status, StubbyClient, StubbyError, StubbyTimeout, Style, Type, encodeFrame } from "../js/stubby.js";
import { FakeStubby } from "./fake-stubby.mjs";

const client = (fake, opts = {}) => new StubbyClient(fake, { pollMs: 1, ...opts });

test("READY after start", async () => {
  const fake = new FakeStubby({ version: "0.5.0-2-gabc" });
  const info = await client(fake).waitReady(100);
  assert.deepEqual(info, { protocol: 2, version: "0.5.0-2-gabc" });
});

test("lost READY: HELLO answers instead", async () => {
  const fake = new FakeStubby({ sendReady: false });
  const info = await client(fake).waitReady(20);
  assert.equal(info.version, "0.5.0");
  assert.equal(fake.requests[0].type, Type.HELLO);
});

test("other protocol version is refused", async () => {
  const fake = new FakeStubby({ protocol: 1 });
  await assert.rejects(client(fake).waitReady(100), /protocol 1/);
});

test("no READY and no HELLO response: timeout", async () => {
  const fake = new FakeStubby({ sendReady: false });
  fake.dropNext = 10;
  const c = client(fake);
  await assert.rejects(c.waitReady(10, 2), StubbyTimeout);
  assert.equal(fake.requests.length, 2);
});

test("request timeout uses the per-type value", async () => {
  const fake = new FakeStubby();
  fake.dropNext = 1;
  let t = 0;
  const c = client(fake, { now: () => (t += 100) });
  await assert.rejects(c.request(Type.HELLO), /no response within 1000 ms/);
});

test("corrupted response is dropped and reported, then times out", async () => {
  const fake = new FakeStubby();
  const logs = [];
  const c = client(fake, { log: (s) => logs.push(s) });
  await c.waitReady(50);
  fake.corruptNext = 1;
  await assert.rejects(c.request(Type.HELLO, [], 30), StubbyTimeout);
  assert.ok(logs.some((l) => /dropped/.test(l)));
});

test("status other than OK raises StubbyError with the status", async () => {
  const fake = new FakeStubby();
  const c = client(fake);
  await assert.rejects(c.stmRead(0x20000000, 4), (e) => e instanceof StubbyError && e.status === Status.NACK);
});

test("responses with a stale sequence are ignored", async () => {
  const fake = new FakeStubby();
  const c = client(fake);
  await c.waitReady(50);
  fake.out.push(...encodeFrame(Type.HELLO | 0x80, 77, Uint8Array.from([0, 9])));
  const info = await c.hello();
  assert.equal(info.protocol, 2);
});

test("sequence numbers run 1..255 and skip 0", async () => {
  const fake = new FakeStubby();
  const c = client(fake);
  c.seq = 254;
  await c.hello();
  await c.hello();
  assert.deepEqual(fake.requests.map((r) => r.seq), [255, 1]);
});

test("request payloads", async () => {
  const fake = new FakeStubby();
  const c = client(fake);
  await c.screen("ESP32 backup\nabout 4 minä", { style: Style.DONE, progress: 40 });
  assert.deepEqual(fake.screens[0], { style: 1, progress: 40, text: "ESP32 backup\nabout 4 min?" });
  const info = await c.stmEnter();
  assert.deepEqual([info.bootloader, info.productId], [0x31, 0x440]);
  assert.ok(info.commands.includes(0x44));
  await c.stmWrite(0x08000100, Uint8Array.from([1, 2, 3, 4]));
  assert.deepEqual(Array.from(await c.stmRead(0x08000100, 4)), [1, 2, 3, 4]);
  await c.stmErase([0, 1]);
  assert.deepEqual(fake.requests.at(-1).payload, Uint8Array.from([2, 0, 0, 0, 1, 0]));
  await c.stmErase("mass");
  assert.deepEqual(fake.requests.at(-1).payload, Uint8Array.from([0xff, 0xff]));
  await assert.rejects(c.stmWrite(0x08000000, new Uint8Array(6)), RangeError);
  await assert.rejects(c.stmRead(0x08000000, 0), RangeError);
  await c.espReset();
  await c.stmRun();
  await c.baud(921600);
  assert.deepEqual(fake.requests.at(-1).payload, Uint8Array.from([0x00, 0x10, 0x0e, 0x00]));
  assert.equal(fake.baud, 921600);
});
