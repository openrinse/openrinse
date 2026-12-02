// ST7789V 240x320 on SPI2 (GPIO matrix), used as 320x240 landscape, RGB565.
// GPIO17 is shared with the STM32 reset, so the panel is reset by command (SWRESET), not by pin.
#include <stdbool.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_st7789.h"
#include "esp_lvgl_port.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "board.h"
#include "stm32.h"
#include "display.h"

#define LVGL_STACK		6144	// high-water mark 4.2 KB
#define DRAW_LINES		10	// two DMA buffers of 6.4 KB; 20 lines cost 12.8 KB more heap
#define LCD_PCLK_HZ		(20 * 1000 * 1000)
#define PANEL_SLPOUT_MS		5	// ST7789V datasheet 9.1.12: 5 ms before the next command
#define PANEL_REINIT_US		150000
#define ROW_BYTES		(LCD_H_RES * 2)

static esp_lcd_panel_io_handle_t lcd_io;
static esp_lcd_panel_handle_t lcd_panel;
static lv_display_t *lcd_disp;
static volatile uint32_t refr_last_us, refr_max_us, refr_count;
static bool asleep;		// LVGL lock
static uint32_t flushes_started;
static volatile uint32_t flushes_done;
static uint8_t *grab_buf;	// LVGL lock
static int32_t grab_row, grab_end;
static SemaphoreHandle_t grab_done;

static void lcd_init(esp_lcd_panel_io_handle_t *io, esp_lcd_panel_handle_t *panel)
{
	spi_bus_config_t bus = {
		.sclk_io_num = PIN_LCD_SCLK,
		.mosi_io_num = PIN_LCD_MOSI,
		.miso_io_num = -1,
		.quadwp_io_num = -1,
		.quadhd_io_num = -1,
		.max_transfer_sz = LCD_H_RES * DRAW_LINES * 2,
	};
	esp_lcd_panel_io_spi_config_t io_cfg = {
		.cs_gpio_num = PIN_LCD_CS,
		.dc_gpio_num = PIN_LCD_DC,
		.spi_mode = 0,
		.pclk_hz = LCD_PCLK_HZ,
		.trans_queue_depth = 10,
		.lcd_cmd_bits = 8,
		.lcd_param_bits = 8,
	};
	esp_lcd_panel_dev_config_t dev_cfg = {
		.reset_gpio_num = -1,
		.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
		.bits_per_pixel = 16,
	};

	ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));
	ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_cfg, io));
	ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(*io, &dev_cfg, panel));
	ESP_ERROR_CHECK(esp_lcd_panel_reset(*panel));
	ESP_ERROR_CHECK(esp_lcd_panel_init(*panel));
	ESP_ERROR_CHECK(esp_lcd_panel_invert_color(*panel, false));
	ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(*panel, true));
}

// Rows are taken from full-width bands as they pass; other areas rendered meanwhile are skipped
static void grab_band(const lv_area_t *a)
{
	const uint8_t *px = lv_display_get_buf_active(lcd_disp)->data;
	int32_t n;

	if (a->x1 != 0 || a->x2 != LCD_H_RES - 1 || a->y1 > grab_row || a->y2 < grab_row)
		return;
	n = LV_MIN(a->y2 + 1, grab_end) - grab_row;
	memcpy(grab_buf, px + (grab_row - a->y1) * ROW_BYTES, n * ROW_BYTES);
	grab_buf += n * ROW_BYTES;
	grab_row += n;
	if (grab_row == grab_end) {
		grab_buf = NULL;
		xSemaphoreGive(grab_done);
	}
}

static void flush_started_cb(lv_event_t *e)
{
	flushes_started++;
	if (grab_buf)
		grab_band(lv_event_get_param(e));
}

// Replaces the esp_lvgl_port callback to count finished transfers
static bool flush_done_cb(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *edata, void *ctx)
{
	flushes_done++;
	lv_display_flush_ready(ctx);
	return false;
}

static void refr_cb(lv_event_t *e)
{
	static int64_t start;
	int64_t now = esp_timer_get_time();

	if (lv_event_get_code(e) == LV_EVENT_REFR_START) {
		start = now;
		return;
	}
	refr_last_us = (uint32_t)(now - start);
	if (refr_last_us > refr_max_us)
		refr_max_us = refr_last_us;
	refr_count++;
}

void display_refr_stats(uint32_t *last_us, uint32_t *max_us, uint32_t *count)
{
	*last_us = refr_last_us;
	*max_us = refr_max_us;
	*count = refr_count;
	refr_max_us = 0;
}

