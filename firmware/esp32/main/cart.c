#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "app.h"
#include "cart.h"
#include "evlog.h"
#include "link_master.h"
#include "settings.h"

static const char *TAG = "cart";

#define IO_TIMEOUT_MS		1000
#define START_TIMEOUT_MS	1000
#define RECIPE_TIMEOUT_MS	1000
#define NAME_READ_LEN		(CART_ADDR_BLOCK + CART_BLOCK_LEN - CART_ADDR_NAME)

// Full count per type. Maintenance cassette: one cycle per cassette, doses at count 0 as stock.
static const struct cart_type {
	const char *name;
	uint8_t full;
	bool dose_empty;
} types[] = {
	{ "Classique", 30, false },
	{ "Entretien", 1, true },
};

// Maintenance from the reservoir doses the detergent of 30 normal cycles (cycle_def.doses).
// Cassette still uses the same dose as stock for now, which is excessive but doesn't hurt anything.
#define DOSE_NORMAL		34	// 100 ms, bath dose of the normal cycles
#define DOSE_MAINTENANCE	1400

// Counter decrement at the first dose (LINK_FL_DOSED), written during the cycle. A cycle aborted before its first
// dose does not count; an ESP reset between the first dose and the write (one commands-task tick) loses it.
struct pending {
	bool active;
	bool armed;		// STATUS seen with the cycle running: LINK_FL_DOSED belongs to this cycle
	bool due;		// dosed: write count - 1
	uint8_t count;		// before the cycle
	uint8_t doses;		// reservoir counter instead of the cassette
	uint32_t cycle_ends;
	char guid[CART_GUID_LEN + 1];
};

static struct pending pend;

static portMUX_TYPE last_lock = portMUX_INITIALIZER_UNLOCKED;
static bool last_valid;
static struct cart_info last;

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

static void set_last(const struct cart_info *ci)
{
	bool same;

	taskENTER_CRITICAL(&last_lock);
	same = last_valid && !memcmp(&last, ci, sizeof(last));
	last = *ci;
	last_valid = true;
	taskEXIT_CRITICAL(&last_lock);
	if (!same)
		app_changed();
}

