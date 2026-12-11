#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "mbedtls/platform_util.h"
#include "mqtt_client.h"

#include "app.h"
#include "board.h"
#include "commands.h"
#include "cycles.h"
#include "evlog.h"
#include "lock.h"
#include "mqtt.h"
#include "mqtt_ha.h"
#include "settings.h"
#include "status.h"
#include "stm32_update.h"
#include "update.h"
#include "wifi.h"

static const char *TAG = "mqtt";

#define TASK_STACK		4096
#define CLIENT_STACK		3072
#define TICK_MS			200
#define STATE_GAP_MS		1000
#define STATE_PERIOD_MS		60000
#define RESULT_TIMEOUT_MS	30000
#define RX_QUEUE_LEN		4
#define RX_TOPIC_MAX		64
#define BASE_MAX		(sizeof(MQTT_ROOT) + 8)

struct rx_msg {
	char topic[RX_TOPIC_MAX];
	char data[SETTING_STR_MAX + 1];
};

// Values at the resolution shown in Home Assistant; a difference triggers a state publish
struct state_key {
	uint32_t ip, wait_start;
	int16_t temp_c, reservoir_left;
	uint16_t remaining_min;
	uint8_t state, recipe, phase, phase_type, pause, fault, inputs, cart_count;
	bool status_valid, link, cart_valid, cart_present, reservoir, remote_start, wifi, time_valid, waiting;
};

struct pending {
	uint32_t ticket;		// 0: none
	const char *name;
	int cycle;			// start: enum cycle_id, else -1
	TickType_t t0;
};

static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;

// Shared with the esp-mqtt task and readers: under lock
static enum mqtt_state state;
static bool pause_req;
static uint32_t connects, sent, received;
static char last_error[48];

// Service task only
static esp_mqtt_client_handle_t client;
static QueueHandle_t rx;
static uint32_t cfg_seq = UINT32_MAX;
static bool cfg_paused;
static char uri[SETTING_STR_MAX + 1], user[SETTING_STR_MAX + 1], pass[SETTING_STR_MAX + 1];
static char id[8], base[BASE_MAX], prefix[MQTT_PREFIX_MAX + 1], sw[24];
static uint32_t hidden;
static uint32_t connects_seen;
static bool was_connected;
static uint8_t cycle;
static struct pending pending;
struct update_key {
	uint8_t state, progress;
	bool available;
	char version[UPDATE_VERSION_MAX];
};

static struct state_key last_key;
static struct update_key last_update;
static bool update_due;
static TickType_t update_tick;
static bool state_due;
static int8_t can_start = -1, can_cancel = -1;	// last published control availability, -1: none
static TickType_t state_tick;
static char topic[MQTT_TOPIC_MAX];
static char payload[MQTT_PAYLOAD_MAX];

// ---- esp-mqtt task ----

static void set_error(const char *msg)
{
	LOCKED(strlcpy(last_error, msg, sizeof(last_error)));
}

static void set_state(enum mqtt_state s)
{
	LOCKED(state = s; if (s == MQTT_CONNECTED) { connects++; last_error[0] = 0; });
}

static void record_error(const esp_mqtt_error_codes_t *e)
{
	char buf[sizeof(last_error)];

	if (e->error_type == MQTT_ERROR_TYPE_CONNECTION_REFUSED)
		snprintf(buf, sizeof(buf), "connection refused, code %d", e->connect_return_code);
	else if (e->esp_tls_last_esp_err)
		snprintf(buf, sizeof(buf), "%s", esp_err_to_name(e->esp_tls_last_esp_err));
	else
		snprintf(buf, sizeof(buf), "transport, errno %d", e->esp_transport_sock_errno);
	set_error(buf);
}

// Retained command messages are dropped: a stale retained start would run on every reconnect
static void receive(const esp_mqtt_event_t *e)
{
	struct rx_msg msg;

	LOCKED(received++);
	if (e->retain || e->current_data_offset || e->data_len != e->total_data_len ||
	    e->topic_len >= (int)sizeof(msg.topic) || e->data_len >= (int)sizeof(msg.data))
		return;
	memcpy(msg.topic, e->topic, e->topic_len);
	msg.topic[e->topic_len] = 0;
	memcpy(msg.data, e->data, e->data_len);
	msg.data[e->data_len] = 0;
	if (xQueueSend(rx, &msg, 0) != pdTRUE)
		ESP_LOGW(TAG, "rx queue full, %s dropped", msg.topic);
	mbedtls_platform_zeroize(&msg, sizeof(msg));
}

