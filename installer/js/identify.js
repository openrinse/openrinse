// Identification of the stock images against supported.json

import {
  PartType,
  hex,
  parseAppDesc,
  parseImage,
  parsePartitionTable,
  selectBootPartition,
} from "./image.js";
import { toHex } from "./md5.js";

export async function sha256(data) {
  return toHex(new Uint8Array(await globalThis.crypto.subtle.digest("SHA-256", data)));
}

// Length of the data before the trailing 0xff fill, rounded up to 4 B
export function codeEnd(flash) {
  let i = flash.length;
  while (i > 0 && flash[i - 1] === 0xff) i--;
  return Math.min(flash.length, (i + 3) & ~3);
}

export function validateSupported(list) {
  if (list?.format !== 1 || !Array.isArray(list.esp32) || !Array.isArray(list.stm32))
    throw new Error("supported.json: format 1 with esp32 and stm32 lists expected");
  for (const e of [...list.esp32, ...list.stm32])
    if (typeof e.version !== "string" || !Number.isInteger(e.length) || !/^[0-9a-f]{64}$/.test(e.sha256))
      throw new Error(`supported.json: bad entry ${JSON.stringify(e)}`);
  return list;
}

async function describeApp(flash, part) {
  const app = { label: part.label, offset: hex(part.offset), size: hex(part.size) };
  try {
    const image = parseImage(flash, part.offset, { limit: part.size });
    const desc = parseAppDesc(flash, part.offset);
    app.length = image.length;
    app.sha256 = await sha256(flash.subarray(part.offset, part.offset + image.length));
    if (desc) Object.assign(app, desc);
  } catch (e) {
    app.empty = flash.subarray(part.offset, part.offset + 32).every((b) => b === 0xff);
    app.error = app.empty ? "erased" : e.message;
  }
  return app;
}

export async function identifyEsp32(flash, supported) {
  const result = { partitionTable: null, apps: [], running: null, match: null, openrinse: null };
  let table;
  try {
    table = parsePartitionTable(flash);
  } catch (e) {
    result.error = e.message;
    return result;
  }
  result.partitionTable = {
    md5: table.md5ok,
    entries: table.entries.map((e) => ({
      label: e.label,
      type: hex(e.type, 2),
      subtype: hex(e.subtype, 2),
      offset: hex(e.offset),
      size: hex(e.size),
    })),
  };
  for (const part of table.entries.filter((e) => e.type === PartType.APP))
    result.apps.push(await describeApp(flash, part));
  const boot = selectBootPartition(table.entries, flash);
  if (!boot.partition) {
    result.error = "no app partition";
    return result;
  }
  result.running = { label: boot.partition.label, reason: boot.reason };
  const app = result.apps.find((a) => a.label === boot.partition.label);
  result.match =
    supported.esp32.find((s) => app.sha256 && s.length === app.length && s.sha256 === app.sha256) ?? null;
  if (app.sha256 && app.projectName?.startsWith("openrinse")) result.openrinse = app.version ?? "";
  return result;
}

export async function identifyStm32(flash, supported) {
  const end = codeEnd(flash);
  const result = { codeEnd: hex(end), sha256: await sha256(flash.subarray(0, end)), match: null };
  for (const s of supported.stm32) {
    if (s.length > flash.length || !flash.subarray(s.length).every((b) => b === 0xff)) continue;
    if ((await sha256(flash.subarray(0, s.length))) === s.sha256) {
      result.match = s;
      break;
    }
  }
  return result;
}

// stm32Flash null: STM32 not read
export async function identify({ esp32Flash, stm32Flash, supported, boardRevision }) {
  const esp32 = await identifyEsp32(esp32Flash, supported);
  const stm32 = stm32Flash ? await identifyStm32(stm32Flash, supported) : { error: "not read", match: null };
  return {
    boardRevision,
    esp32,
    stm32,
    supported: Boolean(esp32.match && stm32.match),
    openrinse: esp32.openrinse,
  };
}
