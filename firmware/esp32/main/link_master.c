#include <string.h>

#include "driver/uart.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"

#include "app.h"
#include "board.h"
#include "evlog.h"
#include "link.h"
#include "link_master.h"
#include "pumps.h"
#include "stm32.h"
#include "stm32_update.h"

static const char *TAG = "link";

#define NVS_NS			"link"
#define POLL_MS			100
#define REPLY_MS		20
#define REPLY_CART_MS		40
#define TX_DONE_MS		20
#define QUERY_ATTEMPTS		3
#define COMMAND_ATTEMPTS	5
#define LOSS_MS			2000
#define RESET_AFTER_MS		30000
#define RESET_BACKOFF_MAX	4	// reset interval doubles per reset without reply, up to 16 x
#define INCOMPATIBLE_POLL_MS	1000
#define LOG_READS_PER_POLL	4
#define CMD_QUEUE_LEN		8
#define CMD_PAYLOAD_MAX		LINK_PAYLOAD_MAX

struct cmd {
	uint8_t type;
	uint8_t len;
	uint8_t payload[CMD_PAYLOAD_MAX];
	uint8_t id;
	bool quiet;		// cartridge access: reply kept, no command snapshot, no log entry
	TaskHandle_t waiter;
	int64_t deadline;	// waiter's timeout [ms]: not sent after it, no notification after it
};

static QueueHandle_t cmd_q;
static SemaphoreHandle_t cart_lock;
static struct link_frame quiet_reply;
static uint8_t quiet_reply_id;
static portMUX_TYPE snap_lock = portMUX_INITIALIZER_UNLOCKED;
static struct linkm_snapshot snap;
static volatile bool suspend_req;
static volatile bool suspended;

static struct link_rx rx;
static uint8_t seq;
static int64_t last_ok_us;
static int64_t last_reset_us;
static unsigned resets_since_ok;
static bool up;
static bool need_info = true;
static bool incompatible;
static bool stm_next_valid;
static uint16_t stm_next;
static bool log_id_valid;
static uint16_t log_id;
static bool cycle_stored;
static bool cycle_possible;
static bool first_status = true;
static uint32_t nrst_seen;
static uint32_t nrst_own_seen;

static int64_t now_ms(void)
{
	return esp_timer_get_time() / 1000;
}

#define SNAP(stmt)	do { taskENTER_CRITICAL(&snap_lock); stmt; taskEXIT_CRITICAL(&snap_lock); } while (0)

static bool wait_reply(const struct link_frame *req, struct link_frame *rep, int timeout_ms)
{
	int64_t deadline = esp_timer_get_time() + timeout_ms * 1000LL;
	uint8_t buf[64];

	for (;;) {
		int64_t left_us = deadline - esp_timer_get_time();
		size_t avail = 0;
		int n;

		if (left_us <= 0)
			return false;
		n = uart_read_bytes(LINK_UART, buf, 1, pdMS_TO_TICKS(left_us / 1000) + 1);
		if (n <= 0)
			continue;
		uart_get_buffered_data_len(LINK_UART, &avail);
		if (avail) {
			int m = uart_read_bytes(LINK_UART, buf + 1, avail < sizeof(buf) - 1 ? avail : sizeof(buf) - 1, 0);

			if (m > 0)
				n += m;
		}
		for (int i = 0; i < n; i++) {
			enum link_err err;

			if (!link_rx_push(&rx, buf[i], rep, &err))
				continue;
			if (err != LINK_OK) {
				SNAP(snap.stats.rx_errors++);
				continue;
			}
			if (rep->type == (req->type | LINK_REPLY) && rep->seq == req->seq)
				return true;
		}
	}
}