static void on_event(void *arg, esp_event_base_t evbase, int32_t evid, void *data)
{
	esp_mqtt_event_handle_t e = data;

	switch ((esp_mqtt_event_id_t)evid) {
	case MQTT_EVENT_CONNECTED:
		set_state(MQTT_CONNECTED);
		break;
	case MQTT_EVENT_DISCONNECTED:
		set_state(MQTT_CONNECTING);
		break;
	case MQTT_EVENT_ERROR:
		record_error(e->error_handle);
		break;
	case MQTT_EVENT_DATA:
		receive(e);
		break;
	default:
		break;
	}
}

// ---- publishing ----

static const char *own_topic(const char *sub)
{
	snprintf(topic, sizeof(topic), "%s/%s", base, sub);
	return topic;
}

static bool publish(const char *t, const char *data, bool retain)
{
	if (esp_mqtt_client_publish(client, t, data, strlen(data), 0, retain) < 0)
		return false;
	LOCKED(sent++);
	return true;
}

static void dev_info(struct mqtt_dev *d)
{
	*d = (struct mqtt_dev){
		.id = id, .host = wifi_hostname(), .prefix = prefix, .sw = sw, .hidden_cycles = hidden,
	};
}

static void publish_config(unsigned i)
{
	struct mqtt_dev d;

	dev_info(&d);
	if (!mqtt_ha_topic(i, &d, topic, sizeof(topic)) || mqtt_ha_config(i, &d, payload, sizeof(payload)) < 0) {
		ESP_LOGE(TAG, "discovery %u does not fit", i);
		return;
	}
	publish(topic, payload, true);
}

static void remove_configs(void)
{
	struct mqtt_dev d;

	dev_info(&d);
	for (unsigned i = 0; i < mqtt_ha_count(); i++)
		if (mqtt_ha_topic(i, &d, topic, sizeof(topic)))
			publish(topic, "", true);
}

static void publish_cycle(void)
{
	publish(own_topic("cycle"), cycle_get(cycle)->name, true);
}

static void publish_json(cJSON *j)
{
	if (cJSON_PrintPreallocated(j, payload, sizeof(payload), false))
		publish(own_topic("result"), payload, false);
	cJSON_Delete(j);
}

static void cmd_result(const char *name, int res, const struct cmd_done *d, int cyc)
{
	cJSON *j = cJSON_CreateObject();

	cJSON_AddStringToObject(j, "cmd", name);
	if (cyc >= 0)
		cJSON_AddStringToObject(j, "cycle", cycle_get(cyc)->key);
	cmd_result_json(j, res, d);
	publish_json(j);
}

static void simple_result(const char *key, const char *name, bool ok, const char *text)
{
	cJSON *j = cJSON_CreateObject();

	cJSON_AddStringToObject(j, key, name);
	cJSON_AddBoolToObject(j, "ok", ok);
	cJSON_AddStringToObject(j, "result", text);
	publish_json(j);
}

static void make_key(struct state_key *k, const struct app_state *a)
{
	const struct link_status *st = &a->link.st;

	memset(k, 0, sizeof(*k));
	k->status_valid = a->link.status_valid;
	k->link = a->link.up;
	if (k->status_valid) {
		k->state = st->state;
		k->recipe = st->recipe;
		k->phase = st->phase;
		k->phase_type = st->phase_type;
		k->pause = st->pause_reason;
		k->fault = st->fault;
		k->inputs = st->inputs & (LINK_IN_DOOR_OPEN | LINK_IN_TANK_FULL);
		k->remaining_min = (st->remaining_s + 59) / 60;
		k->temp_c = st->temp_dc == LINK_TEMP_INVALID ? INT16_MIN : (st->temp_dc + 5) / 10;
	}
	k->cart_valid = a->cart_valid;
	k->cart_present = a->cart_valid && a->cart.present;
	k->cart_count = k->cart_present ? a->cart.count : 0;
	k->waiting = a->wait.active;
	k->wait_start = a->wait.start;
	k->reservoir = a->reservoir;
	k->reservoir_left = a->reservoir ? a->reservoir_left : 0;
	k->remote_start = settings_get(SET_REMOTE_START);
	k->wifi = a->wifi_up;
	k->ip = a->ip;
	k->time_valid = a->time_valid;
}

