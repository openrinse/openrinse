#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "esp_http_server.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"

#include "api.h"
#include "app.h"
#include "build_id.h"
#include "debug.h"
#include "link_master.h"
#include "settings.h"
#include "sys.h"
#include "ui.h"
#include "ui/display.h"
#include "ui/input.h"
#include "web.h"
#include "wifi.h"

#define FRAME_BYTES		(LCD_H_RES * LCD_V_RES * 2)
#define FRAME_CHUNK		1024
#define FRAME_TIMEOUT_MS	2000
#define WAKE_TIMEOUT_MS		3000
#define WAKE_POLL_MS		50
#define SERVICE_TIMEOUT_MS	500

extern const char debug_start[] asm("_binary_debug_html_gz_start");
extern const char debug_end[] asm("_binary_debug_html_gz_end");

static const char *const out_names[LINK_OUT_COUNT] = {
	[LINK_OUT_WASH_PUMP] = "wash", [LINK_OUT_DRAIN_PUMP] = "drain", [LINK_OUT_FILL_PUMP] = "fill",
	[LINK_OUT_INLET_VALVE] = "valve", [LINK_OUT_DOSE_DETERGENT] = "det",
	[LINK_OUT_DOSE_RINSE] = "rinse", [LINK_OUT_DOOR_RELEASE] = "door",
};
static const char *const key_names[] = { [KEY_PREV] = "prev", [KEY_NEXT] = "next", [KEY_OK] = "ok" };

static esp_err_t page_get(httpd_req_t *req)
{
	return api_send_page(req, debug_start, debug_end - debug_start);
}

// ---- frame ----

// The grab is refused in standby: wakes the display and retries until the wake has flushed
static bool grab_awake(StreamBufferHandle_t sb)
{
	for (int t = 0; t < WAKE_TIMEOUT_MS; t += WAKE_POLL_MS) {
		if (display_grab(sb))
			return true;
		ui_wake();
		vTaskDelay(pdMS_TO_TICKS(WAKE_POLL_MS));
	}
	return false;
}

// Raw RGB565 little endian, LCD_H_RES x LCD_V_RES, row-major
static esp_err_t frame_get(httpd_req_t *req)
{
	StreamBufferHandle_t sb = xStreamBufferCreate(4 * FRAME_CHUNK, 1);
	static uint8_t buf[FRAME_CHUNK];	// used by the single grab owner only
	size_t sent = 0, n;

	if (!sb)
		return api_send_error(req, "500 Internal Server Error", "out of memory");
	if (!grab_awake(sb)) {
		vStreamBufferDelete(sb);
		return api_send_error(req, "503 Service Unavailable", "display busy or not awake");
	}
	httpd_resp_set_type(req, "application/octet-stream");
	httpd_resp_set_hdr(req, "Cache-Control", "no-store");
	while (sent < FRAME_BYTES) {
		n = xStreamBufferReceive(sb, buf, sizeof(buf), pdMS_TO_TICKS(FRAME_TIMEOUT_MS));
		if (!n || httpd_resp_send_chunk(req, (char *)buf, n) != ESP_OK)
			break;
		sent += n;
	}
	display_grab_cancel();
	vStreamBufferDelete(sb);
	if (sent < FRAME_BYTES)
		return ESP_FAIL;
	return httpd_resp_send_chunk(req, NULL, 0);
}

// ---- debug data ----

static void add_link(cJSON *j, const struct linkm_snapshot *s)
{
	const struct linkm_stats *k = &s->stats;
	cJSON *o = cJSON_AddObjectToObject(j, "link");

	cJSON_AddBoolToObject(o, "up", s->up);
	cJSON_AddBoolToObject(o, "ever_up", s->ever_up);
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
	char buf[24];
	cJSON *o = cJSON_AddObjectToObject(j, "esp");

	wifi_info(&wi);
	snprintf(buf, sizeof(buf), "0x%08lx%s", (unsigned long)OPENRINSE_BUILD_ID, OPENRINSE_BUILD_DIRTY ? "-dirty" : "");
	cJSON_AddStringToObject(o, "build", buf);
	cJSON_AddNumberToObject(o, "uptime", (double)(esp_timer_get_time() / 1000000));
	cJSON_AddNumberToObject(o, "heap", esp_get_free_heap_size());
	cJSON_AddNumberToObject(o, "min_heap", esp_get_minimum_free_heap_size());
	cJSON_AddNumberToObject(o, "rssi", wi.rssi);
	cJSON_AddStringToObject(o, "standby", ui_standby_state());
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

static esp_err_t refuse_type(httpd_req_t *req)
{
	return api_send_error(req, "415 Unsupported Media Type", "Content-Type application/json required");
}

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

	if (!api_json_type(req))
		return refuse_type(req);
	b = api_recv_json(req);
	ok = b && parse_service(b, &sv);
	cJSON_Delete(b);
	if (!ok)
		return api_send_error(req, "400 Bad Request",
				      "body {\"output\": \"wash|drain|fill|valve|det|rinse|door\", \"ms\": n} or {\"output\": \"stop\"}");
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

	if (!api_json_type(req))
		return refuse_type(req);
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
	web_register("/debug", HTTP_GET, page_get, true);
	web_register("/api/frame", HTTP_GET, frame_get, true);
	web_register("/api/debug", HTTP_GET, debug_get, true);
	web_register("/api/service", HTTP_POST, service_post, true);
	web_register("/api/key", HTTP_POST, key_post, true);
}
