#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cJSON.h"
#include "esp_http_server.h"
#include "esp_netif_ip_addr.h"
#include "esp_timer.h"
#include "mbedtls/platform_util.h"

#include "api.h"
#include "app.h"
#include "auth.h"
#include "build_id.h"
#include "commands.h"
#include "debug.h"
#include "cycles.h"
#include "evlog.h"
#include "settings.h"
#include "strings.h"
#include "wallclock.h"
#include "web.h"

#define CMD_WAIT_MS		10000
#define BODY_MAX		1024
#define ELEM_MAX		512	// one settings or log element of a streamed array
#define LOG_DEFAULT		20
#define LOG_MAX			200
#define RECV_TIMEOUTS_MAX	3

extern const char page_start[] asm("_binary_index_html_gz_start");
extern const char page_end[] asm("_binary_index_html_gz_end");

#define NAME(tab, i)	((unsigned)(i) < sizeof(tab) / sizeof(tab[0]) && tab[i] ? tab[i] : "?")

static const char *const state_names[] = { "idle", "prefill", "running", "paused", "cancelling" };
static const char *const pause_names[] = { "none", "user", "door", "water" };
static const char *const phase_names[] = {
	[LINK_PH_EMPTY] = "empty", [LINK_PH_DRAIN] = "drain", [LINK_PH_FILL] = "fill", [LINK_PH_BATH] = "bath",
	[LINK_PH_BATH_PULSED] = "bath_pulsed", [LINK_PH_DRY] = "dry", [LINK_PH_WAIT] = "wait",
	[LINK_PH_DOOR_DRY] = "door_dry",
};
static const char *const type_names[] = {
	[SETTING_BOOL] = "bool", [SETTING_ENUM] = "enum", [SETTING_UINT] = "uint", [SETTING_MASK] = "mask",
	[SETTING_STRING] = "string",
};
static const char *const src_names[] = { "esp", "stm32", "dose" };

// ---- request and response helpers ----

static esp_err_t send_json(httpd_req_t *req, cJSON *j, const char *status)
{
	char *s = cJSON_PrintUnformatted(j);
	esp_err_t err;

	cJSON_Delete(j);
	if (!s)
		return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
	httpd_resp_set_type(req, "application/json");
	if (status)
		httpd_resp_set_status(req, status);
	err = httpd_resp_sendstr(req, s);
	cJSON_free(s);
	return err;
}

static esp_err_t send_error(httpd_req_t *req, const char *status, const char *msg)
{
	cJSON *j = cJSON_CreateObject();

	cJSON_AddBoolToObject(j, "ok", false);
	cJSON_AddStringToObject(j, "error", msg);
	return send_json(req, j, status);
}

// Cross-site form posts cannot set this type without a CORS preflight, which is not answered
static bool json_type(httpd_req_t *req)
{
	char t[32] = "";

	return httpd_req_get_hdr_value_str(req, "Content-Type", t, sizeof(t)) != ESP_ERR_NOT_FOUND &&
	       !strncmp(t, "application/json", 16);
}

// NULL for an empty, oversized or malformed body
static cJSON *recv_json(httpd_req_t *req)
{
	int len = req->content_len, got = 0, timeouts = 0;
	cJSON *j = NULL;
	char *buf;

	if (len <= 0 || len > BODY_MAX || !(buf = malloc(len)))
		return NULL;
	while (got < len) {
		int n = httpd_req_recv(req, buf + got, len - got);

		if (n == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < RECV_TIMEOUTS_MAX)
			continue;
		if (n <= 0)
			break;
		got += n;
	}
	if (got == len)
		j = cJSON_ParseWithLength(buf, len);
	free(buf);
	return j;
}

// Array streamed in chunks, one element at a time: the whole document is never held in RAM
struct stream {
	httpd_req_t *req;
	bool started;
	esp_err_t err;
};

