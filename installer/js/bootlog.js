// First boot check on the UART0 log: docs/installer.md, Session flow step 8

const ANSI = /\x1b\[[0-9;]*m/g;

export const WATCH_MS = 60000;

export class BootCheck {
  constructor(expectedVersion) {
    this.expected = expectedVersion;
    this.version = null;
    this.linkUp = false;
    this.autoUpdate = false;
    this.startedAt = null;
  }

  line(text, now) {
    const s = text.replace(ANSI, "");
    const v = /App version:\s+(\S+)/.exec(s);
    if (v) {
      this.version = v[1];
      this.startedAt ??= now;
    }
    if (/: link up\s*$/.test(s)) this.linkUp = true;
    if (/automatic update/.test(s)) this.autoUpdate = true;
  }

  done(now) {
    return this.autoUpdate || (this.startedAt !== null && now - this.startedAt >= WATCH_MS);
  }

  result() {
    const problems = [];
    if (this.version === null) problems.push("no app version in the boot log");
    else if (this.version !== this.expected) problems.push(`app version ${this.version}, expected ${this.expected}`);
    if (!this.linkUp) problems.push("no 'link up'");
    if (this.autoUpdate) problems.push("automatic STM32 update started");
    return { ok: problems.length === 0, problems };
  }
}
