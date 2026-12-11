// Texts on the display board panel, drawn by stubby: heading, then up to 4 body lines. ASCII 0x20..0x7e only
// (stubby font). About 30 characters per body line fit the 320 px panel.

const lines = (...l) => l.join("\n");

export const Panel = {
  error: (message) => lines("Error", message, "Check installer"),

  stm32Backup: (eta) => lines("Connected", "STM32 backup", eta),
  stm32BackupProgress: "STM32 backup",
  esp32Backup: lines("ESP32 backup", "Do not switch off"),
  esp32Verify: lines("ESP32 backup", "Verifying", "Do not switch off"),
  backupListed: lines("Backup done", "Version listed", "Check installer to continue"),
  backupOpenrinse: (version) => lines("Backup done", `openrinse ${version} found`, "Check installer to continue"),
  backupUnlisted: lines("Backup done", "Version not listed", "Check installer"),
  backupPartial: lines("ESP32 backup done", "STM32 unreachable", "Check installer"),

  installCheck: lines("Installing openrinse", "STM32 check"),
  installErase: (eta) => lines("Installing openrinse", "ESP32 firmware: erase", eta, "Do not switch off"),
  installWrite: (eta) => lines("Installing openrinse", "ESP32 firmware: write", eta, "Do not switch off"),
  installStm32: (eta) => lines("Installing openrinse", "STM32 firmware", eta),
  installStm32Progress: lines("Installing openrinse", "STM32 firmware"),
  installDone: lines("openrinse installed", "Remove the GPIO0-GND wire", "Power-cycle the dishwasher"),

  restoreStm32: (eta) => lines("Restore", "STM32 flash", eta),
  restoreStm32Progress: lines("Restore", "STM32 flash"),
  restoreEsp32: (eta) => lines("Restore", "ESP32 flash", eta, "Do not switch off"),
  restoreDone: lines("Restore done", "Remove the GPIO0-GND wire", "Power-cycle the dishwasher"),
};