bool cart_last(struct cart_info *ci)
{
	bool valid;

	taskENTER_CRITICAL(&last_lock);
	*ci = last;
	valid = last_valid;
	taskEXIT_CRITICAL(&last_lock);
	return valid;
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
enum cart_res cart_read(struct cart_info *ci)
{
	const struct cart_type *t;
	uint8_t guid[CART_GUID_LEN], nb[NAME_READ_LEN];
	int res;

	memset(ci, 0, sizeof(*ci));
	res = linkm_cart_read(CART_ADDR_NAME, nb, sizeof(nb), IO_TIMEOUT_MS);
	if (res == LINK_RES_OK)
		res = linkm_cart_read(CART_ADDR_GUID, guid, sizeof(guid), IO_TIMEOUT_MS);
	if (res == LINK_RES_HW_ERROR) {
		set_last(ci);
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
	set_last(ci);
	return CART_OK;
}

static void pend_clear(void)
{
	memset(&pend, 0, sizeof(pend));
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

enum cart_res cart_rewind(struct cart_info *ci, uint8_t src)
{
	enum cart_res res;
	uint8_t full;

	if (!idle())
		return CART_ERR_CYCLE;
	res = cart_read(ci);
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
	res = cart_read(ci);
	if (res != CART_OK)
		return res;
	if (!ci->present || ci->count != full)
		return CART_ERR_VERIFY;
	evlog_esp(EV_CART_REWIND, full, src);
	ESP_LOGI(TAG, "rewound %s to %u", ci->name, full);
	return CART_OK;
}

void cart_reservoir_reset(uint8_t src)
{
	evlog_esp(EV_RESERVOIR_RESET, settings_get(SET_RESERVOIR_USED), src);
	settings_set(SET_RESERVOIR_USED, 0, SETTING_SRC_INTERNAL);
}

static void reservoir_use(uint8_t doses)
{
	uint32_t used = settings_get(SET_RESERVOIR_USED) + doses;

	if (used > RESERVOIR_USED_MAX)
		used = RESERVOIR_USED_MAX;
	settings_set(SET_RESERVOIR_USED, used, SETTING_SRC_INTERNAL);
	evlog_esp(EV_RESERVOIR_USE, used, doses);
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

// Dish cycles only: not Maintenance, Fruit or Flush. A power board without LINK_CAP_UV would refuse the START
static bool uv_wash(const struct cycle_def *def)
{
	struct linkm_snapshot s;

	if (!settings_get(SET_UV_WASH) || !def->dosing || def->descaler)
		return false;
	linkm_get(&s);
	return s.info_valid && (s.info.caps & LINK_CAP_UV);
}

static void log_flags(uint8_t flags, uint8_t count)
{
	if (flags & LINK_START_PRIME)
		evlog_esp(EV_CART_PRIME, count, 0);
	if (flags & LINK_START_PURGE)
		evlog_esp(EV_CART_PURGE, count, 0);
}

static void pend_begin(const struct cart_info *ci, uint8_t reservoir_doses)
{
	struct linkm_snapshot s;

	linkm_get(&s);
	memset(&pend, 0, sizeof(pend));
	pend.active = true;
	pend.doses = reservoir_doses;
	pend.count = ci->count;
	pend.cycle_ends = s.cycle_ends;
	memcpy(pend.guid, ci->guid, sizeof(pend.guid));
}

static void pend_dosed(void)
{
	struct cart_info ci;

	if (pend.doses) {
		reservoir_use(pend.doses);
		pend_clear();
		return;
	}
	pend.due = true;
	if (cart_last(&ci) && ci.present && !strcmp(ci.guid, pend.guid) && ci.count == pend.count) {
		ci.count--;
		ci.block[0] = ci.count ^ CART_COUNT_XOR;
		set_last(&ci);
	}
}

// The cassette of the cycle is written once; another cassette or count drops the decrement
static void pend_apply(void)
{
	uint8_t nb[NAME_READ_LEN], guid[CART_GUID_LEN];
	char g[CART_GUID_LEN + 1];
	int res = linkm_cart_read(CART_ADDR_GUID, guid, sizeof(guid), IO_TIMEOUT_MS);

	if (res == LINK_RES_OK)
		res = linkm_cart_read(CART_ADDR_NAME, nb, sizeof(nb), IO_TIMEOUT_MS);
	if (res != LINK_RES_OK)
		return;
	copy_text(g, guid, sizeof(guid));
	if (!strcmp(g, pend.guid) && (nb[CART_ADDR_BLOCK - CART_ADDR_NAME] ^ CART_COUNT_XOR) == pend.count &&
	    pend.count) {
		res = write_count(pend.count - 1);
		if (res != CART_OK)
			return;
		evlog_esp(EV_CART_USE, pend.count - 1, pend.count);
	}
	pend_clear();
}

void cart_tick(void)
{
	struct linkm_snapshot s;
	bool idle;

	if (!pend.active && !pend.due)
		return;
	linkm_get(&s);
	if (!s.up || !s.status_valid)
		return;
	idle = s.st.state == LINK_ST_IDLE;
	if (!idle)
		pend.armed = true;
	if (pend.armed && !pend.due && (s.st.flags & LINK_FL_DOSED))
		pend_dosed();
	if (pend.due)
		pend_apply();
	else if (idle && s.cycle_ends != pend.cycle_ends)
		pend_clear();
}

enum cart_res cart_start(const struct cycle_sel *sel, uint8_t fill, const struct cart_dose *dose,
			 struct cart_start *out)
{
	const struct cycle_def *def = cycle_get(sel->id);
	struct link_start ls = { .fill = fill };
	struct link_phase ph[CUSTOM_PHASES_MAX];
	struct cart_info *ci = &out->ci;
	uint8_t p[LINK_PAYLOAD_MAX];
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
	if (pend.due)
		pend_apply();
	pend_clear();
	if (!def->dosing) {
		out->use = CART_USE_NONE;
	} else if (dose->reservoir) {
		out->use = CART_USE_RESERVOIR;
		out->dosing = true;
	} else {
		res = cart_read(ci);
		if (res != CART_OK)
			return res;
		if (!ci->present) {
			out->use = CART_USE_ABSENT;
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
		}
		if (!out->dosing)
			out->flags = LINK_START_NO_DOSE;
	}
	for (int i = 0; i < 2; i++)
		out->dose_pct[i] = def->dose_scaled ? dose->pct[i] : 100;
	if (def->descaler && out->use == CART_USE_RESERVOIR) {
		out->dose_pct[0] = (dose->pct[0] * def->doses * DOSE_NORMAL + DOSE_MAINTENANCE / 2) / DOSE_MAINTENANCE;
		if (dose->descaler == DESCALER_OFF)
			out->dose_pct[1] = 0;
		else if (dose->descaler == DESCALER_MANUAL)
			out->flags |= LINK_START_RINSE_MANUAL;
	}
	if (uv_wash(def))
		out->flags |= LINK_START_UV;
	ls.flags = out->flags;
	memcpy(ls.dose_pct, out->dose_pct, sizeof(ls.dose_pct));
	out->link_res = linkm_command(LINK_START, p, link_enc_start(&ls, p), START_TIMEOUT_MS);
	if (out->use == CART_USE_COUNTED) {
		if (out->link_res == LINK_RES_OK) {
			log_flags(out->flags, ci->count);
			pend_begin(ci, 0);
		}
	} else if (out->use == CART_USE_RESERVOIR) {
		if (out->link_res == LINK_RES_OK)
			pend_begin(ci, def->doses);
	} else if (def->dosing && !out->dosing && out->link_res == LINK_RES_OK) {
		evlog_esp(EV_CART_NO_DOSE, out->use == CART_USE_ABSENT, 0);
	}
	return CART_OK;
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
		[CART_USE_RESERVOIR]	= "reservoir",
	};

	return use < sizeof(names) / sizeof(names[0]) ? names[use] : "?";
}
