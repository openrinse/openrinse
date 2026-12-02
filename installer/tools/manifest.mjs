#!/usr/bin/env node
// Release files for the page: copies the build outputs to OUT and writes OUT/manifest.json.
//
// node tools/manifest.mjs --version V --esp32-build DIR --stm32 FILE --stubby FILE --out DIR
//   DIR of the ESP32 build: bootloader/bootloader.bin, partition_table/partition-table.bin, ota_data_initial.bin,
//   and the app named in flasher_args.json

import { copyFileSync, mkdirSync, readFileSync, writeFileSync } from "node:fs";
import { basename, join } from "node:path";
import { createHash } from "node:crypto";
import { OFFSETS, Role, checkRelease, parseManifest } from "../js/firmware.js";

function args(argv) {
  const out = {};
  for (let i = 0; i < argv.length; i += 2) out[argv[i].replace(/^--/, "")] = argv[i + 1];
  for (const k of ["version", "esp32-build", "stm32", "stubby", "out"]) if (!out[k]) throw new Error(`--${k} missing`);
  return out;
}

function main() {
  const a = args(process.argv.slice(2));
  const flasher = JSON.parse(readFileSync(join(a["esp32-build"], "flasher_args.json")));
  const sources = {
    [Role.BOOTLOADER]: join(a["esp32-build"], flasher.bootloader.file),
    [Role.PARTITIONS]: join(a["esp32-build"], flasher["partition-table"].file),
    [Role.OTADATA]: join(a["esp32-build"], flasher.otadata.file),
    [Role.APP]: join(a["esp32-build"], flasher.app.file),
    [Role.STM32]: a.stm32,
    [Role.STUBBY]: a.stubby,
  };
  const names = { [Role.STM32]: "openrinse_stm32.bin", [Role.STUBBY]: "stubby.bin" };
  mkdirSync(a.out, { recursive: true });
  const files = {};
  const entries = [];
  for (const [role, src] of Object.entries(sources)) {
    const data = new Uint8Array(readFileSync(src));
    const name = names[role] ?? basename(src);
    files[role] = { name, data, version: "" };
    copyFileSync(src, join(a.out, name));
    const entry = { role, name, size: data.length, sha256: createHash("sha256").update(data).digest("hex") };
    if (role in OFFSETS) entry.offset = OFFSETS[role];
    entries.push(entry);
  }
  const release = checkRelease({ version: a.version, files });
  for (const e of entries) if (release.files[e.role].version) e.version = release.files[e.role].version;
  const manifest = { format: 1, version: a.version, files: entries };
  parseManifest(manifest);
  writeFileSync(join(a.out, "manifest.json"), JSON.stringify(manifest, null, 2) + "\n");
}

try {
  main();
} catch (e) {
  process.stderr.write(`manifest: ${e.message}\n`);
  process.exit(1);
}
