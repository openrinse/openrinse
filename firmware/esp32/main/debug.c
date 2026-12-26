#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_http_server.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "api.h"
#include "app.h"
#include "status.h"
#include "debug.h"
#include "evlog.h"
#include "link_master.h"
#include "settings.h"
#include "sys.h"
#include "ui.h"
#include "ui/display.h"
#include "ui/input.h"
#include "web.h"
#include "wifi.h"

#define SLICE_ROWS		20	// 12.8 KB heap
#define SLICE_TIMEOUT_MS	500

_Static_assert(LCD_V_RES % SLICE_ROWS == 0, "whole slices");
#define WAKE_TIMEOUT_MS		3000
#define WAKE_POLL_MS		50
#define SERVICE_TIMEOUT_MS	500

extern const char debug_start[] asm("_binary_debug_html_gz_start");
extern const char debug_end[] asm("_binary_debug_html_gz_end");

static const char *const out_names[LINK_OUT_COUNT] = {
	[LINK_OUT_WASH_PUMP] = "wash", [LINK_OUT_DRAIN_PUMP] = "drain", [LINK_OUT_FILL_PUMP] = "fill",
	[LINK_OUT_INLET_VALVE] = "valve", [LINK_OUT_DOSE_DETERGENT] = "det",
	[LINK_OUT_DOSE_RINSE] = "rinse", [LINK_OUT_DOOR_RELEASE] = "door", [LINK_OUT_UV_LAMP] = "uv",
};
static const char *const key_names[] = { [KEY_PREV] = "prev", [KEY_NEXT] = "next", [KEY_OK] = "ok" };

static esp_err_t page_get(httpd_req_t *req)
{
	return api_send_page(req, debug_start, debug_end - debug_start);
}

// ---- frame ----

// The grab is refused in standby: wakes the display and retries until the wake has flushed
static bool grab_awake(uint8_t *buf, int32_t y)
{
	for (int t = 0; t < WAKE_TIMEOUT_MS; t += WAKE_POLL_MS) {
		if (display_grab(buf, y, SLICE_ROWS, SLICE_TIMEOUT_MS))
			return true;
		ui_wake();
		vTaskDelay(pdMS_TO_TICKS(WAKE_POLL_MS));
	}
	return false;
}

// Raw RGB565 little endian, LCD_H_RES x LCD_V_RES, row-major. Grabbed in slices, so the LVGL task never waits for
// the network; content changing between slices can show as a tear.
static esp_err_t frame_get(httpd_req_t *req)
{
	uint8_t *buf = malloc(SLICE_ROWS * LCD_H_RES * 2);
	int32_t y = 0;

	if (!buf)
		return api_send_error(req, "500 Internal Server Error", "out of memory");
	if (!grab_awake(buf, y)) {
		free(buf);
		return api_send_error(req, "503 Service Unavailable", "display busy or not awake");
	}
	httpd_resp_set_type(req, "application/octet-stream");
	httpd_resp_set_hdr(req, "Cache-Control", "no-store");
	while (httpd_resp_send_chunk(req, (char *)buf, SLICE_ROWS * LCD_H_RES * 2) == ESP_OK) {
		y += SLICE_ROWS;
		if (y == LCD_V_RES || !grab_awake(buf, y))
			break;
	}
	free(buf);
	if (y < LCD_V_RES)
		return ESP_FAIL;
	return httpd_resp_send_chunk(req, NULL, 0);
}

// ---- debug data ----

static void add_link(cJSON *j, const struct linkm_snapshot *s)
{
	const struct linkm_stats *k = &s->stats;
	cJSON *o = cJSON_AddObjectToObject(j, "link");

	cJSON_AddBoolToObject(o, "up", s->up);
	cJSON_AddBoolToObject(o, "suspended", s->suspended);
	cJSON_AddBoolToObject(o, "incompatible", s->incompatible);
	cJSON_AddNumberToObject(o, "down_ms", s->down_ms);
	cJSON_AddNumberToObject(o, "requests", k->requests);
	cJSON_AddNumberToObject(o, "retries", k->retries);
	cJSON_AddNumberToObject(o, "no_reply", k->no_reply);
	cJSON_AddNumberToObject(o, "rx_errors", k->rx_errors);
	cJSON_AddNumberToObject(o, "losses", k->losses);
	cJSON_AddNumberToObject(o, "stm32_resets", k->stm32_resets);
	cJSON_AddNumberToObject(o, "commands", s->cmd_count);
	cJSON_AddNumberToObject(o, "last_cmd", s->cmd_type);
	cJSON_AddStringToObject(o, "last_result", linkm_result_str(s->cmd_result));
	cJSON_AddNumberToObject(o, "starts", s->starts);
	cJSON_AddNumberToObject(o, "cycle_ends", s->cycle_ends);
}

