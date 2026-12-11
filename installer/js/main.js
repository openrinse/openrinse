// Flow and UI state

import * as esptool from "../vendor/esptool-js/bundle.js";
import { BootCheck } from "./bootlog.js";
import { CleanError, cleanEsp32 } from "./clean.js";
import { Esp, ROM_BAUD } from "./esp.js";
import { OFFSETS, Role, fetchRelease, localRelease } from "./firmware.js";
import { flashErase, flashInfo, flashMd5, flashRead, flashWrite } from "./flash.js";
import { codeEnd, identify, sha256, validateSupported } from "./identify.js";
import { md5Hex, toHex } from "./md5.js";
import { Log, Session, readBackup } from "./output.js";
import { Panel } from "./panel-text.js";
import { SerialLink, requestPort, serialSupported } from "./serial.js";
import * as stm32 from "./stm32.js";
import { NO_PROGRESS, StubbyClient, Style } from "./stubby.js";

const $ = (id) => document.getElementById(id);
const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
const MB = 1024 * 1024;

const state = {
  mode: "install",
  session: null,
  privateSaved: false,
  release: null,
  supported: null,
  serial: null,
  esp: null,
  stubby: null,
  where: "none", // none | rom | stubby | app
  stubbyBaud: ROM_BAUD,
  chip: null,
  stubbyVersion: "",
  backup: null,
  identity: null,
  installed: false,
  restore: null,
  busy: false,
};

const log = new Log((e) => {
  const line = document.createElement("span");
  line.className = e.level;
  line.textContent = `${e.time.slice(11, 19)} ${e.text}\n`;
  const pre = $("log");
  pre.append(line);
  pre.scrollTop = pre.scrollHeight;
});

// ---- Estimates ----

const STUBBY_START_S = 3;
const STM32_BACKUP_S = 20;
const STM32_WRITE_S = 45;
// Rig, 2026-12-04, 16 MB flash (id c8 40 18) through stubby: erase 24 s (64 KB blocks, 10 MB of them erased
// before), MD5 9 s. Erase rate below: 0.15 s per programmed block.
const ESP32_ERASE_BPS = 400 * 1024;
const ESP32_MD5_BPS = 1800 * 1024;
const ESP32_BAUD_SWITCH_S = 1;
const COMPRESSED = 0.7;
const SECTOR = 4096;

function serialSeconds(bytes, baud) {
  return (bytes * 10 * 1.15) / baud;
}

function duration(seconds) {
  if (seconds < 90) return `about ${Math.max(5, Math.round(seconds / 5) * 5)} s`;
  return `about ${Math.round(seconds / 60)} min`;
}

// Chosen rate; while stubby runs, the rate it runs at
const baud = () => (state.where === "stubby" ? state.stubbyBaud : Number($("baud").value));
const flashSize = () => state.chip?.flashSize ?? 16 * MB;
// 0 while stubby runs: no RAM download
const stubbySeconds = () =>
  state.where === "stubby"
    ? 0
    : STUBBY_START_S +
      serialSeconds(state.release?.files[Role.STUBBY]?.data.length ?? 0x20000, ROM_BAUD) +
      (baud() === ROM_BAUD ? 0 : ESP32_BAUD_SWITCH_S);
// Upper limit: erased sectors are not transferred
const esp32BackupSeconds = () => serialSeconds(flashSize(), baud()) + (2 * flashSize()) / ESP32_MD5_BPS;

function esp32InstallSeconds() {
  const bytes = [Role.BOOTLOADER, Role.PARTITIONS, Role.OTADATA, Role.APP]
    .map((r) => state.release?.files[r]?.data.length ?? 0)
    .reduce((a, b) => a + b, 0);
  return (flashSize() + bytes) / ESP32_ERASE_BPS + serialSeconds(bytes * COMPRESSED, baud());
}

function esp32RestoreSeconds(image) {
  let used = 0;
  for (let o = 0; o < image.length; o += SECTOR)
    if (!image.subarray(o, o + SECTOR).every((b) => b === 0xff)) used += SECTOR;
  return (
    serialSeconds(used * COMPRESSED, baud()) + image.length / ESP32_ERASE_BPS + image.length / ESP32_MD5_BPS
  );
}

