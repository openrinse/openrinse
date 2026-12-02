// ST7789V 240x320 on SPI2 (GPIO matrix), used as 320x240 landscape, RGB565. Panel setup as in the firmware
// (firmware/esp32/main/ui/display.c). GPIO17 is shared with the STM32 reset, so the panel is reset by command
// (SWRESET), not by pin. No frame buffer: the screen is rendered and sent in bands.
#include <stdbool.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_attr.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_st7789.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "openrinse_board.h"
#include "display.h"
#include "font.h"

#define LCD_W			320
#define LCD_H			240
#define BAND_ROWS		20
#define LCD_PCLK_HZ		(20 * 1000 * 1000)

#define RGB565(c)		((((c) >> 8) & 0xf800) | (((c) >> 5) & 0x07e0) | (((c) >> 3) & 0x001f))

// Firmware palette (firmware/esp32/main/ui/layout.h)
#define COL_SURFACE		RGB565(0xebe7e0)
#define COL_SURFACE_HIGH	RGB565(0xdcd6cd)
#define COL_ON_SURFACE		RGB565(0x1c1b1f)
#define COL_PRIMARY		RGB565(0x00639b)
#define COL_ERROR		RGB565(0xb3261e)
#define COL_DONE		RGB565(0x2e7d32)
#define COL_WHITE		RGB565(0xffffff)

#define MARGIN			12
#define HEADER_H		32
#define HEADING_Y		44
#define BODY_Y			84
#define BODY_PITCH		26
#define BODY_LINES		4
#define BAR_Y			204
#define BAR_H			20
#define LINE_LEN		80

static esp_lcd_panel_io_handle_t lcd_io;
static esp_lcd_panel_handle_t lcd_panel;
static SemaphoreHandle_t flushed;
static WORD_ALIGNED_ATTR uint16_t band[LCD_W * BAND_ROWS];	// RGB565, panel byte order; DMA
static int band_y, band_rows;

static struct {
	uint8_t style;
	uint8_t progress;
	char line[1 + BODY_LINES][LINE_LEN + 1];
} scr;

static void fill(int x, int y, int w, int h, uint16_t c)
{
	int y0 = y > band_y ? y : band_y;
	int y1 = y + h < band_y + band_rows ? y + h : band_y + band_rows;
	uint16_t v = __builtin_bswap16(c);

	for (int r = y0; r < y1; r++) {
		uint16_t *p = &band[(r - band_y) * LCD_W + x];

		for (int i = 0; i < w; i++)
			p[i] = v;
	}
}

static uint16_t blend(uint16_t fg, uint16_t bg, unsigned a, unsigned max)
{
	unsigned r = ((fg >> 11) * a + (bg >> 11) * (max - a) + max / 2) / max;
	unsigned g = (((fg >> 5) & 0x3f) * a + ((bg >> 5) & 0x3f) * (max - a) + max / 2) / max;
	unsigned b = ((fg & 0x1f) * a + (bg & 0x1f) * (max - a) + max / 2) / max;

	return r << 11 | g << 5 | b;
}

static const struct font_glyph *glyph(const struct font *f, char c)
{
	unsigned i = (uint8_t)c - f->first;

	if (i >= f->count)
		i = '?' - f->first;
	return &f->glyph[i];
}

static unsigned glyph_pixel(const struct font *f, const struct font_glyph *g, unsigned i)
{
	unsigned bit = i * f->bpp;
	uint8_t b = f->bitmap[g->bitmap + bit / 8];

	return b >> (8 - f->bpp - bit % 8) & ((1u << f->bpp) - 1);
}

static void draw_glyph(const struct font *f, const struct font_glyph *g, int x, int y, uint16_t fg)
{
	unsigned max = (1u << f->bpp) - 1;

	for (int r = 0; r < g->h; r++) {
		uint16_t *row;

		if (y + r < band_y || y + r >= band_y + band_rows)
			continue;
		row = &band[(y + r - band_y) * LCD_W];
		for (int c = 0; c < g->w; c++) {
			unsigned a = glyph_pixel(f, g, r * g->w + c);
			int px = x + c;

			if (a && px >= 0 && px < LCD_W)
				row[px] = __builtin_bswap16(blend(fg, __builtin_bswap16(row[px]), a, max));
		}
	}
}

static void draw_text(const struct font *f, int x, int top, const char *s, uint16_t fg)
{
	int base = top + f->line_height - f->base_line;

	if (top >= band_y + band_rows || top + f->line_height <= band_y)
		return;
	for (; *s && x < LCD_W; s++) {
		const struct font_glyph *g = glyph(f, *s);

		draw_glyph(f, g, x + g->x, base - g->y - g->h, fg);
		x += (g->adv + 8) >> 4;
	}
}

static uint16_t accent(void)
{
	switch (scr.style) {
	case STYLE_DONE:
		return COL_DONE;
	case STYLE_ERROR:
		return COL_ERROR;
	default:
		return COL_PRIMARY;
	}
}