static void flush_hooks_init(void)
{
	const esp_lcd_panel_io_callbacks_t cbs = { .on_color_trans_done = flush_done_cb };

	lv_display_add_event_cb(lcd_disp, flush_started_cb, LV_EVENT_FLUSH_START, NULL);
	lv_display_add_event_cb(lcd_disp, refr_cb, LV_EVENT_REFR_START, NULL);
	lv_display_add_event_cb(lcd_disp, refr_cb, LV_EVENT_REFR_READY, NULL);
	ESP_ERROR_CHECK(esp_lcd_panel_io_register_event_callbacks(lcd_io, &cbs, lcd_disp));
}

void display_init(uint32_t max_sleep_ms)
{
	lvgl_port_cfg_t port_cfg = ESP_LVGL_PORT_INIT_CONFIG();

	lcd_init(&lcd_io, &lcd_panel);
	port_cfg.task_priority = PRIO_UI;
	port_cfg.task_affinity = CORE_APP;
	port_cfg.task_max_sleep_ms = max_sleep_ms;
	port_cfg.task_stack = LVGL_STACK;
	ESP_ERROR_CHECK(lvgl_port_init(&port_cfg));
	const lvgl_port_display_cfg_t disp_cfg = {
		.io_handle = lcd_io,
		.panel_handle = lcd_panel,
		.buffer_size = LCD_H_RES * DRAW_LINES,
		.double_buffer = true,
		.hres = LCD_H_RES,
		.vres = LCD_V_RES,
		.color_format = LV_COLOR_FORMAT_RGB565,
		.rotation = {
			.swap_xy = true,
			.mirror_x = false,
			.mirror_y = true,
		},
		.flags = {
			.buff_dma = true,
			.swap_bytes = true,
		},
	};
	lcd_disp = lvgl_port_add_disp(&disp_cfg);
	grab_done = xSemaphoreCreateBinary();

	lvgl_port_lock(0);
	flush_hooks_init();
	lvgl_port_unlock();
}

// Full redraw, returns when all pixel data has been sent
static void redraw_now(void)
{
	uint32_t started = flushes_started, done = flushes_done;

	lv_obj_invalidate(lv_screen_active());
	lv_refr_now(lcd_disp);
	while (flushes_done - done < flushes_started - started)
		vTaskDelay(1);
}

// An STM32 reset also resets the panel
static void panel_reinit(void)
{
	lvgl_port_lock(0);
	esp_lcd_panel_reset(lcd_panel);
	esp_lcd_panel_init(lcd_panel);
	esp_lcd_panel_swap_xy(lcd_panel, true);
	esp_lcd_panel_mirror(lcd_panel, false, true);
	esp_lcd_panel_invert_color(lcd_panel, false);
	if (asleep) {
		esp_lcd_panel_disp_sleep(lcd_panel, true);
	} else {
		esp_lcd_panel_disp_on_off(lcd_panel, true);
		lv_obj_invalidate(lv_screen_active());
	}
	lvgl_port_unlock();
}

void display_check_reset(void)
{
	static bool started;
	static uint32_t nrst_seen;
	static int64_t nrst_us;

	if (!started) {
		nrst_seen = stm32_nrst_count();
		started = true;
	}
	if (stm32_nrst_count() != nrst_seen) {
		nrst_seen = stm32_nrst_count();
		nrst_us = esp_timer_get_time();
	}
	if (nrst_us && gpio_get_level(PIN_STM_NRST) && esp_timer_get_time() - nrst_us > PANEL_REINIT_US) {
		nrst_us = 0;
		panel_reinit();
	}
}

void display_sleep(void)
{
	lv_display_enable_invalidation(lcd_disp, false);
	esp_lcd_panel_disp_on_off(lcd_panel, false);
	esp_lcd_panel_disp_sleep(lcd_panel, true);
	asleep = true;
}

void display_wake(void)
{
	esp_lcd_panel_disp_sleep(lcd_panel, false);
	vTaskDelay(pdMS_TO_TICKS(PANEL_SLPOUT_MS));
	lv_display_enable_invalidation(lcd_disp, true);
	redraw_now();
	esp_lcd_panel_disp_on_off(lcd_panel, true);
	asleep = false;
}

bool display_grab(uint8_t *buf, int32_t y, int32_t rows, uint32_t timeout_ms)
{
	lv_area_t a = { 0, y, LCD_H_RES - 1, y + rows - 1 };
	bool ok;

	lvgl_port_lock(0);
	ok = !asleep && !grab_buf;
	if (ok) {
		xSemaphoreTake(grab_done, 0);
		grab_buf = buf;
		grab_row = y;
		grab_end = y + rows;
		lv_obj_invalidate_area(lv_screen_active(), &a);
	}
	lvgl_port_unlock();
	if (!ok || xSemaphoreTake(grab_done, pdMS_TO_TICKS(timeout_ms)))
		return ok;
	lvgl_port_lock(0);
	ok = !grab_buf;
	grab_buf = NULL;
	lvgl_port_unlock();
	return ok;
}