static void stream_elem(struct stream *st, cJSON *j)
{
	char buf[ELEM_MAX];

	buf[0] = st->started ? ',' : '[';
	if (st->err == ESP_OK && !cJSON_PrintPreallocated(j, buf + 1, sizeof(buf) - 1, false))
		st->err = ESP_ERR_NO_MEM;
	if (st->err == ESP_OK) {
		if (!st->started)
			httpd_resp_set_type(st->req, "application/json");
		st->err = httpd_resp_sendstr_chunk(st->req, buf);
	}
	st->started = true;
	cJSON_Delete(j);
}

static esp_err_t stream_end(struct stream *st)
{
	if (st->err != ESP_OK) {
		httpd_resp_sendstr_chunk(st->req, NULL);
		return st->err;
	}
	if (!st->started)
		httpd_resp_set_type(st->req, "application/json");
	httpd_resp_sendstr_chunk(st->req, st->started ? "]" : "[]");
	return httpd_resp_sendstr_chunk(st->req, NULL);
}

esp_err_t api_send_json(httpd_req_t *req, cJSON *j, const char *status)
{
	return send_json(req, j, status);
}

esp_err_t api_send_error(httpd_req_t *req, const char *status, const char *msg)
{
	return send_error(req, status, msg);
}

bool api_json_type(httpd_req_t *req)
{
	return json_type(req);
}

cJSON *api_recv_json(httpd_req_t *req)
{
	return recv_json(req);
}

static int query_int(httpd_req_t *req, const char *key, int def)
{
	char q[48], v[12];

	if (httpd_req_get_url_query_str(req, q, sizeof(q)) != ESP_OK ||
	    httpd_query_key_value(q, key, v, sizeof(v)) != ESP_OK)
		return def;
	return atoi(v);
}

// ---- status ----

static void add_finish(cJSON *j, unsigned remaining_s)
{
	time_t t = time(NULL) + remaining_s;
	struct tm tm;
	char buf[8];

	if (!wallclock_local(t, &tm))
		return;
	snprintf(buf, sizeof(buf), "%02d:%02d", tm.tm_hour, tm.tm_min);
	cJSON_AddStringToObject(j, "finish", buf);
	cJSON_AddNumberToObject(j, "finish_unix", (double)t);
}

static void add_cycle(cJSON *j, const struct link_status *st)
{
	cJSON_AddStringToObject(j, "recipe", cycle_recipe_name(st->recipe));
	cJSON_AddNumberToObject(j, "phase", st->phase);
	cJSON_AddStringToObject(j, "phase_type", NAME(phase_names, st->phase_type & LINK_PH_TYPE_MASK));
	cJSON_AddNumberToObject(j, "phase_elapsed", st->phase_elapsed_s);
	cJSON_AddNumberToObject(j, "phase_total", st->phase_total_s);
	cJSON_AddNumberToObject(j, "remaining", st->remaining_s);
	if (st->state == LINK_ST_PAUSED)
		cJSON_AddStringToObject(j, "pause", NAME(pause_names, st->pause_reason));
	add_finish(j, st->remaining_s);
}

static void add_machine(cJSON *j, const struct linkm_snapshot *s)
{
	const struct link_status *st = &s->st;

	cJSON_AddBoolToObject(j, "link", s->up);
	if (!s->status_valid) {
		cJSON_AddStringToObject(j, "state", "unknown");
		return;
	}
	cJSON_AddStringToObject(j, "state", NAME(state_names, st->state));
	if (st->state != LINK_ST_IDLE)
		add_cycle(j, st);
	if (st->temp_dc == LINK_TEMP_INVALID)
		cJSON_AddNullToObject(j, "temp");
	else
		cJSON_AddNumberToObject(j, "temp", st->temp_dc / 10.0);
	cJSON_AddNumberToObject(j, "setpoint", st->setpoint_c);
	cJSON_AddBoolToObject(j, "door_open", st->inputs & LINK_IN_DOOR_OPEN);
	cJSON_AddBoolToObject(j, "tank_full", st->inputs & LINK_IN_TANK_FULL);
	cJSON_AddNumberToObject(j, "fault", st->fault);
}

