// Session files and step log: docs/installer.md, Output files

import { unzip, zip } from "./zip.js";

const pad = (n, w = 2) => String(n).padStart(w, "0");

export function sessionName(date) {
  const d = `${date.getFullYear()}${pad(date.getMonth() + 1)}${pad(date.getDate())}`;
  const t = `${pad(date.getHours())}${pad(date.getMinutes())}${pad(date.getSeconds())}`;
  return `openrinse-${d}-${t}`;
}

// Session files in memory, saved as two zip downloads: <name>-private.zip and <name>-share.zip
export class Session {
  constructor(name) {
    this.name = name;
    this.files = new Map();
  }

  static create(date = new Date()) {
    return new Session(sessionName(date));
  }

  // path: "private/x.bin" or "share/x.json"
  write(path, data) {
    this.files.set(path, typeof data === "string" ? new TextEncoder().encode(data) : data);
  }

  writeJson(path, value) {
    this.write(path, JSON.stringify(value, null, 2) + "\n");
  }

  has(part) {
    return [...this.files.keys()].some((p) => p.startsWith(`${part}/`));
  }

  // part: "private" or "share"
  archive(part, date = new Date()) {
    const entries = [...this.files]
      .filter(([p]) => p.startsWith(`${part}/`))
      .map(([p, data]) => ({ name: p.slice(part.length + 1), data }));
    return { name: `${this.name}-${part}.zip`, data: zip(entries, date) };
  }
}

// Restore input: one zip as saved by the installer, or the single files; returns Map name -> Uint8Array
export function readBackup(files) {
  if (files.length === 1 && files[0].name.endsWith(".zip")) return unzip(files[0].data);
  return new Map(files.map((f) => [f.name, f.data]));
}

// Entries marked private (MAC, file names of the private folder) are shown on the page and left out of
// share/installer.log
export class Log {
  constructor(onEntry = () => {}, now = () => new Date()) {
    this.entries = [];
    this.onEntry = onEntry;
    this.now = now;
  }

  add(text, { level = "info", private: priv = false } = {}) {
    const entry = { time: this.now().toISOString(), level, text, private: priv };
    this.entries.push(entry);
    this.onEntry(entry);
  }

  info(text, opts) {
    this.add(text, { ...opts, level: "info" });
  }

  warn(text, opts) {
    this.add(text, { ...opts, level: "warn" });
  }

  error(text, opts) {
    this.add(text, { ...opts, level: "error" });
  }

  shareText() {
    return this.entries
      .filter((e) => !e.private)
      .map((e) => `${e.time} ${e.level.padEnd(5)} ${e.text}`)
      .join("\n") + "\n";
  }
}
