#include <string.h>

#include "test.h"

#include "core.h"
#include "../src/core/evlog.h"

TEST(server_messages)
{
	struct link_frame r;
	struct link_status st;
	struct link_info info;
	struct link_log lg;
	struct link_cart cart;
	uint8_t p[LINK_PAYLOAD_MAX];

	power_on();
	run_ms(100);

	CHECK(link_request(LINK_STATUS_REQ, NULL, 0, &r));
	CHECK(link_dec_status(r.payload, r.len, &st));
	CHECK_EQ(st.state, LINK_ST_IDLE);
	CHECK_EQ(st.phase, LINK_PHASE_NONE);
	CHECK_NEAR(st.temp_dc, 210, 3);
	CHECK_EQ(st.inputs, LINK_IN_TANK_FULL | LINK_IN_DET_SENSE | LINK_IN_RINSE_SENSE);
	CHECK_EQ(st.outputs, 0);
	CHECK(st.flags & LINK_FL_NTC_VALID);

	CHECK(link_request(LINK_INFO_REQ, NULL, 0, &r));
	CHECK(link_dec_info(r.payload, r.len, &info));
	CHECK_EQ(info.proto, LINK_PROTO);
	CHECK_EQ(info.mcu_id, 0x440);
	CHECK_EQ(info.flash_kb, 64);
	CHECK_EQ(info.caps, 0);
	CHECK_EQ(info.image_crc, 0x4f524952);
	CHECK_EQ(info.reset_cause, HW_RESET_POWER_ON);
	CHECK_EQ(info.uptime_ms, sim.now);

	CHECK(link_request(LINK_LOG_READ, p, link_enc_log_read(&(struct link_log_read){ 0 }, p), &r));
	CHECK(link_dec_log(r.payload, r.len, &lg));
	CHECK(lg.count >= 1);
	CHECK_EQ(lg.first, 0);
	CHECK_EQ(lg.e[0].code, LINK_EV_BOOT);

	for (int i = 0; i < 16; i++)
		sim.eeprom[0x40 + i] = (uint8_t)(0xc0 + i);
	CHECK(link_request(LINK_CART_READ, p, link_enc_cart_read(&(struct link_cart_read){ 0x40, 16 }, p), &r));
	CHECK(link_dec_cart(r.payload, r.len, &cart));
	CHECK(cart.len == 16 && cart.data[15] == 0xcf);
	CHECK_EQ(link_cmd(LINK_CART_READ, p, link_enc_cart_read(&(struct link_cart_read){ 0xf8, 16 }, p)),
		 LINK_RES_BAD_PARAM);
	CHECK_EQ(link_cmd(LINK_CART_READ, p, link_enc_cart_read(&(struct link_cart_read){ 0, 33 }, p)),
		 LINK_RES_BAD_PARAM);

	cart = (struct link_cart){ .addr = 0x20, .len = 16 };
	memset(cart.data, 0x5a, 16);
	CHECK_EQ(link_cmd(LINK_CART_WRITE, p, link_enc_cart_write(&cart, p)), LINK_RES_OK);
	CHECK_EQ(sim.eeprom[0x2f], 0x5a);
	cart.addr = 0x28;
	CHECK_EQ(link_cmd(LINK_CART_WRITE, p, link_enc_cart_write(&cart, p)), LINK_RES_BAD_PARAM);
	sim.cart_present = false;
	cart.addr = 0x20;
	CHECK_EQ(link_cmd(LINK_CART_WRITE, p, link_enc_cart_write(&cart, p)), LINK_RES_HW_ERROR);
	CHECK_EQ(link_cmd(LINK_CART_READ, p, link_enc_cart_read(&(struct link_cart_read){ 0, 8 }, p)),
		 LINK_RES_HW_ERROR);
	sim.cart_present = true;

	CHECK_EQ(link_cmd(LINK_PAUSE, NULL, 0), LINK_RES_BAD_STATE);
	CHECK_EQ(link_cmd(LINK_RESUME, NULL, 0), LINK_RES_BAD_STATE);
	CHECK_EQ(link_cmd(LINK_PAUSE, p, 1), LINK_RES_BAD_LENGTH);
	CHECK_EQ(link_cmd(LINK_STATUS_REQ, p, 1), LINK_RES_BAD_LENGTH);
	CHECK_EQ(link_cmd(LINK_START, p, 5), LINK_RES_BAD_LENGTH);
	CHECK_EQ(link_cmd(0x3f, NULL, 0), LINK_RES_UNKNOWN_TYPE);
	CHECK_EQ(link_cmd(0x70, NULL, 0), LINK_RES_UNKNOWN_TYPE);

	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
	CHECK_EQ(link_cmd(LINK_CART_READ, p, link_enc_cart_read(&(struct link_cart_read){ 0, 8 }, p)),
		 LINK_RES_BAD_STATE);
	CHECK_EQ(link_cmd(LINK_CART_WRITE, p, link_enc_cart_write(&cart, p)), LINK_RES_BAD_STATE);
	run_ms(30000);
	CHECK(link_request(LINK_STATUS_REQ, NULL, 0, &r));
	CHECK(link_dec_status(r.payload, r.len, &st));
	CHECK_EQ(st.state, LINK_ST_RUNNING);
	CHECK_EQ(st.phase, 1);
	CHECK_EQ(st.phase_type, LINK_PH_FILL);
	CHECK_EQ(st.phase_total_s, 34);
	CHECK_NEAR(st.phase_elapsed_s, 9, 1);
	CHECK_NEAR(st.remaining_s, 3622 - 30, 2);
	CHECK_EQ(st.outputs, OUT(FILL_PUMP));
}

