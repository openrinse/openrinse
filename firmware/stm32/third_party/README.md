# Third-party headers

Unmodified copies of the listed files. Licences in the respective directories.

| Directory | Source | Version | Files | Licence |
|---|---|---|---|---|
| `cmsis_core` | https://github.com/ARM-software/CMSIS_6 | tag `v6.4.0` | `CMSIS/Core/Include`: `cmsis_*.h`, `core_cm0.h`, `m-profile/cmsis_*_m.h` | Apache-2.0 (`cmsis_core/LICENSE`) |
| `cmsis_device_f0` | https://github.com/STMicroelectronics/cmsis-device-f0 | tag `v2.3.8` | `Include/stm32f0xx.h`, `stm32f030x8.h`, `system_stm32f0xx.h` | Apache-2.0 (`cmsis_device_f0/LICENSE.md`) |

Only the subset needed for a Cortex-M0 build is copied. `system_stm32f0xx.c` is not used: clock setup is in
`src/board/clock.c`.

Update: download the release archive of the new tag, copy the same files, update this table and `THIRD_PARTY.md`.