// Sends a new request; retransmissions reuse the sequence number. Returns false without a reply.
static bool transact(uint8_t type, const uint8_t *payload, uint8_t len, struct link_frame *rep)
{
	struct link_frame req = { .type = type, .seq = ++seq, .len = len };
	uint8_t wire[LINK_WIRE_MAX];
	int attempts = link_type_is_command(type) ? COMMAND_ATTEMPTS : QUERY_ATTEMPTS;
	int timeout = type == LINK_CART_READ || type == LINK_CART_WRITE ? REPLY_CART_MS : REPLY_MS;
	size_t n;

	if (len)
		memcpy(req.payload, payload, len);
	n = link_frame_encode(&req, wire);
	SNAP(snap.stats.requests++);
	for (int a = 0; a < attempts; a++) {
		if (a)
			SNAP(snap.stats.retries++);
		uart_write_bytes(LINK_UART, wire, n);
		uart_wait_tx_done(LINK_UART, pdMS_TO_TICKS(TX_DONE_MS));
		if (wait_reply(&req, rep, timeout)) {
			last_ok_us = esp_timer_get_time();
			return true;
		}
	}
	SNAP(snap.stats.no_reply++);
	return false;
}

static bool info_changed(const struct link_info *a, const struct link_info *b)
{
	return a->fw_major != b->fw_major || a->fw_minor != b->fw_minor || a->fw_patch != b->fw_patch ||
	       a->proto != b->proto || a->build_id != b->build_id || a->boot_count != b->boot_count;
}

static bool fetch_info(void)
{
	struct link_frame rep;
	struct link_info info;
	bool changed, was_incompatible = incompatible;

	if (!transact(LINK_INFO_REQ, NULL, 0, &rep) || !link_dec_info(rep.payload, rep.len, &info))
		return false;
	need_info = false;
	resets_since_ok = 0;
	changed = !snap.info_valid || info_changed(&info, &snap.info);
	if (info.proto != LINK_PROTO && !incompatible) {
		ESP_LOGW(TAG, "STM32 protocol %u, expected %u", info.proto, LINK_PROTO);
		evlog_esp(EV_STM32_INCOMPATIBLE, info.proto, LINK_PROTO);
	}
	incompatible = info.proto != LINK_PROTO;
	SNAP(snap.info = info; snap.info_valid = true; snap.incompatible = incompatible;
	     if (incompatible) snap.status_valid = false);
	if (changed)
		evlog_esp(EV_STM32_INFO, info.fw_major << 16 | info.fw_minor << 8 | info.fw_patch, info.build_id);
	if (changed || incompatible != was_incompatible)
		app_changed();
	if (up)
		stm32_update_on_info(&info);
	return true;
}

static void store_entry(const struct link_log_entry *e, uint16_t idx)
{
	evlog_stm32(e, idx);
	pumps_on_log(e);
	if (e->code == LINK_EV_BOOT)
		need_info = true;
	if (e->code == LINK_EV_CYCLE_END) {
		SNAP(snap.cycle_ends++; snap.end_reason = e->a; snap.end_active_s = e->b);
		app_changed();
	}
}

// NVS, written when the STM32 log starts afresh (about once per power cycle)
static void log_id_load(void)
{
	nvs_handle_t h;

	if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK)
		return;
	log_id_valid = nvs_get_u16(h, "log_id", &log_id) == ESP_OK;
	nvs_close(h);
}

static void log_id_store(uint16_t id)
{
	nvs_handle_t h;

	log_id = id;
	log_id_valid = true;
	if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK)
		return;
	nvs_set_u16(h, "log_id", id);
	nvs_commit(h);
	nvs_close(h);
}

// Cycle activity in NVS, two writes per cycle: after a power loss the STM32 starts idle without a trace of the cycle
static void cycle_load(void)
{
	esp_reset_reason_t reason;
	nvs_handle_t h;
	uint8_t v = 0;

	if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK)
		return;
	cycle_stored = nvs_get_u8(h, "cycle", &v) == ESP_OK && v;
	nvs_close(h);
	// Power-on or brown-out: the STM32 on the same supply restarted idle
	reason = esp_reset_reason();
	cycle_possible = cycle_stored && reason != ESP_RST_POWERON && reason != ESP_RST_BROWNOUT;
	SNAP(snap.cycle_possible = cycle_possible);
}

static void cycle_store(bool active)
{
	nvs_handle_t h;

	cycle_stored = active;
	if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK)
		return;
	nvs_set_u8(h, "cycle", active);
	nvs_commit(h);
	nvs_close(h);
}

