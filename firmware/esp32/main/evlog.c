#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "board.h"
#include "evlog.h"
#include "link.h"
#include "wallclock.h"

static const char *TAG = "evlog";

#define LOG_SUBTYPE		0x40
#define SECTOR			4096
#define REC_SIZE		sizeof(struct evlog_rec)
#define REC_PER_SECTOR		(SECTOR / REC_SIZE)
#define REC_CRC_LEN		offsetof(struct evlog_rec, crc)
#define SEQ_EMPTY		0xffffffffu
#define QUEUE_LEN		64
#define SCAN_CHUNK		16

_Static_assert(sizeof(struct evlog_rec) == 32, "record size");

static const esp_partition_t *part;
static SemaphoreHandle_t lock;
static QueueHandle_t queue;
static uint32_t nrec;
static uint32_t wpos;
static uint32_t next_seq = 1;
static uint16_t esp_boot = 1;
static bool stm_found;
static uint16_t stm_last;
static volatile uint32_t dropped;

static bool rec_valid(const struct evlog_rec *r)
{
	return r->seq != SEQ_EMPTY && link_crc16(LINK_CRC_INIT, (const uint8_t *)r, REC_CRC_LEN) == r->crc;
}

static bool rec_empty(const struct evlog_rec *r)
{
	const uint8_t *p = (const uint8_t *)r;

	for (size_t i = 0; i < REC_SIZE; i++)
		if (p[i] != 0xff)
			return false;
	return true;
}

static bool rec_read(uint32_t pos, struct evlog_rec *r)
{
	return esp_partition_read(part, pos * REC_SIZE, r, REC_SIZE) == ESP_OK;
}

static uint32_t newest_sector(void)
{
	uint32_t best = 0, best_seq = 0;
	struct evlog_rec r;

	for (uint32_t s = 0; s < nrec / REC_PER_SECTOR; s++) {
		if (rec_read(s * REC_PER_SECTOR, &r) && rec_valid(&r) && r.seq >= best_seq) {
			best = s;
			best_seq = r.seq;
		}
	}
	return best;
}

// Walks backwards from the write position for the newest valid record and the newest STM32 record
static void scan_back(void)
{
	struct evlog_rec buf[SCAN_CHUNK];
	bool newest = false;
	uint32_t pos = wpos;

	for (uint32_t done = 0; done < nrec && !stm_found; ) {
		uint32_t end = pos ? pos : nrec;
		uint32_t n = end < SCAN_CHUNK ? end : SCAN_CHUNK;
		uint32_t start = end - n;

		if (esp_partition_read(part, start * REC_SIZE, buf, n * REC_SIZE) != ESP_OK)
			return;
		for (int i = n - 1; i >= 0 && !stm_found; i--) {
			const struct evlog_rec *r = &buf[i];

			if (!rec_valid(r))
				continue;
			if (!newest) {
				newest = true;
				next_seq = r->seq + 1;
				esp_boot = r->esp_boot + 1;
			}
			if (r->src == EVLOG_SRC_STM32) {
				stm_found = true;
				stm_last = r->stm_idx;
			}
		}
		pos = start;
		done += n;
	}
}

static void locate(void)
{
	uint32_t s = newest_sector();
	struct evlog_rec r;

	wpos = s * REC_PER_SECTOR;
	for (uint32_t i = 0; i < REC_PER_SECTOR; i++, wpos++) {
		if (!rec_read(wpos, &r) || rec_empty(&r))
			break;
	}
	wpos %= nrec;
	scan_back();
}

static void store(struct evlog_rec *r)
{
	xSemaphoreTake(lock, portMAX_DELAY);
	if (wpos % REC_PER_SECTOR == 0)
		esp_partition_erase_range(part, wpos * REC_SIZE, SECTOR);
	r->seq = next_seq++;
	r->esp_boot = esp_boot;
	r->crc = link_crc16(LINK_CRC_INIT, (const uint8_t *)r, REC_CRC_LEN);
	if (esp_partition_write(part, wpos * REC_SIZE, r, REC_SIZE) != ESP_OK)
		ESP_LOGE(TAG, "write at %lu failed", (unsigned long)wpos);
	wpos = (wpos + 1) % nrec;
	xSemaphoreGive(lock);
}

