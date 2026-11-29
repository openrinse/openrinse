// Placeholder UI (stage 1 layout, stage 2 menu).
//
// Display: ST7789V 240x320 on SPI2 (GPIO matrix), used as 320x240 landscape, RGB565.
// GPIO17 is shared with the STM32 reset, so the panel is reset by command (SWRESET), not by pin.
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "driver/touch_sens.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_st7789.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_task_wdt.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "board.h"
#include "cart.h"
#include "config.h"
#include "cycles.h"
#include "link_master.h"
#include "net.h"
#include "stm32.h"
#include "stm32_update.h"
#include "ui.h"
#include "wallclock.h"

static const char *TAG = "ui";

#define LCD_H_RES		320
#define LCD_V_RES		240
#define LCD_PCLK_HZ		(20 * 1000 * 1000)

#define TONE_DUTY		200
#define KEY_HZ			4200
#define KEY_MS			14
#define PANEL_SLPOUT_MS		5	// ST7789V datasheet 9.1.12: 5 ms before the next command
#define TOUCH_DEBOUNCE_SAMPLES	5	// 50 ms; isolated low samples were seen without a touch
#define TOUCH_COOLDOWN_MS	2000	// opening the door touches the handle electrode repeatedly
#define INPUT_PERIOD_MS		10
#define TICK_MS			100
#define PANEL_REINIT_US		150000
#define MSG_US			3000000
#define DOOR_RELEASE_MS		600	// stock
#define END_TIMEOUT_US		30000000

#define LED_MODE		LEDC_LOW_SPEED_MODE
#define LED_TIMER		LEDC_TIMER_1
#define LED_CH_KEYS		LEDC_CHANNEL_1
#define LED_CH_BL		LEDC_CHANNEL_2
#define LED_PWM_HZ		20000
#define LED_FULL		1024	// 10 bit, constant high
#define FADE_OUT_MS		3000
#define FADE_IN_MS		500
#define BL_PWM			1	// 0: backlight on/off only, off at the end of the fade-out
// Visible area behind the front bezel (test pattern photo, rev 2.4): about 5 px hidden left, right and top, 3 px
// at the bottom. Padding keeps about 7..10 px visible margin.
#define PAD_LEFT		15
#define PAD_RIGHT		12
#define PAD_TOP			12
#define PAD_BOTTOM		12
#define TANK_W			14
#define TANK_H			20
#define TANK_X			38	// right edge to tank, leaves room for the Wi-Fi symbol

// Light theme: dark colours on this panel suffer most from the narrow viewing angle
#define COL_BG			0xebe7e0
#define COL_TEXT		0x1c1b1f
#define COL_MUTED		0x5d5a55
#define COL_TRACK		0xd2cdc4
#define COL_ACCENT		0x00639b
#define COL_WARN		0x8a5100
#define COL_FAULT		0xb3261e

enum key { KEY_PREV, KEY_NEXT, KEY_OK, KEY_TOUCH, BTN_COUNT = KEY_TOUCH };

enum screen {
	SCR_IDLE, SCR_RUNNING, SCR_PAUSED, SCR_FAULT, SCR_END, SCR_LINK, SCR_UPDATE, SCR_SETTINGS, SCR_CASSETTE,
	SCR_CYCLES, SCR_CUSTOM, SCR_VISIBLE
};

enum idle_item { IDLE_START, IDLE_CHOOSE, IDLE_CASSETTE, IDLE_SETTINGS, IDLE_ITEMS };

enum custom_item { CUS_TIME, CUS_TEMP, CUS_START, CUS_BACK, CUS_ITEMS };

enum settings_item {
	SET_FILL, SET_REMOTE_START, SET_DOSE_WITHOUT_CASSETTE, SET_CYCLES, SET_NETWORK, SET_BACK, SET_ITEMS
};

// Cycle list and visibility list: one entry per enum cycle_id, then back
#define LIST_BACK		CYC_COUNT

enum cassette_item { CAS_REFILL, CAS_BACK, CAS_ITEMS };

enum standby { SB_AWAKE, SB_FADING, SB_DARK };

static const int btn_pin[BTN_COUNT] = { PIN_BTN_PREV, PIN_BTN_NEXT, PIN_BTN_OK };
static int btn_idle[BTN_COUNT];
static volatile bool btn_down[BTN_COUNT];
static volatile unsigned btn_presses[BTN_COUNT];

static touch_sensor_handle_t touch;
static touch_channel_handle_t touch_ch;
static uint32_t touch_base;
static volatile uint32_t touch_smooth;
static volatile unsigned touch_events;
static volatile uint32_t user_inputs;
static volatile uint32_t fade_req;	// seq << 24 | duty << 12 | ms; applied by the input task

struct tone {
	int hz;
	int ms;
};

static QueueHandle_t tone_q;
static QueueHandle_t key_q;
static esp_lcd_panel_io_handle_t lcd_io;
static esp_lcd_panel_handle_t lcd_panel;
static lv_display_t *lcd_disp;
static volatile bool alive;

static lv_obj_t *lbl_clock, *lbl_wifi, *tank, *tank_fill;
static lv_obj_t *lbl_main, *lbl_sub, *lbl_detail, *lbl_extra, *lbl_hint, *bar;

// UI state, LVGL task only
static uint8_t idle_sel = IDLE_START;
static bool cycles_open;
static uint8_t cycles_sel;
static bool custom_open;
static uint8_t custom_sel;
static struct cycle_sel custom = { CYC_CUSTOM, CUSTOM_DEFAULT_MIN, CUSTOM_DEFAULT_TEMP };
static bool settings_open;
static uint8_t settings_sel;
static bool visible_open;
static uint8_t visible_sel;
static bool cassette_open;
static uint8_t cassette_sel;
static bool cassette_confirm;
static bool cart_reading;
static uint32_t cart_seen;
static uint8_t fault_acked;
static uint32_t end_seen;
static bool saw_cycle;
static bool upd_fail_acked = true;
static uint8_t paused_sel;
static uint16_t cycle_total_s;
static uint32_t cmd_seen;
static int64_t msg_until;
static char msg[48];
static uint32_t inputs_seen;
static int64_t fade_end_us;
static struct link_led led_normal = { .mode = LINK_LED_AUTO, .brightness = 255 };
static struct link_led led_req;
static bool led_pending;
static uint32_t flushes_started;
static volatile uint32_t flushes_done;

static volatile enum standby standby;
static volatile bool standby_req, wake_req;
static volatile bool pattern_req;
static lv_obj_t *pattern;
static volatile uint8_t shown_scr;

// ---- display ----

