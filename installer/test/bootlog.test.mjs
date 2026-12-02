import { test } from "node:test";
import assert from "node:assert/strict";
import { BootCheck, WATCH_MS } from "../js/bootlog.js";

test("app version, link up, 60 s without automatic update: pass", () => {
  const c = new BootCheck("0.5.0");
  c.line("rst:0x1 (POWERON_RESET),boot:0x13 (SPI_FAST_FLASH_BOOT)", 0);
  c.line("\x1b[0;32mI (312) app_init: App version:      0.5.0\x1b[0m", 1000);
  c.line("I (900) link_master: link up", 2000);
  assert.equal(c.done(1000 + WATCH_MS - 1), false);
  assert.equal(c.done(1000 + WATCH_MS), true);
  assert.deepEqual(c.result(), { ok: true, problems: [] });
});

test("wrong version, no link, automatic update: fail", () => {
  const c = new BootCheck("0.5.0");
  c.line("I (312) cpu_start: App version:      c414ad075", 0);
  c.line("I (5000) stm32_update: automatic update 1 started", 5000);
  assert.equal(c.done(5000), true);
  const r = c.result();
  assert.equal(r.ok, false);
  assert.equal(r.problems.length, 3);
});

test("no boot log: not done, fails", () => {
  const c = new BootCheck("0.5.0");
  assert.equal(c.done(1e9), false);
  assert.match(c.result().problems[0], /no app version/);
});