static void log_task(void *arg)
{
	struct evlog_rec r;

	for (;;) {
		xQueueReceive(queue, &r, portMAX_DELAY);
		store(&r);
	}
}

void evlog_init(void)
{
	part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, LOG_SUBTYPE, "log");
	lock = xSemaphoreCreateMutex();
	queue = xQueueCreate(QUEUE_LEN, REC_SIZE);
	if (!part) {
		ESP_LOGE(TAG, "no log partition");
		return;
	}
	nrec = part->size / SECTOR * REC_PER_SECTOR;
	locate();
	ESP_LOGI(TAG, "%lu records, write position %lu, next seq %lu, ESP boot %u", (unsigned long)nrec,
		 (unsigned long)wpos, (unsigned long)next_seq, esp_boot);
	xTaskCreatePinnedToCore(log_task, "log", 3072, NULL, PRIO_LOG, NULL, CORE_NET);
}

uint16_t evlog_esp_boot(void)
{
	return esp_boot;
}

bool evlog_last_stm32(uint16_t *idx)
{
	*idx = stm_last;
	return stm_found;
}

static void enqueue(struct evlog_rec *r)
{
	if (wallclock_valid()) {
		r->time = (uint32_t)time(NULL);
		r->flags |= EVLOG_TIME_UNIX;
	} else {
		r->time = (uint32_t)(esp_timer_get_time() / 1000);
	}
	if (!part || xQueueSend(queue, r, 0) != pdTRUE)
		dropped++;
}

void evlog_esp(uint8_t code, uint32_t a, uint32_t b)
{
	struct evlog_rec r = {
		.src = EVLOG_SRC_ESP,
		.code = code,
		.a = a,
		.b = b,
		.stm_phase = LINK_PHASE_NONE,
	};

	ESP_LOGI(TAG, "ESP event %u a=%lu b=%lu", code, (unsigned long)a, (unsigned long)b);
	enqueue(&r);
}

void evlog_stm32(const struct link_log_entry *e, uint16_t idx)
{
	struct evlog_rec r = {
		.src = EVLOG_SRC_STM32,
		.code = e->code,
		.a = e->a,
		.b = e->b,
		.stm_ms = e->t_ms,
		.stm_idx = idx,
		.stm_phase = e->phase,
		.stm_boot = e->boot,
	};

	enqueue(&r);
}

void evlog_dose(const struct evlog_dose *d)
{
	struct evlog_rec r = {
		.src = EVLOG_SRC_DOSE,
		.code = d->pump,
		.stm_phase = d->on,
		.a = d->run_ms,
		.b = d->last_edge_us,
		.stm_ms = d->t_us,
		.stm_idx = d->run_edges,
		.stm_boot = d->edges,
		.flags = d->flags,
	};

	enqueue(&r);
}

void evlog_each_latest(unsigned n, void (*fn)(const struct evlog_rec *r, void *arg), void *arg)
{
	struct evlog_rec r;
	uint32_t pos;

	if (!part)
		return;
	if (n > nrec)
		n = nrec;
	xSemaphoreTake(lock, portMAX_DELAY);
	pos = (wpos + nrec - n) % nrec;
	xSemaphoreGive(lock);
	for (unsigned i = 0; i < n; i++, pos = (pos + 1) % nrec) {
		xSemaphoreTake(lock, portMAX_DELAY);
		bool ok = rec_read(pos, &r);
		xSemaphoreGive(lock);
		if (ok && rec_valid(&r))
			fn(&r, arg);
	}
}