static void render(void)
{
	uint16_t a = accent();

	fill(0, band_y, LCD_W, band_rows, COL_SURFACE);
	fill(0, 0, LCD_W, HEADER_H, a);
	draw_text(&font_header, MARGIN, (HEADER_H - font_header.line_height) / 2, "openrinse stubby", COL_WHITE);
	draw_text(&font_heading, MARGIN, HEADING_Y, scr.line[0], scr.style == STYLE_NORMAL ? COL_ON_SURFACE : a);
	for (int i = 0; i < BODY_LINES; i++)
		draw_text(&font_body, MARGIN, BODY_Y + i * BODY_PITCH, scr.line[1 + i], COL_ON_SURFACE);
	if (scr.progress != PROGRESS_NONE) {
		fill(MARGIN, BAR_Y, LCD_W - 2 * MARGIN, BAR_H, COL_SURFACE_HIGH);
		fill(MARGIN, BAR_Y, (LCD_W - 2 * MARGIN) * scr.progress / 100, BAR_H, a);
	}
}

static bool flush_done(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *edata, void *ctx)
{
	BaseType_t woken = pdFALSE;

	xSemaphoreGiveFromISR(flushed, &woken);
	return woken == pdTRUE;
}

static void redraw_rows(int y0, int y1)
{
	for (band_y = y0 - y0 % BAND_ROWS; band_y < y1; band_y += BAND_ROWS) {
		band_rows = LCD_H - band_y < BAND_ROWS ? LCD_H - band_y : BAND_ROWS;
		render();
		esp_lcd_panel_draw_bitmap(lcd_panel, 0, band_y, LCD_W, band_y + band_rows, band);
		xSemaphoreTake(flushed, portMAX_DELAY);
	}
}

static void redraw(void)
{
	redraw_rows(0, LCD_H);
}

static void panel_setup(void)
{
	esp_lcd_panel_reset(lcd_panel);
	esp_lcd_panel_init(lcd_panel);
	esp_lcd_panel_swap_xy(lcd_panel, true);
	esp_lcd_panel_mirror(lcd_panel, false, true);
	esp_lcd_panel_invert_color(lcd_panel, false);
}

void display_init(void)
{
	spi_bus_config_t bus = {
		.sclk_io_num = PIN_LCD_SCLK,
		.mosi_io_num = PIN_LCD_MOSI,
		.miso_io_num = -1,
		.quadwp_io_num = -1,
		.quadhd_io_num = -1,
		.max_transfer_sz = sizeof(band),
	};
	esp_lcd_panel_io_spi_config_t io_cfg = {
		.cs_gpio_num = PIN_LCD_CS,
		.dc_gpio_num = PIN_LCD_DC,
		.spi_mode = 0,
		.pclk_hz = LCD_PCLK_HZ,
		.trans_queue_depth = 4,
		.lcd_cmd_bits = 8,
		.lcd_param_bits = 8,
	};
	esp_lcd_panel_dev_config_t dev_cfg = {
		.reset_gpio_num = -1,
		.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
		.bits_per_pixel = 16,
	};
	const esp_lcd_panel_io_callbacks_t cbs = { .on_color_trans_done = flush_done };
	gpio_config_t bl = {
		.pin_bit_mask = 1ULL << PIN_LCD_BL,
		.mode = GPIO_MODE_OUTPUT,
	};

	flushed = xSemaphoreCreateBinary();
	ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));
	ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_cfg, &lcd_io));
	ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(lcd_io, &dev_cfg, &lcd_panel));
	ESP_ERROR_CHECK(esp_lcd_panel_io_register_event_callbacks(lcd_io, &cbs, NULL));
	panel_setup();
	scr.progress = PROGRESS_NONE;
	redraw();
	esp_lcd_panel_disp_on_off(lcd_panel, true);
	gpio_set_level(PIN_LCD_BL, 1);
	ESP_ERROR_CHECK(gpio_config(&bl));
}

void display_show(uint8_t style, uint8_t progress, const char *text, size_t len)
{
	unsigned l = 0, k = 0;

	memset(&scr, 0, sizeof(scr));
	scr.style = style;
	scr.progress = progress;
	for (size_t i = 0; i < len && l <= BODY_LINES; i++) {
		char c = text[i];

		if (c == '\n') {
			l++;
			k = 0;
		} else if (c != '\r' && k < LINE_LEN) {
			scr.line[l][k++] = c >= 0x20 && c <= 0x7e ? c : '?';
		}
	}
	redraw();
}

void display_progress(uint8_t progress)
{
	if (progress == scr.progress)
		return;
	scr.progress = progress;
	redraw_rows(BAR_Y, BAR_Y + BAR_H);
}

void display_reinit(void)
{
	panel_setup();
	redraw();
	esp_lcd_panel_disp_on_off(lcd_panel, true);
}
