#include "test.h"

#include <stdio.h>
#include <string.h>

#include "core.h"
#include "../src/core/core_priv.h"
#include "../src/core/cycle.h"
#include "../src/core/evlog.h"

#define HEAT_PRIME_MS		2000u

uint32_t step_ms = 10;

static uint8_t seq;

static struct {
	uint8_t phase_seq;
	uint32_t wash_ms;	// wash pump on-time in the current phase
} mon;

static void violation(const char *what)
{
	if (sim.violations++ < 5)
		printf("    invariant violated at %u ms: %s (req 0x%03x eff 0x%03x)\n", sim.now, what,
		       sim.requested, sim.effective);
}

static void check_invariants(void)
{
	uint16_t r = sim.requested;
	uint16_t e = sim.effective;

	if (sim.door_open && r)
		violation("outputs requested with door open");
	if ((r & OUT(DRAIN_PUMP)) && (r & OUT(FILL_PUMP)))
		violation("drain and fill pump together");
	if ((r & OUT(UV_LAMP)) && (r & OUT(DOOR_RELEASE)))
		violation("UV lamp with the door release");
	if (e & OUT(HEATER)) {
		if (mon.wash_ms < HEAT_PRIME_MS)
			violation("heater before wash pump ran 2 s in the phase");
		if (sim.door_open)
			violation("heater with door open");
		if (!sim_ntc_valid())
			violation("heater with invalid NTC");
	}
	if (sim.dry_heat_ms) {
		violation("heater on without water in the tub");
		sim.dry_heat_ms = 0;
	}
}

static void boot(void)
{
	memset(&evlog_store, 0xa5, sizeof(evlog_store));
	memset(&core_inject, 0, sizeof(core_inject));
	memset(&mon, 0, sizeof(mon));
	core_init();
}

void power_on(void)
{
	sim_reset();
	boot();
}

// The tank counts as full from the float at boot
void power_on_tank(double tank_l, double float_l)
{
	sim_reset();
	sim.tank_l = tank_l;
	sim.float_l = float_l;
	boot();
}

void reboot(enum hw_reset_cause cause)
{
	sim.reset_cause = cause;
	sim.requested = 0;
	sim.effective = 0;
	sim.rx_len = sim.rx_pos = sim.tx_len = 0;
	memset(&core_inject, 0, sizeof(core_inject));
	memset(&mon, 0, sizeof(mon));
	core_init();
}

static void poll_once(uint32_t ms)
{
	if (sim.effective & OUT(WASH_PUMP))
		mon.wash_ms += ms;
	sim_step(ms);
	core_poll();
	if (cycle_request()->phase_seq != mon.phase_seq) {
		mon.phase_seq = cycle_request()->phase_seq;
		mon.wash_ms = 0;
	}
	check_invariants();
}

void run_ms(uint32_t ms)
{
	while (ms) {
		uint32_t s = ms < step_ms ? ms : step_ms;

		poll_once(s);
		ms -= s;
	}
}

bool run_until(bool (*cond)(void), uint32_t max_ms)
{
	for (uint32_t t = 0; t < max_ms; t += step_ms) {
		if (cond())
			return true;
		poll_once(step_ms);
	}
	return cond();
}

bool run_until_phase(uint8_t phase, uint32_t elapsed_ms, uint32_t max_ms)
{
	for (uint32_t t = 0; t < max_ms; t += step_ms) {
		struct link_status st = status_now();

		if (st.phase == phase && st.phase_elapsed_s * 1000u >= elapsed_ms)
			return true;
		poll_once(step_ms);
	}
	return false;
}

struct link_status status_now(void)
{
	struct link_status st;

	core_status(&st);
	return st;
}

uint8_t state_now(void)
{
	return status_now().state;
}

bool is_idle(void)
{
	return state_now() == LINK_ST_IDLE;
}

