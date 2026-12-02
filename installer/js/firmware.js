// openrinse release files: firmware/manifest.json next to the page, or local build outputs (development)

import { crc32le, parseAppDesc, parseImage, parsePartitionTable, PARTITION_TABLE_OFFSET } from "./image.js";
import { sha256 } from "./identify.js";

export const Role = Object.freeze({
  BOOTLOADER: "esp32-bootloader",
  PARTITIONS: "esp32-partition-table",
  OTADATA: "esp32-otadata",
  APP: "esp32-app",
  STM32: "stm32",
  STUBBY: "stubby",
});

export const OFFSETS = Object.freeze({
  [Role.BOOTLOADER]: 0x1000,
  [Role.PARTITIONS]: PARTITION_TABLE_OFFSET,
  [Role.OTADATA]: 0x19000,
  [Role.APP]: 0x20000,
});

export const APP_PROJECT = "openrinse_esp32";

// STM32 image record: firmware/common/link/link_image.h
const STM32_RECORD_OFFSET = 0xc0;
const STM32_RECORD_MAGIC = 0x5249524f;
const STM32_RECORD_FORMAT = 1;
const STM32_RECORD_SIZE = 24;
const STM32_RECORD_LENGTH = STM32_RECORD_OFFSET + 16;
const STM32_RECORD_CRC = STM32_RECORD_OFFSET + 20;
const STM32_FLASH_SIZE = 0x10000;

const u32 = (b, o) => (b[o] | (b[o + 1] << 8) | (b[o + 2] << 16) | (b[o + 3] << 24)) >>> 0;

export function parseManifest(json) {
  if (json?.format !== 1 || !Array.isArray(json.files)) throw new Error("manifest: format 1 with files expected");
  const byRole = {};
  for (const f of json.files) {
    if (!Object.values(Role).includes(f.role)) throw new Error(`manifest: unknown role ${f.role}`);
    if (typeof f.name !== "string" || /[/\\]/.test(f.name) || !/^[0-9a-f]{64}$/.test(f.sha256))
      throw new Error(`manifest: bad entry for ${f.role}`);
    if (f.role in OFFSETS && f.offset !== OFFSETS[f.role])
      throw new Error(`manifest: ${f.role} offset ${f.offset}, expected ${OFFSETS[f.role]}`);
    byRole[f.role] = f;
  }
  const missing = Object.values(Role).filter((r) => !byRole[r]);
  if (missing.length) throw new Error(`manifest: missing ${missing.join(", ")}`);
  return { version: json.version ?? "", files: byRole };
}

export async function fetchRelease(base = "firmware/") {
  const response = await fetch(`${base}manifest.json`, { cache: "no-store" });
  if (!response.ok) throw new Error(`manifest.json: HTTP ${response.status}`);
  const manifest = parseManifest(await response.json());
  const files = {};
  for (const [role, entry] of Object.entries(manifest.files)) {
    const r = await fetch(base + entry.name, { cache: "no-store" });
    if (!r.ok) throw new Error(`${entry.name}: HTTP ${r.status}`);
    const data = new Uint8Array(await r.arrayBuffer());
    if ((await sha256(data)) !== entry.sha256) throw new Error(`${entry.name}: SHA-256 differs from the manifest`);
    files[role] = { name: entry.name, data, version: entry.version ?? "" };
  }
  return checkRelease({ version: manifest.version, files });
}

function isStm32Image(data) {
  return (
    data.length >= STM32_RECORD_OFFSET + STM32_RECORD_SIZE && u32(data, STM32_RECORD_OFFSET) === STM32_RECORD_MAGIC
  );
}

// CRC-32 as zlib crc32 over the image with the CRC field 0 (firmware/stm32/tools/image_record.py)
export function stm32ImageCrc(data) {
  const copy = data.slice();
  copy.fill(0, STM32_RECORD_CRC, STM32_RECORD_CRC + 4);
  return crc32le(0, copy);
}

