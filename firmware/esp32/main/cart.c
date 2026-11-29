#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "board.h"
#include "cart.h"
#include "evlog.h"
#include "link_master.h"

static const char *TAG = "cart";

#define IO_TIMEOUT_MS		1000
#define START_TIMEOUT_MS	1000
#define RECIPE_TIMEOUT_MS	1000
#define OP_WAIT_MS		5000
#define NAME_READ_LEN		(CART_ADDR_BLOCK + CART_BLOCK_LEN - CART_ADDR_NAME)

// Full count per type (docs/hardware.md). Maintenance cassette: one cycle per cassette, doses at count 0 as stock.
static const struct cart_type {
	const char *name;
	uint8_t full;
	bool dose_empty;
} types[] = {
	{ "Classique", 30, false },
	{ "Entretien", 1, true },
};

struct request {
	uint8_t op;
	uint8_t fill;
	struct cycle_sel sel;
};

static SemaphoreHandle_t op_lock;
static QueueHandle_t req_q;
static portMUX_TYPE snap_lock = portMUX_INITIALIZER_UNLOCKED;
static struct cart_snapshot snap;

#define SNAP(stmt)	do { taskENTER_CRITICAL(&snap_lock); stmt; taskEXIT_CRITICAL(&snap_lock); } while (0)

// Copies printable ASCII up to the first other byte
static void copy_text(char *dst, const uint8_t *src, size_t len)
{
	size_t n = 0;

	while (n < len && src[n] >= 0x20 && src[n] < 0x7f)
		n++;
	while (n && src[n - 1] == ' ')
		n--;
	memcpy(dst, src, n);
	dst[n] = 0;
}

static const struct cart_type *find_type(const char *name)
{
	for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++)
		if (!strcmp(types[i].name, name))
			return &types[i];
	return NULL;
}

static enum cart_res link_res(int res)
{
	switch (res) {
	case LINK_RES_OK:
		return CART_OK;
	case LINK_RES_BAD_STATE:
		return CART_ERR_CYCLE;
	case LINK_RES_HW_ERROR:
		return CART_ERR_NONE;
	}
	return CART_ERR_LINK;
}

// The name field ends where the counter block starts: bytes 0xa1.. belong to the block
static enum cart_res read_locked(struct cart_info *ci)
{
	const struct cart_type *t;
	uint8_t guid[CART_GUID_LEN], nb[NAME_READ_LEN];
	int res;

	memset(ci, 0, sizeof(*ci));
	res = linkm_cart_read(CART_ADDR_NAME, nb, sizeof(nb), IO_TIMEOUT_MS);
	if (res == LINK_RES_OK)
		res = linkm_cart_read(CART_ADDR_GUID, guid, sizeof(guid), IO_TIMEOUT_MS);
	if (res == LINK_RES_HW_ERROR) {
		SNAP(snap.ci = *ci; snap.valid = true);
		return CART_OK;
	}
	if (res != LINK_RES_OK)
		return link_res(res);
	ci->present = true;
	copy_text(ci->guid, guid, sizeof(guid));
	copy_text(ci->name, nb, CART_NAME_MAX);
	memcpy(ci->block, &nb[CART_ADDR_BLOCK - CART_ADDR_NAME], CART_BLOCK_LEN);
	ci->count = ci->block[0] ^ CART_COUNT_XOR;
	t = find_type(ci->name);
	if (t) {
		ci->full = t->full;
		ci->dose_empty = t->dose_empty;
	}
	SNAP(snap.ci = *ci; snap.valid = true);
	return CART_OK;
}

static enum cart_res write_count(uint8_t count)
{
	uint8_t v = count ^ CART_COUNT_XOR;
	int res = linkm_cart_write(CART_ADDR_BLOCK, &v, 1, IO_TIMEOUT_MS);

	return res == LINK_RES_OK ? CART_OK : res == LINK_RES_BAD_STATE ? CART_ERR_CYCLE : CART_ERR_WRITE;
}

static bool idle(void)
{
	struct linkm_snapshot s;

	linkm_get(&s);
	return s.up && s.status_valid && s.st.state == LINK_ST_IDLE;
}

static enum cart_res refill_locked(struct cart_info *ci, enum config_src src)
{
	enum cart_res res;
	uint8_t full;

