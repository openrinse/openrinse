# Third-party components

| Component | Version | Used by | Licence | Inclusion |
|---|---|---|---|---|
| ESP-IDF | 6.0.1 | `firmware/esp32` | Apache-2.0 | Build environment (docker image `espressif/idf:v6.0.1`) |
| LVGL | 9.2.2 | `firmware/esp32` | MIT | IDF component manager, pinned in `dependencies.lock` |
| esp_lvgl_port | 2.6.3 | `firmware/esp32` | Apache-2.0 | IDF component manager, pinned in `dependencies.lock` |
| cJSON (`espressif/cjson`) | 1.7.19~2 | `firmware/esp32` | MIT | IDF component manager, pinned in `dependencies.lock` |
| mDNS (`espressif/mdns`) | 1.15.1 | `firmware/esp32` | Apache-2.0 | IDF component manager, pinned in `dependencies.lock` |
| ESP-MQTT (`espressif/mqtt`) | 1.1.0 | `firmware/esp32` | Apache-2.0 | IDF component manager, pinned in `dependencies.lock` |
| CMSIS Core (Arm, CMSIS_6) | 6.4.0 | `firmware/stm32` | Apache-2.0 | Header subset copied to `firmware/stm32/third_party/cmsis_core` |
| CMSIS device headers STM32F0 (ST, `cmsis-device-f0`) | 2.3.8 | `firmware/stm32` | Apache-2.0 | Header subset copied to `firmware/stm32/third_party/cmsis_device_f0` |
| Roboto (googlefonts/roboto-classic, variable) | 3.011 | `firmware/esp32` | OFL-1.1 | Glyph bitmaps generated into `firmware/esp32/main/ui/fonts` (`tools/fonts.sh`) |
| Font Awesome Free 5 (from LVGL `scripts/built_in_font`) | 5 | `firmware/esp32` | OFL-1.1 (font), CC BY 4.0 (icons) | Icon bitmaps generated into `firmware/esp32/main/ui/fonts` |
| DejaVu Sans (from LVGL `scripts/built_in_font`) | 2.x | `firmware/esp32` | Bitstream Vera licence | Arrow glyph U+2192 generated into `firmware/esp32/main/ui/fonts` |
| Montserrat 14 (LVGL built-in font) | LVGL 9.2.2 | `firmware/esp32` | OFL-1.1 | Compiled from LVGL (`CONFIG_LV_FONT_MONTSERRAT_14`, LVGL default font) |

Licence texts: `LICENSES/` (Apache-2.0, OFL-1.1, Bitstream Vera, CC BY 4.0, MIT of LVGL and cJSON); CMSIS licence
files in `firmware/stm32/third_party`.

Host tools: Python standard library; `firmware/esp32/tools/fonts.sh` uses lv_font_conv 1.5.3 (MIT) and fontTools
(MIT).

Not part of this repository: stock firmware images, data extracted from them, and vendor documents (datasheets,
reference manuals).