// ---- UI helpers ----

function status(id, text, level = "") {
  const el = $(id);
  el.textContent = text;
  el.className = `status ${level}`;
}

function progress(id) {
  const bar = $(id);
  return (done, total) => {
    bar.max = total;
    bar.value = done;
  };
}

function substep(id, cls) {
  const el = $(id);
  el.classList.remove("running", "done", "failed");
  if (cls) el.classList.add(cls);
}

function refresh() {
  const install = state.mode === "install";
  for (const s of document.querySelectorAll("section[data-mode]")) s.hidden = s.dataset.mode !== state.mode;
  $("output-hint").hidden = !install;
  $("restore-input").hidden = install;
  $("local-files").hidden = $("firmware-source").querySelector("input[name=source]:checked").value !== "local";

  const prepared = releaseComplete() && (install ? state.supported && boardRevision() : state.restore);
  $("connect").disabled = state.busy || !prepared;
  $("baud").disabled = state.busy || state.where === "stubby";
  const connected = state.where === "rom" || state.where === "stubby";
  $("backup").disabled = state.busy || !install || !connected;
  const basis = installBasis();
  const force = install && connected && (basis === "unlisted" || basis === "none");
  $("force-box").hidden = !force;
  $("force-unlisted").hidden = basis !== "unlisted";
  $("force-no-backup").hidden = basis !== "none";
  if (!force) $("install-force").checked = false;
  $("install-force").disabled = state.busy || !force || !connected;
  const saved = basis === "none" || state.privateSaved;
  $("save-first").hidden = saved || !install || !connected;
  $("no-stm32").hidden = basis !== "partial" || !install;
  $("install").disabled =
    state.busy || !connected || !saved || basis === "partial" || (force && !$("install-force").checked);
  $("save-private").disabled = state.busy || !state.session?.has("private");
  $("save-share").disabled = state.busy || !state.session?.has("share");
  $("boot-check").disabled = state.busy || !state.installed;
  const foreign = !install && macMismatch();
  $("mac-box").hidden = !foreign;
  if (foreign)
    $("mac-detail").textContent = `Backup: ESP32 MAC ${state.restore.session.mac}. Connected: ${state.chip.mac}.`;
  if (!foreign) $("restore-force").checked = false;
  $("restore-force").disabled = state.busy || !foreign || !connected;
  $("restore").disabled = state.busy || !state.restore || !connected || (foreign && !$("restore-force").checked);

  document.querySelector("#sub-stubby .eta").textContent = duration(stubbySeconds());
  document.querySelector("#sub-stm32 .eta").textContent = duration(STM32_BACKUP_S);
  document.querySelector("#sub-esp32 .eta").textContent =
    `${duration(esp32BackupSeconds())} at ${baud()} Bd (worst case, usually much faster)`;
  $("install-eta").textContent = `Duration: ${duration(stubbySeconds() + esp32InstallSeconds() + STM32_WRITE_S)}.`;
  if (state.restore)
    $("restore-eta").textContent =
      `Duration: ${duration(stubbySeconds() + STM32_WRITE_S + esp32RestoreSeconds(state.restore.esp32))}.`;
}

function releaseComplete() {
  const needed = state.mode === "install" ? Object.values(Role) : [Role.STUBBY];
  return Boolean(state.release && needed.every((r) => state.release.files[r]));
}

// listed: stock versions listed; openrinse: reinstall; unlisted: backup without a listed match; partial: STM32
// not reached, no install; none: no backup of the connected ESP32 in this session
function installBasis() {
  const id = state.identity;
  if (!id || !state.chip || state.backup?.mac !== state.chip.mac) return "none";
  if (!state.backup.stm32) return "partial";
  if (id.supported) return "listed";
  return id.openrinse !== null && id.openrinse !== undefined ? "openrinse" : "unlisted";
}

function macMismatch() {
  return Boolean(state.restore && state.chip && state.restore.session.mac !== state.chip.mac);
}

