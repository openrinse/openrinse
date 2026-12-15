#include <string.h>

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "board.h"
#include "rtttl.h"
#include "settings.h"
#include "sound.h"

#define KEY_HZ			4200
#define KEY_MS			14
#define GAP_DIV			8	// articulation gap: 1/8 of the note, so repeated notes stay separate
#define GAP_MAX_MS		30
#define PREVIEW			MELODY_COUNT	// interrupts a melody, stopped by any

struct tone {
	int16_t hz;			// 0: pause
	uint16_t ms;
	int8_t melody;			// enum melody or PREVIEW, -1: tone
};

static const char *const names[MELODY_COUNT] = {
	[MELODY_FILL] = "fill",
	[MELODY_START] = "start",
	[MELODY_FINISH] = "finish",
	[MELODY_FAULT] = "fault",
	[MELODY_ATTENTION] = "attention",
};

static const char *const builtin[MELODY_COUNT] = {
	[MELODY_FILL] = "fill:d=16,o=7,b=125:g6,c7,e7",
	[MELODY_START] = "start:d=16,o=7,b=150:16g6,16c7,16d7,8g7",
	[MELODY_FINISH] = "finish:d=8,o=6,b=250:f#,a#,c#7,f7,4f#7.",
	[MELODY_FAULT] = "fault:d=8,o=6,b=200:16d7,16c#7,16c7,8p,16d7,16c#7,16c7",
	[MELODY_ATTENTION] = "attention:d=8,o=6,b=250:8c#7,8g#7",
};

static const enum setting_id setting[MELODY_COUNT] = {
	[MELODY_FILL] = SET_FILL_MELODY,
	[MELODY_START] = SET_START_MELODY,
	[MELODY_FINISH] = SET_FINISH_MELODY,
	[MELODY_FAULT] = SET_FAULT_MELODY,
	[MELODY_ATTENTION] = SET_ATTENTION_MELODY,
};

static const uint16_t duty[] = {
	[VOLUME_QUIET] = 70,
	[VOLUME_LOW] = 120,
	[VOLUME_NORMAL] = 200,
	[VOLUME_MAX] = 512,
};

static QueueHandle_t tone_q;
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static char preview[SETTING_STR_MAX + 1];
static char text[SETTING_STR_MAX + 1];		// tone task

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

static void tone_on(int hz)
{
	gpio_set_level(PIN_AMP, 1);
	ledc_set_freq(LEDC_HIGH_SPEED_MODE, LEDC_TIMER_0, hz);
	ledc_set_duty(LEDC_HIGH_SPEED_MODE, LEDC_CHANNEL_0, duty[settings_get(SET_VOLUME)]);
	ledc_update_duty(LEDC_HIGH_SPEED_MODE, LEDC_CHANNEL_0);
}

static void tone_off(void)
{
	ledc_set_duty(LEDC_HIGH_SPEED_MODE, LEDC_CHANNEL_0, 0);
	ledc_update_duty(LEDC_HIGH_SPEED_MODE, LEDC_CHANNEL_0);
}

// True if a tone or a melody of priority m or higher is queued: melody m stops. Lower melodies are dropped. A
// preview stops for anything queued.
static bool wait(uint32_t ms, int m)
{
	TickType_t end = xTaskGetTickCount() + pdMS_TO_TICKS(ms);
	struct tone t;

	for (TickType_t now = xTaskGetTickCount(); (int32_t)(end - now) > 0; now = xTaskGetTickCount()) {
		if (xQueuePeek(tone_q, &t, end - now) != pdTRUE)
			return false;
		if (t.melody < 0 || t.melody >= m || m == PREVIEW)
			return true;
		xQueueReceive(tone_q, &t, 0);
	}
	return false;
}

// Text of melody m in text[]; false: none
static bool load(int m)
{
	if (m == PREVIEW) {
		taskENTER_CRITICAL(&lock);
		strcpy(text, preview);
		taskEXIT_CRITICAL(&lock);
	} else {
		settings_get_str(setting[m], text, sizeof(text));
		if (!strcmp(text, MELODY_OFF))
			return false;
		if (!text[0])
			strcpy(text, builtin[m]);
	}
	return true;
}

static void play(int m)
{
	struct rtttl r;
	struct rtttl_note n;

	if (!load(m) || !rtttl_check(text))
		return;
	rtttl_begin(&r, text);
	while (rtttl_next(&r, &n) > 0) {
		uint16_t gap = n.ms / GAP_DIV < GAP_MAX_MS ? n.ms / GAP_DIV : GAP_MAX_MS;

		if (n.hz)
			tone_on(n.hz);
		if (wait(n.ms - gap, m)) {
			tone_off();
			return;
		}
		tone_off();
		if (wait(gap, m))
			return;
	}
}

static void tone_task(void *arg)
{
	struct tone t;

	for (;;) {
		xQueueReceive(tone_q, &t, portMAX_DELAY);
		if (t.melody >= 0) {
			play(t.melody);
		} else if (t.hz) {
			tone_on(t.hz);
			vTaskDelay(pdMS_TO_TICKS(t.ms));
			tone_off();
		} else {
			vTaskDelay(pdMS_TO_TICKS(t.ms));
		}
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

static void send(int hz, int ms, int melody)
{
	struct tone t = { hz, ms, melody };

	if (tone_q)
		xQueueSend(tone_q, &t, 0);
}

void sound_key_click(void)
{
	if (settings_get(SET_KEY_SOUND))
		send(KEY_HZ, KEY_MS, -1);
}

void sound_melody(enum melody m)
{
	if (m < MELODY_COUNT)
		send(0, 0, m);
}

bool sound_preview(const char *s)
{
	for (int m = 0; m < MELODY_COUNT; m++)
		if (!strcmp(s, names[m]))
			s = builtin[m];
	if (strlen(s) > SETTING_STR_MAX || !rtttl_check(s))
		return false;
	taskENTER_CRITICAL(&lock);
	strcpy(preview, s);
	taskEXIT_CRITICAL(&lock);
	send(0, 0, PREVIEW);
	return true;
}
