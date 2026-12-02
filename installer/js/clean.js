// Cleaned ESP32 dump for unlisted versions: docs/installer.md, Output folder

import { DataSubtype, PartType, parsePartitionTable } from "./image.js";

export class CleanError extends Error {
  constructor(message) {
    super(message);
    this.name = "CleanError";
  }
}

export function partitionsToErase(entries) {
  return entries.filter(
    (e) => (e.type === PartType.DATA && e.subtype === DataSubtype.NVS) || e.label === "aws_credentials",
  );
}

// Returns { data, erased: [labels] }; throws CleanError if the table does not parse or an entry lies outside
// the dump
export function cleanEsp32(flash) {
  let table;
  try {
    table = parsePartitionTable(flash);
  } catch (e) {
    throw new CleanError(`cleaning failed: ${e.message}`);
  }
  const targets = partitionsToErase(table.entries);
  if (!targets.length) throw new CleanError("cleaning failed: no NVS partition in the table");
  for (const e of targets)
    if (e.offset + e.size > flash.length) throw new CleanError(`cleaning failed: ${e.label} outside the dump`);
  const data = flash.slice();
  for (const e of targets) data.fill(0xff, e.offset, e.offset + e.size);
  return { data, erased: targets.map((e) => e.label) };
}