function boardRevision() {
  return $("board-revision").value.trim();
}

function saveShareLog() {
  if (state.session) state.session.write("share/installer.log", log.shareText());
}

function download(part) {
  saveShareLog();
  const { name, data } = state.session.archive(part);
  const url = URL.createObjectURL(new Blob([data], { type: "application/zip" }));
  const a = document.createElement("a");
  a.href = url;
  a.download = name;
  a.click();
  setTimeout(() => URL.revokeObjectURL(url), 60000);
  log.info(`saved ${name}`, { private: part === "private" });
  if (part === "private") state.privateSaved = true;
  refresh();
}

async function run(statusId, fn) {
  state.busy = true;
  refresh();
  try {
    await fn();
  } catch (e) {
    for (const li of document.querySelectorAll(".substeps li.running")) substep(li.id, "failed");
    log.error(e.message ?? String(e));
    status(statusId, `Failed: ${e.message ?? e}. Repeat from step 2 after switching the machine off and on.`, "error");
    await errorScreen(e);
    state.where = "none";
    saveShareLog();
  } finally {
    state.busy = false;
    refresh();
  }
}

// ---- Mode transitions ----

async function screen(text, { style = Style.NORMAL, progress = NO_PROGRESS } = {}) {
  try {
    await state.stubby.screen(text, { style, progress });
  } catch (e) {
    log.warn(`screen: ${e.message}`);
  }
}

async function errorScreen(e) {
  if (state.where !== "stubby" || !state.stubby) return;
  const text = String(e.message ?? e).replace(/\s+/g, " ").slice(0, 60);
  await screen(Panel.error(text), { style: Style.ERROR });
}

function screenProgress(heading, every = 5) {
  let last = -every;
  return async (done, total) => {
    const pct = Math.floor((100 * done) / total);
    if (pct - last < every && pct < 100) return;
    last = pct;
    await screen(heading, { progress: pct });
  };
}

async function connect() {
  const port = await requestPort();
  if (state.serial) await state.serial.close().catch(() => {});
  state.serial = new SerialLink(port, esptool.Transport);
  state.esp = new Esp(esptool, state.serial, (t) => log.info(t));
  state.where = "none";
  $("restore-force").checked = false;
  const info = await state.esp.connectRom();
  const size = await state.esp.flashSize();
  state.chip = { ...info, flashSize: size };
  state.where = "rom";
  if (state.backup && state.backup.mac !== info.mac) {
    state.backup = null;
    state.identity = null;
    state.session = null;
    state.privateSaved = false;
    state.installed = false;
    $("identify-result").replaceChildren();
    log.warn("connected ESP32 differs from the backed-up one: backup and identification of this session dropped");
  } else if (state.backup) {
    log.info("same ESP32 as the backup of this session: identification kept");
  }
  await state.esp.backlightOn();
  log.info(`${info.chip}, flash ${size / MB} MB`);
  log.info(`MAC ${info.mac}`, { private: true });
  status("connect-status", `Connected: ${info.chip}, flash ${size / MB} MB.`, "ok");
}

// stubby stays loaded until the next ESP32 reset: one RAM download per session
async function startStubby(text, statusId, bar) {
  if (state.where === "stubby") {
    await screen(text);
    return;
  }
  const image = state.release.files[Role.STUBBY].data;
  log.info(`stubby: RAM download, ${image.length} B`);
  status(statusId, `stubby: RAM download (${duration(stubbySeconds())}).`);
  await state.esp.loadRam(image, bar);
  state.where = "unknown";
  state.stubby = new StubbyClient(state.serial, { log: (t) => log.info(t) });
  const ready = await state.stubby.waitReady();
  state.stubbyVersion = ready.version;
  const rate = baud();
  state.stubbyBaud = ROM_BAUD;
  state.where = "stubby";
  log.info(`stubby ${ready.version} running, protocol ${ready.protocol}`);
  if (rate !== ROM_BAUD) await stubbyBaud(rate);
  await screen(text);
}