	if (!idle())
		return CART_ERR_CYCLE;
	res = read_locked(ci);
	if (res != CART_OK)
		return res;
	if (!ci->present)
		return CART_ERR_NONE;
	if (!ci->full)
		return CART_ERR_TYPE;
	full = ci->full;
	res = write_count(full);
	if (res != CART_OK)
		return res;
	res = read_locked(ci);
	if (res != CART_OK)
		return res;
	if (!ci->present || ci->count != full)
		return CART_ERR_VERIFY;
	evlog_esp(EV_CART_REFILL, full, src);
	ESP_LOGI(TAG, "refilled %s to %u", ci->name, full);
	return CART_OK;
}

static int upload(const struct link_phase *ph, uint8_t n, struct link_start *ls)
{
	struct link_recipe r;
	uint8_t p[LINK_PAYLOAD_MAX];
	int res = LINK_RES_OK;

	ls->recipe = LINK_RCP_UPLOADED;
	ls->phases = n;
	ls->crc = LINK_CRC_INIT;
	for (uint8_t i = 0; i < n; i++) {
		link_enc_phase(&ph[i], p);
		ls->crc = link_crc16(ls->crc, p, LINK_PHASE_LEN);
	}
	for (uint8_t i = 0; i < n && res == LINK_RES_OK; i += LINK_RECIPE_CHUNK) {
		r.index = i;
		r.count = n - i < LINK_RECIPE_CHUNK ? n - i : LINK_RECIPE_CHUNK;
		memcpy(r.ph, &ph[i], r.count * sizeof(ph[0]));
		res = linkm_command(LINK_RECIPE, p, link_enc_recipe(&r, p), RECIPE_TIMEOUT_MS);
	}
	return res;
}

// Stock: prime when a full cassette is detected at start, purge on its last cycle. A single-use cassette
// (maintenance, full count 1) only gets the purge, as stock (prime only at count 30).
static uint8_t cassette_flags(const struct cart_info *ci)
{
	uint8_t f = 0;

	if (ci->count == ci->full && ci->full > 1)
		f |= LINK_START_PRIME;
	if (ci->count == 1)
		f |= LINK_START_PURGE;
	return f;
}

#ifdef CONFIG_OPENRINSE_DEVTOOLS
static volatile uint8_t force_flags;

void cart_force_flags(uint8_t flags)
{
	force_flags = flags;
}
#endif

static enum cart_res start_locked(const struct cycle_sel *sel, uint8_t fill, struct cart_start *out)
{
	const struct cycle_def *def = cycle_get(sel->id);
	struct link_start ls = { .fill = fill };
	struct link_phase ph[CUSTOM_PHASES_MAX];
	struct cart_info *ci = &out->ci;
	uint8_t p[6];
	enum cart_res res;

	memset(out, 0, sizeof(*out));
	out->link_res = LINKM_ERR_NO_REPLY;
	if (!def)
		return CART_ERR_RECIPE;
	ls.recipe = def->recipe;
	if (sel->id == CYC_CUSTOM) {
		uint8_t n = custom_build(sel->minutes, sel->temp_c, ph);

		if (!n)
			return CART_ERR_RECIPE;
		out->link_res = upload(ph, n, &ls);
		if (out->link_res != LINK_RES_OK)
			return CART_OK;
	}
	if (!def->dosing) {
		out->use = CART_USE_NONE;
	} else {
		res = read_locked(ci);
		if (res != CART_OK)
			return res;
		if (!ci->present) {
			out->use = CART_USE_ABSENT;
			out->dosing = config_get(CONFIG_DOSE_WITHOUT_CASSETTE);
		} else if (ci->count == 0) {
			out->use = CART_USE_EMPTY;
			out->dosing = ci->dose_empty;
		} else if (!ci->full || ci->count > ci->full) {
			out->use = CART_USE_UNCOUNTED;
			out->dosing = true;
		} else {
			out->use = CART_USE_COUNTED;
			out->dosing = true;
			out->flags = cassette_flags(ci);
			res = write_count(ci->count - 1);
			if (res != CART_OK)
				return res;
		}
		if (!out->dosing)
			out->flags = LINK_START_NO_DOSE;
#ifdef CONFIG_OPENRINSE_DEVTOOLS
		if (out->dosing)
			out->flags |= force_flags;
		force_flags = 0;
#endif
	}
	ls.flags = out->flags;
	out->link_res = linkm_command(LINK_START, p, link_enc_start(&ls, p), START_TIMEOUT_MS);
	if (out->use == CART_USE_COUNTED) {
		if (out->link_res == LINK_RES_OK) {
			evlog_esp(EV_CART_USE, ci->count - 1, ci->count);
			if (out->flags & LINK_START_PRIME)
				evlog_esp(EV_CART_PRIME, ci->count, 0);
			if (out->flags & LINK_START_PURGE)
				evlog_esp(EV_CART_PURGE, ci->count, 0);
			ci->count--;
			ci->block[0] = ci->count ^ CART_COUNT_XOR;
			SNAP(snap.ci = *ci);
		} else {
			evlog_esp(EV_CART_RESTORE, ci->count, write_count(ci->count));
		}
	} else if (def->dosing && !out->dosing && out->link_res == LINK_RES_OK) {
		evlog_esp(EV_CART_NO_DOSE, out->use == CART_USE_ABSENT, 0);
	}
	return CART_OK;
}

