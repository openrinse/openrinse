#include <string.h>

#include "cJSON.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "app.h"
#include "auth.h"
#include "board.h"
#include "commands.h"
#include "evlog.h"
#include "link_master.h"
#include "lock.h"
#include "settings.h"
#include "stm32_update.h"
#include "update.h"
#include "wallclock.h"

#define QUEUE_LEN		4
#define DONE_RING		8
#define SRC_COUNT		(CMD_SRC_MQTT + 1)
#define LINK_TIMEOUT_MS		1000
#define DOOR_RELEASE_MS		600	// stock
#define REBOOT_DELAY_MS		300	// lets the caller send its reply
#define CART_POLL_MS		3000	// no presence input: the cassette is detected by reading its EEPROM

struct item {
	struct cmd_req rq;
	uint8_t src;
	uint32_t ticket;
};

static QueueHandle_t q;
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static uint32_t next_ticket;
static struct cmd_done last_src[SRC_COUNT];
static struct cmd_done ring[DONE_RING];
static struct item held;		// commands task only
static uint8_t held_fault;		// STATUS fault code when the start was held
static struct cmd_wait waiting;

static int check(const struct cmd_req *rq, enum cmd_src src)
{
	struct linkm_snapshot s;

	bool start = rq->type == CMD_START || rq->type == CMD_START_NOW;

	struct cmd_wait w = { 0 };

	if (start && CMD_SRC_REMOTE(src) && !settings_get(SET_REMOTE_START)) {
		cmd_waiting(&w);
		evlog_esp(EV_REMOTE_REFUSED, rq->type == CMD_START ? rq->start.sel.id : w.sel.id, 0);
		return CMD_ERR_REMOTE_START;
	}
	if (rq->type == CMD_AUTH_RESET)
		return src == CMD_SRC_DEVICE ? CMD_OK : CMD_ERR_SOURCE;
	if (rq->type == CMD_FW_SWITCH && src != CMD_SRC_DEVICE)
		return CMD_ERR_SOURCE;
	if (rq->type == CMD_CART_READ)
		return CMD_OK;
	if (stm32_update_busy() || update_busy())
		return CMD_ERR_STATE;
	linkm_get(&s);
	if (rq->type == CMD_REBOOT || rq->type == CMD_FW_SWITCH)
		return linkm_snap_running(&s) || cmd_waiting(NULL) ? CMD_ERR_STATE : CMD_OK;
	if (rq->type == CMD_STM32_UPDATE)
		return linkm_snap_running(&s) ? CMD_ERR_STATE : CMD_OK;
	return s.incompatible ? CMD_ERR_INCOMPATIBLE : CMD_OK;
}

static bool params_valid(const struct cmd_req *rq)
{
	const struct cycle_sel *sel = &rq->start.sel;
	uint8_t fill = rq->start.fill;

	if (rq->type >= CMD_COUNT)
		return false;
	if (rq->type != CMD_START)
		return true;
	if (sel->id >= CYC_COUNT || (sel->id == CYC_CUSTOM && !custom_valid(sel->minutes, sel->temp_c)))
		return false;
	return fill == LINK_FILL_NV || fill == LINK_FILL_YV || fill == CMD_FILL_SETTING;
}

static uint8_t link_res(int res)
{
	if (res == LINK_RES_OK)
		return CMD_OK;
	return res == LINKM_ERR_INCOMPATIBLE ? CMD_ERR_INCOMPATIBLE : CMD_ERR_LINK;
}

static void link_cmd(struct cmd_done *d, uint8_t type, const uint8_t *p, uint8_t len)
{
	d->link_res = linkm_command(type, p, len, LINK_TIMEOUT_MS);
	d->res = link_res(d->link_res);
}

bool cmd_waiting(struct cmd_wait *w)
{
	bool active;

	LOCKED(active = waiting.active; if (w) *w = waiting);
	return active;
}

static void wait_set(const struct cmd_wait *w)
{
	LOCKED(waiting = *w);
	app_changed();
}

static void wait_end(uint8_t reason, uint32_t detail)
{
	struct cmd_wait none = { 0 };

	evlog_esp(EV_WAIT_END, reason, detail);
	wait_set(&none);
}

static bool idle(const struct linkm_snapshot *s)
{
	return s->up && s->status_valid && !s->incompatible && s->st.state == LINK_ST_IDLE;
}

