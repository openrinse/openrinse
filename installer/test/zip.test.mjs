import { test } from "node:test";
import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { mkdtempSync, readFileSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { unzip, zip } from "../js/zip.js";

const entries = [
  { name: "esp32-flash.bin", data: new Uint8Array(70000).fill(0xff) },
  { name: "session.json", data: new TextEncoder().encode('{"format":1}\n') },
  { name: "empty.bin", data: new Uint8Array(0) },
];

test("zip round trip", () => {
  const files = unzip(zip(entries));
  assert.deepEqual([...files.keys()], entries.map((e) => e.name));
  for (const e of entries) assert.deepEqual(files.get(e.name), e.data);
});

test("zip readable by python zipfile", (t) => {
  const dir = mkdtempSync(join(tmpdir(), "zip-"));
  const path = join(dir, "t.zip");
  writeFileSync(path, zip(entries, new Date(2026, 11, 3, 12, 0, 0)));
  let out;
  try {
    const script =
      "import sys,zipfile\n" +
      "z = zipfile.ZipFile(sys.argv[1])\n" +
      "assert z.testzip() is None\n" +
      "print(','.join(f'{i.filename}:{i.file_size}' for i in z.infolist()))\n";
    out = execFileSync("python3", ["-I", "-c", script, path]).toString().trim();
  } catch {
    t.skip("python3 not available");
    return;
  }
  assert.equal(out, "esp32-flash.bin:70000,session.json:13,empty.bin:0");
});

test("unzip reads a stored zip written by python, refuses compressed entries", (t) => {
  const dir = mkdtempSync(join(tmpdir(), "zip-"));
  const script =
    "import sys,zipfile\n" +
    "with zipfile.ZipFile(sys.argv[1]+'/s.zip','w',zipfile.ZIP_STORED) as z: z.writestr('d/a.bin', b'abc')\n" +
    "with zipfile.ZipFile(sys.argv[1]+'/c.zip','w',zipfile.ZIP_DEFLATED) as z: z.writestr('a.bin', b'a'*100)\n";
  try {
    execFileSync("python3", ["-I", "-c", script, dir]);
  } catch {
    t.skip("python3 not available");
    return;
  }
  const stored = unzip(new Uint8Array(readFileSync(join(dir, "s.zip"))));
  assert.deepEqual([...stored.get("a.bin")], [97, 98, 99]);
  assert.throws(() => unzip(new Uint8Array(readFileSync(join(dir, "c.zip")))), /compressed/);
});

test("unzip detects corruption", () => {
  const z = zip(entries);
  z[50] ^= 0xff;
  assert.throws(() => unzip(z), /CRC/);
  assert.throws(() => unzip(new Uint8Array(100)), /not a zip/);
});