// Interrupted is a notice; an acknowledged fault no longer blocks remote starts
static uint8_t blocking_fault(uint8_t code)
{
	return code == LINK_FAULT_INTERRUPTED || code == app_fault_acked() ? 0 : code;
}

static void get_machine(struct mqtt_machine *m, const struct linkm_snapshot *s)
{
	*m = (struct mqtt_machine){
		.valid = s->up && s->status_valid,
		.state = s->st.state,
		.pause = s->st.pause_reason,
		.inputs = s->st.inputs,
		.fault = blocking_fault(s->st.fault),
		.remote_start = settings_get(SET_REMOTE_START),
		.supply = settings_get(SET_FILL) == LINK_FILL_YV,
		.busy = stm32_update_busy() || update_busy(),
		.waiting = cmd_waiting(NULL),
	};
}

static void publish_avail(int8_t *last, bool now, const char *sub)
{
	if (*last == now)
		return;
	if (publish(own_topic(sub), now ? "online" : "offline", true))
		*last = now;
}

static void update_controls(const struct linkm_snapshot *s)
{
	struct mqtt_machine m;

	get_machine(&m, s);
	publish_avail(&can_start, !mqtt_ha_start_block(&m), MQTT_START_AVAIL);
	publish_avail(&can_cancel, mqtt_ha_can_cancel(&m), MQTT_CANCEL_AVAIL);
}

static void publish_state(const struct app_state *a)
{
	cJSON *j = cJSON_CreateObject();
	struct mqtt_machine m;

	get_machine(&m, &a->link);
	status_json(j, a);
	cJSON_AddStringToObject(j, "activity", mqtt_ha_activity(&m));
	if (cJSON_PrintPreallocated(j, payload, sizeof(payload), false))
		publish(own_topic("state"), payload, true);
	else
		ESP_LOGE(TAG, "state does not fit");
	cJSON_Delete(j);
}

// Home Assistant update entity: JSON state
static void publish_update(const struct update_summary *u)
{
	static struct update_status us;		// too large for the task stack
	char text[UPDATE_VERSION_MAX + UPDATE_BUILD_MAX + 4], url[128];
	const char *installed = update_version(), *latest = installed;
	cJSON *j = cJSON_CreateObject();

	update_get(&us);
	if (us.available) {
		latest = us.release.version;
		// same version, other build
		if (!strcmp(latest, installed)) {
			snprintf(text, sizeof(text), "%s (%s)", latest, us.release.build);
			latest = text;
		}
		if (update_release_url(url, sizeof(url)))
			cJSON_AddStringToObject(j, "release_url", url);
		if (us.release.notes[0])
			cJSON_AddStringToObject(j, "release_summary", us.release.notes);
	}
	cJSON_AddStringToObject(j, "installed_version", installed);
	cJSON_AddStringToObject(j, "latest_version", latest);
	cJSON_AddBoolToObject(j, "in_progress", u->state == UPDATE_DOWNLOADING || u->state == UPDATE_INSTALLING);
	if (u->state == UPDATE_DOWNLOADING)
		cJSON_AddNumberToObject(j, "update_percentage", u->progress);
	else
		cJSON_AddNullToObject(j, "update_percentage");
	if (!cJSON_PrintPreallocated(j, payload, sizeof(payload), false)) {
		cJSON_DeleteItemFromObject(j, "release_summary");
		if (!cJSON_PrintPreallocated(j, payload, sizeof(payload), false))
			payload[0] = 0;
	}
	if (payload[0])
		publish(own_topic(MQTT_UPDATE_STATE), payload, true);
	cJSON_Delete(j);
}

// Progress at most every STATE_GAP_MS
static void update_entity(const struct update_summary *u)
{
	TickType_t now = xTaskGetTickCount();
	struct update_key k = { .state = u->state, .progress = u->progress, .available = u->available };

	memcpy(k.version, u->version, sizeof(k.version));
	if (!update_due && !memcmp(&k, &last_update, sizeof(k)))
		return;
	if (!update_due && k.state == last_update.state && now - update_tick < pdMS_TO_TICKS(STATE_GAP_MS))
		return;
	publish_update(u);
	last_update = k;
	update_tick = now;
	update_due = false;
}

