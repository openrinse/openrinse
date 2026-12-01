#include "link_msg.h"

#include <string.h>

#define STATUS_LEN		22
#define INFO_LEN		23
#define INFO_V1_LEN		17
#define LOG_HDR_LEN		6
#define LOG_ENTRY_LEN		13
#define CART_HDR_LEN		3
#define START_LEN		6
#define START_SCALED_LEN	10
#define RECIPE_HDR_LEN		2

void link_enc_phase(const struct link_phase *ph, uint8_t *p)
{
	p[0] = ph->type;
	p[1] = ph->setpoint_c;
	link_put_u16(&p[2], ph->time_s);
	link_put_u16(&p[4], ph->detergent);
	link_put_u16(&p[6], ph->rinse);
}

void link_dec_phase(const uint8_t *p, struct link_phase *ph)
{
	ph->type = p[0];
	ph->setpoint_c = p[1];
	ph->time_s = link_get_u16(&p[2]);
	ph->detergent = link_get_u16(&p[4]);
	ph->rinse = link_get_u16(&p[6]);
}

uint8_t link_enc_result(uint8_t *p, uint8_t result)
{
	p[0] = result;
	return 1;
}

uint8_t link_reply_result(const uint8_t *p, uint8_t len)
{
	return len ? p[0] : LINK_RES_BAD_LENGTH;
}

static bool reply_ok(const uint8_t *p, uint8_t len, uint8_t min)
{
	return len >= min && p[0] == LINK_RES_OK;
}

uint8_t link_enc_status(const struct link_status *s, uint8_t *p)
{
	p[0] = LINK_RES_OK;
	p[1] = s->state;
	p[2] = s->pause_reason;
	p[3] = s->recipe;
	p[4] = s->phase;
	p[5] = s->phase_type;
	link_put_u16(&p[6], s->phase_elapsed_s);
	link_put_u16(&p[8], s->phase_total_s);
	link_put_u16(&p[10], s->remaining_s);
	link_put_u16(&p[12], (uint16_t)s->temp_dc);
	p[14] = s->setpoint_c;
	p[15] = s->inputs;
	link_put_u16(&p[16], s->outputs);
	p[18] = s->fault;
	p[19] = s->flags;
	link_put_u16(&p[20], s->log_head);
	return STATUS_LEN;
}

bool link_dec_status(const uint8_t *p, uint8_t len, struct link_status *s)
{
	if (!reply_ok(p, len, STATUS_LEN))
		return false;
	s->state = p[1];
	s->pause_reason = p[2];
	s->recipe = p[3];
	s->phase = p[4];
	s->phase_type = p[5];
	s->phase_elapsed_s = link_get_u16(&p[6]);
	s->phase_total_s = link_get_u16(&p[8]);
	s->remaining_s = link_get_u16(&p[10]);
	s->temp_dc = (int16_t)link_get_u16(&p[12]);
	s->setpoint_c = p[14];
	s->inputs = p[15];
	s->outputs = link_get_u16(&p[16]);
	s->fault = p[18];
	s->flags = p[19];
	s->log_head = link_get_u16(&p[20]);
	return true;
}

uint8_t link_enc_info(const struct link_info *s, uint8_t *p)
{
	p[0] = LINK_RES_OK;
	p[1] = s->fw_major;
	p[2] = s->fw_minor;
	p[3] = s->fw_patch;
	p[4] = s->proto;
	link_put_u32(&p[5], s->build_id);
	p[9] = s->reset_cause;
	p[10] = s->boot_count;
	link_put_u32(&p[11], s->uptime_ms);
	link_put_u16(&p[15], s->rx_errors);
	link_put_u16(&p[17], s->caps);
	link_put_u16(&p[19], s->mcu_id);
	link_put_u16(&p[21], s->flash_kb);
	return INFO_LEN;
}

// Protocol 1 INFO (17 B) decodes with caps, mcu_id and flash_kb 0, so that the version can be compared
bool link_dec_info(const uint8_t *p, uint8_t len, struct link_info *s)
{
	if (!reply_ok(p, len, INFO_V1_LEN))
		return false;
	s->fw_major = p[1];
	s->fw_minor = p[2];
	s->fw_patch = p[3];
	s->proto = p[4];
	s->build_id = link_get_u32(&p[5]);
	s->reset_cause = p[9];
	s->boot_count = p[10];
	s->uptime_ms = link_get_u32(&p[11]);
	s->rx_errors = link_get_u16(&p[15]);
	s->caps = 0;
	s->mcu_id = 0;
	s->flash_kb = 0;
	if (len >= INFO_LEN) {
		s->caps = link_get_u16(&p[17]);
		s->mcu_id = link_get_u16(&p[19]);
		s->flash_kb = link_get_u16(&p[21]);
	}
	return true;
}

