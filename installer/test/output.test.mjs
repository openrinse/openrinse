import { test } from "node:test";
import assert from "node:assert/strict";
import { Log, Session, readBackup, sessionName } from "../js/output.js";
import { unzip } from "../js/zip.js";

test("session folder name", () => {
  assert.equal(sessionName(new Date(2026, 11, 2, 9, 5, 7)), "openrinse-20261202-090507");
});

test("session archives private and share files separately", () => {
  const s = Session.create(new Date(2026, 0, 31, 23, 59, 0));
  assert.equal(s.name, "openrinse-20260131-235900");
  assert.equal(s.has("private"), false);
  s.write("private/stm32-flash.bin", Uint8Array.from([1, 2]));
  s.writeJson("private/session.json", { a: 1 });
  s.write("share/installer.log", "log\n");
  assert.equal(s.has("private"), true);
  const priv = s.archive("private");
  assert.equal(priv.name, "openrinse-20260131-235900-private.zip");
  const files = unzip(priv.data);
  assert.deepEqual([...files.keys()], ["stm32-flash.bin", "session.json"]);
  assert.deepEqual([...files.get("stm32-flash.bin")], [1, 2]);
  assert.deepEqual([...unzip(s.archive("share").data).keys()], ["installer.log"]);
});

test("restore input: zip or single files", () => {
  const s = Session.create();
  s.write("private/a.bin", Uint8Array.from([7]));
  const fromZip = readBackup([{ name: "x-private.zip", data: s.archive("private").data }]);
  assert.deepEqual([...fromZip.get("a.bin")], [7]);
  const fromFiles = readBackup([
    { name: "a.bin", data: Uint8Array.from([8]) },
    { name: "b.json", data: Uint8Array.from([9]) },
  ]);
  assert.deepEqual([...fromFiles.keys()], ["a.bin", "b.json"]);
});

test("share log leaves out private entries", () => {
  const log = new Log(() => {}, () => new Date("2026-12-02T10:00:00Z"));
  log.info("connected");
  log.info("MAC aa:bb:cc:dd:ee:ff", { private: true });
  log.error("failed");
  const text = log.shareText();
  assert.match(text, /info  connected/);
  assert.match(text, /error failed/);
  assert.doesNotMatch(text, /aa:bb/);
  assert.equal(log.entries.length, 3);
});
