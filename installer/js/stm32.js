// STM32F030R8 flash and option bytes through stubby (AN3155 commands executed by stubby)

export const FLASH_BASE = 0x08000000;
export const FLASH_SIZE = 0x10000;
export const PAGE_SIZE = 0x400;
export const BLOCK = 256;
export const OPTIONS_ADDR = 0x1ffff800;
export const OPTIONS_LEN = 16;
export const PRODUCT_ID = 0x440;

// RDP level 0, USER 0xff, DATA0/1 0xff, no write protection: state as shipped (docs/hardware.md)
export const DEFAULT_OPTIONS = Uint8Array.from([
  0xaa, 0x55, 0xff, 0x00, 0xff, 0x00, 0xff, 0x00, 0xff, 0x00, 0xff, 0x00, 0xff, 0x00, 0xff, 0x00,
]);

// As shipped, but USER 0xfe: nWDG_SW = 0, IWDG started in hardware at reset (docs/firmware-design.md)
export const OPENRINSE_OPTIONS = Uint8Array.from([
  0xaa, 0x55, 0xfe, 0x01, 0xff, 0x00, 0xff, 0x00, 0xff, 0x00, 0xff, 0x00, 0xff, 0x00, 0xff, 0x00,
]);

const AN3155 = Object.freeze({ READ: 0x11, WRITE: 0x31, EXT_ERASE: 0x44 });

export function checkBootloader(info) {
  const missing = Object.entries(AN3155)
    .filter(([, c]) => !info.commands.includes(c))
    .map(([n]) => n);
  if (info.productId !== PRODUCT_ID)
    throw new Error(`STM32 product id 0x${info.productId.toString(16)}, expected 0x${PRODUCT_ID.toString(16)}`);
  if (missing.length) throw new Error(`STM32 bootloader lacks ${missing.join(", ")}`);
}

export async function readMemory(client, address, length, onProgress = () => {}) {
  const out = new Uint8Array(length);
  for (let off = 0; off < length; off += BLOCK) {
    const n = Math.min(BLOCK, length - off);
    out.set(await client.stmRead(address + off, n), off);
    await onProgress(off + n, length);
  }
  return out;
}

export function readFlash(client, onProgress) {
  return readMemory(client, FLASH_BASE, FLASH_SIZE, onProgress);
}

export function readOptions(client) {
  return readMemory(client, OPTIONS_ADDR, OPTIONS_LEN);
}

// Blocks of 256 B, last block padded with 0xff to a multiple of 4 B. The first block (vector table, image record)
// is written last, after all other blocks are verified, as in the firmware updater (stm32_update.c): an
// interrupted write leaves erased vectors and the ROM bootloader stays reachable.
export function planWrite(image) {
  if (!image.length || image.length > FLASH_SIZE) throw new RangeError(`STM32 image size ${image.length} B`);
  const blocks = [];
  for (let off = 0; off < image.length; off += BLOCK) {
    const n = Math.min(BLOCK, image.length - off);
    const data = new Uint8Array((n + 3) & ~3).fill(0xff);
    data.set(image.subarray(off, off + n));
    blocks.push({ address: FLASH_BASE + off, data });
  }
  const pages = Array.from({ length: Math.ceil(image.length / PAGE_SIZE) }, (_, i) => i);
  return { pages, body: blocks.slice(1), vectors: blocks[0] };
}

async function verifyBlock(client, block) {
  const back = await client.stmRead(block.address, block.data.length);
  if (!back.every((b, i) => b === block.data[i]))
    throw new Error(`STM32 verify mismatch at 0x${block.address.toString(16)}`);
}

// erasePages: pages to erase; defaults to the pages the image covers. onProgress may be async: one stubby
// request at a time
export async function writeImage(client, image, { erasePages, onProgress = () => {} } = {}) {
  const plan = planWrite(image);
  const steps = 2 * (plan.body.length + 1);
  let done = 0;
  const step = (what) => onProgress(what, ++done, steps);
  await client.stmErase(erasePages ?? plan.pages);
  for (const b of plan.body) {
    await client.stmWrite(b.address, b.data);
    await step("write");
  }
  for (const b of plan.body) {
    await verifyBlock(client, b);
    await step("verify");
  }
  await client.stmWrite(plan.vectors.address, plan.vectors.data);
  await step("write");
  await verifyBlock(client, plan.vectors);
  await step("verify");
}

export function allPages() {
  return Array.from({ length: FLASH_SIZE / PAGE_SIZE }, (_, i) => i);
}

export function optionsValid(bytes) {
  if (bytes.length !== OPTIONS_LEN) return false;
  for (let i = 0; i < OPTIONS_LEN; i += 2) if ((bytes[i] ^ bytes[i + 1]) !== 0xff) return false;
  return true;
}

const RDP_LEVEL0 = 0xaa;
const WRP_BYTES = [8, 10, 12, 14];

// Option bytes allowed as a write target: consistent pairs and RDP level 0. Level 1 blocks the bootloader read
// and write commands, level 2 is permanent (RM0360, option bytes).
export function optionsProblem(bytes) {
  if (!optionsValid(bytes)) return "value/complement pairs inconsistent";
  if (bytes[0] !== RDP_LEVEL0) return `read protection active (RDP 0x${bytes[0].toString(16)})`;
  return null;
}

// Install preflight on the current option bytes, before the ESP32 is erased
export function checkWritable(current) {
  const problem = optionsProblem(current);
  if (problem) throw new Error(`STM32 option bytes: ${problem}`);
  if (WRP_BYTES.some((i) => current[i] !== 0xff)) throw new Error("STM32 option bytes: write protection active");
}

// Writes the option bytes only if they differ; stubby resets the STM32 and re-syncs after a write
export async function ensureOptions(client, wanted) {
  const problem = optionsProblem(wanted);
  if (problem) throw new Error(`option bytes not written: ${problem}`);
  const current = await readOptions(client);
  if (current.every((b, i) => b === wanted[i])) return false;
  await client.stmOptions(wanted);
  const back = await readOptions(client);
  if (!back.every((b, i) => b === wanted[i])) throw new Error("option bytes: verify mismatch");
  return true;
}
