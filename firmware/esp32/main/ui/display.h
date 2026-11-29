// ST7789V panel and LVGL display
#pragma once

#include <stdint.h>

#define LCD_H_RES		320
#define LCD_V_RES		240

// Panel, LVGL port task and display; max_sleep_ms: longest LVGL task sleep
void display_init(uint32_t max_sleep_ms);
// Input task: panel re-init after an STM32 reset, takes the LVGL lock
void display_check_reset(void);
// LVGL task
void display_sleep(void);
// LVGL task: SLPOUT, full redraw into panel RAM, DISPON; returns when the frame is flushed
void display_wake(void);
