#include "driver/gpio.h"
#include "driver/ledc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "board.h"
#include "sound.h"

#define TONE_DUTY		200
#define KEY_HZ			4200
#define KEY_MS			14
#define ALERT_HZ		2700
#define ALERT_MS		120
#define ALERT_GAP_MS		90
#define ALERT_BEEPS		3

struct tone {
	int hz;
	int ms;
};

static QueueHandle_t tone_q;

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
		if (!t.hz) {
			vTaskDelay(pdMS_TO_TICKS(t.ms));
			if (!uxQueueMessagesWaiting(tone_q))
				gpio_set_level(PIN_AMP, 0);
			continue;
		}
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

void sound_init(void)
{
	tone_q = xQueueCreate(8, sizeof(struct tone));
	tone_init();
	xTaskCreatePinnedToCore(tone_task, "tone", 2048, NULL, PRIO_TONE, NULL, CORE_APP);
}

void sound_beep(int hz, int ms)
{
	struct tone t = { hz, ms };

	if (tone_q)
		xQueueSend(tone_q, &t, 0);
}

void sound_key_click(void)
{
	sound_beep(KEY_HZ, KEY_MS);
}

void sound_alert(void)
{
	for (int i = 0; i < ALERT_BEEPS; i++) {
		sound_beep(ALERT_HZ, ALERT_MS);
		sound_beep(0, ALERT_GAP_MS);
	}
}