static void launch(struct cmd_done *d, const struct cmd_req *rq)
{
	uint8_t fill = rq->start.fill == CMD_FILL_SETTING ? settings_get(SET_FILL) : rq->start.fill;
	struct cart_dose dose = {
		.reservoir = settings_get(SET_RESERVOIR),
		.pct = { settings_get(SET_DOSE_DETERGENT_PCT), settings_get(SET_DOSE_RINSE_PCT) },
		.descaler = settings_get(SET_DESCALER),
	};
	enum cart_res cres;

	// cart_start() drops the pending counter update of the running cycle before the STM32 refuses
	if (linkm_cycle_running()) {
		d->link_res = LINK_RES_BAD_STATE;
		d->res = CMD_ERR_LINK;
		return;
	}
	cres = cart_start(&rq->start.sel, fill, &dose, &d->start);
	d->cart_res = cres;
	d->ci = d->start.ci;
	if (cres != CART_OK) {
		d->res = CMD_ERR_CART;
		return;
	}
	d->link_res = d->start.link_res;
	d->res = link_res(d->link_res);
	if (d->res == CMD_OK)
		settings_set_recent_cycle(&rq->start.sel);
}

static void start(struct cmd_done *d, const struct item *it)
{
	const struct cmd_req *rq = &it->rq;
	uint8_t fill = rq->start.fill == CMD_FILL_SETTING ? settings_get(SET_FILL) : rq->start.fill;
	struct linkm_snapshot s;
	time_t end = wallclock_dnd_end();

	if (cmd_waiting(NULL)) {
		d->res = CMD_ERR_STATE;
		return;
	}
	linkm_get(&s);
	if (!end || !idle(&s)) {
		launch(d, rq);
		return;
	}
	// The tank is filled when the start is requested, not by the unattended start
	if (!(s.st.inputs & LINK_IN_TANK_FULL)) {
		struct link_start ls = { .recipe = LINK_RCP_TANK, .fill = fill };
		uint8_t p[LINK_PAYLOAD_MAX];

		link_cmd(d, LINK_START, p, link_enc_start(&ls, p));
		if (d->res != CMD_OK)
			return;
	}
	held = *it;
	held_fault = s.st.fault;
	wait_set(&(struct cmd_wait){ .active = true, .sel = rq->start.sel, .start = end });
	evlog_esp(EV_WAIT_START, rq->start.sel.id, it->src);
	d->held = true;
}

static void start_now(struct cmd_done *d, uint8_t src)
{
	if (!cmd_waiting(NULL)) {
		d->res = CMD_ERR_STATE;
		return;
	}
	launch(d, &held.rq);
	if (d->res == CMD_OK)
		wait_end(WAIT_END_NOW, src);
}

static void publish(const struct cmd_done *d)
{
	LOCKED(last_src[d->src] = *d; ring[d->ticket % DONE_RING] = *d);
	app_changed();
}

// The held start is sent once the local time is outside SET_DND, evaluated from the current time and settings
static void wait_tick(struct cmd_done *d)
{
	struct linkm_snapshot s;
	struct cmd_wait w;
	time_t end;

	if (!cmd_waiting(&w))
		return;
	linkm_get(&s);
	if (s.up && s.status_valid && s.st.fault && s.st.fault != held_fault) {
		wait_end(WAIT_END_FAULT, s.st.fault);
		return;
	}
	end = wallclock_dnd_end();
	if (end != w.start) {
		w.start = end;
		wait_set(&w);
	}
	if (end || !idle(&s) || stm32_update_busy() || update_busy())
		return;
	memset(d, 0, sizeof(*d));
	d->type = CMD_START;
	d->src = held.src;
	d->link_res = LINK_RES_OK;
	// The start is unattended: it must not fill the tank
	if (s.st.inputs & LINK_IN_TANK_FULL)
		launch(d, &held.rq);
	else
		d->res = CMD_ERR_TANK;
	if (d->res == CMD_OK) {
		wait_end(WAIT_END_TIME, 0);
		return;
	}
	wait_end(WAIT_END_REFUSED, d->res);
	LOCKED(d->ticket = ++next_ticket; if (!d->ticket) d->ticket = ++next_ticket);
	publish(d);
}

static void cancel(struct cmd_done *d, uint8_t src)
{
	bool wait = cmd_waiting(NULL);

	if (wait)
		wait_end(WAIT_END_CANCEL, src);
	if (!wait || linkm_cycle_running())
		link_cmd(d, LINK_CANCEL, NULL, 0);
}