// stubby keeps the new rate after two valid frames; without them it returns to 115200 after BAUD_REVERT_MS.
// The second HELLO is sent only if the first was answered: both directions work at the new rate.
const BAUD_REVERT_MS = 3000;

async function stubbyBaud(rate) {
  await state.stubby.baud(rate);
  const changed = Date.now();
  await sleep(50);
  await state.serial.setBaud(rate);
  try {
    await state.stubby.hello();
    await state.stubby.hello();
    state.stubbyBaud = rate;
    log.info(`stubby at ${rate} Bd`);
  } catch (e) {
    log.warn(`stubby: no answer at ${rate} Bd (${e.message}), continuing at ${ROM_BAUD} Bd`);
    await state.serial.setBaud(ROM_BAUD);
    await sleep(Math.max(0, changed + BAUD_REVERT_MS + 500 - Date.now()));
    state.serial.discardInput();
    await state.stubby.hello();
  }
}

async function checkFlash() {
  const info = await flashInfo(state.stubby);
  log.info(`ESP32 flash id 0x${info.id.toString(16)}`);
  if (info.size !== state.chip.flashSize)
    throw new Error(`flash size ${info.size / MB} MB from stubby, ${state.chip.flashSize / MB} MB from the ROM`);
}

async function verifyFlash(address, data) {
  const remote = toHex(await flashMd5(state.stubby, address, data.length));
  const local = md5Hex(data);
  if (remote !== local) throw new Error(`MD5 mismatch at 0x${address.toString(16)}: flash ${remote}, data ${local}`);
}

async function enterStm32() {
  const info = await state.stubby.stmEnter();
  stm32.checkBootloader(info);
  const version = `${info.bootloader >> 4}.${info.bootloader & 0xf}`;
  log.info(`STM32 bootloader ${version}, product id 0x${info.productId.toString(16)}`);
  return { bootloader: version, productId: `0x${info.productId.toString(16)}`, commands: info.commands };
}

// ---- Steps ----

async function fileRecord(data) {
  return { size: data.length, sha256: await sha256(data), md5: md5Hex(data) };
}

async function backup() {
  const bar = progress("backup-progress");
  state.identity = null;
  state.backup = null;
  state.installed = false;
  state.session = Session.create();
  state.privateSaved = false;
  log.info(`session ${state.session.name}`);

  substep("sub-stubby", "running");
  await startStubby(Panel.stm32Backup(duration(STM32_BACKUP_S)), "backup-status", bar);
  substep("sub-stubby", "done");

  substep("sub-stm32", "running");
  status("backup-status", "STM32 backup.");
  const stm = await backupStm32(bar);
  const { boot, options, flash: stmFlash } = stm;
  if (stmFlash) {
    state.session.write("private/stm32-flash.bin", stmFlash);
    state.session.write("private/stm32-options.bin", options);
  }
  substep("sub-stm32", stmFlash ? "done" : "failed");

  substep("sub-esp32", "running");
  status("backup-status", "ESP32 backup.");
  await checkFlash();
  await screen(Panel.esp32Backup, { progress: 0 });
  const read = await flashRead(state.stubby, 0, state.chip.flashSize, { onProgress: bar, bar: [0, 95] });
  const espFlash = read.data;
  log.info(`ESP32 flash read: ${read.stats.data} B transferred, ${read.stats.erased} B erased`);
  status("backup-status", "ESP32 backup: MD5 verify.");
  await screen(Panel.esp32Verify, { progress: 95 });
  await verifyFlash(0, espFlash);
  log.info("ESP32 flash MD5 verified");
  state.session.write("private/esp32-flash.bin", espFlash);
  state.backup = { esp32: espFlash, stm32: stmFlash, options, mac: state.chip.mac };
  state.session.writeJson("private/session.json", {
    format: 1,
    created: new Date().toISOString(),
    boardRevision: boardRevision(),
    chip: state.chip.chip,
    mac: state.chip.mac,
    flashSize: state.chip.flashSize,
    stm32Bootloader: boot,
    stm32Error: stm.error,
    stubby: state.stubbyVersion,
    files: {
      "esp32-flash.bin": await fileRecord(espFlash),
      ...(stmFlash && {
        "stm32-flash.bin": await fileRecord(stmFlash),
        "stm32-options.bin": await fileRecord(options),
      }),
    },
  });
  substep("sub-esp32", "done");

  substep("sub-identify", "running");
  const result = await identify({
    esp32Flash: espFlash,
    stm32Flash: stmFlash,
    supported: state.supported,
    boardRevision: boardRevision(),
  });
  if (stmFlash) result.stm32.bootloader = boot;
  else result.stm32.error = stm.error;
  state.identity = result;
  state.session.writeJson("share/identify.json", result);
  if (!result.supported && result.openrinse === null) await writeShareDumps(espFlash, stmFlash);
  renderIdentity(result);
  substep("sub-identify", "done");

  const basis = installBasis();
  const screenText = {
    listed: Panel.backupListed,
    openrinse: Panel.backupOpenrinse(result.openrinse),
    unlisted: Panel.backupUnlisted,
    partial: Panel.backupPartial,
  };
  await screen(screenText[basis]);
  saveShareLog();
  const statusText = {
    listed: "Backup done. Stock versions are listed. Save the private backup, then install.",
    openrinse: `Backup done. openrinse ${result.openrinse} found. Save the private backup, then reinstall.`,
    unlisted:
      "Backup done. Stock version not listed. Save both files and send the share file to the openrinse project. " +
      "Install only with the override in step 7.",
    partial:
      `ESP32 backup done, STM32 backup failed: ${stm.error}. Save both files and send the share file to the ` +
      "openrinse project. Install is not yet possible on this board.",
  };
  status("backup-status", statusText[basis], basis === "listed" || basis === "openrinse" ? "ok" : "warn");
}