static cJSON *cart_json(const struct cart_info *ci)
{
	cJSON *c = cJSON_CreateObject();

	cJSON_AddBoolToObject(c, "present", ci->present);
	if (!ci->present)
		return c;
	cJSON_AddStringToObject(c, "type", ci->name);
	cJSON_AddNumberToObject(c, "count", ci->count);
	if (ci->full)
		cJSON_AddNumberToObject(c, "full", ci->full);
	else
		cJSON_AddNullToObject(c, "full");
	return c;
}

static void add_system(cJSON *j, const struct app_state *a)
{
	esp_ip4_addr_t ip = { .addr = a->ip };
	char buf[24];
	struct tm tm;

	cJSON_AddBoolToObject(j, "remote_start", settings_get(SET_REMOTE_START));
	cJSON_AddBoolToObject(j, "password_set", auth_is_set());
	cJSON_AddBoolToObject(j, "wifi", a->wifi_up);
	snprintf(buf, sizeof(buf), IPSTR, IP2STR(&ip));
	cJSON_AddStringToObject(j, "ip", a->ip ? buf : "");
	if (wallclock_local(time(NULL), &tm)) {
		strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tm);
		cJSON_AddStringToObject(j, "time", buf);
	}
	snprintf(buf, sizeof(buf), "0x%08lx%s", (unsigned long)OPENRINSE_BUILD_ID, OPENRINSE_BUILD_DIRTY ? "-dirty" : "");
	cJSON_AddStringToObject(j, "build", buf);
	cJSON_AddNumberToObject(j, "uptime", (double)(esp_timer_get_time() / 1000000));
}

static esp_err_t status_get(httpd_req_t *req)
{
	struct app_state a;
	cJSON *j = cJSON_CreateObject();

	app_get(&a);
	add_machine(j, &a.link);
	cJSON_AddItemToObject(j, "cassette", a.cart_valid ? cart_json(&a.cart) : cJSON_CreateNull());
	add_system(j, &a);
	return send_json(req, j, NULL);
}

// ---- commands ----

static const char *http_status(int res)
{
	switch (res) {
	case CMD_OK:
		return NULL;
	case CMD_ERR_PARAM:
		return "400 Bad Request";
	case CMD_ERR_REMOTE_START:
	case CMD_ERR_SOURCE:
		return "403 Forbidden";
	case CMD_ERR_TIMEOUT:
		return "504 Gateway Timeout";
	default:
		return "409 Conflict";
	}
}

// Adds ok, result, link (executed commands) and cassette (cassette errors) to j
static esp_err_t send_result(httpd_req_t *req, int res, const struct cmd_done *d, cJSON *j)
{
	cJSON_AddBoolToObject(j, "ok", res == CMD_OK);
	cJSON_AddStringToObject(j, "result", cmd_res_str(res));
	if (res == CMD_OK || res == CMD_ERR_LINK)
		cJSON_AddStringToObject(j, "link", linkm_result_str(d->link_res));
	if (res == CMD_ERR_CART)
		cJSON_AddStringToObject(j, "cassette", cart_res_str(d->cart_res));
	return send_json(req, j, http_status(res));
}

static const struct {
	const char *name;
	uint8_t type;
} commands[] = {
	{ "pause", CMD_PAUSE },
	{ "resume", CMD_RESUME },
	{ "cancel", CMD_CANCEL },
	{ "drain", CMD_DRAIN },
	{ "door", CMD_DOOR_RELEASE },
};