TEST(server_bad_frames)
{
	uint8_t w[LINK_WIRE_MAX];
	struct link_frame f = { .type = LINK_STATUS_REQ, .seq = 1 };
	struct link_info info;
	struct link_frame r;
	size_t n;

	power_on();
	n = link_frame_encode(&f, w);
	w[2] ^= 0x10;
	sim.tx_len = 0;
	sim_link_rx(w, n);
	run_ms(20);
	CHECK_EQ(sim.tx_len, 0);

	memset(w, 0x41, sizeof(w));
	sim_link_rx(w, sizeof(w));
	sim_link_rx(w, sizeof(w));
	sim_link_rx((const uint8_t[]){ 0 }, 1);
	n = link_frame_encode(&f, w);
	sim_link_rx(w, n - 3);
	sim_link_rx((const uint8_t[]){ 0 }, 1);
	run_ms(20);
	CHECK_EQ(sim.tx_len, 0);

	CHECK(link_request(LINK_INFO_REQ, NULL, 0, &r));
	CHECK(link_dec_info(r.payload, r.len, &info));
	CHECK_EQ(info.rx_errors, 3);
}

TEST(server_duplicate)
{
	struct link_start s = { .recipe = LINK_RCP_DAILY };
	uint8_t p[LINK_PAYLOAD_MAX];
	uint8_t len = link_enc_start(&s, p);
	struct link_frame r;

	power_on();
	CHECK(link_request_seq(LINK_START, 7, p, len, &r));
	CHECK_EQ(link_reply_result(r.payload, r.len), LINK_RES_OK);
	CHECK(link_request_seq(LINK_START, 7, p, len, &r));
	CHECK_EQ(link_reply_result(r.payload, r.len), LINK_RES_OK);
	CHECK_EQ(log_count(LINK_EV_CYCLE_START), 1);
	CHECK(link_request_seq(LINK_START, 8, p, len, &r));
	CHECK_EQ(link_reply_result(r.payload, r.len), LINK_RES_BAD_STATE);

	CHECK(link_request_seq(LINK_PAUSE, 9, NULL, 0, &r));
	CHECK_EQ(link_reply_result(r.payload, r.len), LINK_RES_OK);
	CHECK(link_request_seq(LINK_RESUME, 10, NULL, 0, &r));
	CHECK_EQ(link_reply_result(r.payload, r.len), LINK_RES_OK);
	CHECK(link_request_seq(LINK_RESUME, 10, NULL, 0, &r));
	CHECK_EQ(link_reply_result(r.payload, r.len), LINK_RES_OK);
	CHECK_EQ(log_count(LINK_EV_RESUME), 1);
	CHECK(link_request_seq(LINK_CANCEL, 11, NULL, 0, &r));
	CHECK(link_request_seq(LINK_CANCEL, 11, NULL, 0, &r));
	CHECK_EQ(log_count(LINK_EV_CANCEL), 1);

	// same sequence number after another frame is a new command
	CHECK(link_request_seq(LINK_STATUS_REQ, 12, NULL, 0, &r));
	CHECK(link_request_seq(LINK_STATUS_REQ, 12, NULL, 0, &r));
	CHECK_EQ(r.len, 22);
}

static uint8_t cart_read(uint8_t addr, uint8_t len, struct link_cart *c)
{
	struct link_frame r;
	uint8_t p[2];

	if (!link_request(LINK_CART_READ, p, link_enc_cart_read(&(struct link_cart_read){ addr, len }, p), &r))
		return 0xff;
	if (link_reply_result(r.payload, r.len) != LINK_RES_OK)
		return link_reply_result(r.payload, r.len);
	return link_dec_cart(r.payload, r.len, c) ? LINK_RES_OK : 0xfe;
}