static void cart_op(struct cmd_done *d, enum cart_res cres)
{
	d->cart_res = cres;
	d->res = cres == CART_OK ? CMD_OK : CMD_ERR_CART;
}

static void execute(const struct item *it, struct cmd_done *d)
{
	const struct cmd_req *rq = &it->rq;
	uint8_t p[LINK_PAYLOAD_MAX];

	switch (rq->type) {
	case CMD_START:
		start(d, it);
		break;
	case CMD_START_NOW:
		start_now(d, it->src);
		break;
	case CMD_PAUSE:
		link_cmd(d, LINK_PAUSE, NULL, 0);
		break;
	case CMD_RESUME:
		link_cmd(d, LINK_RESUME, NULL, 0);
		break;
	case CMD_CANCEL:
		cancel(d, it->src);
		break;
	case CMD_DOOR_RELEASE: {
		struct link_door_release dr = { .ms = DOOR_RELEASE_MS };

		link_cmd(d, LINK_DOOR_RELEASE, p, link_enc_door_release(&dr, p));
		break;
	}
	case CMD_DRAIN: {
		struct link_start ls = { .recipe = LINK_RCP_DRAIN };

		link_cmd(d, LINK_START, p, link_enc_start(&ls, p));
		break;
	}
	case CMD_CART_READ:
		if (!settings_get(SET_RESERVOIR) && !settings_get(SET_IGNORE_CASSETTE))
			cart_op(d, cart_read(&d->ci));
		break;
	case CMD_CART_REWIND:
		if (settings_get(SET_RESERVOIR))
			cart_reservoir_reset(it->src);
		else if (!settings_get(SET_IGNORE_CASSETTE))
			cart_op(d, cart_rewind(&d->ci, it->src));
		break;
	case CMD_LED:
		link_cmd(d, LINK_LED, p, link_enc_led(&rq->led, p));
		break;
	case CMD_STM32_UPDATE:
		d->upd_err = stm32_update_request(true);
		d->res = d->upd_err == UPD_OK ? CMD_OK : CMD_ERR_UPDATE;
		break;
	case CMD_REBOOT:
		d->res = stm32_update_busy() || cmd_waiting(NULL) ? CMD_ERR_STATE : CMD_OK;
		break;
	case CMD_AUTH_RESET:
		auth_clear();
		break;
	case CMD_FW_SWITCH:
		if (cmd_waiting(NULL)) {
			d->res = CMD_ERR_STATE;
			break;
		}
		d->upd_err = update_switch_other();
		d->res = d->upd_err == UPDATE_OK ? CMD_OK : CMD_ERR_UPDATE;
		break;
	}
}

static void cart_poll(void)
{
	struct linkm_snapshot s;
	struct cart_info ci;

	linkm_get(&s);
	if (settings_get(SET_RESERVOIR) || settings_get(SET_IGNORE_CASSETTE))
		return;
	if (s.up && s.status_valid && s.st.state == LINK_ST_IDLE && !s.incompatible && !stm32_update_busy())
		cart_read(&ci);
}

static void cmd_task(void *arg)
{
	TickType_t polled = xTaskGetTickCount();
	struct item it;

	for (;;) {
		struct cmd_done d;
		TickType_t since = xTaskGetTickCount() - polled;
		TickType_t wait = since < pdMS_TO_TICKS(CART_POLL_MS) ? pdMS_TO_TICKS(CART_POLL_MS) - since : 0;

		// by time, not by idle queue: periodic commands (LED fades) would hold the poll off
		if (xQueueReceive(q, &it, wait) != pdTRUE) {
			cart_tick();
			cart_poll();
			wait_tick(&d);
			polled = xTaskGetTickCount();
			continue;
		}
		memset(&d, 0, sizeof(d));
		d.ticket = it.ticket;
		d.type = it.rq.type;
		d.src = it.src;
		d.link_res = LINK_RES_OK;
		execute(&it, &d);
		publish(&d);
		cart_tick();
		if ((d.type == CMD_REBOOT || d.type == CMD_FW_SWITCH) && d.res == CMD_OK) {
			vTaskDelay(pdMS_TO_TICKS(REBOOT_DELAY_MS));
			esp_restart();
		}
	}
}

void cmd_init(void)
{
	q = xQueueCreate(QUEUE_LEN, sizeof(struct item));
	xTaskCreatePinnedToCore(cmd_task, "cmd", 4096, NULL, PRIO_CMD, NULL, CORE_APP);
}

