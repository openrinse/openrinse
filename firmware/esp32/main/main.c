// openrinse ESP32 display board firmware
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_core_dump.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "app.h"
#include "auth.h"
#include "board.h"
#include "commands.h"
#include "build_id.h"
#include "confirm.h"
#include "evlog.h"
#include "link_master.h"
#include "net.h"
#include "pumps.h"
#include "settings.h"
#include "stm32.h"
#include "stm32_update.h"
#include "sys.h"
#include "ui.h"
#include "wifi.h"

static const char *TAG = "main";

#define SAFE_MODE_CRASHES	3
#define CRASH_CLEAR_US		(60 * 1000 * 1000)
#define VALID_AFTER_US		(60 * 1000 * 1000)
#define VALID_CHECK_US		(1000 * 1000)
#define ROLLBACK_AFTER_US	(10 * 60 * 1000 * 1000LL)
#define RESET_HIST_MAGIC	0x6f62686eu
#define SAFE_KEYS_POLL_MS	50
#define SAFE_KEYS_BLINK		10	// polls per LED phase
#define OTA_NS			"ota"
#define OTA_KEY_ABORTED		"aborted"	// set: abort of the other image logged

static RTC_NOINIT_ATTR uint32_t crash_boots;
static RTC_NOINIT_ATTR uint32_t reset_hist_magic;
static RTC_NOINIT_ATTR uint8_t reset_hist[SYS_RESET_HIST_LEN];
static bool safe_mode;
static esp_timer_handle_t valid_timer;
static bool rollback_logged;

bool sys_safe_mode(void)
{
	return safe_mode;
}

uint32_t sys_crash_boots(void)
{
	return crash_boots;
}

void sys_reset_history(uint8_t out[SYS_RESET_HIST_LEN])
{
	memcpy(out, reset_hist, SYS_RESET_HIST_LEN);
}

// Read from the partition table
const char *sys_ota_state(void)
{
	esp_ota_img_states_t st = ESP_OTA_IMG_UNDEFINED;

	esp_ota_get_state_partition(esp_ota_get_running_partition(), &st);
	switch (st) {
	case ESP_OTA_IMG_PENDING_VERIFY:
		return "pending";
	case ESP_OTA_IMG_VALID:
		return "valid";
	default:
		return "undefined";
	}
}

void sys_stacks(void (*fn)(const char *name, unsigned free_b, void *arg), void *arg)
{
	static const char *const names[] = {
		"link", "cmd", "taskLVGL", "input", "tone", "stm32_update", "log", "settings", "httpd",
		"update", "confirm",
		"tiT", "wifi", "wifi_mgr", "dns", "mdns", "sys_evt", "esp_timer", "mqtt_svc", "mqtt_task",
	};

	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		TaskHandle_t t = xTaskGetHandle(names[i]);

		if (t)
			fn(names[i], uxTaskGetStackHighWaterMark(t), arg);
	}
}

static bool is_crash(esp_reset_reason_t r)
{
	return r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT;
}

static void crash_count_clear(void *arg)
{
	crash_boots = 0;
}

static void reset_record(void)
{
	esp_reset_reason_t r = esp_reset_reason();
	const esp_timer_create_args_t t = { .callback = crash_count_clear, .name = "crash_clr" };
	esp_timer_handle_t h;

	if (reset_hist_magic != RESET_HIST_MAGIC || r == ESP_RST_POWERON) {
		memset(reset_hist, 0, sizeof(reset_hist));
		reset_hist_magic = RESET_HIST_MAGIC;
		crash_boots = 0;
	}
	memmove(reset_hist + 1, reset_hist, SYS_RESET_HIST_LEN - 1);
	reset_hist[0] = r;
	crash_boots = is_crash(r) ? crash_boots + 1 : 0;
	safe_mode = crash_boots >= SAFE_MODE_CRASHES;
	esp_timer_create(&t, &h);
	esp_timer_start_once(h, CRASH_CLEAR_US);
}

static void log_boot(void)
{
	esp_reset_reason_t r = esp_reset_reason();
	esp_core_dump_summary_t *sum;

	evlog_esp(EV_ESP_BOOT, r, crash_boots);
	evlog_esp(EV_ESP_VERSION, OPENRINSE_BUILD_ID, OPENRINSE_BUILD_DIRTY);
	if (safe_mode)
		evlog_esp(EV_ESP_SAFE_MODE, crash_boots, 0);
	if (!is_crash(r) || esp_core_dump_image_check() != ESP_OK)
		return;
	sum = calloc(1, sizeof(*sum));
	if (sum && esp_core_dump_get_summary(sum) == ESP_OK) {
		ESP_LOGW(TAG, "core dump: task %s pc 0x%08lx", sum->exc_task, (unsigned long)sum->exc_pc);
		evlog_esp(EV_ESP_COREDUMP, sum->exc_pc,
			  sum->exc_bt_info.depth > 1 ? sum->exc_bt_info.bt[1] : 0);
	}
	free(sum);
}

