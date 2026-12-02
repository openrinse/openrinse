// Port ownership. The esptool-js Transport is the only reader of the port for the whole session: its read loop
// collects all received bytes in transport.buffer. esptool-js parses SLIP from that buffer in ROM/stub mode;
// the stubby client and the boot log take raw bytes from it. The port stays open from the RAM download to the
// stubby READY frame unless the RAM download ran at a higher baud rate: the reopen at 115200 can then lose READY,
// and the stubby client falls back to HELLO.

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

export class SerialLink {
  // Transport: esptool-js Transport class
  constructor(port, Transport) {
    this.port = port;
    this.transport = new Transport(port, false);
    this.baud = 0;
  }

  get isOpen() {
    return Boolean(this.port.readable);
  }

  // Called after esptool-js opened the port or changed its baud rate
  opened(baud) {
    this.baud = baud;
  }

  async open(baud) {
    if (this.isOpen) await this.close();
    await this.transport.connect(baud);
    this.transport.readLoop();
    this.baud = baud;
  }

  async close() {
    if (this.isOpen) await this.transport.disconnect();
    this.baud = 0;
  }

  async setBaud(baud) {
    if (!this.isOpen) return this.open(baud);
    if (baud !== this.baud) await this.transport.changeBaudrate(baud);
    this.baud = baud;
  }

  read() {
    const bytes = this.transport.buffer;
    this.transport.buffer = new Uint8Array(0);
    return bytes;
  }

  discardInput() {
    this.transport.flushInput();
  }

  async write(bytes) {
    const writer = this.port.writable.getWriter();
    try {
      await writer.write(bytes);
    } finally {
      writer.releaseLock();
    }
  }

  // Boot log: lines at the current baud rate until stop() returns true
  async readLines(onLine, stop, pollMs = 50) {
    const decoder = new TextDecoder("latin1");
    let partial = "";
    while (!stop()) {
      const bytes = this.read();
      if (bytes.length) {
        const lines = (partial + decoder.decode(bytes)).split(/\r?\n/);
        partial = lines.pop();
        for (const line of lines) onLine(line);
      }
      await sleep(pollMs);
    }
    if (partial) onLine(partial);
  }
}

export function serialSupported() {
  return typeof navigator !== "undefined" && "serial" in navigator;
}

export async function requestPort() {
  return navigator.serial.requestPort();
}