static esp_err_t command_post(httpd_req_t *req)
{
	const char *name = strrchr(req->uri, '/') + 1;
	size_t n = strcspn(name, "?");
	struct cmd_done d;

	if (!json_type(req))
		return send_error(req, "415 Unsupported Media Type", "Content-Type application/json required");
	for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
		struct cmd_req rq = { .type = commands[i].type };

		if (strlen(commands[i].name) == n && !strncmp(name, commands[i].name, n))
			return send_result(req, cmd_run(&rq, CMD_SRC_WEB, CMD_WAIT_MS, &d), &d, cJSON_CreateObject());
	}
	return send_error(req, "404 Not Found", "unknown command");
}

// 0..255; -1 if missing or out of range
static int json_u8(const cJSON *o, const char *key)
{
	const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);

	return cJSON_IsNumber(v) && v->valuedouble >= 0 && v->valuedouble <= 255 ? (int)v->valuedouble : -1;
}

// false if the body names an unknown cycle or fill mode
static bool parse_start(const cJSON *b, struct cmd_req *rq)
{
	const cJSON *cyc = cJSON_GetObjectItemCaseSensitive(b, "cycle");
	const cJSON *fill = cJSON_GetObjectItemCaseSensitive(b, "fill");
	struct cycle_sel *sel = &rq->start.sel;
	int id = cJSON_IsString(cyc) ? cycle_find(cyc->valuestring) : -1;

	if (id < 0)
		return false;
	sel->id = id;
	if (id == CYC_CUSTOM) {
		int min = json_u8(b, "minutes"), temp = json_u8(b, "temp");

		if (min < 0 || temp < 0)
			return false;
		sel->minutes = min;
		sel->temp_c = temp;
	}
	rq->start.fill = CMD_FILL_SETTING;
	if (!fill)
		return true;
	if (!cJSON_IsString(fill))
		return false;
	if (!strcmp(fill->valuestring, "nv"))
		rq->start.fill = LINK_FILL_NV;
	else if (!strcmp(fill->valuestring, "yv"))
		rq->start.fill = LINK_FILL_YV;
	else
		return false;
	return true;
}

static esp_err_t start_post(httpd_req_t *req)
{
	struct cmd_req rq = { .type = CMD_START };
	struct cmd_done d;
	cJSON *b, *j;
	bool ok;
	int res;

	if (!json_type(req))
		return send_error(req, "415 Unsupported Media Type", "Content-Type application/json required");
	b = recv_json(req);
	ok = b && parse_start(b, &rq);
	cJSON_Delete(b);
	if (!ok)
		return send_error(req, "400 Bad Request",
				  "body {\"cycle\": key, \"minutes\": n, \"temp\": n (custom), \"fill\": \"nv\"|\"yv\"}");
	res = cmd_run(&rq, CMD_SRC_WEB, CMD_WAIT_MS, &d);
	j = cJSON_CreateObject();
	if (res == CMD_OK || res == CMD_ERR_LINK) {
		cJSON_AddStringToObject(j, "cycle", cycle_get(rq.start.sel.id)->name);
		cJSON_AddNumberToObject(j, "duration", cycle_duration_s(&rq.start.sel));
		cJSON_AddStringToObject(j, "cassette_use", cart_use_str(d.start.use));
		cJSON_AddBoolToObject(j, "dosing", d.start.dosing);
	}
	return send_result(req, res, &d, j);
}

// ---- cassette ----

static esp_err_t cassette_get(httpd_req_t *req)
{
	struct cmd_req rq = { .type = CMD_CART_READ };
	struct app_state a;
	struct cmd_done d;
	cJSON *j;
	int res;

	if (query_int(req, "read", 0)) {
		res = cmd_run(&rq, CMD_SRC_WEB, CMD_WAIT_MS, &d);
		j = res == CMD_OK ? cart_json(&d.ci) : cJSON_CreateObject();
		return send_result(req, res, &d, j);
	}
	app_get(&a);
	j = a.cart_valid ? cart_json(&a.cart) : cJSON_CreateObject();
	cJSON_AddBoolToObject(j, "valid", a.cart_valid);
	return send_json(req, j, NULL);
}