// An STM32 reset in a cycle is reported by the STM32 (fault INTERRUPTED); a power loss only by the stored activity
static void track_cycle(const struct link_status *st)
{
	bool running = st->state != LINK_ST_IDLE;

	if (first_status) {
		first_status = false;
		if (cycle_stored && !running && !st->fault && !(st->flags & LINK_FL_INTERRUPTED)) {
			SNAP(snap.power_lost = true);
			evlog_esp(EV_POWER_LOSS, 0, 0);
			app_changed();
		}
	}
	if (running)
		SNAP(snap.power_lost = false);
	cycle_possible = running;
	SNAP(snap.cycle_possible = running);
	if (running != cycle_stored)
		cycle_store(running);
}

void linkm_power_lost_clear(void)
{
	SNAP(snap.power_lost = false);
	app_changed();
}

static void fetch_log(uint16_t head)
{
	struct link_frame rep;
	struct link_log log;
	uint8_t p[2];

	if (stm_next_valid && (int16_t)(head - stm_next) < 0)
		stm_next = 0;
	for (int i = 0; i < LOG_READS_PER_POLL && stm_next != head; i++) {
		struct link_log_read r = { .from = stm_next };

		link_enc_log_read(&r, p);
		if (!transact(LINK_LOG_READ, p, sizeof(p), &rep) || !link_dec_log(rep.payload, rep.len, &log))
			return;
		if (!log_id_valid || log.id != log_id) {
			log_id_store(log.id);
			if (stm_next) {
				stm_next = 0;
				stm_next_valid = false;
				continue;
			}
		}
		if (stm_next_valid && (int16_t)(log.first - stm_next) > 0)
			evlog_esp(EV_STM32_LOG_GAP, (uint16_t)(log.first - stm_next), 0);
		for (int k = 0; k < log.count; k++)
			store_entry(&log.e[k], log.first + k);
		stm_next = log.first + log.count;
		stm_next_valid = true;
		if (log.count < LINK_LOG_MAX)
			return;
	}
}

static void connected(void)
{
	struct link_led led = { .mode = LINK_LED_AUTO, .brightness = LINK_LED_FULL };
	struct link_frame rep;
	uint8_t p[8];

	up = true;
	resets_since_ok = 0;
	SNAP(snap.up = true; snap.ever_up = true);
	app_changed();
	evlog_esp(EV_LINK_UP, snap.down_ms, 0);
	ESP_LOGI(TAG, "link up");
	transact(LINK_LED, p, link_enc_led(&led, p), &rep);
}

// STATUS byte 1 (state) has the same position in all protocol versions
static void poll_incompatible_state(void)
{
	struct link_frame rep;
	uint8_t state = 0xff;
	bool changed;

	if (transact(LINK_STATUS_REQ, NULL, 0, &rep) && rep.len >= 2 && rep.payload[0] == LINK_RES_OK)
		state = rep.payload[1];
	SNAP(changed = snap.incompatible_state != state; snap.incompatible_state = state);
	if (changed)
		app_changed();
	stm32_update_on_info(&snap.info);
}

// INFO first after link loss or STM32 boot: STATUS is interpreted only with a matching protocol
static void poll(void)
{
	static uint8_t prev_state = LINK_ST_IDLE;
	static int64_t next_incompatible_poll;
	struct link_frame rep;
	struct link_status st;
	bool changed;

	memset(&st, 0, sizeof(st));
	if (incompatible) {
		if (now_ms() < next_incompatible_poll)
			return;
		next_incompatible_poll = now_ms() + INCOMPATIBLE_POLL_MS;
		need_info = true;
	}
	if (need_info && !fetch_info())
		return;
	if (incompatible) {
		poll_incompatible_state();
		return;
	}
	if (!transact(LINK_STATUS_REQ, NULL, 0, &rep) || !link_dec_status(rep.payload, rep.len, &st))
		return;
	SNAP(changed = !snap.status_valid || memcmp(&snap.st, &st, sizeof(st)); snap.st = st; snap.status_valid = true);
	if (changed)
		app_changed();
	track_cycle(&st);
	if (!up) {
		connected();
		stm32_update_on_info(&snap.info);
	}
	fetch_log(st.log_head);
	if (st.state == LINK_ST_IDLE && prev_state != LINK_ST_IDLE && snap.info_valid)
		stm32_update_on_info(&snap.info);
	prev_state = st.state;
}

