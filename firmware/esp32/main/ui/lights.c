#include <math.h>
#include <stdbool.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_timer.h"

#include "board.h"
#include "commands.h"
#include "lights.h"
#include "settings.h"

#define LED_MODE		LEDC_LOW_SPEED_MODE
#define LED_TIMER		LEDC_TIMER_1
#define LED_CH_KEYS		LEDC_CHANNEL_1
#define LED_CH_BL		LEDC_CHANNEL_2
#define LED_PWM_HZ		20000
#define LED_FULL		1024	// 10 bit, constant high
#define BL_PWM			1	// 0: backlight on/off only, off at the end of the fade-out
#define SETTING_FADE_MS		500
#define GAMMA			2.2f	// colour picker values to linear PWM duty
#define HUE_STEP_MS		2000	// gaming: linear fades between 12 hues, 24 s per turn

static volatile uint32_t fade_req;	// seq << 24 | duty << 12 | ms; applied by lights_step()

// Full saturation, 30° apart (sRGB)
static const uint8_t hues[][3] = {
	{ 255, 0, 0 }, { 255, 128, 0 }, { 255, 255, 0 }, { 128, 255, 0 }, { 0, 255, 0 }, { 0, 255, 128 },
	{ 0, 255, 255 }, { 0, 128, 255 }, { 0, 0, 255 }, { 128, 0, 255 }, { 255, 0, 255 }, { 255, 0, 128 },
};

// Interior LED, LVGL task
static struct {
	bool dark;			// standby
	uint16_t fade_ms;		// for the next request
	bool sent_valid;
	struct link_led sent;
	uint8_t hue;
	int64_t next_hue_us;
} il = { .fade_ms = SETTING_FADE_MS };

void lights_init(void)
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

	gpio_set_level(PIN_LCD_BL, 0);
	gpio_set_direction(PIN_LCD_BL, GPIO_MODE_INPUT_OUTPUT);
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

void lights_step(void)
{
	static uint32_t req_seen;
	static int duty, steps_left;
	uint32_t req = fade_req;
	int target = req >> 12 & 0xfff;

	if (req != req_seen) {
		req_seen = req;
		steps_left = (req & 0xfff) / LIGHTS_STEP_MS;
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

void lights_on(void)
{
	leds_fade(LED_FULL, LIGHTS_FADE_IN_MS);
	if (!BL_PWM)
		gpio_set_level(PIN_LCD_BL, 1);
}

void lights_dark(void)
{
	if (!BL_PWM)
		gpio_set_level(PIN_LCD_BL, 0);
}

static uint8_t linear(uint8_t v)
{
	return (uint8_t)lroundf(255 * powf(v / 255.0f, GAMMA));
}

static void wanted(struct link_led *l, bool rgb_cap)
{
	uint8_t mode = settings_get(SET_LED_MODE), c[3] = { 0 };

	memset(l, 0, sizeof(*l));
	l->mode = mode == LED_STATE ? LINK_LED_AUTO : LINK_LED_FIXED;
	l->brightness = il.dark || mode == LED_OFF ? 0 : LINK_LED_FULL;
	if (mode == LED_STATIC)
		settings_led_colour(c);
	else if (mode == LED_GAMING)
		memcpy(c, hues[il.hue], 3);
	for (int i = 0; i < 3; i++)
		c[i] = linear(c[i]);
	if (rgb_cap) {
		l->levels = true;
		memcpy(l->level, c, 3);
	} else {
		l->rgb = (c[0] >= 128) << 2 | (c[1] >= 128) << 1 | (c[2] >= 128);
	}
}

static bool same(const struct link_led *a, const struct link_led *b)
{
	return a->mode == b->mode && a->rgb == b->rgb && a->brightness == b->brightness && a->levels == b->levels &&
	       !memcmp(a->level, b->level, sizeof(a->level));
}

void lights_interior_update(const struct app_state *s, bool allowed)
{
	static bool up;
	static uint32_t resets;
	int64_t now = esp_timer_get_time();
	struct cmd_req rq = { .type = CMD_LED };

	// An STM32 reset or a reconnect resets the LED to state colours (link_master)
	if (s->link.up && (!up || s->link.stats.stm32_resets != resets))
		il.sent_valid = false;
	up = s->link.up;
	resets = s->link.stats.stm32_resets;
	if (settings_get(SET_LED_MODE) == LED_GAMING && !il.dark && now >= il.next_hue_us) {
		il.hue = (il.hue + 1) % (sizeof(hues) / sizeof(hues[0]));
		il.next_hue_us = now + HUE_STEP_MS * 1000LL;
		il.fade_ms = HUE_STEP_MS;
	}
	wanted(&rq.led, s->link.info_valid && (s->link.info.caps & LINK_CAP_LED_RGB));
	if (!allowed || (il.sent_valid && same(&rq.led, &il.sent)))
		return;
	rq.led.fade_ms = il.fade_ms;
	if (cmd_submit(&rq, CMD_SRC_DEVICE, NULL) != CMD_OK)
		return;
	il.sent = rq.led;
	il.sent_valid = true;
	il.fade_ms = SETTING_FADE_MS;
}

void lights_fade_out(void)
{
	il.dark = true;
	il.fade_ms = LIGHTS_FADE_OUT_MS;
	leds_fade(0, LIGHTS_FADE_OUT_MS);
}

void lights_fade_in(void)
{
	il.dark = false;
	il.fade_ms = LIGHTS_FADE_IN_MS;
	lights_on();
}
