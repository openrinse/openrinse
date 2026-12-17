<p align="center"><img src="https://github.com/user-attachments/assets/6906320d-7bb0-47ea-a64e-74ff0c6a88f9" alt="openrinse" width="100%"></p>

# openrinse

Open firmware for the Daan Tech Bob dishwasher with carefully curated UX/UI and [plenty of new and improved features](#features).  
Fixes the safety flaws and bugs of stock firmware, more on that [below](#safety).

> [!NOTE]
> This project is not affiliated with, endorsed by or supported by Daan Tech. This repository does not contain any proprietary Daan Tech software, firmware, or copyrighted assets. 
> All product names, trademarks, and registered trademarks are the property of their respective owners.

## Status

Early release. Firmware has been tested extensively on a reference machine and development rig.

Support is tied to stock firmware versions, which are automatically identified by the installer.

| Item | Supported | Unsupported |
|---|---|---|
| ESP32 (shown as stock version) | 8.0.2, 8.0.3, 10.2.2 | 6.1.6, 6.1.0 |
| STM32 | 4.0.3, 4.0.6, 6.1.1 | |
| ESP32 board revision | V2.4 | V1.1 |

Versions listed as supported: These versions have been analyzed for full hardware compatibility with openrinse.

Versions listed as unsupported: The early pre-order/launch units don't have a functional STM32 update path, so openrinse cannot be installed. Upgrading to newer boards with the "Kit Evolution V10" is recommended.

Versions not listed: The installer generates a shareable debug package, send them to openrinse@hermel.ing so support can be added.  
If you're feeling lucky: Units from OS version 8.x.x onwards all appear to be compatible, and the installer lets you force an install. If the backup was successful, you can always go back if there are any problems.

## Installation

> [!WARNING]
> Provided as is, without warranty (see `LICENSE`). Use at your own risk.

The openrinse installer will automatically create a backup, allowing you to restore your dishwasher to factory firmware.  
Aborting at any point before the install step leaves your dishwasher unmodified.  
From what is known, the installer is considered safe and a softbrick can easily be recovered.

All instructions are in the installer:

### https://openrinse.github.io/openrinse/

## Features

**Cycles**
- All stock cycles
- Accurate remaining and finish time from the power board's cycle state, not an estimate
- Stock cycles contain various obvious mistakes depending on version, all fixed here
- Stock uses rinse aid wrong in most cycles, openrinse always doses rinse aid in the last bath before drying
- Do not disturb (instead of "delayed start")
  - One or more do-not-disturb time ranges, set in the web UI
  - Starting a cycle will automatically delay it until the end of the range and show the predicted finish time
  - Water tank is filled right away since some people might use a tap diverter. If you have a continuous water supply, the end-of-cycle fill will effectively skip this.
  - "Start now" override available
  - You can open the door during the delay, but don't forget to close it or the cycle will fail to start

**Interface**
- Modern, clean Material 3 style UI
- Optimized for responsiveness and framerate
- Customizable melodies via RTTTL
- Adjustable beeper volume (can also go louder than stock)
- Light customization and smooth fades
- UX approach minimizes interaction for everyday tasks
- The interface is currently english only with 24 h time

**Cassette and dosing**
- Cassette support
- Built-in rewinder: You can reset the cassette directly from the main menu
- External reservoir mode (for external detergent & rinse-aid reservoirs)
  - No cassette or EEPROM hack needed
  - Configurable cycle counter
  - Maintenance cycle reuses detergent with a 30-cycle dose
  - Configurable maintenance descaler source: pause and add manually / skip / swap reservoir
- Dose scaling per pump, 0..200 %; intended for external reservoir mode and water hardness fine-tuning
- Disconnected or seized dosing pump warning (experimental)

**Network**
- Local only except for update check which can be disabled
- Web UI: status, start, all settings, log, debug
- Home Assistant autodiscovery via MQTT
- Remote start (disabled by default)
- Optional web password

**Updates and recovery**
- OTA from GitHub or by upload
- Update repository/URL can be changed at any time
- Insecure OTA sources or changes to OTA settings need physical confirmation by default
- Power board firmware is bundled and managed by openrinse
- Automatic rollback, manual rollback and safe mode

**Web installer**
- Web app (Web Serial); needs a 3.3 V USB-UART adapter
- Full backup of both controllers before anything is written
- Identifies supported versions
- Restore to stock from the private zip
- Relies on ESP32 and STM32 ROM bootloader: Recovery always possible

**Safety & Diagnostics**
- STM32 handles all output logic and safety
- Monitoring and hardened checks for detectable faults like a failed or stuck-on heater
- Debug UI let's you test all inputs and outputs for easy troubleshooting and repairs
- Only aborts a cycle if required
- See Safety section for full overview

**Missing a feature?**
- Request it and be clear about how and why you are going to use it. Good UX decisions need to come from somebody using the feature.
- UV will be added if there's evidence of it actually working. The effectiveness of UV-C during a cycle is questionable and the test of one user in the dry cycle came back with zero ozone smell.

## Safety

This is what initially started this project. The stock firmware my unit was shipped with is quite buggy. Most of those bugs affect day to day usability, but one of them is significantly worse: The firmware can freeze with the outputs latched, running the pump and heater indefinitely. I came home to a burning enamel smell, realizing that my dishwasher must have been running for over 8 hours straight, far beyond the rated duty cycle. I contacted the manufacturer, and they sent me a new identical board, with a newer firmware version. I swapped it and the same issue happened again, many months later. My trust in their software is pretty much gone.

> [!NOTE]
> The manufacturer started shipping new units with seemingly completely reworked v10 firmware end of 2023, which appears to fix the lockup described above, and mitigates other safety concerns.  
> For previous owners it's only available as an upgrade kit where both boards have to be fully replaced.

Stock behaviour from analysis and measurements. Instead of a clear root cause for the lockup, this revealed many possible causes, because of an architecture that lacks even the most basic hardening.

Notably, the 10.2.2 firmware is a 2023 build and comes from a unit which has been connected to wifi in late 2026. So even with functional OTA, updates and security patches don't seem to be regular by any means.

| Situation | Stock (ESP32 8.0.x, STM32 4.0.3/4.0.6) | Stock (ESP32 10.2.2, STM32 6.1.1) | openrinse |
|---|---|---|---|
| Watchdog | Not used | STM32: not used, ESP: interrupt watchdog only, effectively no task watchdog | Both chips have hardware watchdog configured to resolve any stall |
| Blocking receive | Message receive blocks without timeout (ESP lockup causes STM32 to lock up) | STM32 receive has timeouts, ESP can still lock up (but is no longer safety relevant) | Everything has a timeout |
| Link loss during cycle | Same as above: Power board stops with all outputs as they were | All outputs off when a step ends | ESP is irrelevant for safety. Cycle continues with safety intact and the event is logged. ESP does not attempt to reset STM during a cycle and will attempt recovering communication afterwards |
| Phase and cycle duration | No limit | ESP sends each step with a duration and STM32 enforces it, no additional limits | Phase duration is monitored and triggers a fault if exceeded. Cycle: 4 h, then cancel and drain |
| Outputs at phase ends | Output of circulation pump and heater isn't cleanly managed during phase transitions, multiple conditional loops | All outputs off when a step ends | Cycle is defined in one table, one supervisor sets outputs |
| Door opened | Only hardware interlock for all mains loads; fill pump (might depend on revision), dosing pumps, door actuator are firmware only | Same hardware interlock; STM32 only reports door, ESP has to send pause | All outputs off within 50 ms in any state; resume needs user interaction |
| Heater without effect (failed disk, open thermofuse) | Not detected; cycle runs cold | Not detected; cycle runs cold | Detected via temperature slope: heater off, fault reported, cycle completes cold |
| Invalid custom cycle values | Can cause lockup | no clamping for temperature | Validated against fixed limits |
| Remaining time | Independent timer; stays at 00:01 when communication fails | Independent timer; stays at 00:00 when communication fails | Read from STM state |
| STM update | no read-back; failed writes can softbrick | Read-back added but ineffective; vector table written first; no retry or repair | Read-back verify, vector table written last; automatic repair with up to 3 attempts |
| Network | *Undisclosed* | - | No cloud service; Default physical confirmation for updates; Dependency updates |

> [!CAUTION]
> If you are still running stock firmware, I highly recommend to keep it disconnected from the cloud due to a potential critical vulnerability.

Additional checks in openrinse:
- Water overtemperature: heater off above 80 °C or setpoint + 10 °C, fault, cancel and drain
- Heater requires: door closed, valid temperature, water present, circulation pump running
- Temperature sensor plausibility (range, open/short)
- Invalid output combinations are refused
- Unexpected reset or power loss during cycle: detected, fault, drain offered
- All faults and resets logged, shown on device, web UI, Home Assistant

Heater disk overtemperature is only covered by safety thermostat and thermal fuse.

## Hardware tips

If you hear a cheap rattle from the beeper: that's actually the keypad and easily fixed if you're opening your front panel anyways.  
Attach ~2mm thick pieces of foam (as soft as possible, cut thinner strips if it's firm) to gently preload the button assembly:

<img width="1200" height="675" alt="rattlefix" src="https://github.com/user-attachments/assets/f9393379-51d5-469d-87a7-7d29f5879439" />

2.54mm standard pin headers neatly fit the debug header, and a jumper can be used for GPIO0. Soldering them is a little tricky and wires remain the recommended method.

<img width="1200" height="675" alt="pinheader" src="https://github.com/user-attachments/assets/6b70c08a-0213-49a9-975c-e03304b29d00" />

## Building

| Part | Toolchain | Command |
|---|---|---|
| Power board (`firmware/stm32`) | CMake 3.20+, Arm GNU Toolchain 14.2.rel1 | `cmake -S . -B build -DARM_TOOLCHAIN_DIR=<toolchain> && cmake --build build` |
| Power board host tests | gcc/any | `cmake -S test -B build-test && cmake --build build-test && build-test/core_test` |
| Display board (`firmware/esp32`) | ESP-IDF 6.0.1 (`espressif/idf:v6.0.1`); requires STM32 build output | `docker run --rm -v <repo>:/openrinse -w /openrinse/firmware/esp32 -u $(id -u):$(id -g) -e HOME=/tmp espressif/idf:v6.0.1 idf.py build` |
| stubby (`firmware/stubby`) | Same as above | `docker run --rm -v <repo>:/openrinse -w /openrinse/firmware/stubby -u $(id -u):$(id -g) -e HOME=/tmp espressif/idf:v6.0.1 idf.py build` |
| Installer (`installer`) | Node.js 22 for tests | `node --test` |

## Repository

| Path | Content |
|---|---|
| `firmware/stm32` | Power board firmware |
| `firmware/esp32` | Display board firmware |
| `firmware/common/link` | Link protocol between STM and ESP |
| `firmware/stubby` | ESP installer stub for backup / recon / install |
| `firmware/cmake` | Version and build id |
| `installer` | Web Serial installer |
| `THIRD_PARTY.md` | Third-party components and licences |
| `LICENSES/` | Licence texts of third-party components |

## Licence

See `LICENSE`. Third-party components: `THIRD_PARTY.md`.