// On change at most every STATE_GAP_MS, otherwise every STATE_PERIOD_MS
static void update_state(bool changed)
{
	TickType_t now = xTaskGetTickCount(), since = now - state_tick;
	struct app_state a;
	struct state_key k;

	if (!changed && !state_due && since < pdMS_TO_TICKS(STATE_PERIOD_MS))
		return;
	app_get(&a);
	update_controls(&a.link);
	update_entity(&a.update);
	make_key(&k, &a);
	if (memcmp(&k, &last_key, sizeof(k)))
		state_due = true;
	if (since >= pdMS_TO_TICKS(STATE_PERIOD_MS))
		state_due = true;
	if (!state_due || since < pdMS_TO_TICKS(STATE_GAP_MS))
		return;
	publish_state(&a);
	last_key = k;
	state_tick = now;
	state_due = false;
}

static void announce(void)
{
	char t[MQTT_TOPIC_MAX];

	publish(own_topic("availability"), "online", true);
	esp_mqtt_client_subscribe_single(client, own_topic("cmd/#"), 0);
	esp_mqtt_client_subscribe_single(client, own_topic("set/#"), 0);
	snprintf(t, sizeof(t), "%s/status", prefix);
	esp_mqtt_client_subscribe_single(client, t, 0);
	for (unsigned i = 0; i < mqtt_ha_count(); i++)
		publish_config(i);
	publish_cycle();
	can_start = can_cancel = -1;
	state_due = true;
	update_due = true;
	state_tick = xTaskGetTickCount() - pdMS_TO_TICKS(STATE_GAP_MS);
}

// ---- incoming ----

static const struct {
	const char *name;
	uint8_t type;
} commands[] = {
	{ "start", CMD_START },
	{ "pause", CMD_PAUSE },
	{ "resume", CMD_RESUME },
	{ "cancel", CMD_CANCEL },
	{ "start_now", CMD_START_NOW },
};

// Ignored during a cycle; the published selection resets the select in Home Assistant
static void select_cycle(const char *name)
{
	struct linkm_snapshot s;
	int c = mqtt_ha_cycle_find(name);

	linkm_get(&s);
	if (linkm_snap_running(&s)) {
		publish_cycle();
		cmd_result("cycle", CMD_ERR_STATE, NULL, -1);
		return;
	}
	if (c < 0 || !settings_cycle_visible(c)) {
		cmd_result("cycle", CMD_ERR_PARAM, NULL, -1);
		return;
	}
	cycle = c;
	publish_cycle();
	cmd_result("cycle", CMD_OK, NULL, c);
}

// Start payload: empty or "PRESS" (Home Assistant button) starts the selected cycle, otherwise a cycle name or key
static int start_cycle(const char *data)
{
	if (!data[0] || !strcmp(data, "PRESS"))
		return cycle;
	return mqtt_ha_cycle_find(data);
}

// remote_start off is left to cmd_submit, which logs the refusal
static bool start_ready(const char *name, int cyc)
{
	struct linkm_snapshot s;
	struct mqtt_machine m;
	const char *block;
	cJSON *j;

	linkm_get(&s);
	get_machine(&m, &s);
	block = mqtt_ha_start_block(&m);
	if (!block || !m.remote_start)
		return true;
	j = cJSON_CreateObject();
	cJSON_AddStringToObject(j, "cmd", name);
	cJSON_AddStringToObject(j, "cycle", cycle_get(cyc)->key);
	cJSON_AddBoolToObject(j, "ok", false);
	cJSON_AddStringToObject(j, "result", block);
	publish_json(j);
	return false;
}

static void command(const char *name, const char *data)
{
	struct cmd_req rq = { 0 };
	uint32_t ticket;
	int res, cyc = -1;
	size_t i;

	if (!strcmp(name, "cycle")) {
		select_cycle(data);
		return;
	}
	if (!strcmp(name, "update_check")) {
		bool ok = update_check() == UPDATE_OK;

		simple_result("cmd", name, ok, ok ? "OK" : "not available");
		return;
	}
	if (!strcmp(name, "update_install")) {
		int err = update_install(false);

		simple_result("cmd", name, !err, err ? update_err_str(err) : "OK");
		return;
	}
	for (i = 0; i < sizeof(commands) / sizeof(commands[0]) && strcmp(name, commands[i].name); i++)
		;
	if (i == sizeof(commands) / sizeof(commands[0])) {
		simple_result("cmd", name, false, "unknown command");
		return;
	}
	rq.type = commands[i].type;
	if (rq.type == CMD_START) {
		settings_recent_cycle(&rq.start.sel);
		cyc = start_cycle(data);
		if (cyc < 0) {
			cmd_result(name, CMD_ERR_PARAM, NULL, -1);
			return;
		}
		rq.start.sel.id = cyc;
		rq.start.fill = CMD_FILL_SETTING;
		if (!start_ready(name, cyc))
			return;
	}
	res = cmd_submit(&rq, CMD_SRC_MQTT, &ticket);
	if (res != CMD_OK) {
		cmd_result(name, res, NULL, cyc);
		return;
	}
	pending = (struct pending){ ticket, commands[i].name, cyc, xTaskGetTickCount() };
}