// New image is valid after: STM32 INFO received (any protocol), UI running, station address, 60 s uptime. Without
// a station address a reset returns to the previous image, which could still connect. An image not valid after
// ROLLBACK_AFTER_US returns to the previous one when no cycle or STM32 update runs.
static void valid_check(void *arg)
{
	struct linkm_snapshot s;
	int64_t now = esp_timer_get_time();

	linkm_get(&s);
	if (now >= VALID_AFTER_US && s.info_valid && ui_running() && wifi_up()) {
		if (esp_ota_mark_app_valid_cancel_rollback() != ESP_OK)
			return;
		evlog_esp(EV_OTA_VALID, 0, 0);
		ESP_LOGI(TAG, "image marked valid");
		esp_timer_stop(valid_timer);
		return;
	}
	if (now < ROLLBACK_AFTER_US || stm32_update_busy() || linkm_snap_running(&s))
		return;
	// one check period for the log task to store the record
	if (!rollback_logged) {
		ESP_LOGE(TAG, "image not valid in time: rollback");
		evlog_esp(EV_OTA_ROLLBACK, s.info_valid, wifi_up());
		rollback_logged = true;
		return;
	}
	esp_ota_mark_app_invalid_rollback_and_reboot();
}

// Safe mode without UI: a pending confirmation blinks the keys, OK confirms, timeout rejects
static void safe_keys_task(void *arg)
{
	const gpio_config_t in = { .pin_bit_mask = 1ULL << PIN_BTN_OK, .mode = GPIO_MODE_INPUT };
	struct confirm_info c;
	unsigned n = 0;
	int ok, last;

	gpio_config(&in);
	last = gpio_get_level(PIN_BTN_OK);
	for (;;) {
		ok = gpio_get_level(PIN_BTN_OK);
		confirm_get(&c);
		gpio_set_level(PIN_KEY_LED, c.type == CONFIRM_NONE || (n++ / SAFE_KEYS_BLINK & 1));
		if (c.type != CONFIRM_NONE && ok && !last)
			confirm_decide(true);
		last = ok;
		vTaskDelay(pdMS_TO_TICKS(SAFE_KEYS_POLL_MS));
	}
}

// The bootloader marks a pending image that resets as aborted and starts the previous one, which logs it once.
// The flag is cleared by every pending image, so a reinstalled image that aborts again is logged again.
static void aborted_check(bool pending)
{
	const esp_partition_t *other = esp_ota_get_next_update_partition(NULL);
	esp_ota_img_states_t st;
	nvs_handle_t h;
	uint8_t logged = 0;

	if (nvs_open(OTA_NS, NVS_READWRITE, &h) != ESP_OK)
		return;
	if (pending) {
		nvs_erase_key(h, OTA_KEY_ABORTED);
	} else if (other && esp_ota_get_state_partition(other, &st) == ESP_OK && st == ESP_OTA_IMG_ABORTED &&
		   nvs_get_u8(h, OTA_KEY_ABORTED, &logged) != ESP_OK) {
		evlog_esp(EV_OTA_ABORTED, 0, 0);
		nvs_set_u8(h, OTA_KEY_ABORTED, 1);
	}
	nvs_commit(h);
	nvs_close(h);
}

static void rollback_init(void)
{
	const esp_timer_create_args_t t = { .callback = valid_check, .name = "ota_valid" };
	esp_ota_img_states_t st = ESP_OTA_IMG_UNDEFINED;

	esp_ota_get_state_partition(esp_ota_get_running_partition(), &st);
	aborted_check(st == ESP_OTA_IMG_PENDING_VERIFY);
	if (st != ESP_OTA_IMG_PENDING_VERIFY)
		return;
	ESP_LOGW(TAG, "new image, rollback armed");
	esp_timer_create(&t, &valid_timer);
	esp_timer_start_periodic(valid_timer, VALID_CHECK_US);
}

void app_main(void)
{
	gpio_config_t out = {
		.pin_bit_mask = (1ULL << PIN_KEY_LED) | (1ULL << PIN_AMP),
		.mode = GPIO_MODE_INPUT_OUTPUT,
	};
	esp_err_t err;

	stm32_io_init();
	gpio_set_level(PIN_KEY_LED, 1);
	gpio_set_level(PIN_AMP, 0);
	ESP_ERROR_CHECK(gpio_config(&out));

	err = nvs_flash_init();
	if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
		nvs_flash_erase();
		nvs_flash_init();
	}

	reset_record();
	evlog_init();
	app_init();
	settings_init();
	pumps_init();
	auth_init();
	log_boot();
	rollback_init();

	stm32_update_init();
	linkm_start();
	cmd_init();
	if (safe_mode) {
		ESP_LOGW(TAG, "%lu crash resets in a row: UI disabled", (unsigned long)crash_boots);
		xTaskCreatePinnedToCore(safe_keys_task, "safe_keys", 2048, NULL, PRIO_INPUT, NULL, CORE_APP);
	} else
		ui_start();
	net_start();
	ESP_LOGI(TAG, "running, ESP boot %u", evlog_esp_boot());
}