// A board without STM32 bootloader access still gets its ESP32 backup: error set, no flash
async function backupStm32(bar) {
  try {
    const boot = await enterStm32();
    const options = await stm32.readOptions(state.stubby);
    if (!stm32.optionsValid(options)) log.warn("STM32 option bytes: value/complement pairs inconsistent");
    const shown = screenProgress(Panel.stm32BackupProgress);
    const flash = await stm32.readFlash(state.stubby, async (d, t) => {
      bar(d, t);
      await shown(d, t);
    });
    await state.stubby.stmRun();
    return { boot, options, flash, error: null };
  } catch (e) {
    const error = String(e.message ?? e);
    log.error(`STM32 backup failed: ${error}. Continuing with the ESP32 backup`);
    await state.stubby.stmRun().catch((r) => log.warn(`STM_RUN: ${r.message}`));
    return { boot: null, options: null, flash: null, error };
  }
}

async function writeShareDumps(espFlash, stmFlash) {
  try {
    const cleaned = cleanEsp32(espFlash);
    state.session.write("share/esp32-flash-clean.bin", cleaned.data);
    log.info(`cleaned ESP32 dump: erased ${cleaned.erased.join(", ")}`);
  } catch (e) {
    if (!(e instanceof CleanError)) throw e;
    log.warn(`${e.message}. The private dump must not be shared.`);
  }
  if (stmFlash) state.session.write("share/stm32-flash.bin", stmFlash.subarray(0, codeEnd(stmFlash)));
}

function renderIdentity(r) {
  const out = $("identify-result");
  out.replaceChildren();
  const table = document.createElement("table");
  const row = (...cells) => {
    const tr = table.insertRow();
    for (const c of cells) tr.insertCell().textContent = c;
  };
  row("Item", "Found", "Listed");
  const running = r.esp32.apps.find((a) => a.label === r.esp32.running?.label);
  row(
    "ESP32 running app",
    running ? `${running.label}: ${running.version ?? running.error}` : (r.esp32.error ?? "-"),
    r.esp32.match ? `yes (${r.esp32.match.version})` : "no",
  );
  for (const a of r.esp32.apps.filter((x) => x !== running)) row(`ESP32 ${a.label}`, a.version ?? a.error, "");
  row(
    "STM32 image",
    r.stm32.error ?? `data up to ${r.stm32.codeEnd}, SHA-256 ${r.stm32.sha256.slice(0, 16)}...`,
    r.stm32.match ? `yes (${r.stm32.match.version})` : "no",
  );
  out.append(table);
  const listed = (m) => m?.version ?? "not listed";
  log.info(`identify: ESP32 ${listed(r.esp32.match)}, STM32 ${r.stm32.error ?? listed(r.stm32.match)}`);
}