static esp_err_t refill_post(httpd_req_t *req)
{
	struct cmd_req rq = { .type = CMD_CART_REFILL };
	struct cmd_done d;
	cJSON *j;
	int res;

	if (!json_type(req))
		return send_error(req, "415 Unsupported Media Type", "Content-Type application/json required");
	res = cmd_run(&rq, CMD_SRC_WEB, CMD_WAIT_MS, &d);
	j = cJSON_CreateObject();
	if (res == CMD_OK)
		cJSON_AddNumberToObject(j, "count", d.ci.count);
	return send_result(req, res, &d, j);
}

// ---- settings ----

static void add_flags(cJSON *o, uint8_t access)
{
	static const char *const names[] = { "device", "remote", "confirm", "boot", "internal", "secret" };
	cJSON *f = cJSON_AddArrayToObject(o, "flags");

	for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++)
		if (access & 1u << i)
			cJSON_AddItemToArray(f, cJSON_CreateString(names[i]));
}

// Hidden cycles: bit n is enum cycle_id n
static void add_cycle_names(cJSON *o)
{
	cJSON *keys = cJSON_AddArrayToObject(o, "names");
	cJSON *labels = cJSON_AddArrayToObject(o, "labels");

	for (int i = 0; i < CYC_COUNT; i++) {
		cJSON_AddItemToArray(keys, cJSON_CreateString(cycle_get(i)->key));
		cJSON_AddItemToArray(labels, cJSON_CreateString(cycle_get(i)->name));
	}
}

static cJSON *setting_json(enum setting_id id)
{
	const struct setting_def *d = settings_def(id);
	char v[SETTING_STR_MAX + 1];
	cJSON *o = cJSON_CreateObject();

	settings_format(id, v, sizeof(v));
	cJSON_AddStringToObject(o, "name", d->name);
	cJSON_AddStringToObject(o, "type", NAME(type_names, d->type));
	cJSON_AddStringToObject(o, "value", v);
	cJSON_AddStringToObject(o, "label", str(d->label));
	cJSON_AddStringToObject(o, "hint", d->hint != S_NONE ? str(d->hint) : "");
	if (d->type == SETTING_ENUM) {
		cJSON_AddItemToObject(o, "names", cJSON_CreateStringArray(d->names, d->max + 1));
	} else if (d->type != SETTING_BOOL) {
		cJSON_AddNumberToObject(o, "min", d->min);
		cJSON_AddNumberToObject(o, "max", d->max);
	}
	if (id == SET_HIDDEN_CYCLES)
		add_cycle_names(o);
	add_flags(o, d->access);
	return o;
}

static esp_err_t settings_get_handler(httpd_req_t *req)
{
	struct stream st = { .req = req };

	for (int id = 0; id < SET_COUNT; id++)
		if (!(settings_def(id)->access & SETTING_INTERNAL))
			stream_elem(&st, setting_json(id));
	return stream_end(&st);
}

static esp_err_t settings_post(httpd_req_t *req)
{
	cJSON *b, *it, *out;
	bool all_ok = true;

	if (!json_type(req))
		return send_error(req, "415 Unsupported Media Type", "Content-Type application/json required");
	b = recv_json(req);
	if (!cJSON_IsObject(b)) {
		cJSON_Delete(b);
		return send_error(req, "400 Bad Request", "body {\"<name>\": \"<text>\", ...}");
	}
	out = cJSON_CreateObject();
	cJSON_ArrayForEach(it, b) {
		int id = settings_find(it->string);
		int err = id < 0 ? SETTINGS_ERR_ID :
			  !cJSON_IsString(it) ? SETTINGS_ERR_VALUE : settings_parse(id, it->valuestring, SETTING_SRC_NETWORK);

		all_ok &= err == SETTINGS_OK;
		cJSON_AddStringToObject(out, it->string, settings_err_str(err));
	}
	cJSON_Delete(b);
	return send_json(req, out, all_ok ? NULL : "400 Bad Request");
}