uint8_t link_enc_log(const struct link_log *s, uint8_t *p)
{
	uint8_t n = s->count > LINK_LOG_MAX ? LINK_LOG_MAX : s->count;
	uint8_t *q = &p[LOG_HDR_LEN];

	p[0] = LINK_RES_OK;
	link_put_u16(&p[1], s->head);
	link_put_u16(&p[3], s->first);
	p[5] = n;
	for (uint8_t i = 0; i < n; i++, q += LOG_ENTRY_LEN) {
		const struct link_log_entry *e = &s->e[i];

		link_put_u32(&q[0], e->t_ms);
		link_put_u16(&q[4], e->a);
		link_put_u16(&q[6], e->b);
		q[8] = e->code;
		q[9] = e->phase;
		q[10] = e->boot;
		q[11] = 0;
		q[12] = 0;
	}
	return (uint8_t)(LOG_HDR_LEN + n * LOG_ENTRY_LEN);
}

bool link_dec_log(const uint8_t *p, uint8_t len, struct link_log *s)
{
	const uint8_t *q = &p[LOG_HDR_LEN];

	if (len < LOG_HDR_LEN || p[0] != LINK_RES_OK || p[5] > LINK_LOG_MAX ||
	    len != LOG_HDR_LEN + p[5] * LOG_ENTRY_LEN)
		return false;
	s->head = link_get_u16(&p[1]);
	s->first = link_get_u16(&p[3]);
	s->count = p[5];
	for (uint8_t i = 0; i < s->count; i++, q += LOG_ENTRY_LEN) {
		struct link_log_entry *e = &s->e[i];

		e->t_ms = link_get_u32(&q[0]);
		e->a = link_get_u16(&q[4]);
		e->b = link_get_u16(&q[6]);
		e->code = q[8];
		e->phase = q[9];
		e->boot = q[10];
	}
	return true;
}

uint8_t link_enc_cart(const struct link_cart *s, uint8_t *p)
{
	uint8_t n = s->len > LINK_CART_READ_MAX ? LINK_CART_READ_MAX : s->len;

	p[0] = LINK_RES_OK;
	p[1] = s->addr;
	p[2] = n;
	memcpy(&p[CART_HDR_LEN], s->data, n);
	return (uint8_t)(CART_HDR_LEN + n);
}

bool link_dec_cart(const uint8_t *p, uint8_t len, struct link_cart *s)
{
	if (len < CART_HDR_LEN || p[0] != LINK_RES_OK || p[2] > LINK_CART_READ_MAX || len != CART_HDR_LEN + p[2])
		return false;
	s->addr = p[1];
	s->len = p[2];
	memcpy(s->data, &p[CART_HDR_LEN], s->len);
	return true;
}

uint8_t link_enc_log_read(const struct link_log_read *s, uint8_t *p)
{
	link_put_u16(p, s->from);
	return 2;
}

bool link_dec_log_read(const uint8_t *p, uint8_t len, struct link_log_read *s)
{
	if (len != 2)
		return false;
	s->from = link_get_u16(p);
	return true;
}

uint8_t link_enc_cart_read(const struct link_cart_read *s, uint8_t *p)
{
	p[0] = s->addr;
	p[1] = s->len;
	return 2;
}

bool link_dec_cart_read(const uint8_t *p, uint8_t len, struct link_cart_read *s)
{
	if (len != 2)
		return false;
	s->addr = p[0];
	s->len = p[1];
	return true;
}

uint8_t link_enc_cart_write(const struct link_cart *s, uint8_t *p)
{
	uint8_t n = s->len > LINK_CART_WRITE_MAX ? LINK_CART_WRITE_MAX : s->len;

	p[0] = s->addr;
	p[1] = n;
	memcpy(&p[2], s->data, n);
	return (uint8_t)(2 + n);
}

bool link_dec_cart_write(const uint8_t *p, uint8_t len, struct link_cart *s)
{
	if (len < 2 || p[1] > LINK_CART_WRITE_MAX || len != 2 + p[1])
		return false;
	s->addr = p[0];
	s->len = p[1];
	memcpy(s->data, &p[2], s->len);
	return true;
}