static uint8_t cart_write(uint8_t addr, const uint8_t *data, uint8_t len)
{
	struct link_cart c = { .addr = addr, .len = len };
	uint8_t p[LINK_PAYLOAD_MAX];

	memcpy(c.data, data, len);
	return link_cmd(LINK_CART_WRITE, p, link_enc_cart_write(&c, p));
}

// Cassette layout: GUID at 0x01 (37 B), name at 0x90, counter block at 0xA1 (16 B)
TEST(server_cartridge)
{
	static const char guid[] = "0123abcd-4567-89ef-0123-456789abcdef";
	struct link_cart c;
	struct link_frame r;
	uint8_t p[LINK_PAYLOAD_MAX];
	uint8_t len;
	uint32_t writes;

	power_on();
	memcpy(&sim.eeprom[0x01], guid, sizeof(guid));
	memcpy(&sim.eeprom[0x90], "Classique", 10);
	sim.eeprom[0xa1] = 12 ^ 0x50;
	for (int i = 1; i < 16; i++)
		sim.eeprom[0xa1 + i] = (uint8_t)i;

	CHECK_EQ(cart_read(0x01, LINK_CART_READ_MAX, &c), LINK_RES_OK);
	CHECK(c.addr == 0x01 && c.len == LINK_CART_READ_MAX && !memcmp(c.data, guid, LINK_CART_READ_MAX));
	CHECK_EQ(cart_read(0x21, 5, &c), LINK_RES_OK);
	CHECK(!memcmp(c.data, &guid[32], 5));
	CHECK_EQ(cart_read(0x90, LINK_CART_READ_MAX, &c), LINK_RES_OK);
	CHECK(!memcmp(c.data, "Classique", 10) && c.data[0x11] == (12 ^ 0x50) && c.data[0x1f] == 14);
	CHECK_EQ(cart_read(0xb0, 1, &c), LINK_RES_OK);
	CHECK_EQ(c.data[0], 15);
	CHECK_EQ(cart_read(0xe0, LINK_CART_READ_MAX, &c), LINK_RES_OK);
	CHECK_EQ(cart_read(0xff, 1, &c), LINK_RES_OK);
	CHECK_EQ(cart_read(0xff, 2, &c), LINK_RES_BAD_PARAM);
	CHECK_EQ(cart_read(0x10, 0, &c), LINK_RES_BAD_PARAM);
	CHECK_EQ(link_cmd(LINK_CART_READ, p, 1), LINK_RES_BAD_LENGTH);

	writes = sim.eeprom_writes;
	CHECK_EQ(cart_write(0xa1, (const uint8_t[]){ 11 ^ 0x50 }, 1), LINK_RES_OK);
	CHECK_EQ(sim.eeprom[0xa1], 11 ^ 0x50);
	CHECK_EQ(sim.eeprom[0xa2], 1);
	CHECK_EQ(sim.eeprom[0xa0], 0);
	CHECK_EQ(sim.eeprom_writes, writes + 1);
	CHECK_EQ(cart_write(0xaf, (const uint8_t[]){ 0x77 }, 1), LINK_RES_OK);
	CHECK_EQ(cart_write(0xaf, (const uint8_t[]){ 0x77, 0x78 }, 2), LINK_RES_BAD_PARAM);
	CHECK_EQ(cart_write(0xa1, (const uint8_t[16]){ 0 }, 16), LINK_RES_BAD_PARAM);
	CHECK_EQ(cart_write(0xf0, (const uint8_t[16]){ 0 }, 16), LINK_RES_OK);
	CHECK_EQ(cart_write(0xa1, (const uint8_t[]){ 0 }, 0), LINK_RES_BAD_PARAM);
	CHECK_EQ(link_cmd(LINK_CART_WRITE, (const uint8_t[]){ 0xa1, 2, 0 }, 3), LINK_RES_BAD_LENGTH);
	CHECK_EQ(link_cmd(LINK_CART_WRITE, (const uint8_t[]){ 0xa0, 17 }, 2), LINK_RES_BAD_LENGTH);
	CHECK_EQ(sim.eeprom_writes, writes + 3);

	// a retransmitted write is answered from the cache, not written again
	len = link_enc_cart_write(&(struct link_cart){ .addr = 0xa1, .len = 1, .data = { 10 ^ 0x50 } }, p);
	CHECK(link_request_seq(LINK_CART_WRITE, 200, p, len, &r));
	CHECK_EQ(link_reply_result(r.payload, r.len), LINK_RES_OK);
	sim.eeprom[0xa1] = 0;
	CHECK(link_request_seq(LINK_CART_WRITE, 200, p, len, &r));
	CHECK_EQ(link_reply_result(r.payload, r.len), LINK_RES_OK);
	CHECK_EQ(sim.eeprom[0xa1], 0);
	CHECK_EQ(sim.eeprom_writes, writes + 4);

	sim.cart_present = false;
	CHECK_EQ(cart_read(0xa1, 16, &c), LINK_RES_HW_ERROR);
	CHECK_EQ(cart_write(0xa1, (const uint8_t[]){ 0x4e }, 1), LINK_RES_HW_ERROR);
	sim.cart_present = true;

	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, LINK_START_NO_DOSE), LINK_RES_OK);
	CHECK(status_now().flags & LINK_FL_NO_DOSE);
	CHECK_EQ(link_cmd(LINK_PAUSE, NULL, 0), LINK_RES_OK);
	CHECK_EQ(cart_read(0xa1, 16, &c), LINK_RES_BAD_STATE);
	CHECK_EQ(cart_write(0xa1, (const uint8_t[]){ 0x4e }, 1), LINK_RES_BAD_STATE);
	CHECK_EQ(sim.eeprom_writes, writes + 4);
	CHECK_EQ(link_cmd(LINK_CANCEL, NULL, 0), LINK_RES_OK);
	CHECK(run_until(is_idle, 20000));
	CHECK_EQ(cart_read(0xa1, 1, &c), LINK_RES_OK);
}