// A late result would overwrite the waiter's next one
static void notify(const struct cmd *c, int res)
{
	if (now_ms() < c->deadline)
		xTaskNotify(c->waiter, (uint32_t)c->id << 8 | (uint8_t)res, eSetValueWithOverwrite);
}

static void execute(const struct cmd *c)
{
	struct link_frame rep;
	int res = LINKM_ERR_NO_REPLY;

	if (now_ms() >= c->deadline)
		return;
	// INFO first after a boot, an STM32 reset or a link loss
	if (need_info && !incompatible)
		fetch_info();
	if (incompatible)
		res = LINKM_ERR_INCOMPATIBLE;
	else if (need_info)
		res = LINKM_ERR_NO_REPLY;
	else if (transact(c->type, c->payload, c->len, &rep))
		res = link_reply_result(rep.payload, rep.len);
	if (c->quiet) {
		if (res == LINK_RES_OK)
			SNAP(quiet_reply = rep; quiet_reply_id = c->id);
		notify(c, res);
		return;
	}
	if (res != LINK_RES_OK)
		evlog_esp(EV_CMD_FAIL, c->type, (uint32_t)res);
	SNAP(snap.cmd_type = c->type; snap.cmd_result = res; snap.cmd_count++;
	     if (c->type == LINK_START && res == LINK_RES_OK) snap.starts++);
	app_changed();
	notify(c, res);
}

static void supervise(void)
{
	int64_t now = esp_timer_get_time();
	uint32_t down = (uint32_t)((now - last_ok_us) / 1000);
	uint32_t nrst = stm32_nrst_count(), own = stm32_nrst_own();
	unsigned backoff = resets_since_ok < RESET_BACKOFF_MAX ? resets_since_ok : RESET_BACKOFF_MAX;
	int64_t reset_after_us = (RESET_AFTER_MS * 1000LL) << backoff;

	if (nrst != nrst_seen) {
		uint32_t ext = (nrst - nrst_seen) - (own - nrst_own_seen);

		if ((int32_t)ext > 0)
			evlog_esp(EV_STM32_NRST, nrst, 0);
		nrst_seen = nrst;
		nrst_own_seen = own;
	}
	SNAP(snap.down_ms = down);
	if (down > LOSS_MS && (up || incompatible)) {
		if (up) {
			SNAP(snap.stats.losses++);
			evlog_esp(EV_LINK_LOST, 0, 0);
			ESP_LOGW(TAG, "link lost");
		}
		up = false;
		incompatible = false;
		need_info = true;
		SNAP(snap.up = false; snap.incompatible = false; snap.status_valid = false);
		app_changed();
	}
	if (!up && now - last_ok_us > RESET_AFTER_MS * 1000LL && now - last_reset_us > reset_after_us &&
	    !(cycle_possible && down < LINKM_CYCLE_HOLD_MS)) {
		ESP_LOGW(TAG, "no link for %lu ms: STM32 reset", (unsigned long)down);
		evlog_esp(EV_STM32_RESET, down, 0);
		stm32_reset();
		last_reset_us = esp_timer_get_time();
		SNAP(snap.stats.stm32_resets++);
		link_rx_reset(&rx);
		uart_flush_input(LINK_UART);
		if (++resets_since_ok >= 2)
			stm32_update_on_link_dead();
	}
}

// Commands queued before the suspension are not sent to the bootloader or the freshly started firmware
static void drop_commands(void)
{
	struct cmd c;

	while (xQueueReceive(cmd_q, &c, 0) == pdTRUE)
		if (c.waiter)
			xTaskNotify(c.waiter, (uint32_t)c.id << 8 | (uint8_t)LINKM_ERR_BUSY, eSetValueWithOverwrite);
}

