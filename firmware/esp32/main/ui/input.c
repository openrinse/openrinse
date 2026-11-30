#include <stdio.h>

#include "driver/gpio.h"
#include "driver/touch_sens.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "board.h"
#include "link_master.h"
#include "display.h"
#include "input.h"
#include "lights.h"
#include "sound.h"

static const char *TAG = "ui";

#define BTN_COUNT		KEY_TOUCH
#define INPUT_PERIOD_MS		LIGHTS_STEP_MS
#define TOUCH_DEBOUNCE_SAMPLES	5	// 50 ms; isolated low samples were seen without a touch
#define TOUCH_COOLDOWN_MS	2000	// opening the door touches the handle electrode repeatedly
#define HOLD_BACK_MS		700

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

static QueueHandle_t key_q;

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
	sound_key_click();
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
	unsigned touch_run = 0, prev_held = 0;

	ESP_ERROR_CHECK(esp_task_wdt_add(NULL));
	for (;;) {
		uint32_t smooth;

		esp_task_wdt_reset();
		display_check_reset();

		for (int i = 0; i < BTN_COUNT; i++) {
			bool down = gpio_get_level(btn_pin[i]) != btn_idle[i];

			if (down && !btn_down[i]) {
				btn_presses[i]++;
				key_event(i);
				user_inputs++;
			}
			btn_down[i] = down;
		}
		prev_held = btn_down[KEY_PREV] ? prev_held + 1 : 0;
		if (prev_held == HOLD_BACK_MS / INPUT_PERIOD_MS)
			key_event(KEY_BACK);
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
		lights_step();
		vTaskDelay(pdMS_TO_TICKS(INPUT_PERIOD_MS));
	}
}

void input_init(void)
{
	key_q = xQueueCreate(8, sizeof(uint8_t));
	buttons_init();
	touch_init();
}

void input_start(void)
{
	xTaskCreatePinnedToCore(input_task, "input", 2560, NULL, PRIO_INPUT, NULL, CORE_APP);
}

void input_inject(uint8_t key)
{
	key_event(key | KEY_REMOTE);
}

bool input_key(uint8_t *key)
{
	return xQueueReceive(key_q, key, 0) == pdTRUE;
}

uint32_t input_count(void)
{
	return user_inputs;
}

void input_status(char *buf, size_t len)
{
	snprintf(buf, len, "buttons prev=%u next=%u ok=%u idle=%d%d%d touch=%lu base=%lu events=%u",
		 btn_presses[KEY_PREV], btn_presses[KEY_NEXT], btn_presses[KEY_OK], btn_idle[0], btn_idle[1],
		 btn_idle[2], (unsigned long)touch_smooth, (unsigned long)touch_base, touch_events);
}
