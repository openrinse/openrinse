#include <stdbool.h>

#include "driver/gpio.h"
#include "driver/ledc.h"

#include "../board.h"
#include "lights.h"

#define LED_MODE		LEDC_LOW_SPEED_MODE
#define LED_TIMER		LEDC_TIMER_1
#define LED_CH_KEYS		LEDC_CHANNEL_1
#define LED_CH_BL		LEDC_CHANNEL_2
#define LED_PWM_HZ		20000
#define LED_FULL		1024	// 10 bit, constant high
#define BL_PWM			1	// 0: backlight on/off only, off at the end of the fade-out

static volatile uint32_t fade_req;	// seq << 24 | duty << 12 | ms; applied by lights_step()
static const struct link_led led_normal = { .mode = LINK_LED_AUTO, .brightness = 255 };
static struct link_led led_req;
static bool led_pending;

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

// Single place for LED commands; retried while the queue is busy or the link is down
static void interior_led(const struct link_led *l)
{
	led_req = *l;
	led_pending = true;
}

void lights_interior_send(const struct linkm_snapshot *s)
{
	uint8_t p[LINK_PAYLOAD_MAX];

	if (led_pending && s->up && linkm_command_async(LINK_LED, p, link_enc_led_ext(&led_req, p)) == LINK_RES_OK)
		led_pending = false;
}

void lights_fade_out(void)
{
	struct link_led off = led_normal;

	off.brightness = 0;
	off.fade_ms = LIGHTS_FADE_OUT_MS;
	leds_fade(0, LIGHTS_FADE_OUT_MS);
	interior_led(&off);
}

void lights_fade_in(void)
{
	struct link_led on = led_normal;

	on.fade_ms = LIGHTS_FADE_IN_MS;
	interior_led(&on);
	lights_on();
}