static void hold_suspended(void)
{
	drop_commands();
	suspended = true;
	SNAP(snap.suspended = true);
	app_changed();
	while (suspend_req) {
		esp_task_wdt_reset();
		vTaskDelay(pdMS_TO_TICKS(POLL_MS));
	}
	drop_commands();
	link_rx_reset(&rx);
	uart_flush_input(LINK_UART);
	last_ok_us = esp_timer_get_time();
	last_reset_us = last_ok_us;
	up = false;
	incompatible = false;
	SNAP(snap.up = false; snap.suspended = false; snap.status_valid = false; snap.incompatible = false);
	app_changed();
	need_info = true;
	suspended = false;
}

static void link_task(void *arg)
{
	int64_t next_poll = now_ms();

	ESP_ERROR_CHECK(esp_task_wdt_add(NULL));
	last_ok_us = esp_timer_get_time();
	last_reset_us = last_ok_us;
	nrst_seen = stm32_nrst_count();
	nrst_own_seen = stm32_nrst_own();
	stm_next_valid = evlog_last_stm32(&stm_next);
	if (stm_next_valid)
		stm_next++;
	log_id_load();
	cycle_load();
	link_rx_reset(&rx);
	uart_flush_input(LINK_UART);

	for (;;) {
		struct cmd c;
		int64_t wait;

		esp_task_wdt_reset();
		if (suspend_req) {
			hold_suspended();
			next_poll = now_ms();
			continue;
		}
		wait = next_poll - now_ms();
		if (xQueueReceive(cmd_q, &c, wait > 0 ? pdMS_TO_TICKS(wait) : 0) == pdTRUE)
			execute(&c);
		if (now_ms() >= next_poll) {
			poll();
			next_poll += POLL_MS;
			if (next_poll < now_ms())
				next_poll = now_ms() + POLL_MS;
		}
		supervise();
	}
}

void linkm_start(void)
{
	cmd_q = xQueueCreate(CMD_QUEUE_LEN, sizeof(struct cmd));
	cart_lock = xSemaphoreCreateMutex();
	xTaskCreatePinnedToCore(link_task, "link", 3072, NULL, PRIO_LINK, NULL, CORE_APP);
}

bool linkm_cycle_running(void)
{
	bool running;

	SNAP(running = linkm_snap_running(&snap));
	return running;
}

void linkm_get(struct linkm_snapshot *s)
{
	SNAP(*s = snap);
}

static int submit(const struct cmd *c)
{
	if (c->len > CMD_PAYLOAD_MAX || !(link_type_is_command(c->type) || (c->quiet && c->type == LINK_CART_READ)))
		return LINK_RES_BAD_LENGTH;
	if (suspend_req)
		return LINKM_ERR_BUSY;
	return xQueueSend(cmd_q, c, 0) == pdTRUE ? LINK_RES_OK : LINKM_ERR_BUSY;
}

static int request(uint8_t type, const uint8_t *payload, uint8_t len, bool quiet, int timeout_ms, uint8_t *id)
{
	static uint8_t next_id;
	int64_t deadline = now_ms() + timeout_ms;
	struct cmd c = { .type = type, .len = len, .quiet = quiet, .waiter = xTaskGetCurrentTaskHandle(),
			 .deadline = deadline };
	int res;

	if (len <= CMD_PAYLOAD_MAX)
		memcpy(c.payload, payload, len);
	SNAP(c.id = ++next_id);
	if (id)
		*id = c.id;
	xTaskNotifyStateClear(NULL);
	res = submit(&c);
	if (res != LINK_RES_OK)
		return res;
	for (;;) {
		int64_t left = deadline - now_ms();
		uint32_t v;

		if (left <= 0 || xTaskNotifyWait(0, 0, &v, pdMS_TO_TICKS(left)) != pdTRUE)
			return LINKM_ERR_TIMEOUT;
		if ((v >> 8 & 0xff) == c.id)
			return (int8_t)(v & 0xff);
	}
}

int linkm_command(uint8_t type, const uint8_t *payload, uint8_t len, int timeout_ms)
{
	return request(type, payload, len, false, timeout_ms, NULL);
}

