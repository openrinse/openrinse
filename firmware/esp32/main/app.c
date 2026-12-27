#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"

#include "app.h"
#include "auth.h"
#include "wifi.h"
#include "pumps.h"
#include "settings.h"
#include "wallclock.h"

static volatile uint8_t fault_acked;

#define CHANGED_BIT		(1u << 0)
#define WAIT_SLICE_MS		50	// bounds a change missed between the seq check and the wait

static EventGroupHandle_t events;
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static uint32_t seq;

static uint32_t get_seq(void)
{
	uint32_t v;

	taskENTER_CRITICAL(&lock);
	v = seq;
	taskEXIT_CRITICAL(&lock);
	return v;
}

void app_init(void)
{
	events = xEventGroupCreate();
}

void app_get(struct app_state *s)
{
	bool ignore_cassette = settings_get(SET_IGNORE_CASSETTE);

	s->seq = get_seq();
	linkm_get(&s->link);
	stm32_update_progress(&s->stm32_upd);
	update_summary(&s->update);
	cmd_waiting(&s->wait);
	s->reservoir = settings_get(SET_RESERVOIR) && !ignore_cassette;
	s->reservoir_left = settings_reservoir_left();
	s->reservoir_full = settings_get(SET_RESERVOIR_CYCLES);
	s->cart_valid = cart_last(&s->cart) && !s->reservoir && !ignore_cassette;
	s->ip = wifi_ip_addr();
	s->wifi_up = s->ip != 0;
	s->wifi_state = wifi_state();
	s->portal = wifi_portal_active();
	s->host = wifi_hostname();
	s->time_valid = wallclock_valid();
	s->password_set = auth_is_set();
	s->fault_acked = fault_acked;
	confirm_get(&s->confirm);
	s->pump_warnings = pumps_warnings();
	s->pump_warning_seq = pumps_warning_seq();
}

bool app_wait(uint32_t *last_seq, int timeout_ms)
{
	TickType_t t0 = xTaskGetTickCount(), limit = pdMS_TO_TICKS(timeout_ms);

	for (;;) {
		uint32_t now = get_seq();
		TickType_t used = xTaskGetTickCount() - t0, slice;

		if (now != *last_seq) {
			*last_seq = now;
			return true;
		}
		if (used >= limit)
			return false;
		slice = limit - used;
		if (slice > pdMS_TO_TICKS(WAIT_SLICE_MS))
			slice = pdMS_TO_TICKS(WAIT_SLICE_MS);
		xEventGroupWaitBits(events, CHANGED_BIT, pdFALSE, pdFALSE, slice);
	}
}

// Setting and clearing the bit wakes all tasks waiting at that moment
void app_changed(void)
{
	taskENTER_CRITICAL(&lock);
	seq++;
	taskEXIT_CRITICAL(&lock);
	if (!events)
		return;
	xEventGroupSetBits(events, CHANGED_BIT);
	xEventGroupClearBits(events, CHANGED_BIT);
}

void app_fault_ack(uint8_t code)
{
	if (fault_acked != code) {
		fault_acked = code;
		app_changed();
	}
}

uint8_t app_fault_acked(void)
{
	return fault_acked;
}