const ERASE_BAR = 30;

const FORCE_LOG = {
  unlisted: "install on an unlisted stock version, confirmed by the user",
  none: "install without a backup of this ESP32 in this session, confirmed by the user",
};

async function install(force) {
  const bar = progress("install-progress");
  const f = state.release.files;
  const basis = installBasis();
  if (basis === "partial") throw new Error("STM32 not reachable");
  if (FORCE_LOG[basis]) {
    if (!force) throw new Error(basis === "none" ? "no backup in this session" : "stock version not listed");
    log.warn(FORCE_LOG[basis]);
  } else if (basis === "openrinse") {
    log.info(`reinstall over openrinse ${state.identity.openrinse}`);
  }
  if (!state.session) {
    state.session = Session.create();
    log.info(`session ${state.session.name}`);
  }
  log.info(`install: openrinse ${state.release.version}, app ${f[Role.APP].version}, STM32 ${f[Role.STM32].version}`);

  await startStubby(Panel.installCheck, "install-status", bar);
  status("install-status", "STM32 check: bootloader, option bytes.");
  await enterStm32();
  const options = await stm32.readOptions(state.stubby).catch((e) => {
    throw new Error(`STM32 option bytes not readable, read protection likely (${e.message})`);
  });
  stm32.checkWritable(options);
  await state.stubby.stmRun();
  log.info("STM32 check passed: no read or write protection");

  const espEta = duration(esp32InstallSeconds());
  await checkFlash();
  status("install-status", `ESP32: erasing flash (ESP32 install ${espEta}).`);
  await screen(Panel.installErase(espEta), { progress: 0 });
  await flashErase(state.stubby, 0, state.chip.flashSize, { onProgress: bar, bar: [0, ERASE_BAR] });
  status("install-status", "ESP32: writing and verifying.");
  await screen(Panel.installWrite(espEta), { progress: ERASE_BAR });
  const roles = [Role.BOOTLOADER, Role.PARTITIONS, Role.OTADATA, Role.APP];
  const total = roles.reduce((n, r) => n + f[r].data.length, 0);
  const barAt = (bytes) => ERASE_BAR + Math.floor(((100 - ERASE_BAR) * bytes) / total);
  let done = 0;
  for (const r of roles) {
    const before = done;
    await flashWrite(state.stubby, OFFSETS[r], f[r].data, {
      onProgress: (d) => bar(before + d, total),
      bar: [barAt(before), barAt(before + f[r].data.length)],
    });
    done += f[r].data.length;
  }
  log.info("ESP32 written, MD5 verified");

  await screen(Panel.installStm32(duration(STM32_WRITE_S)));
  status("install-status", "STM32: erase, write, verify.");
  await enterStm32();
  const shown = screenProgress(Panel.installStm32Progress);
  await stm32.writeImage(state.stubby, f[Role.STM32].data, {
    erasePages: stm32.allPages(),
    onProgress: async (_, d, t) => {
      bar(d, t);
      await shown(d, t);
    },
  });
  if (await stm32.ensureOptions(state.stubby, stm32.OPENRINSE_OPTIONS)) log.info("STM32 option bytes written");
  await state.stubby.stmRun();
  log.info("STM32 written and verified");
  await screen(Panel.installDone, { style: Style.DONE });
  state.installed = true;
  saveShareLog();
  status("install-status", "Installed. Continue with step 8.", "ok");
}