// ---- password ----

// {"password": "<new>"} sets or changes it, "" removes it; a set password is checked by the route auth
static esp_err_t password_post(httpd_req_t *req)
{
	cJSON *b, *p;
	const char *err = NULL;
	size_t n;

	if (!json_type(req))
		return send_error(req, "415 Unsupported Media Type", "Content-Type application/json required");
	b = recv_json(req);
	p = cJSON_GetObjectItem(b, "password");
	if (!cJSON_IsString(p)) {
		err = "body {\"password\": \"<new>\"}, empty removes it";
	} else if (!(n = strlen(p->valuestring))) {
		auth_clear();
	} else if (n < AUTH_PASS_MIN || n > AUTH_PASS_MAX) {
		err = "password length 8..63";
	} else if (!auth_set(p->valuestring)) {
		err = "password not stored";
	}
	if (cJSON_IsString(p))
		mbedtls_platform_zeroize(p->valuestring, strlen(p->valuestring));
	cJSON_Delete(b);
	if (err)
		return send_error(req, "400 Bad Request", err);
	b = cJSON_CreateObject();
	cJSON_AddBoolToObject(b, "ok", true);
	cJSON_AddBoolToObject(b, "password_set", auth_is_set());
	return send_json(req, b, NULL);
}

// ---- log ----

static void log_rec(const struct evlog_rec *r, void *arg)
{
	char text[200];
	size_t n = evlog_format(r, text, sizeof(text));
	cJSON *o = cJSON_CreateObject();

	if (n && n < sizeof(text) && text[n - 1] == '\n')
		text[n - 1] = 0;
	cJSON_AddNumberToObject(o, "seq", r->seq);
	cJSON_AddNumberToObject(o, "boot", r->esp_boot);
	if (r->flags & EVLOG_TIME_UNIX)
		cJSON_AddNumberToObject(o, "unix", r->time);
	else
		cJSON_AddNumberToObject(o, "up_ms", r->time);
	cJSON_AddStringToObject(o, "src", NAME(src_names, r->src));
	cJSON_AddNumberToObject(o, "code", r->code);
	cJSON_AddNumberToObject(o, "a", r->a);
	cJSON_AddNumberToObject(o, "b", r->b);
	cJSON_AddStringToObject(o, "text", text);
	stream_elem(arg, o);
}

static esp_err_t log_get(httpd_req_t *req)
{
	struct stream st = { .req = req };
	int n = query_int(req, "n", LOG_DEFAULT);

	evlog_each_latest(n > 0 && n <= LOG_MAX ? n : LOG_DEFAULT, log_rec, &st);
	return stream_end(&st);
}

// ---- web UI ----

esp_err_t api_send_page(httpd_req_t *req, const char *gz, size_t len)
{
	httpd_resp_set_type(req, "text/html");
	httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
	httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
	return httpd_resp_send(req, gz, len);
}

static esp_err_t page_get(httpd_req_t *req)
{
	return api_send_page(req, page_start, page_end - page_start);
}

void api_register(void)
{
	web_register("/", HTTP_GET, page_get, true);
	web_register("/api/status", HTTP_GET, status_get, true);
	web_register("/api/start", HTTP_POST, start_post, true);
	for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
		static char uris[sizeof(commands) / sizeof(commands[0])][16];

		snprintf(uris[i], sizeof(uris[i]), "/api/%s", commands[i].name);
		web_register(uris[i], HTTP_POST, command_post, true);
	}
	web_register("/api/settings", HTTP_GET, settings_get_handler, true);
	web_register("/api/settings", HTTP_POST, settings_post, true);
	web_register("/api/log", HTTP_GET, log_get, true);
	web_register("/api/password", HTTP_POST, password_post, true);
	web_register("/api/cassette", HTTP_GET, cassette_get, true);
	web_register("/api/cassette/refill", HTTP_POST, refill_post, true);
	debug_register();
}