bool link_request_seq(uint8_t type, uint8_t sq, const uint8_t *p, uint8_t len, struct link_frame *reply)
{
	struct link_frame f = { .type = type, .seq = sq, .len = len };
	uint8_t wire[LINK_WIRE_MAX];
	struct link_rx rx;
	enum link_err err;
	size_t n;

	if (len)
		memcpy(f.payload, p, len);
	n = link_frame_encode(&f, wire);
	sim.tx_len = 0;
	sim_link_rx(wire, n);
	for (int t = 0; t < 10 && sim.tx_len == 0; t++)
		poll_once(1);

	link_rx_reset(&rx);
	for (size_t i = 0; i < sim.tx_len; i++) {
		if (link_rx_push(&rx, sim.tx[i], reply, &err)) {
			sim.tx_len = 0;
			return err == LINK_OK && reply->type == (type | LINK_REPLY) && reply->seq == sq;
		}
	}
	sim.tx_len = 0;
	return false;
}

bool link_request(uint8_t type, const uint8_t *p, uint8_t len, struct link_frame *reply)
{
	return link_request_seq(type, ++seq, p, len, reply);
}

uint8_t link_cmd(uint8_t type, const uint8_t *p, uint8_t len)
{
	struct link_frame r;

	if (!link_request(type, p, len, &r))
		return 0xff;
	return link_reply_result(r.payload, r.len);
}

uint8_t start_delayed(uint8_t res)
{
	if (res == LINK_RES_OK)
		run_ms(CYCLE_START_DELAY_MS);
	return res;
}

uint8_t start_recipe_now(uint8_t id, uint8_t fill, uint8_t flags)
{
	struct link_start s = { .recipe = id, .fill = fill, .flags = flags, .dose_pct = { 100, 100 } };
	uint8_t p[LINK_PAYLOAD_MAX];

	return link_cmd(LINK_START, p, link_enc_start(&s, p));
}

uint8_t start_recipe(uint8_t id, uint8_t fill, uint8_t flags)
{
	return start_delayed(start_recipe_now(id, fill, flags));
}

uint8_t upload_recipe(const struct link_phase *ph, uint8_t n, uint16_t *crc)
{
	uint8_t p[LINK_PAYLOAD_MAX];
	uint8_t res = LINK_RES_OK;

	*crc = LINK_CRC_INIT;
	for (uint8_t i = 0; i < n; i += LINK_RECIPE_CHUNK) {
		struct link_recipe r = { .index = i, .count = (uint8_t)(n - i) };

		if (r.count > LINK_RECIPE_CHUNK)
			r.count = LINK_RECIPE_CHUNK;
		memcpy(r.ph, &ph[i], r.count * sizeof(ph[0]));
		res = link_cmd(LINK_RECIPE, p, link_enc_recipe(&r, p));
		if (res != LINK_RES_OK)
			return res;
	}
	for (uint8_t i = 0; i < n; i++) {
		uint8_t b[LINK_PHASE_LEN];

		link_enc_phase(&ph[i], b);
		*crc = link_crc16(*crc, b, sizeof(b));
	}
	return res;
}

uint8_t upload_and_start(const struct link_phase *ph, uint8_t n, uint8_t fill)
{
	struct link_start s = { .recipe = LINK_RCP_UPLOADED, .fill = fill, .phases = n, .dose_pct = { 100, 100 } };
	uint8_t p[LINK_PAYLOAD_MAX];
	uint8_t res = upload_recipe(ph, n, &s.crc);

	if (res != LINK_RES_OK)
		return res;
	return start_delayed(link_cmd(LINK_START, p, link_enc_start(&s, p)));
}

int log_count(uint8_t code)
{
	int n = 0;

	for (uint16_t i = 0; i < evlog_store.count; i++)
		if (evlog_store.e[i].code == code)
			n++;
	return n;
}

bool log_last(uint8_t code, uint16_t *a, uint16_t *b)
{
	for (uint16_t k = 1; k <= evlog_store.count; k++) {
		const struct evlog_entry *e = &evlog_store.e[(uint16_t)(evlog_store.head - k) & (EVLOG_SIZE - 1)];

		if (e->code == code) {
			if (a)
				*a = e->a;
			if (b)
				*b = e->b;
			return true;
		}
	}
	return false;
}
