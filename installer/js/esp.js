// esptool-js wrapper, ROM mode only: connect, flash size, backlight register writes, stubby RAM download

import { parseImage } from "./image.js";

export const ROM_BAUD = 115200;

// ESP32 TRM; ESP-IDF components/soc/esp32/register/soc/{io_mux,gpio}_reg.h
export const Reg = Object.freeze({
  IO_MUX_GPIO4: 0x3ff49048,
  GPIO_OUT_W1TS: 0x3ff44008,
  GPIO_ENABLE_W1TS: 0x3ff44024,
  GPIO_FUNC4_OUT_SEL_CFG: 0x3ff44530 + 4 * 4,
});
const MCU_SEL_MASK = 0x7 << 12;
const MCU_SEL_GPIO = 2 << 12;
const SIG_GPIO_OUT = 0x100;
const BACKLIGHT = 1 << 4;

const ESP_SPI_ATTACH = 0x0d;

// ESP image to RAM download blocks, as esptool load_ram (segments padded to 4 B)
export function ramLoadPlan(bytes, blockSize = 0x1800) {
  const image = parseImage(bytes, 0, { withData: true });
  const segments = image.segments.map((s) => {
    const data = new Uint8Array((s.data.length + 3) & ~3);
    data.set(s.data);
    const blocks = [];
    for (let off = 0; off < data.length; off += blockSize) blocks.push(data.subarray(off, off + blockSize));
    return { address: s.address, size: data.length, blocks };
  });
  return { entry: image.entry, segments, blockSize };
}

// esptool-js ESPLoader terminal
function terminal(log) {
  let line = "";
  const flush = () => {
    const text = line.trim();
    line = "";
    if (text) log(`esptool: ${text}`);
  };
  return {
    clean() {},
    write(s) {
      line += s;
      if (line.includes("\n")) flush();
    },
    writeLine(s) {
      line += s;
      flush();
    },
  };
}

export class Esp {
  // esptool: { ESPLoader, Transport } (vendor/esptool-js/bundle.js); serial: SerialLink
  constructor(esptool, serial, log) {
    this.esptool = esptool;
    this.serial = serial;
    this.log = log;
    this.loader = null;
  }

  // Port (re)opened at 115200 and synced without reset: the chip must already be in ROM download mode
  async connectRom(attempts = 7) {
    await this.serial.close();
    this.loader = new this.esptool.ESPLoader({
      transport: this.serial.transport,
      baudrate: ROM_BAUD,
      romBaudrate: ROM_BAUD,
      terminal: terminal(this.log),
    });
    await this.loader.connect("no_reset", attempts, true);
    this.serial.opened(ROM_BAUD);
    const chip = this.loader.chip;
    if (chip.CHIP_NAME !== "ESP32") throw new Error(`chip ${chip.CHIP_NAME}, expected ESP32`);
    return {
      chip: await chip.getChipDescription(this.loader),
      mac: await chip.readMac(this.loader),
    };
  }

  // ROM SPI_ATTACH takes 8 B (esptool flash_spi_attach); esptool-js flashSpiAttach() sends the 4 B stub form
  async flashSize() {
    await this.loader.checkCommand("attach SPI flash", ESP_SPI_ATTACH, new Uint8Array(8));
    const size = await this.loader.detectFlashSize();
    if (!size) throw new Error("flash size not detected");
    return this.loader.flashSizeBytes(size);
  }

  async readReg(addr) {
    return (await this.loader.readReg(addr)) >>> 0;
  }

  async writeReg(addr, value) {
    await this.loader.writeReg(addr, value >>> 0);
  }

  async backlightOn() {
    const mux = await this.readReg(Reg.IO_MUX_GPIO4);
    await this.writeReg(Reg.IO_MUX_GPIO4, (mux & ~MCU_SEL_MASK) | MCU_SEL_GPIO);
    await this.writeReg(Reg.GPIO_FUNC4_OUT_SEL_CFG, SIG_GPIO_OUT);
    await this.writeReg(Reg.GPIO_OUT_W1TS, BACKLIGHT);
    await this.writeReg(Reg.GPIO_ENABLE_W1TS, BACKLIGHT);
  }

  // At 115200: stubby starts at that rate and the port stays open up to its READY frame
  async loadRam(bytes, onProgress = () => {}) {
    const plan = ramLoadPlan(bytes, this.loader.ESP_RAM_BLOCK);
    const total = plan.segments.reduce((n, s) => n + s.size, 0);
    let sent = 0;
    for (const seg of plan.segments) {
      await this.loader.memBegin(seg.size, seg.blocks.length, plan.blockSize, seg.address);
      for (let seq = 0; seq < seg.blocks.length; seq++) {
        await this.loader.memBlock(seg.blocks[seq], seq);
        sent += seg.blocks[seq].length;
        onProgress(sent, total);
      }
    }
    // As esptool mem_finish: in ROM mode the response may be lost when the entry point starts
    try {
      await this.loader.memFinish(plan.entry);
    } catch (e) {
      this.log(`esptool: MEM_END response missing (${e.message}), expected when the app starts at once`);
    }
    this.loader = null;
  }
}