static void add_status(cJSON *j, const struct linkm_snapshot *s)
{
	const struct link_status *st = &s->st;
	cJSON *o;

	if (!s->status_valid) {
		cJSON_AddNullToObject(j, "status");
		return;
	}
	o = cJSON_AddObjectToObject(j, "status");
	cJSON_AddNumberToObject(o, "state", st->state);
	cJSON_AddNumberToObject(o, "pause", st->pause_reason);
	cJSON_AddNumberToObject(o, "recipe", st->recipe);
	cJSON_AddNumberToObject(o, "phase", st->phase);
	cJSON_AddNumberToObject(o, "phase_type", st->phase_type);
	cJSON_AddNumberToObject(o, "phase_elapsed", st->phase_elapsed_s);
	cJSON_AddNumberToObject(o, "phase_total", st->phase_total_s);
	cJSON_AddNumberToObject(o, "remaining", st->remaining_s);
	if (st->temp_dc == LINK_TEMP_INVALID)
		cJSON_AddNullToObject(o, "temp");
	else
		cJSON_AddNumberToObject(o, "temp", st->temp_dc / 10.0);
	cJSON_AddNumberToObject(o, "setpoint", st->setpoint_c);
	cJSON_AddNumberToObject(o, "inputs", st->inputs);
	cJSON_AddNumberToObject(o, "outputs", st->outputs);
	cJSON_AddNumberToObject(o, "fault", st->fault);
	cJSON_AddNumberToObject(o, "flags", st->flags);
	cJSON_AddNumberToObject(o, "log_head", st->log_head);
}

static void add_stm32(cJSON *j, const struct linkm_snapshot *s)
{
	const struct link_info *in = &s->info;
	char buf[16];
	cJSON *o;

	if (!s->info_valid) {
		cJSON_AddNullToObject(j, "stm32");
		return;
	}
	o = cJSON_AddObjectToObject(j, "stm32");
	snprintf(buf, sizeof(buf), "%u.%u.%u", in->fw_major, in->fw_minor, in->fw_patch);
	cJSON_AddStringToObject(o, "version", buf);
	snprintf(buf, sizeof(buf), "0x%08lx", (unsigned long)in->build_id);
	cJSON_AddStringToObject(o, "build", buf);
	cJSON_AddNumberToObject(o, "proto", in->proto);
	cJSON_AddNumberToObject(o, "reset_cause", in->reset_cause);
	cJSON_AddNumberToObject(o, "boot_count", in->boot_count);
	cJSON_AddNumberToObject(o, "uptime_ms", in->uptime_ms);
	cJSON_AddNumberToObject(o, "rx_errors", in->rx_errors);
	cJSON_AddNumberToObject(o, "caps", in->caps);
	cJSON_AddNumberToObject(o, "mcu_id", in->mcu_id);
	cJSON_AddNumberToObject(o, "flash_kb", in->flash_kb);
}

static void add_stack(const char *name, unsigned free_b, void *arg)
{
	cJSON_AddNumberToObject(arg, name, free_b);
}

static void add_esp(cJSON *j)
{
	struct wifi_info wi;
	uint8_t resets[SYS_RESET_HIST_LEN];
	char buf[24];
	cJSON *o = cJSON_AddObjectToObject(j, "esp");
	cJSON *r;

	wifi_info(&wi);
	sys_reset_history(resets);
	status_build(buf, sizeof(buf));
	cJSON_AddStringToObject(o, "build", buf);
	cJSON_AddNumberToObject(o, "uptime", (double)(esp_timer_get_time() / 1000000));
	cJSON_AddNumberToObject(o, "heap", esp_get_free_heap_size());
	cJSON_AddNumberToObject(o, "min_heap", esp_get_minimum_free_heap_size());
	cJSON_AddNumberToObject(o, "rssi", wi.rssi);
	cJSON_AddStringToObject(o, "standby", ui_standby_state());
	r = cJSON_AddArrayToObject(o, "resets");
	for (int i = 0; i < SYS_RESET_HIST_LEN; i++)
		cJSON_AddItemToArray(r, cJSON_CreateNumber(resets[i]));
	cJSON_AddNumberToObject(o, "crash_boots", sys_crash_boots());
	cJSON_AddNumberToObject(o, "log_dropped", evlog_dropped());
	cJSON_AddNumberToObject(o, "store_errors", settings_store_errors());
	sys_stacks(add_stack, cJSON_AddObjectToObject(o, "stacks"));
}

