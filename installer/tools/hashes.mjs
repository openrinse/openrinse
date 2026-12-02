#!/usr/bin/env node
// supported.json entries from analysed dumps. Prints versions, lengths and hashes only.
//
// node tools/hashes.mjs [--note TEXT] [--stm32-version V] [--stm32-factory-version V] FILE...
//   ESP32 flash dump: entry for the app the bootloader starts; with --stm32-factory-version also an STM32
//   entry for the image in the stm32_factory partition
//   STM32 flash dump (64 KB): STM32 entry, version from --stm32-version
// Options apply to the files after them. STM32 length: data up to the last byte != 0xff, rounded up to 4 B.

import { readFileSync } from "node:fs";
import { webcrypto } from "node:crypto";
import { codeEnd } from "../js/identify.js";
import { parseAppDesc, parseImage, parsePartitionTable, selectBootPartition } from "../js/image.js";
import { toHex } from "../js/md5.js";

const STM32_FLASH = 0x10000;

async function sha256(data) {
  return toHex(new Uint8Array(await webcrypto.subtle.digest("SHA-256", data)));
}

async function stm32Entry(image, version, note) {
  const length = codeEnd(image);
  return { version, length, sha256: await sha256(image.subarray(0, length)), note };
}

async function esp32Entries(flash, opts) {
  const table = parsePartitionTable(flash);
  const boot = selectBootPartition(table.entries, flash);
  if (!boot.partition) throw new Error("no app partition");
  const { offset, size, label } = boot.partition;
  const image = parseImage(flash, offset, { limit: size });
  const desc = parseAppDesc(flash, offset);
  const out = {
    esp32: [{
      version: desc?.version ?? "",
      length: image.length,
      sha256: await sha256(flash.subarray(offset, offset + image.length)),
      note: opts.note ?? `${label}, built ${desc?.date} ${desc?.time}, IDF ${desc?.idfVersion}`,
    }],
    stm32: [],
  };
  const factory = table.entries.find((e) => e.label === "stm32_factory");
  if (factory && opts.stm32FactoryVersion) {
    const part = flash.subarray(factory.offset, factory.offset + factory.size);
    const note = `stm32_factory partition of ESP32 ${desc?.version}`;
    out.stm32.push(await stm32Entry(part, opts.stm32FactoryVersion, note));
  }
  return out;
}

async function main(args) {
  const opts = {};
  const result = { format: 1, esp32: [], stm32: [] };
  for (let i = 0; i < args.length; i++) {
    const a = args[i];
    if (a === "--note") opts.note = args[++i];
    else if (a === "--stm32-version") opts.stm32Version = args[++i];
    else if (a === "--stm32-factory-version") opts.stm32FactoryVersion = args[++i];
    else {
      const data = new Uint8Array(readFileSync(a));
      if (data.length === STM32_FLASH) {
        if (!opts.stm32Version) throw new Error(`${a}: STM32 dump needs --stm32-version`);
        result.stm32.push(await stm32Entry(data, opts.stm32Version, opts.note ?? "running image, STM32 flash dump"));
      } else {
        const e = await esp32Entries(data, opts);
        result.esp32.push(...e.esp32);
        result.stm32.push(...e.stm32);
      }
    }
  }
  const unique = (list) => list.filter((e, i) => list.findIndex((x) => x.sha256 === e.sha256) === i);
  result.esp32 = unique(result.esp32);
  result.stm32 = unique(result.stm32);
  process.stdout.write(JSON.stringify(result, null, 2) + "\n");
}

main(process.argv.slice(2)).catch((e) => {
  process.stderr.write(`hashes: ${e.message}\n`);
  process.exit(1);
});
