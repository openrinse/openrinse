# Third-party components

| Component | Version | Used by | Licence | Inclusion |
|---|---|---|---|---|
| ESP-IDF | 6.0.1 | `firmware/esp32` | Apache-2.0 | Build environment (docker image `espressif/idf:v6.0.1`) |
| LVGL | 9.2.2 | `firmware/esp32` | MIT | IDF component manager, pinned in `dependencies.lock` |
| esp_lvgl_port | 2.6.3 | `firmware/esp32` | Apache-2.0 | IDF component manager, pinned in `dependencies.lock` |
| cJSON (`espressif/cjson`) | 1.7.19~2 | `firmware/esp32` | MIT | IDF component manager, pinned in `dependencies.lock` |
| CMSIS Core (Arm, CMSIS_6) | 6.4.0 | `firmware/stm32` | Apache-2.0 | Header subset copied to `firmware/stm32/third_party/cmsis_core` |
| CMSIS device headers STM32F0 (ST, `cmsis-device-f0`) | 2.3.8 | `firmware/stm32` | Apache-2.0 | Header subset copied to `firmware/stm32/third_party/cmsis_device_f0` |

Host tools use the Python standard library only.

Not part of this repository: stock firmware images, data extracted from them, and vendor documents (datasheets,
reference manuals).