static void check_pending(void)
{
	struct cmd_done d;

	if (!pending.ticket)
		return;
	cmd_last_src(CMD_SRC_MQTT, &d);
	if (d.ticket == pending.ticket)
		cmd_result(pending.name, d.res, &d, pending.cycle);
	else if (xTaskGetTickCount() - pending.t0 >= pdMS_TO_TICKS(RESULT_TIMEOUT_MS))
		cmd_result(pending.name, CMD_ERR_TIMEOUT, NULL, pending.cycle);
	else
		return;
	pending.ticket = 0;
}

// MQTT must not unlock its own starts: remote_start is refused
static void set_setting(const char *name, const char *value)
{
	int sid = settings_find(name);
	int err = sid < 0 ? SETTINGS_ERR_ID :
		  sid == SET_REMOTE_START ? SETTINGS_ERR_ACCESS : settings_parse(sid, value, SETTING_SRC_NETWORK);

	simple_result("set", name, err == SETTINGS_OK, settings_err_str(err));
}

static void handle(const struct rx_msg *msg)
{
	char t[MQTT_TOPIC_MAX];
	size_t n = strlen(base);
	const char *sub = msg->topic + n + 1;

	snprintf(t, sizeof(t), "%s/status", prefix);
	if (!strcmp(msg->topic, t)) {
		if (!strcmp(msg->data, "online"))
			announce();
		return;
	}
	if (strncmp(msg->topic, base, n) || msg->topic[n] != '/')
		return;
	if (!strncmp(sub, "cmd/", 4))
		command(sub + 4, msg->data);
	else if (!strncmp(sub, "set/", 4))
		set_setting(sub + 4, msg->data);
}

// ---- client and configuration ----

static void client_start(void)
{
	char lwt[MQTT_TOPIC_MAX];
	esp_mqtt_client_config_t cfg = {
		.broker.address.uri = uri,
		.credentials = {
			.username = user[0] ? user : NULL,
			.client_id = wifi_hostname(),
			.authentication.password = pass[0] ? pass : NULL,
		},
		.session.last_will = { .topic = lwt, .msg = "offline", .qos = 1, .retain = 1 },
		.buffer = { .size = MQTT_PAYLOAD_MAX, .out_size = MQTT_PAYLOAD_MAX },
		.task = { .priority = PRIO_TLS, .stack_size = CLIENT_STACK },
	};

	snprintf(lwt, sizeof(lwt), "%s/availability", base);
	if (!strncmp(uri, "mqtts://", 8))
		cfg.broker.verification.crt_bundle_attach = esp_crt_bundle_attach;
	client = esp_mqtt_client_init(&cfg);
	if (!client) {
		set_error("client not created");
		return;
	}
	esp_mqtt_client_register_event(client, ESP_EVENT_ANY_ID, on_event, NULL);
	set_state(MQTT_CONNECTING);
	if (esp_mqtt_client_start(client) != ESP_OK) {
		esp_mqtt_client_destroy(client);
		client = NULL;
		set_state(MQTT_OFF);
		set_error("client not started");
	}
}

// No last will on a clean disconnect: offline is published first
static void client_stop(void)
{
	bool up;

	LOCKED(up = state == MQTT_CONNECTED);
	if (up)
		publish(own_topic("availability"), "offline", true);
	esp_mqtt_client_destroy(client);
	client = NULL;
	set_state(MQTT_OFF);
	if (was_connected)
		evlog_esp(EV_MQTT, 0, 0);
	was_connected = false;
	pending.ticket = 0;
	xQueueReset(rx);
}

static bool connected(void)
{
	bool up;

	LOCKED(up = state == MQTT_CONNECTED);
	return up;
}