static bool lock(void)
{
	return xSemaphoreTake(op_lock, pdMS_TO_TICKS(OP_WAIT_MS)) == pdTRUE;
}

enum cart_res cart_read(struct cart_info *ci)
{
	enum cart_res res;

	if (!lock())
		return CART_ERR_BUSY;
	res = read_locked(ci);
	xSemaphoreGive(op_lock);
	return res;
}

enum cart_res cart_refill(struct cart_info *ci, enum config_src src)
{
	enum cart_res res;

	if (!lock())
		return CART_ERR_BUSY;
	res = refill_locked(ci, src);
	xSemaphoreGive(op_lock);
	return res;
}

enum cart_res cart_start(const struct cycle_sel *sel, uint8_t fill, struct cart_start *out)
{
	enum cart_res res;

	if (!lock())
		return CART_ERR_BUSY;
	res = start_locked(sel, fill, out);
	xSemaphoreGive(op_lock);
	if (res == CART_OK && out->link_res == LINK_RES_OK)
		config_set_recent(sel);
	return res;
}

static void cart_task(void *arg)
{
	struct request rq;

	for (;;) {
		struct cart_info ci;
		struct cart_start st = { 0 };
		enum cart_res res = CART_ERR_BUSY;

		xQueueReceive(req_q, &rq, portMAX_DELAY);
		switch (rq.op) {
		case CART_OP_READ:
			res = cart_read(&ci);
			break;
		case CART_OP_REFILL:
			res = cart_refill(&ci, CONFIG_SRC_DEVICE);
			break;
		case CART_OP_START:
			res = cart_start(&rq.sel, rq.fill, &st);
			break;
		}
		SNAP(snap.op = rq.op; snap.res = res; snap.start = st; snap.done++; snap.busy = false);
	}
}

void cart_init(void)
{
	op_lock = xSemaphoreCreateMutex();
	req_q = xQueueCreate(1, sizeof(struct request));
	xTaskCreatePinnedToCore(cart_task, "cart", 3072, NULL, PRIO_CART, NULL, CORE_APP);
}

bool cart_request(enum cart_op op, const struct cycle_sel *sel, uint8_t fill)
{
	struct request rq = { .op = op, .fill = fill };
	bool ok = false;

	if (sel)
		rq.sel = *sel;
	SNAP(if (!snap.busy) { snap.busy = true; ok = true; });
	if (ok && xQueueSend(req_q, &rq, 0) != pdTRUE) {
		SNAP(snap.busy = false);
		ok = false;
	}
	return ok;
}

void cart_get(struct cart_snapshot *s)
{
	SNAP(*s = snap);
}

const char *cart_res_str(enum cart_res res)
{
	static const char *const names[] = {
		[CART_OK]		= "OK",
		[CART_ERR_LINK]		= "No reply",
		[CART_ERR_CYCLE]	= "Cycle running",
		[CART_ERR_NONE]		= "No cassette",
		[CART_ERR_TYPE]		= "Unknown cassette type",
		[CART_ERR_WRITE]	= "Cassette write failed",
		[CART_ERR_VERIFY]	= "Cassette verify failed",
		[CART_ERR_BUSY]		= "Busy",
		[CART_ERR_RECIPE]	= "Invalid cycle",
	};

	return res < sizeof(names) / sizeof(names[0]) ? names[res] : "?";
}

const char *cart_use_str(enum cart_use use)
{
	static const char *const names[] = {
		[CART_USE_COUNTED]	= "counted",
		[CART_USE_UNCOUNTED]	= "uncounted",
		[CART_USE_EMPTY]	= "empty",
		[CART_USE_ABSENT]	= "absent",
		[CART_USE_NONE]		= "unused",
	};

	return use < sizeof(names) / sizeof(names[0]) ? names[use] : "?";
}