uint8_t link_enc_start(const struct link_start *s, uint8_t *p)
{
	p[0] = s->recipe;
	p[1] = s->fill;
	p[2] = s->flags;
	p[3] = s->phases;
	link_put_u16(&p[4], s->crc);
	if (!s->dose_scaled)
		return START_LEN;
	link_put_u16(&p[6], s->dose_pct[0]);
	link_put_u16(&p[8], s->dose_pct[1]);
	return START_SCALED_LEN;
}

bool link_dec_start(const uint8_t *p, uint8_t len, struct link_start *s)
{
	if (len != START_LEN && len != START_SCALED_LEN)
		return false;
	s->recipe = p[0];
	s->fill = p[1];
	s->flags = p[2];
	s->phases = p[3];
	s->crc = link_get_u16(&p[4]);
	s->dose_scaled = len == START_SCALED_LEN;
	s->dose_pct[0] = s->dose_scaled ? link_get_u16(&p[6]) : 100;
	s->dose_pct[1] = s->dose_scaled ? link_get_u16(&p[8]) : 100;
	return true;
}

uint8_t link_enc_recipe(const struct link_recipe *s, uint8_t *p)
{
	uint8_t n = s->count > LINK_RECIPE_CHUNK ? LINK_RECIPE_CHUNK : s->count;

	p[0] = s->index;
	p[1] = n;
	for (uint8_t i = 0; i < n; i++)
		link_enc_phase(&s->ph[i], &p[RECIPE_HDR_LEN + i * LINK_PHASE_LEN]);
	return (uint8_t)(RECIPE_HDR_LEN + n * LINK_PHASE_LEN);
}

bool link_dec_recipe(const uint8_t *p, uint8_t len, struct link_recipe *s)
{
	if (len < RECIPE_HDR_LEN || p[1] == 0 || p[1] > LINK_RECIPE_CHUNK ||
	    len != RECIPE_HDR_LEN + p[1] * LINK_PHASE_LEN)
		return false;
	s->index = p[0];
	s->count = p[1];
	for (uint8_t i = 0; i < s->count; i++)
		link_dec_phase(&p[RECIPE_HDR_LEN + i * LINK_PHASE_LEN], &s->ph[i]);
	return true;
}

uint8_t link_enc_door_release(const struct link_door_release *s, uint8_t *p)
{
	link_put_u16(p, s->ms);
	return 2;
}

bool link_dec_door_release(const uint8_t *p, uint8_t len, struct link_door_release *s)
{
	if (len != 2)
		return false;
	s->ms = link_get_u16(p);
	return true;
}

uint8_t link_enc_led(const struct link_led *s, uint8_t *p)
{
	p[0] = s->mode;
	p[1] = s->rgb;
	return LINK_LED_SHORT_LEN;
}

uint8_t link_enc_led_ext(const struct link_led *s, uint8_t *p)
{
	link_enc_led(s, p);
	p[2] = s->brightness;
	link_put_u16(&p[3], s->fade_ms);
	if (!s->levels)
		return LINK_LED_LEN;
	memcpy(&p[5], s->level, 3);
	return LINK_LED_RGB_LEN;
}

bool link_dec_led(const uint8_t *p, uint8_t len, struct link_led *s)
{
	if (len != LINK_LED_SHORT_LEN && len != LINK_LED_LEN && len != LINK_LED_RGB_LEN)
		return false;
	s->mode = p[0];
	s->rgb = p[1];
	s->brightness = LINK_LED_FULL;
	s->fade_ms = 0;
	s->levels = len == LINK_LED_RGB_LEN;
	memset(s->level, 0, 3);
	if (len >= LINK_LED_LEN) {
		s->brightness = p[2];
		s->fade_ms = link_get_u16(&p[3]);
	}
	if (s->levels)
		memcpy(s->level, &p[5], 3);
	return true;
}

uint8_t link_enc_service(const struct link_service *s, uint8_t *p)
{
	p[0] = s->output;
	link_put_u16(&p[1], s->ms);
	return 3;
}

bool link_dec_service(const uint8_t *p, uint8_t len, struct link_service *s)
{
	if (len != 3)
		return false;
	s->output = p[0];
	s->ms = link_get_u16(&p[1]);
	return true;
}
