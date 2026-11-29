#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "app.h"
#include "board.h"
#include "confirm.h"
#include "evlog.h"
#include "link_master.h"

static const char *TAG = "confirm";

#define CONFIRM_STACK		3584	// callbacks: settings, boot partition write, STM32 image request
#define POLL_MS			100
#define DECISION_NONE		-1

static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static struct confirm_info info;
static int64_t deadline_us;
static int8_t decision = DECISION_NONE;
static confirm_fn done_fn;
static void *done_arg;

#define LOCKED(stmt)	do { taskENTER_CRITICAL(&lock); stmt; taskEXIT_CRITICAL(&lock); } while (0)

static bool cycle_running(void)
{
	struct linkm_snapshot s;

	linkm_get(&s);
	return s.status_valid && s.st.state != LINK_ST_IDLE;
}

static uint8_t wait_result(void)
{
	for (;;) {
		int8_t d;
		int64_t dl;

		vTaskDelay(pdMS_TO_TICKS(POLL_MS));
		LOCKED(d = decision; dl = deadline_us);
		if (d != DECISION_NONE)
			return d ? CONFIRM_CONFIRMED : CONFIRM_REJECTED;
		if (cycle_running())
			return CONFIRM_CANCELLED;
		if (esp_timer_get_time() >= dl)
			return CONFIRM_EXPIRED;
	}
}

static void confirm_task(void *arg)
{
	uint8_t res = wait_result(), type;
	confirm_fn fn;
	void *fn_arg;

	LOCKED(type = info.type; fn = done_fn; fn_arg = done_arg;
	       info.type = CONFIRM_NONE; info.detail[0] = 0; info.last_type = type; info.last_result = res);
	evlog_esp(EV_CONFIRM, type, res);
	ESP_LOGI(TAG, "%s: %s", confirm_type_str(type), confirm_result_str(res));
	app_changed();
	fn(res == CONFIRM_CONFIRMED, fn_arg);
	vTaskDelete(NULL);
}

int confirm_request(enum confirm_type type, const char *detail, confirm_fn fn, void *arg)
{
	bool claimed = false;

	if (cycle_running())
		return CONFIRM_ERR_CYCLE;
	LOCKED(if (info.type == CONFIRM_NONE) {
		claimed = true;
		info.type = type;
		strlcpy(info.detail, detail, sizeof(info.detail));
		info.seq++;
		decision = DECISION_NONE;
		deadline_us = esp_timer_get_time() + CONFIRM_TIMEOUT_S * 1000000LL;
		done_fn = fn;
		done_arg = arg;
	});
	if (!claimed)
		return CONFIRM_ERR_BUSY;
	if (xTaskCreatePinnedToCore(confirm_task, "confirm", CONFIRM_STACK, NULL, PRIO_NET, NULL, CORE_NET) != pdPASS) {
		LOCKED(info.type = CONFIRM_NONE; info.detail[0] = 0);
		return CONFIRM_ERR_MEMORY;
	}
	ESP_LOGI(TAG, "%s requested: %s", confirm_type_str(type), detail);
	app_changed();
	return CONFIRM_OK;
}

void confirm_decide(bool confirmed)
{
	LOCKED(if (info.type != CONFIRM_NONE) decision = confirmed);
}

void confirm_get(struct confirm_info *c)
{
	int64_t left;

	LOCKED(*c = info; left = deadline_us - esp_timer_get_time());
	c->remaining_s = c->type == CONFIRM_NONE || left <= 0 ? 0 : (left + 999999) / 1000000;
}

const char *confirm_type_str(int type)
{
	static const char *const names[] = {
		[CONFIRM_NONE] = "none", [CONFIRM_UPDATE] = "update", [CONFIRM_SETTING] = "setting",
		[CONFIRM_STM32_IMAGE] = "stm32_image",
	};

	return (unsigned)type < sizeof(names) / sizeof(names[0]) ? names[type] : "?";
}

const char *confirm_result_str(int result)
{
	static const char *const names[] = {
		[CONFIRM_IDLE] = "idle", [CONFIRM_PENDING] = "pending", [CONFIRM_CONFIRMED] = "confirmed",
		[CONFIRM_REJECTED] = "rejected", [CONFIRM_EXPIRED] = "expired", [CONFIRM_CANCELLED] = "cancelled",
	};

	return (unsigned)result < sizeof(names) / sizeof(names[0]) ? names[result] : "?";
}

const char *confirm_err_str(int err)
{
	static const char *const names[] = {
		[CONFIRM_OK] = "OK", [CONFIRM_ERR_BUSY] = "another confirmation is pending",
		[CONFIRM_ERR_CYCLE] = "cycle running", [CONFIRM_ERR_MEMORY] = "out of memory",
	};

	return (unsigned)err < sizeof(names) / sizeof(names[0]) ? names[err] : "?";
}