TEST(log_survives_reset)
{
	struct link_frame r;
	struct link_log lg;
	uint8_t p[2];
	uint16_t head, id;

	power_on();
	CHECK_EQ(evlog_store.head, 1);
	CHECK_EQ(log_count(LINK_EV_LOG_CORRUPT), 0);
	CHECK_EQ(start_recipe(LINK_RCP_DAILY, LINK_FILL_NV, 0), LINK_RES_OK);
	CHECK_EQ(link_cmd(LINK_CANCEL, NULL, 0), LINK_RES_OK);
	CHECK(run_until(is_idle, 20000));
	head = evlog_store.head;
	CHECK(head >= 5);
	id = evlog_store.id;

	reboot(HW_RESET_SOFTWARE);
	CHECK_EQ(evlog_store.head, head + 1);
	CHECK_EQ(evlog_store.id, id);
	CHECK_EQ(evlog_store.boot, 1);
	CHECK_EQ(log_count(LINK_EV_CYCLE_START), 1);
	CHECK_EQ(log_count(LINK_EV_BOOT), 2);
	CHECK_EQ(log_count(LINK_EV_LOG_CORRUPT), 0);
	CHECK_EQ(status_now().fault, LINK_FAULT_NONE);

	((uint8_t *)&evlog_store.e[2])[1] ^= 0x04;
	reboot(HW_RESET_PIN);
	CHECK(evlog_store.id != id);
	CHECK_EQ(log_count(LINK_EV_LOG_CORRUPT), 1);
	CHECK_EQ(log_count(LINK_EV_CYCLE_START), 0);
	CHECK_EQ(evlog_store.head, 2);
	CHECK_EQ(evlog_store.boot, 0);

	evlog_store.magic ^= 1;
	reboot(HW_RESET_POWER_ON);
	CHECK_EQ(log_count(LINK_EV_LOG_CORRUPT), 0);
	CHECK_EQ(evlog_store.head, 1);

	CHECK_EQ(link_cmd(LINK_PAUSE, NULL, 0), LINK_RES_BAD_STATE);
	head = evlog_store.head;
	for (int i = 0; i < 100; i++)
		evlog_add(LINK_EV_SERVICE, (uint16_t)(head + i), 0);
	head += 100;
	CHECK(link_request(LINK_LOG_READ, p, link_enc_log_read(&(struct link_log_read){ 0 }, p), &r));
	CHECK(link_dec_log(r.payload, r.len, &lg));
	CHECK_EQ(lg.head, head);
	CHECK_EQ(lg.first, head - EVLOG_SIZE);
	CHECK_EQ(lg.count, LINK_LOG_MAX);
	CHECK_EQ(lg.e[0].a, head - EVLOG_SIZE);
	CHECK(link_request(LINK_LOG_READ, p, link_enc_log_read(&(struct link_log_read){ head - 2 }, p), &r));
	CHECK(link_dec_log(r.payload, r.len, &lg));
	CHECK_EQ(lg.first, head - 2);
	CHECK_EQ(lg.count, 2);
	CHECK_EQ(lg.e[1].a, head - 1);
	CHECK(link_request(LINK_LOG_READ, p, link_enc_log_read(&(struct link_log_read){ head }, p), &r));
	CHECK(link_dec_log(r.payload, r.len, &lg));
	CHECK_EQ(lg.count, 0);
	CHECK(link_request(LINK_LOG_READ, p, link_enc_log_read(&(struct link_log_read){ head + 400 }, p), &r));
	CHECK(link_dec_log(r.payload, r.len, &lg));
	CHECK_EQ(lg.first, head - EVLOG_SIZE);
}