uint32_t evlog_dropped(void)
{
	return dropped;
}

// ---- text ----

static const char *const esp_names[] = {
	[EV_ESP_BOOT]		= "ESP_BOOT",
	[EV_ESP_COREDUMP]	= "ESP_COREDUMP",
	[EV_ESP_SAFE_MODE]	= "ESP_SAFE_MODE",
	[EV_LINK_UP]		= "LINK_UP",
	[EV_LINK_LOST]		= "LINK_LOST",
	[EV_STM32_RESET]	= "STM32_RESET",
	[EV_STM32_NRST]		= "STM32_NRST",
	[EV_STM32_INFO]		= "STM32_INFO",
	[EV_STM32_MISMATCH]	= "STM32_MISMATCH",
	[EV_STM32_LOG_GAP]	= "STM32_LOG_GAP",
	[EV_STM32_INCOMPATIBLE]	= "STM32_INCOMPATIBLE",
	[EV_TIME_SYNC]		= "TIME_SYNC",
	[EV_CONFIG_STORE_FAIL]	= "CONFIG_STORE_FAIL",
	[EV_AUTH_FAIL]		= "AUTH_FAIL",
	[EV_AUTH_CHANGE]	= "AUTH_CHANGE",
	[EV_WIFI_PORTAL]	= "WIFI_PORTAL",
	[EV_WIFI_CREDENTIALS]	= "WIFI_CREDENTIALS",
	[EV_MQTT]		= "MQTT",
	[EV_CONFIRM]		= "CONFIRM",
	[EV_OTA_INSTALL]	= "OTA_INSTALL",
	[EV_UPDATE_START]	= "UPDATE_START",
	[EV_UPDATE_OK]		= "UPDATE_OK",
	[EV_UPDATE_FAIL]	= "UPDATE_FAIL",
	[EV_OTA_WRITTEN]	= "OTA_WRITTEN",
	[EV_OTA_FAIL]		= "OTA_FAIL",
	[EV_OTA_VALID]		= "OTA_VALID",
	[EV_CMD_FAIL]		= "CMD_FAIL",
	[EV_CONFIG]		= "CONFIG",
	[EV_REMOTE_REFUSED]	= "REMOTE_REFUSED",
	[EV_CART_USE]		= "CART_USE",
	[EV_CART_RESTORE]	= "CART_RESTORE",
	[EV_CART_NO_DOSE]	= "CART_NO_DOSE",
	[EV_CART_REWIND]	= "CART_REWIND",
	[EV_CART_PRIME]		= "CART_PRIME",
	[EV_CART_PURGE]		= "CART_PURGE",
};

static const char *const stm_names[] = {
	[LINK_EV_BOOT]			= "BOOT",
	[LINK_EV_LOG_CORRUPT]		= "LOG_CORRUPT",
	[LINK_EV_CYCLE_START]		= "CYCLE_START",
	[LINK_EV_PHASE]			= "PHASE",
	[LINK_EV_CYCLE_END]		= "CYCLE_END",
	[LINK_EV_PAUSE]			= "PAUSE",
	[LINK_EV_RESUME]		= "RESUME",
	[LINK_EV_CANCEL]		= "CANCEL",
	[LINK_EV_LINK_LOST]		= "LINK_LOST",
	[LINK_EV_LINK_UP]		= "LINK_UP",
	[LINK_EV_HEATER]		= "HEATER",
	[LINK_EV_SERVICE]		= "SERVICE",
	[LINK_EV_CLOCK]			= "CLOCK",
	[LINK_EV_DOSE_COAST]		= "DOSE_COAST",
	[LINK_FAULT_NTC_OPEN]		= "NTC_OPEN",
	[LINK_FAULT_NTC_SHORT]		= "NTC_SHORT",
	[LINK_FAULT_NTC_RANGE]		= "NTC_RANGE",
	[LINK_FAULT_OVERTEMP]		= "OVERTEMP",
	[LINK_FAULT_HEAT_NO_EFFECT]	= "HEAT_NO_EFFECT",
	[LINK_FAULT_PHASE_TIME]		= "PHASE_TIME",
	[LINK_FAULT_CYCLE_TIME]		= "CYCLE_TIME",
	[LINK_FAULT_OUTPUTS]		= "OUTPUTS",
	[LINK_FAULT_VALVE_TIME]		= "VALVE_TIME",
	[LINK_FAULT_AUX_INPUT]		= "AUX_INPUT",
	[LINK_FAULT_DOOR_RELEASE]	= "DOOR_RELEASE",
	[LINK_FAULT_WATCHDOG]		= "WATCHDOG",
	[LINK_FAULT_INTERRUPTED]	= "INTERRUPTED",
};

