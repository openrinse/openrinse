// ST7789V panel and LVGL display
#pragma once

#include <stdbool.h>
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
// Development frame grab: redraws rows y .. y + rows - 1 and copies them to buf as RGB565 (native byte order),
// row-major, rows x LCD_H_RES. False in standby, while another grab runs or after timeout_ms. Any task except LVGL.
bool display_grab(uint8_t *buf, int32_t y, int32_t rows, uint32_t timeout_ms);
// Duration of the last refresh (render and flush start), maximum since the previous call, refresh count
void display_refr_stats(uint32_t *last_us, uint32_t *max_us, uint32_t *count);