static int cart_read_chunk(uint8_t addr, uint8_t *buf, uint8_t len, int timeout_ms)
{
	struct link_cart_read rq = { .addr = addr, .len = len };
	struct link_frame rep;
	struct link_cart cart;
	uint8_t p[2];
	uint8_t id, rep_id;
	int res = request(LINK_CART_READ, p, link_enc_cart_read(&rq, p), true, timeout_ms, &id);

	if (res != LINK_RES_OK)
		return res;
	SNAP(rep = quiet_reply; rep_id = quiet_reply_id);
	if (rep_id != id || !link_dec_cart(rep.payload, rep.len, &cart) || cart.addr != addr || cart.len != len)
		return LINKM_ERR_BAD_REPLY;
	memcpy(buf, cart.data, len);
	return LINK_RES_OK;
}

int linkm_cart_read(uint8_t addr, uint8_t *buf, size_t len, int timeout_ms)
{
	int res = LINK_RES_OK;

	if (len == 0 || addr + len > LINK_CART_SIZE)
		return LINK_RES_BAD_PARAM;
	if (xSemaphoreTake(cart_lock, pdMS_TO_TICKS(timeout_ms)) != pdTRUE)
		return LINKM_ERR_BUSY;
	while (len && res == LINK_RES_OK) {
		uint8_t n = len < LINK_CART_READ_MAX ? len : LINK_CART_READ_MAX;

		res = cart_read_chunk(addr, buf, n, timeout_ms);
		addr += n;
		buf += n;
		len -= n;
	}
	xSemaphoreGive(cart_lock);
	return res;
}

int linkm_cart_write(uint8_t addr, const uint8_t *buf, size_t len, int timeout_ms)
{
	int res = LINK_RES_OK;

	if (len == 0 || addr + len > LINK_CART_SIZE)
		return LINK_RES_BAD_PARAM;
	if (xSemaphoreTake(cart_lock, pdMS_TO_TICKS(timeout_ms)) != pdTRUE)
		return LINKM_ERR_BUSY;
	while (len && res == LINK_RES_OK) {
		struct link_cart c = { .addr = addr, .len = LINK_CART_PAGE - addr % LINK_CART_PAGE };
		uint8_t p[CMD_PAYLOAD_MAX];

		if (c.len > len)
			c.len = len;
		memcpy(c.data, buf, c.len);
		res = request(LINK_CART_WRITE, p, link_enc_cart_write(&c, p), true, timeout_ms, NULL);
		addr += c.len;
		buf += c.len;
		len -= c.len;
	}
	xSemaphoreGive(cart_lock);
	return res;
}

bool linkm_suspend(int timeout_ms)
{
	suspend_req = true;
	for (int t = 0; t < timeout_ms && !suspended; t += 10)
		vTaskDelay(pdMS_TO_TICKS(10));
	if (!suspended)
		suspend_req = false;
	return suspended;
}

void linkm_resume(void)
{
	suspend_req = false;
}

const char *linkm_result_str(int res)
{
	static const char *const names[] = {
		[LINK_RES_OK]			= "OK",
		[LINK_RES_BAD_LENGTH]		= "BAD_LENGTH",
		[LINK_RES_UNKNOWN_TYPE]		= "UNKNOWN_TYPE",
		[LINK_RES_BAD_STATE]		= "BAD_STATE",
		[LINK_RES_BAD_PARAM]		= "BAD_PARAM",
		[LINK_RES_FAULT]		= "FAULT",
		[LINK_RES_DOOR_OPEN]		= "DOOR_OPEN",
		[LINK_RES_RECIPE_INVALID]	= "RECIPE_INVALID",
		[LINK_RES_HW_ERROR]		= "HW_ERROR",
		[LINK_RES_NO_UV]		= "NO_UV",
	};

	switch (res) {
	case LINKM_ERR_NO_REPLY:
		return "NO_REPLY";
	case LINKM_ERR_BUSY:
		return "BUSY";
	case LINKM_ERR_TIMEOUT:
		return "TIMEOUT";
	case LINKM_ERR_BAD_REPLY:
		return "BAD_REPLY";
	case LINKM_ERR_INCOMPATIBLE:
		return "INCOMPATIBLE";
	}
	if (res >= 0 && res < (int)(sizeof(names) / sizeof(names[0])) && names[res])
		return names[res];
	return "?";
}