#define NAME(tab, i)	((i) < sizeof(tab) / sizeof(tab[0]) && tab[i] ? tab[i] : "?")

// Local wall time, or uptime for records written without valid time
void evlog_time(const struct evlog_rec *r, char *buf, size_t len)
{
	struct tm tm;

	if ((r->flags & EVLOG_TIME_UNIX) && wallclock_local(r->time, &tm))
		snprintf(buf, len, "time=%04d-%02d-%02dT%02d:%02d:%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
			 tm.tm_hour, tm.tm_min, tm.tm_sec);
	else if (r->flags & EVLOG_TIME_UNIX)
		snprintf(buf, len, "unix=%lu", (unsigned long)r->time);
	else
		snprintf(buf, len, "t=%lu.%03lu", (unsigned long)(r->time / 1000), (unsigned long)(r->time % 1000));
}

size_t evlog_format(const struct evlog_rec *r, char *buf, size_t len)
{
	char t[32];
	static const char *const pumps[] = { "det", "rinse", "?" };
	static const char *const on[] = { "off", "on", "?" };
	int n;

	evlog_time(r, t, sizeof(t));
	if (r->src == EVLOG_SRC_DOSE)
		n = snprintf(buf, len, "%lu boot=%u %s DOSE %s %s n=%u run_ms=%lu run_edges=%u last_edge_us=%lu "
			     "stm_t_us=%lu%s%s%s%s%s\n",
			     (unsigned long)r->seq, r->esp_boot, t, NAME(pumps, r->code), NAME(on, r->stm_phase),
			     r->stm_boot, (unsigned long)r->a, r->stm_idx, (unsigned long)r->b,
			     (unsigned long)r->stm_ms, r->flags & EVLOG_DOSE_CUT ? " cut" : "",
			     r->flags & EVLOG_DOSE_STORM ? " storm" : "", r->flags & EVLOG_DOSE_LOST ? " lost" : "",
			     r->flags & EVLOG_DOSE_DROPPED ? " dropped" : "",
			     r->flags & EVLOG_DOSE_RUN_STORM ? " run_storm" : "");
	else if (r->src == EVLOG_SRC_STM32)
		n = snprintf(buf, len, "%lu boot=%u %s STM32 %s(0x%02x) a=%lu b=%lu idx=%u stm_boot=%u "
			     "stm_t=%lu.%03lu phase=%u\n",
			     (unsigned long)r->seq, r->esp_boot, t, NAME(stm_names, r->code), r->code,
			     (unsigned long)r->a, (unsigned long)r->b, r->stm_idx, r->stm_boot,
			     (unsigned long)(r->stm_ms / 1000), (unsigned long)(r->stm_ms % 1000), r->stm_phase);
	else
		n = snprintf(buf, len, "%lu boot=%u %s ESP %s a=%lu b=%lu\n",
			     (unsigned long)r->seq, r->esp_boot, t, NAME(esp_names, r->code),
			     (unsigned long)r->a, (unsigned long)r->b);
	return n < 0 ? 0 : (size_t)n < len ? (size_t)n : len - 1;
}