async function bootCheck() {
  const expected = state.release.files[Role.APP].version;
  state.stubby = null;
  state.where = "app";
  await state.serial.setBaud(ROM_BAUD);
  state.serial.discardInput();
  const check = new BootCheck(expected);
  const deadline = Date.now() + 5 * 60000;
  status("boot-status", "Waiting for the boot log. Switch the machine off and on now.");
  await state.serial.readLines(
    (line) => {
      log.info(`boot: ${line}`, { private: true });
      check.line(line, Date.now());
      if (check.version) status("boot-status", `openrinse ${check.version} started, watching the log for 60 s.`);
    },
    () => check.done(Date.now()) || Date.now() > deadline,
  );
  const r = check.result();
  if (r.ok) {
    log.info(`first boot: app ${check.version}, link up, no automatic update`);
    status(
      "boot-status",
      "First boot passed. Switch off and remove all wires. Save the share files for the complete log.",
      "ok",
    );
  } else {
    log.error(`first boot: ${r.problems.join("; ")}`);
    status("boot-status", `First boot check failed: ${r.problems.join("; ")}.`, "error");
  }
  saveShareLog();
}

async function loadRestore(input) {
  if (!input.has("session.json")) throw new Error("session.json missing: choose the private zip of a session");
  const session = JSON.parse(new TextDecoder().decode(input.get("session.json")));
  const files = {};
  // Backup of a board whose STM32 was not reached: ESP32 only
  const names = session.stm32Error ? ["esp32-flash.bin"] : ["esp32-flash.bin", "stm32-flash.bin", "stm32-options.bin"];
  for (const name of names) {
    const data = input.get(name);
    if (!data) throw new Error(`${name} missing`);
    const rec = session.files?.[name];
    if (!rec || rec.size !== data.length || rec.sha256 !== (await sha256(data)))
      throw new Error(`${name}: size or SHA-256 differs from session.json`);
    files[name] = data;
  }
  const problem = files["stm32-options.bin"] && stm32.optionsProblem(files["stm32-options.bin"]);
  if (problem) throw new Error(`stm32-options.bin: ${problem}; restore not possible with this installer`);
  return {
    session,
    esp32: files["esp32-flash.bin"],
    stm32: files["stm32-flash.bin"],
    options: files["stm32-options.bin"],
  };
}

async function restoreStm32(r, bar) {
  status("restore-status", "STM32: erase, write, verify.");
  await enterStm32();
  const shown = screenProgress(Panel.restoreStm32Progress);
  await stm32.writeImage(state.stubby, r.stm32.subarray(0, codeEnd(r.stm32)), {
    erasePages: stm32.allPages(),
    onProgress: async (_, d, t) => {
      bar(d, t);
      await shown(d, t);
    },
  });
  if (await stm32.ensureOptions(state.stubby, r.options)) log.info("STM32 option bytes restored");
  await state.stubby.stmRun();
  log.info("STM32 restored and verified");
}

async function restore(force) {
  const r = state.restore;
  const bar = progress("restore-progress");
  if (macMismatch()) {
    if (!force) throw new Error("backup doesn't match this ESP32 (MAC differs)");
    log.warn("restoring backup from another ESP32, confirmed by user");
  }
  if (r.esp32.length !== state.chip.flashSize) throw new Error("backup size differs from the flash size");

  await startStubby(Panel.restoreStm32(duration(STM32_WRITE_S)), "restore-status", bar);
  if (r.stm32) await restoreStm32(r, bar);
  else log.warn("backup without STM32 image: ESP32 only");

  const eta = duration(esp32RestoreSeconds(r.esp32));
  status("restore-status", `ESP32: writing full flash (${eta}).`);
  await checkFlash();
  await screen(Panel.restoreEsp32(eta), { progress: 0 });
  await flashWrite(state.stubby, 0, r.esp32, { onProgress: bar, bar: [0, 100] });
  log.info("ESP32 restored, MD5 verified");

  await screen(Panel.restoreDone, { style: Style.DONE });
  status("restore-status", "Restore done. Remove the BOOT wire and switch the machine off and on.", "ok");
}

// ---- Setup ----

async function loadSupported() {
  const r = await fetch("supported.json", { cache: "no-store" });
  if (!r.ok) throw new Error(`supported.json: HTTP ${r.status}`);
  state.supported = validateSupported(await r.json());
}

