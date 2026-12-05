#!/usr/bin/env node
// Writes DIR/manifest.json for the page from the release assets in DIR.
//
// node tools/manifest.mjs --version V --dir DIR

import { readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { createHash } from "node:crypto";
import { OFFSETS, Role, checkRelease, parseManifest } from "../js/firmware.js";

// Release asset names (.github/workflows/release.yml)
const NAMES = Object.freeze({
  [Role.BOOTLOADER]: "bootloader.bin",
  [Role.PARTITIONS]: "partition-table.bin",
  [Role.OTADATA]: "ota_data_initial.bin",
  [Role.APP]: "openrinse_esp32.bin",
  [Role.STM32]: "openrinse_stm32.bin",
  [Role.STUBBY]: "stubby.bin",
});

function args(argv) {
  const out = {};
  for (let i = 0; i < argv.length; i += 2) out[argv[i].replace(/^--/, "")] = argv[i + 1];
  for (const k of ["version", "dir"]) if (!out[k]) throw new Error(`--${k} missing`);
  return out;
}

function main() {
  const a = args(process.argv.slice(2));
  const files = {};
  const entries = [];
  for (const [role, name] of Object.entries(NAMES)) {
    const data = new Uint8Array(readFileSync(join(a.dir, name)));
    files[role] = { name, data, version: "" };
    const entry = { role, name, size: data.length, sha256: createHash("sha256").update(data).digest("hex") };
    if (role in OFFSETS) entry.offset = OFFSETS[role];
    entries.push(entry);
  }
  const release = checkRelease({ version: a.version, files });
  for (const e of entries) if (release.files[e.role].version) e.version = release.files[e.role].version;
  const manifest = { format: 1, version: a.version, files: entries };
  parseManifest(manifest);
  writeFileSync(join(a.dir, "manifest.json"), JSON.stringify(manifest, null, 2) + "\n");
}

try {
  main();
} catch (e) {
  process.stderr.write(`manifest: ${e.message}\n`);
  process.exit(1);
}