static void lcd_init(esp_lcd_panel_io_handle_t *io, esp_lcd_panel_handle_t *panel)
{
	spi_bus_config_t bus = {
		.sclk_io_num = PIN_LCD_SCLK,
		.mosi_io_num = PIN_LCD_MOSI,
		.miso_io_num = -1,
		.quadwp_io_num = -1,
		.quadhd_io_num = -1,
		.max_transfer_sz = LCD_H_RES * 20 * 2,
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

static void flush_started_cb(lv_event_t *e)
{
	flushes_started++;
}

// Replaces the esp_lvgl_port callback to count finished transfers
static bool flush_done_cb(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *edata, void *ctx)
{
	flushes_done++;
	lv_display_flush_ready(ctx);
	return false;
}

static void flush_hooks_init(void)
{
	const esp_lcd_panel_io_callbacks_t cbs = { .on_color_trans_done = flush_done_cb };

	lv_display_add_event_cb(lcd_disp, flush_started_cb, LV_EVENT_FLUSH_START, NULL);
	ESP_ERROR_CHECK(esp_lcd_panel_io_register_event_callbacks(lcd_io, &cbs, lcd_disp));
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
	if (standby == SB_DARK) {
		esp_lcd_panel_disp_sleep(lcd_panel, true);
	} else {
		esp_lcd_panel_disp_on_off(lcd_panel, true);
		lv_obj_invalidate(lv_screen_active());
	}
	lvgl_port_unlock();
}

// ---- key LEDs and backlight ----

static void leds_init(void)
{
	ledc_timer_config_t t = {
		.speed_mode = LED_MODE,
		.duty_resolution = LEDC_TIMER_10_BIT,
		.timer_num = LED_TIMER,
		.freq_hz = LED_PWM_HZ,
		.clk_cfg = LEDC_AUTO_CLK,
	};
	ledc_channel_config_t c = {
		.gpio_num = PIN_KEY_LED,
		.speed_mode = LED_MODE,
		.channel = LED_CH_KEYS,
		.timer_sel = LED_TIMER,
		.duty = 0,
	};

	ESP_ERROR_CHECK(ledc_timer_config(&t));
	ESP_ERROR_CHECK(ledc_channel_config(&c));
	if (BL_PWM) {
		c.gpio_num = PIN_LCD_BL;
		c.channel = LED_CH_BL;
		ESP_ERROR_CHECK(ledc_channel_config(&c));
	}
}

// Software fade: the ESP32 LEDC hardware fade cannot be stopped (no SOC_LEDC_SUPPORT_FADE_STOP)
static void leds_fade(uint32_t duty, int ms)
{
	static uint8_t seq;

	fade_req = (uint32_t)++seq << 24 | duty << 12 | ms;
}

static void leds_step(void)
{
	static uint32_t req_seen;
	static int duty, steps_left;
	uint32_t req = fade_req;
	int target = req >> 12 & 0xfff;

	if (req != req_seen) {
		req_seen = req;
		steps_left = (req & 0xfff) / INPUT_PERIOD_MS;
	}
	if (duty == target)
		return;
	if (steps_left > 1)
		duty += (target - duty) / steps_left--;
	else
		duty = target;
	ledc_set_duty(LED_MODE, LED_CH_KEYS, duty);
	ledc_update_duty(LED_MODE, LED_CH_KEYS);
	if (BL_PWM) {
		ledc_set_duty(LED_MODE, LED_CH_BL, duty);
		ledc_update_duty(LED_MODE, LED_CH_BL);
	}
}

static void lights_on(void)
{
	leds_fade(LED_FULL, FADE_IN_MS);
	if (!BL_PWM)
		gpio_set_level(PIN_LCD_BL, 1);
}

// ---- inputs ----

static void buttons_init(void)
{
	// idle low, pressed high, external pull-downs; GPIO34/35 have no internal pulls
	gpio_config_t in = {
		.mode = GPIO_MODE_INPUT,
	};

	for (int i = 0; i < BTN_COUNT; i++)
		in.pin_bit_mask |= 1ULL << btn_pin[i];
	ESP_ERROR_CHECK(gpio_config(&in));
	vTaskDelay(pdMS_TO_TICKS(20));
	// level at boot is taken as idle; buttons are not expected to be held during boot
	for (int i = 0; i < BTN_COUNT; i++)
		btn_idle[i] = gpio_get_level(btn_pin[i]);
}

static void touch_init(void)
{
	touch_sensor_sample_config_t sample[] = {
		TOUCH_SENSOR_V1_DEFAULT_SAMPLE_CONFIG(5.0, TOUCH_VOLT_LIM_L_0V5, TOUCH_VOLT_LIM_H_1V7),
	};
	touch_sensor_config_t sens_cfg = TOUCH_SENSOR_DEFAULT_BASIC_CONFIG(1, sample);
	touch_channel_config_t ch_cfg = {
		.abs_active_thresh = { 0 },
		.charge_speed = TOUCH_CHARGE_SPEED_7,
		.init_charge_volt = TOUCH_INIT_CHARGE_VOLT_DEFAULT,
		.group = TOUCH_CHAN_TRIG_GROUP_BOTH,
	};
	touch_sensor_filter_config_t filter = TOUCH_SENSOR_DEFAULT_FILTER_CONFIG();
	uint32_t v;

	ESP_ERROR_CHECK(touch_sensor_new_controller(&sens_cfg, &touch));
	ESP_ERROR_CHECK(touch_sensor_new_channel(touch, TOUCH_CHAN, &ch_cfg, &touch_ch));
	ESP_ERROR_CHECK(touch_sensor_config_filter(touch, &filter));
	ESP_ERROR_CHECK(touch_sensor_enable(touch));
	for (int i = 0; i < 3; i++)
		ESP_ERROR_CHECK(touch_sensor_trigger_oneshot_scanning(touch, 2000));
	ESP_ERROR_CHECK(touch_sensor_disable(touch));
	touch_channel_read_data(touch_ch, TOUCH_CHAN_DATA_TYPE_SMOOTH, &v);
	touch_base = v;
	ESP_ERROR_CHECK(touch_sensor_enable(touch));
	ESP_ERROR_CHECK(touch_sensor_start_continuous_scanning(touch));
	ESP_LOGI(TAG, "touch T7 baseline %lu", (unsigned long)touch_base);
}

static bool touch_active(uint32_t smooth)
{
	return smooth < touch_base * 85 / 100;
}

static void key_event(uint8_t key)
{
	xQueueSend(key_q, &key, 0);
	ui_beep(KEY_HZ, KEY_MS);
}

// No beep and no command when the door release would not act: door open, or a cycle running.
static bool touch_accept(void)
{
	static int64_t last_us;
	int64_t now = esp_timer_get_time();
	struct linkm_snapshot snap;

	if (last_us && now - last_us < TOUCH_COOLDOWN_MS * 1000LL)
		return false;
	last_us = now;
	linkm_get(&snap);
	if (!snap.up || !snap.status_valid)
		return true;
	return !(snap.st.inputs & LINK_IN_DOOR_OPEN) && snap.st.state != LINK_ST_RUNNING &&
	       snap.st.state != LINK_ST_CANCELLING && snap.st.state != LINK_ST_PREFILL;
}

static void input_task(void *arg)
{
	bool was_touched = false;
	unsigned touch_run = 0;
	uint32_t nrst_seen = stm32_nrst_count();
	int64_t nrst_us = 0;

	ESP_ERROR_CHECK(esp_task_wdt_add(NULL));
	for (;;) {
		uint32_t smooth;

		esp_task_wdt_reset();
		if (stm32_nrst_count() != nrst_seen) {
			nrst_seen = stm32_nrst_count();
			nrst_us = esp_timer_get_time();
		}
		if (nrst_us && gpio_get_level(PIN_STM_NRST) && esp_timer_get_time() - nrst_us > PANEL_REINIT_US) {
			nrst_us = 0;
			panel_reinit();
		}

		for (int i = 0; i < BTN_COUNT; i++) {
			bool down = gpio_get_level(btn_pin[i]) != btn_idle[i];

			if (down && !btn_down[i]) {
				btn_presses[i]++;
				key_event(i);
				user_inputs++;
			}
			btn_down[i] = down;
		}
		touch_channel_read_data(touch_ch, TOUCH_CHAN_DATA_TYPE_SMOOTH, &smooth);
		touch_smooth = smooth;
		touch_run = touch_active(smooth) ? touch_run + 1 : 0;
		if (touch_run == TOUCH_DEBOUNCE_SAMPLES && !was_touched) {
			touch_events++;
			was_touched = true;
			if (touch_accept())
				key_event(KEY_TOUCH);
			user_inputs++;
		} else if (!touch_run) {
			was_touched = false;
		}
		leds_step();
		vTaskDelay(pdMS_TO_TICKS(INPUT_PERIOD_MS));
	}
}

// ---- tone ----

static void tone_init(void)
{
	ledc_timer_config_t t = {
		.speed_mode = LEDC_HIGH_SPEED_MODE,
		.duty_resolution = LEDC_TIMER_10_BIT,
		.timer_num = LEDC_TIMER_0,
		.freq_hz = 2700,
		.clk_cfg = LEDC_AUTO_CLK,
	};
	ledc_channel_config_t c = {
		.gpio_num = PIN_TONE,
		.speed_mode = LEDC_HIGH_SPEED_MODE,
		.channel = LEDC_CHANNEL_0,
		.timer_sel = LEDC_TIMER_0,
		.duty = 0,
	};

	ESP_ERROR_CHECK(ledc_timer_config(&t));
	ESP_ERROR_CHECK(ledc_channel_config(&c));
}

static void tone_task(void *arg)
{
	struct tone t;

	for (;;) {
		xQueueReceive(tone_q, &t, portMAX_DELAY);
		gpio_set_level(PIN_AMP, 1);
		ledc_set_freq(LEDC_HIGH_SPEED_MODE, LEDC_TIMER_0, t.hz);
		ledc_set_duty(LEDC_HIGH_SPEED_MODE, LEDC_CHANNEL_0, TONE_DUTY);
		ledc_update_duty(LEDC_HIGH_SPEED_MODE, LEDC_CHANNEL_0);
		vTaskDelay(pdMS_TO_TICKS(t.ms));
		ledc_set_duty(LEDC_HIGH_SPEED_MODE, LEDC_CHANNEL_0, 0);
		ledc_update_duty(LEDC_HIGH_SPEED_MODE, LEDC_CHANNEL_0);
		if (!uxQueueMessagesWaiting(tone_q))
			gpio_set_level(PIN_AMP, 0);
	}
}

void ui_beep(int hz, int ms)
{
	struct tone t = { hz, ms };

	if (tone_q)
		xQueueSend(tone_q, &t, 0);
}

// ---- texts ----

struct fault_text {
	uint8_t code;
	const char *text;
	const char *action;
};

static const struct fault_text faults[] = {
	{ LINK_FAULT_NTC_OPEN,		"Temperature sensor open",	"Check NTC connector" },
	{ LINK_FAULT_NTC_SHORT,		"Temperature sensor short",	"Check NTC wiring" },
	{ LINK_FAULT_NTC_RANGE,		"Temperature out of range",	"Check water temperature, check NTC" },
	{ LINK_FAULT_OVERTEMP,		"Water over temperature",	"Check water temperature, check heater relay" },
	{ LINK_FAULT_HEAT_NO_EFFECT,	"Insufficient heat",		"Check heater and heater relay" },
	{ LINK_FAULT_PHASE_TIME,	"Phase time exceeded",		"Restart the cycle" },
	{ LINK_FAULT_CYCLE_TIME,	"Cycle time exceeded",		"Restart the cycle" },
	{ LINK_FAULT_OUTPUTS,		"Output safeguard",	"Firmware fault, report the log" },
	{ LINK_FAULT_VALVE_TIME,	"Tank not full after 180 s",	"Check tap and inlet hose" },
	{ LINK_FAULT_AUX_INPUT,		"Dosing pump feedback",		"Check dosing pumps" },
	{ LINK_FAULT_DOOR_RELEASE,	"Door release fault",		"Check door actuator" },
	{ LINK_FAULT_WATCHDOG,		"Power board watchdog reset",	"Report the log if repeated" },
	{ LINK_FAULT_INTERRUPTED,	"Cycle interrupted by reset",	"Run a drain cycle" },
};

static const struct fault_text *fault_lookup(uint8_t code)
{
	for (size_t i = 0; i < sizeof(faults) / sizeof(faults[0]); i++)
		if (faults[i].code == code)
			return &faults[i];
	return NULL;
}

static const char *phase_name(uint8_t type)
{
	static const char *const names[LINK_PH_COUNT] = {
		[LINK_PH_EMPTY]		= "Draining",
		[LINK_PH_DRAIN]		= "Draining",
		[LINK_PH_FILL]		= "Filling",
		[LINK_PH_BATH]		= "Washing",
		[LINK_PH_BATH_PULSED]	= "Rinsing",
		[LINK_PH_DRY]		= "Drying",
		[LINK_PH_WAIT]		= "Waiting",
		[LINK_PH_DOOR_DRY]	= "Drying",
	};

	return type < LINK_PH_COUNT ? names[type] : "?";
}

static const char *pause_reason(uint8_t r)
{
	switch (r) {
	case LINK_PAUSE_USER:
		return "Paused";
	case LINK_PAUSE_DOOR:
		return "Door open";
	case LINK_PAUSE_WATER:
		return "Tank not full";
	}
	return "Paused";
}

static const char *end_text(uint16_t reason)
{
	switch (reason) {
	case LINK_END_DONE:
		return "Cycle finished";
	case LINK_END_CANCELLED:
		return "Cycle cancelled";
	case LINK_END_ABORTED:
		return "Cycle fault";
	case LINK_END_START_FAILED:
		return "Start failed";
	}
	return "Cycle ended";
}

static const char *idle_text(uint8_t item)
{
	switch (item) {
	case IDLE_CHOOSE:
		return "Choose cycle";
	case IDLE_CASSETTE:
		return "Cassette";
	case IDLE_SETTINGS:
		return "Settings";
	}
	return "Start";
}

static const char *fill_text(void)
{
	return config_get(CONFIG_FILL) == LINK_FILL_YV ? "Fill: supply" : "Fill: manual";
}

static void fmt_duration(char *buf, size_t len, unsigned s)
{
	unsigned min = (s + 30) / 60;

	if (min >= 60)
		snprintf(buf, len, "%u:%02u h", min / 60, min % 60);
	else
		snprintf(buf, len, "%u min", min);
}

static const char *cycle_title(const struct cycle_sel *sel)
{
	static char buf[32];

	if (sel->id != CYC_CUSTOM)
		return cycle_get(sel->id)->name;
	snprintf(buf, sizeof(buf), "Custom %u min %u \xc2\xb0" "C", sel->minutes, sel->temp_c);
	return buf;
}

static void cycle_summary(char *buf, size_t len, const struct cycle_sel *sel)
{
	char d[16];
	uint8_t t = cycle_max_temp(sel);

	fmt_duration(d, sizeof(d), cycle_duration_s(sel));
	if (t)
		snprintf(buf, len, "About %s, up to %u \xc2\xb0" "C", d, t);
	else
		snprintf(buf, len, "About %s, no heating", d);
}

static uint8_t step_sel(uint8_t sel, uint8_t key, uint8_t count)
{
	return key == KEY_PREV ? (sel + count - 1) % count : (sel + 1) % count;
}

// Cycle list: hidden cycles are skipped, back is always shown
static uint8_t step_visible(uint8_t sel, uint8_t key)
{
	do
		sel = step_sel(sel, key, LIST_BACK + 1);
	while (sel != LIST_BACK && !config_cycle_visible(sel));
	return sel;
}

static unsigned visible_count(void)
{
	unsigned n = 0;

	for (uint8_t i = 0; i < CYC_COUNT; i++)
		n += config_cycle_visible(i);
	return n;
}

static void fmt_time(char *buf, size_t len, unsigned s)
{
	if (s >= 3600)
		snprintf(buf, len, "%u:%02u:%02u", s / 3600, s / 60 % 60, s % 60);
	else
		snprintf(buf, len, "%u:%02u", s / 60, s % 60);
}

static void fmt_temp(char *buf, size_t len, int16_t dc)
{
	if (dc == LINK_TEMP_INVALID)
		snprintf(buf, len, "--.-");
	else
		snprintf(buf, len, "%s%d.%d", dc < 0 ? "-" : "", (dc < 0 ? -dc : dc) / 10, (dc < 0 ? -dc : dc) % 10);
}

// Finish time for a cycle of s seconds from now; false without valid wall time
static bool fmt_ready(char *buf, size_t len, unsigned s)
{
	struct tm tm;

	if (!wallclock_local(time(NULL) + s, &tm))
		return false;
	snprintf(buf, len, "Ready at %02d:%02d", tm.tm_hour, tm.tm_min);
	return true;
}

// ---- screen logic ----

static enum screen select_screen(const struct linkm_snapshot *s, const struct stm32_upd_progress *u)
{
	if (u->state == UPD_RUNNING || (u->state == UPD_FAILED && !upd_fail_acked))
		return SCR_UPDATE;
	if (!s->up || !s->status_valid)
		return SCR_LINK;
	switch (s->st.state) {
	case LINK_ST_IDLE:
		if (saw_cycle && s->cycle_ends != end_seen)
			return SCR_END;
		if (s->st.fault && s->st.fault != fault_acked)
			return SCR_FAULT;
		if (visible_open)
			return SCR_VISIBLE;
		if (settings_open)
			return SCR_SETTINGS;
		if (custom_open)
			return SCR_CUSTOM;
		if (cycles_open)
			return SCR_CYCLES;
		return cassette_open ? SCR_CASSETTE : SCR_IDLE;
	case LINK_ST_PAUSED:
		return SCR_PAUSED;
	default:
		return SCR_RUNNING;
	}
}

__attribute__((format(printf, 1, 2)))
static void show_msg(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(msg, sizeof(msg), fmt, ap);
	va_end(ap);
	msg_until = esp_timer_get_time() + MSG_US;
}

static void command(uint8_t type, const uint8_t *p, uint8_t len)
{
	if (linkm_command_async(type, p, len) != LINK_RES_OK)
		show_msg("Busy, try again");
}

static void start(const struct cycle_sel *sel)
{
	if (!cart_request(CART_OP_START, sel, config_get(CONFIG_FILL)))
		show_msg("Busy, try again");
}

static void start_drain(void)
{
	struct link_start s = { .recipe = LINK_RCP_DRAIN };
	uint8_t p[6];

	command(LINK_START, p, link_enc_start(&s, p));
}

static void cart_op(enum cart_op op)
{
	if (cart_request(op, NULL, 0))
		cart_reading = true;
	else
		show_msg("Busy, try again");
}

static void cassette_key(uint8_t key, const struct cart_snapshot *c)
{
	if (cassette_confirm) {
		cassette_confirm = false;
		if (key == KEY_OK)
			cart_op(CART_OP_REFILL);
		return;
	}
	if (key != KEY_OK)
		cassette_sel = step_sel(cassette_sel, key, CAS_ITEMS);
	else if (cassette_sel == CAS_BACK)
		cassette_open = false;
	else if (cart_reading)
		show_msg("Busy, try again");
	else if (!c->valid || !c->ci.present)
		show_msg("No cassette");
	else if (!c->ci.full)
		show_msg("Unknown cassette type");
	else
		cassette_confirm = true;
}

static void cycles_key(uint8_t key)
{
	struct cycle_sel sel = { .id = cycles_sel };

	if (key != KEY_OK) {
		cycles_sel = step_visible(cycles_sel, key);
	} else if (cycles_sel == LIST_BACK) {
		cycles_open = false;
	} else if (cycles_sel == CYC_CUSTOM) {
		config_recent(&custom);
		custom.id = CYC_CUSTOM;
		custom_open = true;
		custom_sel = CUS_TIME;
	} else {
		start(&sel);
	}
}

static void custom_key(uint8_t key)
{
	if (key != KEY_OK)
		custom_sel = step_sel(custom_sel, key, CUS_ITEMS);
	else if (custom_sel == CUS_TIME)
		custom.minutes = custom_next_minutes(custom.minutes);
	else if (custom_sel == CUS_TEMP)
		custom.temp_c = custom_next_temp(custom.temp_c);
	else if (custom_sel == CUS_START)
		start(&custom);
	else
		custom_open = false;
}

static void toggle(enum config_key k, unsigned bit)
{
	if (config_set(k, config_get(k) ^ bit, CONFIG_SRC_DEVICE) != ESP_OK)
		show_msg("Setting not stored");
}

static void settings_key(uint8_t key)
{
	if (key != KEY_OK) {
		settings_sel = step_sel(settings_sel, key, SET_ITEMS);
		return;
	}
	switch (settings_sel) {
	case SET_FILL:
		toggle(CONFIG_FILL, 1);
		break;
	case SET_REMOTE_START:
		toggle(CONFIG_REMOTE_START, 1);
		break;
	case SET_DOSE_WITHOUT_CASSETTE:
		toggle(CONFIG_DOSE_WITHOUT_CASSETTE, 1);
		break;
	case SET_CYCLES:
		visible_open = true;
		visible_sel = 0;
		break;
	case SET_NETWORK:
		break;
	default:
		settings_open = false;
	}
}

static void visible_key(uint8_t key)
{
	if (key != KEY_OK)
		visible_sel = step_sel(visible_sel, key, LIST_BACK + 1);
	else if (visible_sel == LIST_BACK)
		visible_open = false;
	else if (config_cycle_visible(visible_sel) && visible_count() == 1)
		show_msg("One cycle must stay visible");
	else
		toggle(CONFIG_HIDDEN_CYCLES, 1u << visible_sel);
}

static void door_release(void)
{
	struct link_door_release d = { .ms = DOOR_RELEASE_MS };
	uint8_t p[2];

	command(LINK_DOOR_RELEASE, p, link_enc_door_release(&d, p));
}

static void end_dismiss(const struct linkm_snapshot *s)
{
	end_seen = s->cycle_ends;
	saw_cycle = false;
}

static bool end_expired(enum screen scr)
{
	static int64_t since;

	if (scr != SCR_END) {
		since = 0;
		return false;
	}
	if (!since)
		since = esp_timer_get_time();
	return esp_timer_get_time() - since >= END_TIMEOUT_US;
}

static void handle_key(enum screen scr, uint8_t key, const struct linkm_snapshot *s, const struct cart_snapshot *c)
{
	struct cycle_sel recent;

	// As stock: no door release while a cycle runs (pause first, or force the door open)
	if (key == KEY_TOUCH) {
		if (scr != SCR_LINK && scr != SCR_UPDATE && scr != SCR_RUNNING)
			door_release();
		return;
	}
	switch (scr) {
	case SCR_IDLE:
		if (key != KEY_OK) {
			idle_sel = step_sel(idle_sel, key, IDLE_ITEMS);
		} else if (idle_sel == IDLE_SETTINGS) {
			settings_open = true;
			settings_sel = SET_FILL;
		} else if (idle_sel == IDLE_CASSETTE) {
			cassette_open = true;
			cassette_sel = CAS_REFILL;
			cassette_confirm = false;
			cart_op(CART_OP_READ);
		} else if (idle_sel == IDLE_CHOOSE) {
			config_recent(&recent);
			cycles_open = true;
			cycles_sel = recent.id;
		} else {
			config_recent(&recent);
			start(&recent);
		}
		break;
	case SCR_CYCLES:
		cycles_key(key);
		break;
	case SCR_CUSTOM:
		custom_key(key);
		break;
	case SCR_SETTINGS:
		settings_key(key);
		break;
	case SCR_VISIBLE:
		visible_key(key);
		break;
	case SCR_CASSETTE:
		cassette_key(key, c);
		break;
	case SCR_RUNNING:
		if (key == KEY_OK && s->st.state != LINK_ST_CANCELLING)
			command(LINK_PAUSE, NULL, 0);
		break;
	case SCR_PAUSED:
		if (key != KEY_OK)
			paused_sel ^= 1;
		else
			command(paused_sel ? LINK_CANCEL : LINK_RESUME, NULL, 0);
		break;
	case SCR_FAULT:
		if (key != KEY_OK)
			break;
		fault_acked = s->st.fault;
		if (s->st.fault == LINK_FAULT_INTERRUPTED)
			start_drain();
		break;
	case SCR_END:
		end_dismiss(s);
		break;
	case SCR_UPDATE:
		if (key == KEY_OK)
			upd_fail_acked = true;
		break;
	case SCR_LINK:
		if (key == KEY_OK && s->incompatible) {
			int err = stm32_update_request(true);

			if (err != UPD_OK)
				show_msg("Update: %s", stm32_update_err_str(err));
		}
		break;
	}
}

static void cart_result(const struct cart_snapshot *c)
{
	if (c->done == cart_seen)
		return;
	cart_seen = c->done;
	cart_reading = false;
	if (c->op == CART_OP_START && c->res != CART_OK)
		show_msg("Not started: %s", cart_res_str(c->res));
	else if (c->res != CART_OK)
		show_msg("%s", cart_res_str(c->res));
	else if (c->op == CART_OP_REFILL)
		show_msg("Cassette reset");
	else if (c->op == CART_OP_START && c->start.link_res == LINK_RES_OK && c->start.use == CART_USE_EMPTY &&
		 !c->start.dosing)
		show_msg("Cassette empty");
	else if (c->op == CART_OP_START && c->start.link_res == LINK_RES_OK && c->start.use == CART_USE_ABSENT &&
		 !c->start.dosing)
		show_msg("No cassette: no dosing");
	else if (c->op == CART_OP_START && c->start.link_res == LINK_RES_OK && (c->start.flags & LINK_START_PRIME))
		show_msg("New cassette: priming");
	else if (c->op == CART_OP_START && c->start.link_res == LINK_RES_OK && (c->start.flags & LINK_START_PURGE))
		show_msg("Last cassette wash: purging");
}

static void track(const struct linkm_snapshot *s, const struct stm32_upd_progress *u,
		  const struct cart_snapshot *c)
{
	static uint8_t upd_state;

	if (u->state != upd_state && u->state == UPD_FAILED)
		upd_fail_acked = false;
	upd_state = u->state;
	if (!s->status_valid)
		return;
	if (!s->st.fault)
		fault_acked = 0;
	if (s->st.state == LINK_ST_IDLE) {
		cycle_total_s = 0;
	} else {
		idle_sel = IDLE_START;
		settings_open = false;
		visible_open = false;
		cassette_open = false;
		cassette_confirm = false;
		cycles_open = false;
		custom_open = false;
		if (!saw_cycle)
			end_seen = s->cycle_ends;
		saw_cycle = true;
		if (s->st.remaining_s > cycle_total_s)
			cycle_total_s = s->st.remaining_s;
	}
	if (s->st.state != LINK_ST_PAUSED)
		paused_sel = 0;
	if (s->cmd_count != cmd_seen) {
		cmd_seen = s->cmd_count;
		if (s->cmd_result != LINK_RES_OK)
			show_msg("Refused: %s", linkm_result_str(s->cmd_result));
	}
	cart_result(c);
}

static void show_bar(int percent)
{
	if (percent < 0) {
		lv_obj_add_flag(bar, LV_OBJ_FLAG_HIDDEN);
		return;
	}
	lv_obj_remove_flag(bar, LV_OBJ_FLAG_HIDDEN);
	lv_bar_set_value(bar, percent, LV_ANIM_OFF);
}

static void visible(lv_obj_t *o, bool show)
{
	if (show == lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) {
		if (show)
			lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
		else
			lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
	}
}

__attribute__((format(printf, 2, 3)))
static void text(lv_obj_t *l, const char *fmt, ...)
{
	char buf[96];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	if (strcmp(lv_label_get_text(l), buf))
		lv_label_set_text(l, buf);
}

static void status_bar(const struct linkm_snapshot *s)
{
	struct tm tm;
	bool wifi = net_wifi_up();

	if (wallclock_local(time(NULL), &tm))
		text(lbl_clock, "%02d:%02d", tm.tm_hour, tm.tm_min);
	else
		text(lbl_clock, "%s", "");
	lv_obj_set_style_text_opa(lbl_wifi, wifi ? LV_OPA_COVER : LV_OPA_40, 0);
	visible(tank, s->status_valid);
	visible(tank_fill, s->status_valid && (s->st.inputs & LINK_IN_TANK_FULL));
}

static void render(enum screen scr, const struct linkm_snapshot *s, const struct stm32_upd_progress *u,
		   const struct cart_snapshot *c)
{
	const struct link_status *st = &s->st;
	const struct fault_text *f;
	char t1[24], t2[24], line[48];
	uint32_t colour = COL_TEXT;
	int percent = -1;
	struct cycle_sel cs;

	status_bar(s);
	text(lbl_extra, "%s", "");
	switch (scr) {
	case SCR_IDLE:
		config_recent(&cs);
		if (idle_sel == IDLE_START) {
			text(lbl_main, "Start %s", cycle_title(&cs));
			cycle_summary(line, sizeof(line), &cs);
			text(lbl_sub, "%s", line);
			if (!fmt_ready(line, sizeof(line), cycle_duration_s(&cs)))
				line[0] = 0;
			text(lbl_detail, "%s", line);
		} else {
			text(lbl_main, "%s", idle_text(idle_sel));
			text(lbl_sub, "%s", "");
			text(lbl_detail, "%s", "");
		}
		text(lbl_extra, "%s", st->inputs & LINK_IN_DOOR_OPEN ? "Door open" : "");
		text(lbl_hint, "%s", idle_sel == IDLE_START ? "OK: start   < >: select" : "OK: open   < >: select");
		break;
	case SCR_CYCLES:
		text(lbl_main, "Choose cycle");
		if (cycles_sel == LIST_BACK) {
			text(lbl_sub, "Back");
			line[0] = 0;
		} else if (cycles_sel == CYC_CUSTOM) {
			text(lbl_sub, "%s", cycle_get(cycles_sel)->name);
			snprintf(line, sizeof(line), "Choose time and temperature");
		} else {
			cs = (struct cycle_sel){ .id = cycles_sel };
			text(lbl_sub, "%s", cycle_get(cycles_sel)->name);
			cycle_summary(line, sizeof(line), &cs);
			if (fmt_ready(t1, sizeof(t1), cycle_duration_s(&cs)))
				text(lbl_extra, "%s", t1);
		}
		text(lbl_detail, "%s", line);
		text(lbl_hint, "%s", cycles_sel == LIST_BACK ? "< >: select   OK: back" :
				     cycles_sel == CYC_CUSTOM ? "< >: select   OK: open" : "< >: select   OK: start");
		break;
	case SCR_CUSTOM:
		text(lbl_main, "Custom");
		if (custom_sel == CUS_TIME)
			text(lbl_sub, "Time: %u min", custom.minutes);
		else if (custom_sel == CUS_TEMP)
			text(lbl_sub, "Temperature: %u \xc2\xb0" "C", custom.temp_c);
		else if (custom_sel == CUS_START)
			text(lbl_sub, "Start");
		else
			text(lbl_sub, "Back");
		cycle_summary(line, sizeof(line), &custom);
		text(lbl_detail, "%s", line);
		if (fmt_ready(t1, sizeof(t1), cycle_duration_s(&custom)))
			text(lbl_extra, "%s", t1);
		text(lbl_hint, "%s", custom_sel == CUS_START ? "< >: select   OK: start" :
				     custom_sel == CUS_BACK ? "< >: select   OK: back" : "< >: select   OK: change");
		break;
	case SCR_SETTINGS:
		text(lbl_main, "Settings");
		line[0] = 0;
		if (settings_sel == SET_FILL) {
			text(lbl_sub, "%s", fill_text());
			snprintf(line, sizeof(line), "%s", config_get(CONFIG_FILL) == LINK_FILL_YV ?
				 "Tank filled by inlet valve" : "Tank filled by hand");
		} else if (settings_sel == SET_REMOTE_START) {
			text(lbl_sub, "Remote start: %s", config_get(CONFIG_REMOTE_START) ? "on" : "off");
		} else if (settings_sel == SET_DOSE_WITHOUT_CASSETTE) {
			text(lbl_sub, "Dose without cassette: %s",
			     config_get(CONFIG_DOSE_WITHOUT_CASSETTE) ? "on" : "off");
			snprintf(line, sizeof(line), "For external reservoir mods");
		} else if (settings_sel == SET_CYCLES) {
			text(lbl_sub, "Cycles");
			snprintf(line, sizeof(line), "%u of %u shown", visible_count(), CYC_COUNT);
		} else if (settings_sel == SET_NETWORK) {
			char ip[16];

			net_ip(ip, sizeof(ip));
			text(lbl_sub, "Network: %s", net_wifi_up() ? "connected" : "not connected");
			snprintf(line, sizeof(line), "%s   IP %s", CONFIG_OPENRINSE_HOSTNAME, ip);
		} else {
			text(lbl_sub, "Back");
		}
		text(lbl_detail, "%s", line);
		text(lbl_hint, "%s", settings_sel == SET_BACK ? "< >: select   OK: back" :
				     settings_sel == SET_CYCLES ? "< >: select   OK: open" :
				     settings_sel == SET_NETWORK ? "< >: select" : "< >: select   OK: change");
		break;
	case SCR_VISIBLE:
		text(lbl_main, "Cycles");
		if (visible_sel == LIST_BACK)
			text(lbl_sub, "Back");
		else
			text(lbl_sub, "%s: %s", cycle_get(visible_sel)->name,
			     config_cycle_visible(visible_sel) ? "shown" : "hidden");
		text(lbl_detail, "%s", "");
		text(lbl_hint, "%s", visible_sel == LIST_BACK ? "< >: select   OK: back" : "< >: select   OK: change");
		break;
	case SCR_CASSETTE:
		text(lbl_main, "Cassette");
		if (cart_reading)
			text(lbl_sub, "Reading");
		else if (!c->valid)
			text(lbl_sub, "Not read");
		else if (!c->ci.present)
			text(lbl_sub, "No cassette");
		else if (c->ci.full)
			text(lbl_sub, "%s %u/%u", c->ci.name, c->ci.count, c->ci.full);
		else
			text(lbl_sub, "%s %u", c->ci.name[0] ? c->ci.name : "Unknown", c->ci.count);
		if (cassette_confirm) {
			text(lbl_detail, "Rewind to %u? OK to confirm", c->ci.full);
			text(lbl_hint, "< >: cancel   OK: confirm");
		} else {
			text(lbl_detail, "%s", cassette_sel == CAS_REFILL ? "[Rewind]   Back" : " Rewind   [Back]");
			text(lbl_hint, "< >: select   OK: confirm");
		}
		break;
	case SCR_RUNNING:
		if (st->state == LINK_ST_PREFILL)
			text(lbl_main, "Filling tank");
		else if (st->state == LINK_ST_CANCELLING)
			text(lbl_main, "Cancelling: draining");
		else
			text(lbl_main, "%s", phase_name(st->phase_type));
		fmt_time(t1, sizeof(t1), st->remaining_s);
		text(lbl_sub, "%s   %s left", cycle_recipe_name(st->recipe), t1);
		fmt_temp(t2, sizeof(t2), st->temp_dc);
		if (st->setpoint_c)
			text(lbl_detail, "Water %s \xc2\xb0" "C   Setpoint %u \xc2\xb0" "C%s", t2,
					      st->setpoint_c, st->flags & LINK_FL_NO_DOSE ? "   No dosing" : "");
		else
			text(lbl_detail, "Water %s \xc2\xb0" "C%s", t2,
					      st->flags & LINK_FL_NO_DOSE ? "   No dosing" : "");
		if (st->state != LINK_ST_CANCELLING && fmt_ready(line, sizeof(line), st->remaining_s))
			text(lbl_extra, "%s", line);
		if (cycle_total_s)
			percent = 100 * (cycle_total_s - st->remaining_s) / cycle_total_s;
		text(lbl_hint, "%s", st->state == LINK_ST_CANCELLING ? "" : "OK: pause");
		break;
	case SCR_PAUSED:
		colour = COL_WARN;
		text(lbl_main, "%s", pause_reason(st->pause_reason));
		fmt_time(t1, sizeof(t1), st->remaining_s);
		text(lbl_sub, "%s remaining", t1);
		text(lbl_detail, "%s", paused_sel ? "  Resume   [Cancel]" : "[Resume]   Cancel");
		text(lbl_hint, "< >: select   OK: confirm");
		break;
	case SCR_FAULT:
		colour = COL_FAULT;
		f = fault_lookup(st->fault);
		text(lbl_main, "Fault 0x%02x", st->fault);
		text(lbl_sub, "%s", f ? f->text : "Unknown fault");
		text(lbl_detail, "%s", f ? f->action : "");
		text(lbl_hint, "%s", st->fault == LINK_FAULT_INTERRUPTED ? "OK: drain" : "OK: acknowledge");
		break;
	case SCR_END:
		text(lbl_main, "%s", end_text(s->end_reason));
		fmt_time(t1, sizeof(t1), s->end_active_s);
		text(lbl_sub, "Duration %s", t1);
		text(lbl_detail, "%s", "");
		text(lbl_hint, "OK: continue");
		break;
	case SCR_LINK:
		if (s->incompatible) {
			colour = COL_WARN;
			text(lbl_main, "Power board update");
			text(lbl_sub, "Firmware protocol %u, required %u", s->info.proto, LINK_PROTO);
			text(lbl_detail, "%s", stm32_image_present() ? "Update writes the included firmware" :
					       "No power board firmware included");
			text(lbl_hint, "%s", stm32_image_present() ? "OK: update" : "");
			break;
		}
		colour = COL_FAULT;
		if (!s->ever_up) {
			colour = COL_TEXT;
			text(lbl_main, "Connecting");
		} else {
			text(lbl_main, "Link fault");
		}
		text(lbl_sub, "No reply from power board for %lu s",
				      (unsigned long)(s->down_ms / 1000));
		text(lbl_detail, "%s", "");
		text(lbl_hint, "%s", "");
		break;
	case SCR_UPDATE:
		text(lbl_main, "Power board update");
		if (u->state == UPD_FAILED) {
			colour = COL_FAULT;
			text(lbl_sub, "Failed: %s, %s", stm32_update_step_str(u->err_step),
					      stm32_update_err_str(u->err));
			text(lbl_hint, "OK: dismiss");
		} else {
			text(lbl_sub, "%s %u %%", stm32_update_step_str(u->step), u->percent);
			text(lbl_hint, "Do not switch off");
			percent = u->percent;
		}
		text(lbl_detail, "%s", "");
		break;
	}
	if (esp_timer_get_time() < msg_until)
		text(lbl_hint, "%s", msg);
	lv_obj_set_style_text_color(lbl_main, lv_color_hex(colour), 0);
	show_bar(percent);
}

// ---- interior LED ----

// Single place for LED commands; retried while the queue is busy or the link is down
static void interior_led(const struct link_led *l)
{
	led_req = *l;
	led_pending = true;
}

static void interior_led_send(const struct linkm_snapshot *s)
{
	uint8_t p[LINK_PAYLOAD_MAX];

	if (led_pending && s->up && linkm_command_async(LINK_LED, p, link_enc_led_ext(&led_req, p)) == LINK_RES_OK)
		led_pending = false;
}

// ---- standby ----

static bool standby_allowed(enum screen scr)
{
	return scr == SCR_IDLE || scr == SCR_SETTINGS || scr == SCR_VISIBLE || scr == SCR_CASSETTE ||
	       scr == SCR_CYCLES || scr == SCR_CUSTOM || scr == SCR_LINK;
}

static void standby_enter(void)
{
	struct link_led off = led_normal;

	off.brightness = 0;
	off.fade_ms = FADE_OUT_MS;
	standby = SB_FADING;
	fade_end_us = esp_timer_get_time() + FADE_OUT_MS * 1000LL;
	leds_fade(0, FADE_OUT_MS);
	interior_led(&off);
}

static void standby_dark(void)
{
	if (!BL_PWM)
		gpio_set_level(PIN_LCD_BL, 0);
	lv_display_enable_invalidation(lcd_disp, false);
	esp_lcd_panel_disp_on_off(lcd_panel, false);
	esp_lcd_panel_disp_sleep(lcd_panel, true);
	standby = SB_DARK;
}

static void standby_exit(void)
{
	if (standby == SB_AWAKE)
		return;
	// The backlight stays at 0 until the frame is in panel RAM, so the panel wake is not visible
	if (standby == SB_DARK) {
		esp_lcd_panel_disp_sleep(lcd_panel, false);
		vTaskDelay(pdMS_TO_TICKS(PANEL_SLPOUT_MS));
		lv_display_enable_invalidation(lcd_disp, true);
		redraw_now();
		esp_lcd_panel_disp_on_off(lcd_panel, true);
	}
	struct link_led on = led_normal;

	on.fade_ms = FADE_IN_MS;
	standby = SB_AWAKE;
	interior_led(&on);
	lights_on();
}

static void standby_update(enum screen scr, const struct linkm_snapshot *s, bool input)
{
	static bool door_was_open;
	static uint32_t losses;
	static int64_t active_us;
	int64_t now = esp_timer_get_time();
	bool door = s->status_valid && (s->st.inputs & LINK_IN_DOOR_OPEN);
	// STM32 resets are not a wake source: the panel is re-initialised in the background (panel_reinit)
	bool event = (door && !door_was_open) || s->stats.losses != losses;
	int64_t timeout_us = config_get(CONFIG_STANDBY_S) * 1000000LL;
	bool req = standby_req;

	door_was_open = door;
	losses = s->stats.losses;
	if (input || event || wake_req || !active_us || !standby_allowed(scr)) {
		wake_req = false;
		active_us = now;
		standby_exit();
	}
	if (req)
		standby_req = false;
	if (standby == SB_AWAKE && standby_allowed(scr) && (req || (timeout_us && now - active_us >= timeout_us)))
		standby_enter();
	if (standby == SB_FADING && now >= fade_end_us)
		standby_dark();
}

// ---- viewport test pattern ----

#define PATTERN_LINES		20

static lv_color_t pattern_colour(int i)
{
	if (i % 10 == 0)
		return lv_color_hex(0xff0000);
	if (i % 10 == 5)
		return lv_color_hex(0x0000ff);
	return lv_color_hex(i % 2 ? 0xffffff : 0x000000);
}

// 1 px outlines at insets 0..19 (red at 0 and 10, blue at 5 and 15, otherwise black/white alternating), centre
// cross. A photo of the panel shows which insets the bezel hides.
static void pattern_build(void)
{
	lv_obj_t *l;

	pattern = lv_obj_create(lv_layer_top());
	lv_obj_remove_style_all(pattern);
	lv_obj_set_size(pattern, LCD_H_RES, LCD_V_RES);
	lv_obj_set_style_bg_color(pattern, lv_color_hex(0x808080), 0);
	lv_obj_set_style_bg_opa(pattern, LV_OPA_COVER, 0);
	for (int i = 0; i < PATTERN_LINES; i++) {
		lv_obj_t *r = lv_obj_create(pattern);

		lv_obj_remove_style_all(r);
		lv_obj_set_pos(r, i, i);
		lv_obj_set_size(r, LCD_H_RES - 2 * i, LCD_V_RES - 2 * i);
		lv_obj_set_style_border_width(r, 1, 0);
		lv_obj_set_style_border_color(r, pattern_colour(i), 0);
		lv_obj_set_style_border_opa(r, LV_OPA_COVER, 0);
	}
	for (int v = 0; v < 2; v++) {
		lv_obj_t *c = lv_obj_create(pattern);

		lv_obj_remove_style_all(c);
		lv_obj_set_style_bg_color(c, lv_color_hex(0x000000), 0);
		lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
		lv_obj_set_size(c, v ? 1 : 41, v ? 41 : 1);
		lv_obj_set_pos(c, v ? LCD_H_RES / 2 : LCD_H_RES / 2 - 20, v ? LCD_V_RES / 2 - 20 : LCD_V_RES / 2);
	}
	l = lv_label_create(pattern);
	lv_obj_set_style_text_font(l, &lv_font_montserrat_14, 0);
	lv_obj_set_style_text_color(l, lv_color_hex(0x000000), 0);
	lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
	lv_label_set_text(l, "320 x 240\nlines at inset 0..19 px\nred 0, 10   blue 5, 15");
	lv_obj_align(l, LV_ALIGN_CENTER, 0, 50);
}

static void pattern_update(void)
{
	if (pattern_req && !pattern) {
		pattern_build();
	} else if (!pattern_req && pattern) {
		lv_obj_delete(pattern);
		pattern = NULL;
	}
}

static void tick(lv_timer_t *t)
{
	static bool wdt_added;
	struct linkm_snapshot s;
	struct stm32_upd_progress u;
	struct cart_snapshot c;
	enum screen scr;
	uint8_t key;
	bool dark = standby != SB_AWAKE;
	bool input = false;

	if (!wdt_added)
		wdt_added = esp_task_wdt_add(NULL) == ESP_OK;
	esp_task_wdt_reset();
	linkm_get(&s);
	stm32_update_progress(&u);
	cart_get(&c);
	track(&s, &u, &c);
	if (user_inputs != inputs_seen) {
		inputs_seen = user_inputs;
		input = true;
	}
	while (xQueueReceive(key_q, &key, 0) == pdTRUE) {
		input = true;
		// in standby a button only wakes, the touch key also acts
		if (dark && key != KEY_TOUCH)
			continue;
		if (pattern_req) {
			pattern_req = false;
			continue;
		}
		handle_key(select_screen(&s, &u), key, &s, &c);
	}
	scr = select_screen(&s, &u);
	if (end_expired(scr)) {
		end_dismiss(&s);
		scr = select_screen(&s, &u);
	}
	render(scr, &s, &u, &c);
	pattern_update();
	standby_update(scr, &s, input || pattern_req);
	interior_led_send(&s);
	shown_scr = scr;
	alive = true;
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, lv_align_t align, int y)
{
	lv_obj_t *l = lv_label_create(parent);

	lv_obj_set_style_text_font(l, font, 0);
	lv_obj_set_width(l, LV_PCT(100));
	lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
	lv_label_set_text(l, "");
	lv_obj_align(l, align, 0, y);
	return l;
}

// Status bar: clock (only with valid wall time) left; tank float and Wi-Fi right
static void status_bar_build(lv_obj_t *scr)
{
	lbl_clock = lv_label_create(scr);
	lv_obj_set_style_text_font(lbl_clock, &lv_font_montserrat_20, 0);
	lv_label_set_text(lbl_clock, "");
	lv_obj_align(lbl_clock, LV_ALIGN_TOP_LEFT, 0, 0);

	lbl_wifi = lv_label_create(scr);
	lv_obj_set_style_text_font(lbl_wifi, &lv_font_montserrat_20, 0);
	lv_label_set_text(lbl_wifi, LV_SYMBOL_WIFI);
	lv_obj_align(lbl_wifi, LV_ALIGN_TOP_RIGHT, 0, 0);

	tank = lv_obj_create(scr);
	lv_obj_remove_style_all(tank);
	lv_obj_set_size(tank, TANK_W, TANK_H);
	lv_obj_set_style_border_width(tank, 2, 0);
	lv_obj_set_style_border_color(tank, lv_color_hex(COL_TEXT), 0);
	lv_obj_set_style_radius(tank, 3, 0);
	lv_obj_set_style_pad_all(tank, 2, 0);
	lv_obj_align(tank, LV_ALIGN_TOP_RIGHT, -TANK_X, 1);
	lv_obj_add_flag(tank, LV_OBJ_FLAG_HIDDEN);

	tank_fill = lv_obj_create(tank);
	lv_obj_remove_style_all(tank_fill);
	lv_obj_set_size(tank_fill, LV_PCT(100), LV_PCT(100));
	lv_obj_set_style_bg_color(tank_fill, lv_color_hex(COL_ACCENT), 0);
	lv_obj_set_style_bg_opa(tank_fill, LV_OPA_COVER, 0);
	lv_obj_set_style_radius(tank_fill, 1, 0);
	lv_obj_add_flag(tank_fill, LV_OBJ_FLAG_HIDDEN);
}

static void screen_build(void)
{
	lv_obj_t *scr = lv_screen_active();

	lv_obj_set_style_bg_color(scr, lv_color_hex(COL_BG), 0);
	lv_obj_set_style_text_color(scr, lv_color_hex(COL_TEXT), 0);
	lv_obj_set_style_pad_top(scr, PAD_TOP, 0);
	lv_obj_set_style_pad_bottom(scr, PAD_BOTTOM, 0);
	lv_obj_set_style_pad_left(scr, PAD_LEFT, 0);
	lv_obj_set_style_pad_right(scr, PAD_RIGHT, 0);
	lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

	status_bar_build(scr);

	lbl_main = label(scr, &lv_font_montserrat_28, LV_ALIGN_TOP_LEFT, 36);
	lbl_sub = label(scr, &lv_font_montserrat_20, LV_ALIGN_TOP_LEFT, 80);
	lbl_detail = label(scr, &lv_font_montserrat_14, LV_ALIGN_TOP_LEFT, 116);
	lbl_extra = label(scr, &lv_font_montserrat_14, LV_ALIGN_TOP_LEFT, 140);
	lv_obj_set_style_text_color(lbl_extra, lv_color_hex(COL_MUTED), 0);

	bar = lv_bar_create(scr);
	lv_obj_set_size(bar, LV_PCT(100), 14);
	lv_obj_align(bar, LV_ALIGN_TOP_LEFT, 0, 172);
	lv_bar_set_range(bar, 0, 100);
	lv_obj_set_style_bg_color(bar, lv_color_hex(COL_TRACK), LV_PART_MAIN);
	lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_bg_color(bar, lv_color_hex(COL_ACCENT), LV_PART_INDICATOR);
	lv_obj_add_flag(bar, LV_OBJ_FLAG_HIDDEN);

	lbl_hint = label(scr, &lv_font_montserrat_14, LV_ALIGN_BOTTOM_LEFT, 0);
	lv_obj_set_style_text_color(lbl_hint, lv_color_hex(COL_MUTED), 0);

	lv_timer_create(tick, TICK_MS, NULL);
}

void ui_start(void)
{
	lvgl_port_cfg_t port_cfg = ESP_LVGL_PORT_INIT_CONFIG();

	gpio_set_level(PIN_LCD_BL, 0);
	gpio_set_direction(PIN_LCD_BL, GPIO_MODE_INPUT_OUTPUT);

	key_q = xQueueCreate(8, sizeof(uint8_t));
	tone_q = xQueueCreate(8, sizeof(struct tone));
	tone_init();
	leds_init();
	xTaskCreatePinnedToCore(tone_task, "tone", 2048, NULL, PRIO_TONE, NULL, CORE_APP);

	buttons_init();
	touch_init();

	lcd_init(&lcd_io, &lcd_panel);
	port_cfg.task_priority = PRIO_UI;
	port_cfg.task_affinity = CORE_APP;
	port_cfg.task_max_sleep_ms = TICK_MS;
	ESP_ERROR_CHECK(lvgl_port_init(&port_cfg));
	const lvgl_port_display_cfg_t disp_cfg = {
		.io_handle = lcd_io,
		.panel_handle = lcd_panel,
		.buffer_size = LCD_H_RES * 20,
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

	lvgl_port_lock(0);
	flush_hooks_init();
	screen_build();
	lvgl_port_unlock();

	xTaskCreatePinnedToCore(input_task, "input", 3072, NULL, PRIO_INPUT, NULL, CORE_APP);
	lights_on();
	ui_beep(KEY_HZ, KEY_MS);
}

bool ui_running(void)
{
	return alive;
}

void ui_status(char *buf, size_t len)
{
	snprintf(buf, len, "ui alive=%d standby=%s buttons prev=%u next=%u ok=%u idle=%d%d%d touch=%lu base=%lu "
		 "events=%u\n", alive, ui_standby_state(), btn_presses[KEY_PREV], btn_presses[KEY_NEXT],
		 btn_presses[KEY_OK], btn_idle[0], btn_idle[1], btn_idle[2], (unsigned long)touch_smooth,
		 (unsigned long)touch_base, touch_events);
}

bool ui_standby(void)
{
	if (!alive || !standby_allowed(shown_scr))
		return false;
	standby_req = true;
	return true;
}

bool ui_pattern(bool on)
{
	if (!alive)
		return false;
	pattern_req = on;
	return true;
}

bool ui_wake(void)
{
	if (!alive)
		return false;
	wake_req = true;
	return true;
}

const char *ui_standby_state(void)
{
	static const char *const names[] = { [SB_AWAKE] = "off", [SB_FADING] = "fading", [SB_DARK] = "on" };

	return names[standby];
}