async function loadReleaseFiles() {
  state.release = null;
  const source = document.querySelector("input[name=source]:checked").value;
  refresh();
  try {
    if (source === "release") {
      status("firmware-status", "Loading release files.");
      state.release = await fetchRelease();
    } else {
      const picked = Array.from($("local-files").files);
      if (!picked.length) {
        status(
          "firmware-status",
          "Choose the build outputs: bootloader.bin, partition-table.bin, ota_data_initial.bin, app, " +
            "STM32 image, stubby.bin (restore: stubby.bin only).",
        );
        return;
      }
      const list = await Promise.all(
        picked.map(async (f) => ({ name: f.name, data: new Uint8Array(await f.arrayBuffer()) })),
      );
      state.release = localRelease(list);
    }
    const f = state.release.files;
    const found = [
      f[Role.APP] && `app ${f[Role.APP].version}`,
      f[Role.STM32] && `STM32 ${f[Role.STM32].version}`,
      f[Role.STUBBY] && "stubby",
    ];
    status("firmware-status", `openrinse ${state.release.version}: ${found.filter(Boolean).join(", ")}.`, "ok");
  } catch (e) {
    const hint =
      source === "release" ? " No release files next to this page; for development use local build outputs." : "";
    status("firmware-status", `${e.message}.${hint}`, "error");
  } finally {
    refresh();
  }
}

async function chooseBackup() {
  state.restore = null;
  $("restore-force").checked = false;
  const picked = Array.from($("restore-files").files);
  const files = await Promise.all(
    picked.map(async (f) => ({ name: f.name, data: new Uint8Array(await f.arrayBuffer()) })),
  );
  state.restore = await loadRestore(readBackup(files));
  const s = state.restore.session;
  const partial = state.restore.stm32 ? "" : " ESP32 only: the STM32 was not reached in that session.";
  status("restore-file-status", `Backup from ${s.created}, board ${s.boardRevision}.${partial}`, "ok");
}

function boardZoom() {
  const zoom = $("board-zoom");
  const toggle = () => zoom.setAttribute("aria-pressed", zoom.classList.toggle("zoomed"));
  zoom.addEventListener("click", toggle);
  zoom.addEventListener("keydown", (e) => {
    if (e.key !== "Enter" && e.key !== " ") return;
    e.preventDefault();
    toggle();
  });
}

function init() {
  boardZoom();
  if (!serialSupported()) {
    $("unsupported").hidden = false;
    if (!window.isSecureContext)
      $("unsupported").append(" The page is not a secure context: open it over https or as http://localhost.");
    for (const b of document.querySelectorAll("button, input, select")) b.disabled = true;
    return;
  }
  for (const r of document.querySelectorAll("input[name=mode]"))
    r.addEventListener("change", () => {
      state.mode = r.value;
      state.restore = null;
      status("restore-file-status", "");
      refresh();
    });
  for (const r of document.querySelectorAll("input[name=source]")) r.addEventListener("change", loadReleaseFiles);
  $("local-files").addEventListener("change", loadReleaseFiles);
  $("board-revision").addEventListener("input", refresh);
  $("baud").addEventListener("change", refresh);
  $("install-force").addEventListener("change", refresh);
  $("restore-force").addEventListener("change", refresh);
  $("restore-files").addEventListener("change", () =>
    chooseBackup().catch((e) => status("restore-file-status", e.message, "error")).finally(refresh),
  );
  $("save-private").addEventListener("click", () => download("private"));
  $("save-share").addEventListener("click", () => download("share"));
  $("connect").addEventListener("click", () => run("connect-status", connect));
  $("backup").addEventListener("click", () => run("backup-status", backup));
  $("install").addEventListener("click", () => {
    const force = $("install-force").checked;
    run("install-status", () => install(force));
  });
  $("boot-check").addEventListener("click", () => run("boot-status", bootCheck));
  $("restore").addEventListener("click", () => {
    const force = $("restore-force").checked;
    run("restore-status", () => restore(force));
  });

  loadSupported().catch((e) => log.error(e.message)).finally(refresh);
  loadReleaseFiles();
}

init();