static void set_prefix(const char *p)
{
	if (!strcmp(p, prefix))
		return;
	if (client && connected())
		remove_configs();
	strcpy(prefix, p);
	if (client && connected())
		announce();
}

static void set_hidden(uint32_t h)
{
	if (h == hidden)
		return;
	hidden = h;
	if (!settings_cycle_visible(cycle)) {
		struct cycle_sel sel;

		settings_recent_cycle(&sel);
		cycle = sel.id;
	}
	if (!client || !connected())
		return;
	for (unsigned i = 0; i < mqtt_ha_count(); i++)
		if (mqtt_ha_uses_cycles(i))
			publish_config(i);
	publish_cycle();
}

static void configure(void)
{
	char u[sizeof(uri)], us[sizeof(user)], pw[sizeof(pass)], p[sizeof(prefix)];
	uint32_t seq = settings_seq();
	bool paused, restart;

	LOCKED(paused = pause_req);
	if (seq == cfg_seq && paused == cfg_paused)
		return;
	cfg_seq = seq;
	cfg_paused = paused;
	settings_get_str(SET_MQTT_URI, u, sizeof(u));
	settings_get_str(SET_MQTT_USER, us, sizeof(us));
	settings_get_str(SET_MQTT_PASS, pw, sizeof(pw));
	settings_get_str(SET_MQTT_PREFIX, p, sizeof(p));
	restart = strcmp(u, uri) || strcmp(us, user) || strcmp(pw, pass);
	if (client && (restart || paused || !u[0]))
		client_stop();
	strcpy(uri, u);
	strcpy(user, us);
	strcpy(pass, pw);
	mbedtls_platform_zeroize(pw, sizeof(pw));
	set_prefix(p);
	set_hidden(settings_get(SET_HIDDEN_CYCLES));
	if (!client && uri[0] && !paused)
		client_start();
}

static void track_connection(void)
{
	uint32_t c;
	bool up;

	LOCKED(c = connects; up = state == MQTT_CONNECTED);
	if (c != connects_seen && up) {
		connects_seen = c;
		ESP_LOGI(TAG, "connected to %s", uri);
		evlog_esp(EV_MQTT, 1, 0);
		was_connected = true;
		announce();
	} else if (!up && was_connected) {
		ESP_LOGI(TAG, "disconnected");
		evlog_esp(EV_MQTT, 0, 0);
		was_connected = false;
	}
}

static void mqtt_task(void *arg)
{
	struct rx_msg msg;
	uint32_t app_seq = 0;

	for (;;) {
		// one command at a time: the command layer keeps the last result per source
		if (pending.ticket) {
			vTaskDelay(pdMS_TO_TICKS(TICK_MS));
		} else if (xQueueReceive(rx, &msg, pdMS_TO_TICKS(TICK_MS)) == pdTRUE) {
			if (client && connected())
				handle(&msg);
			mbedtls_platform_zeroize(&msg, sizeof(msg));
		}
		configure();
		if (!client)
			continue;
		track_connection();
		if (!connected())
			continue;
		update_state(app_wait(&app_seq, 0));
		check_pending();
	}
}

void mqtt_start(void)
{
	struct cycle_sel sel;
	const char *host = wifi_hostname();

	snprintf(id, sizeof(id), "%s", host + strlen(host) - 6);
	snprintf(base, sizeof(base), MQTT_ROOT "/%s", id);
	status_build(sw, sizeof(sw));
	settings_recent_cycle(&sel);
	cycle = sel.id;
	rx = xQueueCreate(RX_QUEUE_LEN, sizeof(struct rx_msg));
	xTaskCreatePinnedToCore(mqtt_task, "mqtt_svc", TASK_STACK, NULL, PRIO_NET, NULL, CORE_NET);
}

void mqtt_pause(bool p)
{
	LOCKED(pause_req = p);
}

void mqtt_info(struct mqtt_info *mi)
{
	LOCKED(mi->state = state; mi->paused = pause_req; mi->sent = sent; mi->received = received;
	       strcpy(mi->error, last_error));
	settings_get_str(SET_MQTT_URI, mi->uri, sizeof(mi->uri));
}

const char *mqtt_state_str(enum mqtt_state s)
{
	static const char *const names[] = { "off", "connecting", "connected" };

	return (unsigned)s < sizeof(names) / sizeof(names[0]) ? names[s] : "?";
}