int cmd_submit(const struct cmd_req *rq, enum cmd_src src, uint32_t *ticket)
{
	struct item it = { .rq = *rq, .src = src };
	int res;

	if ((unsigned)src >= SRC_COUNT || !params_valid(rq))
		return CMD_ERR_PARAM;
	res = check(rq, src);
	if (res != CMD_OK)
		return res;
	LOCKED(it.ticket = ++next_ticket; if (!it.ticket) it.ticket = ++next_ticket);
	if (xQueueSend(q, &it, 0) != pdTRUE)
		return CMD_ERR_BUSY;
	if (ticket)
		*ticket = it.ticket;
	return CMD_OK;
}

static bool find_done(uint32_t ticket, struct cmd_done *out)
{
	bool found;

	LOCKED(found = ring[ticket % DONE_RING].ticket == ticket; if (found) *out = ring[ticket % DONE_RING]);
	return found;
}

int cmd_run(const struct cmd_req *rq, enum cmd_src src, int timeout_ms, struct cmd_done *out)
{
	TickType_t t0 = xTaskGetTickCount(), limit = pdMS_TO_TICKS(timeout_ms);
	uint32_t ticket, seq = 0;
	int res = cmd_submit(rq, src, &ticket);

	memset(out, 0, sizeof(*out));
	out->type = rq->type;
	out->src = src;
	out->res = res;
	if (res != CMD_OK)
		return res;
	for (;;) {
		TickType_t used = xTaskGetTickCount() - t0;

		if (find_done(ticket, out))
			return out->res;
		if (used >= limit)
			break;
		app_wait(&seq, pdTICKS_TO_MS(limit - used));
	}
	out->res = CMD_ERR_TIMEOUT;
	return CMD_ERR_TIMEOUT;
}

void cmd_last_src(enum cmd_src src, struct cmd_done *d)
{
	if ((unsigned)src >= SRC_COUNT) {
		memset(d, 0, sizeof(*d));
		return;
	}
	LOCKED(*d = last_src[src]);
}

void cmd_result_json(struct cJSON *j, int res, const struct cmd_done *d)
{
	cJSON_AddBoolToObject(j, "ok", res == CMD_OK);
	cJSON_AddStringToObject(j, "result", d && d->held ? "waiting" : cmd_res_str(res));
	if (d && !d->held && (res == CMD_OK || res == CMD_ERR_LINK))
		cJSON_AddStringToObject(j, "link", linkm_result_str(d->link_res));
	if (d && res == CMD_ERR_CART)
		cJSON_AddStringToObject(j, "cassette", cart_res_str(d->cart_res));
}

const char *cmd_res_str(int res)
{
	static const char *const names[] = {
		[CMD_OK]		= "OK",
		[CMD_ERR_REMOTE_START]	= "remote start disabled",
		[CMD_ERR_BUSY]		= "busy",
		[CMD_ERR_STATE]		= "not allowed while a cycle or update runs or a start waits",
		[CMD_ERR_PARAM]		= "invalid parameter",
		[CMD_ERR_INCOMPATIBLE]	= "STM32 protocol incompatible",
		[CMD_ERR_LINK]		= "link",
		[CMD_ERR_CART]		= "cassette",
		[CMD_ERR_UPDATE]	= "STM32 update refused",
		[CMD_ERR_TIMEOUT]	= "timeout",
		[CMD_ERR_SOURCE]	= "not allowed from this source",
		[CMD_ERR_TANK]		= "tank not full",
	};

	return res >= 0 && res < (int)(sizeof(names) / sizeof(names[0])) ? names[res] : "?";
}

const char *cmd_type_str(int type)
{
	static const char *const names[] = {
		[CMD_START]		= "start",
		[CMD_PAUSE]		= "pause",
		[CMD_RESUME]		= "resume",
		[CMD_CANCEL]		= "cancel",
		[CMD_DOOR_RELEASE]	= "door_release",
		[CMD_DRAIN]		= "drain",
		[CMD_CART_READ]		= "cart_read",
		[CMD_CART_REWIND]	= "cart_rewind",
		[CMD_LED]		= "led",
		[CMD_STM32_UPDATE]	= "stm32_update",
		[CMD_REBOOT]		= "reboot",
		[CMD_AUTH_RESET]	= "auth_reset",
		[CMD_FW_SWITCH]		= "fw_switch",
		[CMD_START_NOW]		= "start_now",
	};

	return type >= 0 && type < (int)(sizeof(names) / sizeof(names[0])) ? names[type] : "?";
}