export function checkStm32Image(data) {
  if (!isStm32Image(data)) throw new Error("STM32 image: no image record");
  if (data.length > STM32_FLASH_SIZE) throw new Error(`STM32 image: ${data.length} B, flash is 64 KB`);
  if (data[STM32_RECORD_OFFSET + 4] !== STM32_RECORD_FORMAT)
    throw new Error(`STM32 image: record format ${data[STM32_RECORD_OFFSET + 4]}`);
  if (u32(data, STM32_RECORD_LENGTH) !== data.length)
    throw new Error(`STM32 image: record length ${u32(data, STM32_RECORD_LENGTH)} B, file ${data.length} B`);
  if (u32(data, STM32_RECORD_CRC) !== stm32ImageCrc(data)) throw new Error("STM32 image: record CRC mismatch");
}

function contains(haystack, needle) {
  const first = needle[0];
  const last = haystack.length - needle.length;
  outer: for (let i = haystack.indexOf(first); i !== -1 && i <= last; i = haystack.indexOf(first, i + 1)) {
    for (let k = 1; k < needle.length; k++) if (haystack[i + k] !== needle[k]) continue outer;
    return true;
  }
  return false;
}

export function stm32ImageVersion(data) {
  const o = STM32_RECORD_OFFSET;
  return `${data[o + 5]}.${data[o + 6]}.${data[o + 7]}`;
}

// Local build outputs by file name and content: bootloader.bin, partition-table.bin, ota_data_initial.bin,
// stubby.bin, the STM32 image (image record at 0xc0) and the ESP32 app (any other ESP image)
export function classifyLocal(name, data) {
  if (name === "bootloader.bin") return Role.BOOTLOADER;
  if (name === "partition-table.bin") return Role.PARTITIONS;
  if (name === "ota_data_initial.bin") return Role.OTADATA;
  if (/stubby.*\.bin$/.test(name)) return Role.STUBBY;
  if (isStm32Image(data)) return Role.STM32;
  if (data[0] === 0xe9 && parseAppDesc(data)) return Role.APP;
  return null;
}

// files: [{ name, data }]; a subset is allowed (restore needs stubby only)
export function localRelease(list) {
  const files = {};
  for (const { name, data } of list) {
    const role = classifyLocal(name, data);
    if (!role) throw new Error(`${name}: not recognised`);
    files[role] = { name, data, version: "" };
  }
  return checkRelease({ version: "local", files });
}

// Consistency of the present release files with the fixed offsets
export function checkRelease(release) {
  const f = release.files;
  if (f[Role.PARTITIONS]) {
    const table = parsePartitionTable(f[Role.PARTITIONS].data, PARTITION_TABLE_OFFSET);
    const ota0 = table.entries.find((e) => e.label === "ota_0");
    const otadata = table.entries.find((e) => e.type === 1 && e.subtype === 0);
    if (ota0?.offset !== OFFSETS[Role.APP]) throw new Error("partition table: ota_0 not at the app offset");
    if (otadata?.offset !== OFFSETS[Role.OTADATA])
      throw new Error("partition table: otadata not at the OTA data offset");
  }
  for (const role of [Role.BOOTLOADER, Role.APP, Role.STUBBY]) if (f[role]) parseImage(f[role].data);
  if (f[Role.APP]) {
    const desc = parseAppDesc(f[Role.APP].data);
    if (desc?.projectName !== APP_PROJECT)
      throw new Error(`ESP32 app: project ${desc?.projectName ?? "unknown"}, expected ${APP_PROJECT}`);
    f[Role.APP].version ||= desc.version;
  }
  if (f[Role.STM32]) {
    checkStm32Image(f[Role.STM32].data);
    f[Role.STM32].version ||= stm32ImageVersion(f[Role.STM32].data);
  }
  // The app embeds the STM32 image for its updater (firmware/esp32/main/CMakeLists.txt, EMBED_FILES)
  if (f[Role.APP] && f[Role.STM32] && !contains(f[Role.APP].data, f[Role.STM32].data))
    throw new Error("STM32 image differs from the image embedded in the ESP32 app: files from different builds");
  return release;
}