static esp_err_t debug_get(httpd_req_t *req)
{
	struct app_state a;
	cJSON *j = cJSON_CreateObject();

	app_get(&a);
	cJSON_AddBoolToObject(j, "remote_start", settings_get(SET_REMOTE_START));
	add_link(j, &a.link);
	add_status(j, &a.link);
	add_stm32(j, &a.link);
	add_esp(j);
	return api_send_json(req, j, NULL);
}

// ---- controls ----

static esp_err_t refuse_remote(httpd_req_t *req)
{
	return api_send_error(req, "403 Forbidden", "remote start disabled");
}

static int find(const char *const *names, int count, const char *name)
{
	for (int i = 0; i < count; i++)
		if (names[i] && !strcmp(names[i], name))
			return i;
	return -1;
}

static const char *link_status(int res)
{
	switch (res) {
	case LINK_RES_OK:
		return NULL;
	case LINKM_ERR_NO_REPLY:
	case LINKM_ERR_TIMEOUT:
		return "504 Gateway Timeout";
	default:
		return "409 Conflict";
	}
}

// Door, state and duration limits are checked by the STM32. Stop is not gated by remote start
static bool parse_service(const cJSON *b, struct link_service *sv)
{
	const cJSON *out = cJSON_GetObjectItemCaseSensitive(b, "output");
	const cJSON *ms = cJSON_GetObjectItemCaseSensitive(b, "ms");
	int id;

	if (!cJSON_IsString(out))
		return false;
	sv->output = LINK_OUT_NONE;
	sv->ms = 0;
	if (!strcmp(out->valuestring, "stop"))
		return true;
	id = find(out_names, LINK_OUT_COUNT, out->valuestring);
	if (id < 0 || !cJSON_IsNumber(ms) || ms->valuedouble < 1 || ms->valuedouble > UINT16_MAX)
		return false;
	sv->output = id;
	sv->ms = (uint16_t)ms->valuedouble;
	return true;
}

static esp_err_t service_post(httpd_req_t *req)
{
	struct link_service sv;
	uint8_t p[8];
	cJSON *b, *j;
	bool ok;
	int res;

	b = api_recv_json(req);
	ok = b && parse_service(b, &sv);
	cJSON_Delete(b);
	if (!ok)
		return api_send_error(req, "400 Bad Request",
				      "body {\"output\": \"wash|drain|fill|valve|det|rinse|door|uv\", \"ms\": n} or {\"output\": \"stop\"}");
	if (sv.output != LINK_OUT_NONE && !settings_get(SET_REMOTE_START))
		return refuse_remote(req);
	res = linkm_command(LINK_SERVICE_OUTPUT, p, link_enc_service(&sv, p), SERVICE_TIMEOUT_MS);
	j = cJSON_CreateObject();
	cJSON_AddBoolToObject(j, "ok", res == LINK_RES_OK);
	cJSON_AddStringToObject(j, "link", linkm_result_str(res));
	return api_send_json(req, j, link_status(res));
}

// Gated like the output test: OK on the main menu starts a cycle
static esp_err_t key_post(httpd_req_t *req)
{
	const cJSON *k;
	cJSON *b, *j;
	int id;

	if (!settings_get(SET_REMOTE_START))
		return refuse_remote(req);
	b = api_recv_json(req);
	k = cJSON_GetObjectItemCaseSensitive(b, "key");
	id = cJSON_IsString(k) ? find(key_names, sizeof(key_names) / sizeof(key_names[0]), k->valuestring) : -1;
	cJSON_Delete(b);
	if (id < 0)
		return api_send_error(req, "400 Bad Request", "body {\"key\": \"prev|next|ok\"}");
	input_inject(id);
	j = cJSON_CreateObject();
	cJSON_AddBoolToObject(j, "ok", true);
	return api_send_json(req, j, NULL);
}

void debug_register(void)
{
	web_register("/debug", HTTP_GET, page_get, WEB_AUTH);
	web_register("/api/frame", HTTP_GET, frame_get, WEB_AUTH);
	web_register("/api/debug", HTTP_GET, debug_get, WEB_AUTH);
	web_register("/api/service", HTTP_POST, service_post, WEB_AUTH | WEB_JSON);
	web_register("/api/key", HTTP_POST, key_post, WEB_AUTH | WEB_JSON);
}
