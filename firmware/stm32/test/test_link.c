#include <string.h>

#include "test.h"

static size_t frame(uint8_t type, uint8_t seq, const uint8_t *p, uint8_t len, uint8_t *wire)
{
	struct link_frame f = { .type = type, .seq = seq, .len = len };

	if (len)
		memcpy(f.payload, p, len);
	return link_frame_encode(&f, wire);
}

// Feeds bytes; returns the number of valid frames, the last one in *f.
static int feed(const uint8_t *w, size_t n, struct link_frame *f, int *errors)
{
	struct link_rx rx;
	struct link_frame tmp;
	enum link_err err;
	int ok = 0;

	link_rx_reset(&rx);
	*errors = 0;
	for (size_t i = 0; i < n; i++) {
		if (!link_rx_push(&rx, w[i], &tmp, &err))
			continue;
		if (err == LINK_OK) {
			ok++;
			*f = tmp;
		} else {
			(*errors)++;
		}
	}
	return ok;
}

static void roundtrip(uint8_t type, const uint8_t *p, uint8_t len, struct link_frame *out)
{
	uint8_t w[LINK_WIRE_MAX];
	size_t n = frame(type, 0x5a, p, len, w);
	int errors;

	CHECK(n > 0 && n <= LINK_WIRE_MAX);
	CHECK_EQ(w[0], 0);
	CHECK_EQ(w[n - 1], 0);
	for (size_t i = 1; i + 1 < n; i++)
		CHECK(w[i] != 0);
	CHECK_EQ(feed(w, n, out, &errors), 1);
	CHECK_EQ(errors, 0);
	CHECK_EQ(out->type, type);
	CHECK_EQ(out->seq, 0x5a);
	CHECK_EQ(out->len, len);
	CHECK(memcmp(out->payload, p, len) == 0);
}

TEST(crc)
{
	CHECK_EQ(link_crc16(LINK_CRC_INIT, (const uint8_t *)"123456789", 9), 0x29b1);
}

TEST(cobs)
{
	uint8_t in[300], enc[310], dec[300];

	for (size_t len = 0; len < sizeof(in); len += 7) {
		for (size_t i = 0; i < len; i++)
			in[i] = (uint8_t)(i % 5 == 0 ? 0 : i * 37);
		size_t n = link_cobs_encode(in, len, enc);

		CHECK(n <= len + len / 254 + 1);
		for (size_t i = 0; i < n; i++)
			CHECK(enc[i] != 0);
		if (len)
			CHECK_EQ(link_cobs_decode(enc, n, dec, sizeof(dec)), len);
		CHECK(memcmp(in, dec, len) == 0);
	}
	memset(in, 0x11, sizeof(in));
	size_t n = link_cobs_encode(in, 260, enc);
	CHECK_EQ(link_cobs_decode(enc, n, dec, sizeof(dec)), 260);
	CHECK_EQ(link_cobs_decode(enc, n, dec, 100), 0);
	enc[3] = 0;
	CHECK_EQ(link_cobs_decode(enc, n, dec, sizeof(dec)), 0);
}

TEST(msg_roundtrip)
{
	uint8_t p[LINK_PAYLOAD_MAX], q[LINK_PAYLOAD_MAX];
	struct link_frame f;

	struct link_status st = { 2, 1, 0xff, 7, LINK_PH_BATH, 1234, 1661, 2900, -55, 65, 0x13, 0x0123, 0x43,
				  0x05, 0xbeef };
	struct link_status st2;
	roundtrip(LINK_STATUS_REQ | LINK_REPLY, p, link_enc_status(&st, p), &f);
	CHECK(link_dec_status(f.payload, f.len, &st2));
	CHECK(st2.temp_dc == -55 && st2.log_head == 0xbeef && st2.outputs == 0x0123 && st2.flags == 0x05);
	CHECK_EQ(link_enc_status(&st2, q), f.len);
	CHECK(memcmp(q, f.payload, f.len) == 0);

	struct link_info in = { 0, 1, 2, 2, 0xdeadbeef, 3, 9, 123456789, 77, 0x0007, 0x440, 64 }, in2;
	memset(&in2, 0, sizeof(in2));
	roundtrip(LINK_INFO_REQ | LINK_REPLY, p, link_enc_info(&in, p), &f);
	CHECK(link_dec_info(f.payload, f.len, &in2));
	CHECK(in2.build_id == 0xdeadbeef && in2.uptime_ms == 123456789 && in2.rx_errors == 77);
	CHECK(in2.caps == 0x0007 && in2.mcu_id == 0x440 && in2.flash_kb == 64);
	CHECK_EQ(link_enc_info(&in2, q), f.len);
	CHECK(memcmp(q, f.payload, f.len) == 0);

	// protocol 1 INFO without the appended fields; reply with fields of a newer peer
	CHECK(link_dec_info(f.payload, 17, &in2));
	CHECK(in2.proto == 2 && in2.rx_errors == 77 && in2.caps == 0 && in2.mcu_id == 0);
	CHECK(!link_dec_info(f.payload, 16, &in2));
	CHECK(link_dec_info(f.payload, (uint8_t)(f.len + 4), &in2) && in2.flash_kb == 64);
	memset(p, 0, sizeof(p));
	CHECK(link_dec_status(p, (uint8_t)(link_enc_status(&st, p) + 2), &st2) && st2.log_head == 0xbeef);

	struct link_log lg = { .head = 70, .first = 67, .count = 3 }, lg2;
	for (int i = 0; i < 3; i++)
		lg.e[i] = (struct link_log_entry){ 1000u * (uint32_t)i + 0xffff0000u, (uint16_t)i, 0x8000, 0x40,
						   (uint8_t)i, 5 };
	memset(&lg2, 0, sizeof(lg2));
	roundtrip(LINK_LOG_READ | LINK_REPLY, p, link_enc_log(&lg, p), &f);
	CHECK(f.len <= LINK_PAYLOAD_MAX);
	CHECK(link_dec_log(f.payload, f.len, &lg2));
	CHECK(lg2.e[2].t_ms == 0xffff07d0u && lg2.e[1].b == 0x8000 && lg2.e[2].phase == 2);
	CHECK_EQ(link_enc_log(&lg2, q), f.len);
	CHECK(memcmp(q, f.payload, f.len) == 0);

	struct link_cart c = { .addr = 0x20, .len = 32 }, c2;
	for (int i = 0; i < 32; i++)
		c.data[i] = (uint8_t)(i * 3);
	roundtrip(LINK_CART_READ | LINK_REPLY, p, link_enc_cart(&c, p), &f);
	CHECK(link_dec_cart(f.payload, f.len, &c2));
	CHECK(c2.addr == c.addr && c2.len == c.len && memcmp(c.data, c2.data, 32) == 0);

	struct link_log_read lr = { 0xfffe }, lr2;
	roundtrip(LINK_LOG_READ, p, link_enc_log_read(&lr, p), &f);
	CHECK(link_dec_log_read(f.payload, f.len, &lr2) && lr2.from == 0xfffe);

	struct link_cart_read cr = { 0xf0, 16 }, cr2;
	roundtrip(LINK_CART_READ, p, link_enc_cart_read(&cr, p), &f);
	CHECK(link_dec_cart_read(f.payload, f.len, &cr2) && cr2.addr == 0xf0 && cr2.len == 16);

	struct link_cart cw = { .addr = 0x10, .len = 16 }, cw2;
	memset(cw.data, 0, sizeof(cw.data));
	roundtrip(LINK_CART_WRITE, p, link_enc_cart_write(&cw, p), &f);
	CHECK(link_dec_cart_write(f.payload, f.len, &cw2) && cw2.len == 16 && cw2.addr == 0x10);

	struct link_start s = { LINK_RCP_UPLOADED, LINK_FILL_YV, LINK_START_NO_DOSE, 17, 0xa55a, false, { 0, 0 } }, s2;
	roundtrip(LINK_START, p, link_enc_start(&s, p), &f);
	CHECK(link_dec_start(f.payload, f.len, &s2));
	CHECK(s2.recipe == s.recipe && s2.fill == s.fill && s2.flags == s.flags && s2.phases == 17 &&
	      s2.crc == 0xa55a && !s2.dose_scaled && s2.dose_pct[0] == 100 && s2.dose_pct[1] == 100);
	s.dose_scaled = true;
	s.dose_pct[0] = 500;
	s.dose_pct[1] = 0;
	roundtrip(LINK_START, p, link_enc_start(&s, p), &f);
	CHECK(f.len == 10 && link_dec_start(f.payload, f.len, &s2));
	CHECK(s2.dose_scaled && s2.dose_pct[0] == 500 && s2.dose_pct[1] == 0 && s2.crc == 0xa55a);

	struct link_recipe r = { .index = 5, .count = 5 }, r2;
	for (int i = 0; i < 5; i++)
		r.ph[i] = (struct link_phase){ (uint8_t)i, 65, (uint16_t)(1660 + i), 34, 0x1500 };
	memset(&r2, 0, sizeof(r2));
	roundtrip(LINK_RECIPE, p, link_enc_recipe(&r, p), &f);
	CHECK(link_dec_recipe(f.payload, f.len, &r2));
	CHECK(r2.index == 5 && r2.count == 5 && r2.ph[4].time_s == 1664 && r2.ph[4].detergent == 34 &&
	      r2.ph[4].rinse == 0x1500 && r2.ph[3].type == 3 && r2.ph[3].setpoint_c == 65);

	struct link_door_release d = { 600 }, d2;
	roundtrip(LINK_DOOR_RELEASE, p, link_enc_door_release(&d, p), &f);
	CHECK(link_dec_door_release(f.payload, f.len, &d2) && d2.ms == 600);

	struct link_led l = { .mode = LINK_LED_FIXED, .rgb = 5 }, l2;
	roundtrip(LINK_LED, p, link_enc_led(&l, p), &f);
	CHECK(f.len == LINK_LED_SHORT_LEN);
	CHECK(link_dec_led(f.payload, f.len, &l2) && l2.mode == 1 && l2.rgb == 5 &&
	      l2.brightness == LINK_LED_FULL && l2.fade_ms == 0);
	l = (struct link_led){ .mode = LINK_LED_FIXED, .rgb = 3, .brightness = 40, .fade_ms = 0x1234 };
	roundtrip(LINK_LED, p, link_enc_led_ext(&l, p), &f);
	CHECK(f.len == LINK_LED_LEN && f.payload[2] == 40 && f.payload[3] == 0x34 && f.payload[4] == 0x12);
	CHECK(link_dec_led(f.payload, f.len, &l2) && l2.mode == 1 && l2.rgb == 3 && l2.brightness == 40 &&
	      l2.fade_ms == 0x1234);
	for (uint8_t len = 0; len <= LINK_LED_RGB_LEN + 1; len++)
		CHECK(link_dec_led(f.payload, len, &l2) ==
		      (len == LINK_LED_SHORT_LEN || len == LINK_LED_LEN || len == LINK_LED_RGB_LEN));
	l.levels = true;
	l.level[0] = 1;
	l.level[1] = 2;
	l.level[2] = 250;
	roundtrip(LINK_LED, p, link_enc_led_ext(&l, p), &f);
	CHECK(f.len == LINK_LED_RGB_LEN && link_dec_led(f.payload, f.len, &l2) && l2.levels && l2.level[0] == 1 &&
	      l2.level[1] == 2 && l2.level[2] == 250 && l2.brightness == 40);

	struct link_service sv = { LINK_OUT_FILL_PUMP, 5000 }, sv2;
	roundtrip(LINK_SERVICE_OUTPUT, p, link_enc_service(&sv, p), &f);
	CHECK(link_dec_service(f.payload, f.len, &sv2) && sv2.output == LINK_OUT_FILL_PUMP && sv2.ms == 5000);

	static const uint8_t empty_types[] = { LINK_STATUS_REQ, LINK_INFO_REQ, LINK_PAUSE, LINK_RESUME,
					       LINK_CANCEL };
	for (size_t i = 0; i < sizeof(empty_types); i++)
		roundtrip(empty_types[i], p, 0, &f);

	roundtrip(LINK_PAUSE | LINK_REPLY, p, link_enc_result(p, LINK_RES_BAD_STATE), &f);
	CHECK_EQ(link_reply_result(f.payload, f.len), LINK_RES_BAD_STATE);

	memset(p, 0, sizeof(p));
	roundtrip(0x7f, p, LINK_PAYLOAD_MAX, &f);
}

TEST(msg_bad_length)
{
	uint8_t p[LINK_PAYLOAD_MAX] = { 0 };
	struct link_status st;
	struct link_start s;
	struct link_recipe r;
	struct link_cart c;
	struct link_log lg;

	CHECK(!link_dec_status(p, 21, &st));
	p[0] = LINK_RES_FAULT;
	CHECK(!link_dec_status(p, 22, &st));
	CHECK(!link_dec_start(p, 5, &s));
	CHECK(!link_dec_start(p, 7, &s));
	p[1] = 0;
	CHECK(!link_dec_recipe(p, 2, &r));
	p[1] = 6;
	CHECK(!link_dec_recipe(p, 50, &r));
	p[1] = 2;
	CHECK(!link_dec_recipe(p, 17, &r));
	CHECK(link_dec_recipe(p, 18, &r));
	p[1] = 17;
	CHECK(!link_dec_cart_write(p, 19, &c));
	p[0] = LINK_RES_OK;
	p[5] = 4;
	CHECK(!link_dec_log(p, 6 + 4 * 13, &lg));
	CHECK_EQ(link_reply_result(p, 0), LINK_RES_BAD_LENGTH);
}

TEST(frame_corrupt)
{
	uint8_t p[20], w[LINK_WIRE_MAX], bad[LINK_WIRE_MAX];
	struct link_frame f;
	int errors;
	size_t n;

	for (int i = 0; i < 20; i++)
		p[i] = (uint8_t)(i * 11);
	n = frame(LINK_START, 9, p, sizeof(p), w);
	for (size_t i = 1; i + 1 < n; i++) {
		for (int bit = 0; bit < 8; bit++) {
			memcpy(bad, w, n);
			bad[i] ^= (uint8_t)(1u << bit);
			CHECK_EQ(feed(bad, n, &f, &errors), 0);
			CHECK(errors >= 1);
		}
	}
}

TEST(frame_truncated)
{
	uint8_t p[10] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 }, w[LINK_WIRE_MAX], t[LINK_WIRE_MAX];
	struct link_frame f;
	int errors;
	size_t n = frame(LINK_RECIPE, 1, p, sizeof(p), w);

	for (size_t k = 2; k + 1 < n; k++) {
		memcpy(t, w, k);
		t[k] = 0;
		CHECK_EQ(feed(t, k + 1, &f, &errors), 0);
		CHECK_EQ(errors, 1);
	}
	CHECK_EQ(link_frame_decode(w, 0, &f), LINK_ERR_COBS);
}

TEST(frame_oversized)
{
	uint8_t w[400];
	struct link_frame f = { .type = 1, .len = LINK_PAYLOAD_MAX + 1 };
	struct link_frame out;
	int errors;
	size_t n;

	CHECK_EQ(link_frame_encode(&f, w), 0);

	memset(w, 0x33, 200);
	w[200] = 0;
	n = 201 + frame(LINK_STATUS_REQ, 3, NULL, 0, &w[201]);
	CHECK_EQ(feed(w, n, &out, &errors), 1);
	CHECK_EQ(errors, 1);
	CHECK_EQ(out.type, LINK_STATUS_REQ);

	// valid COBS and CRC, payload one byte too long
	uint8_t raw[LINK_RAW_MAX + 1] = { LINK_VERSION, 1, 2 };
	size_t len = LINK_RAW_MAX + 1 - LINK_CRC_LEN;
	link_put_u16(&raw[len], link_crc16(LINK_CRC_INIT, raw, len));
	n = link_cobs_encode(raw, sizeof(raw), w);
	CHECK(link_frame_decode(w, n, &out) != LINK_OK);
}

TEST(frame_version)
{
	uint8_t raw[LINK_RAW_MIN] = { LINK_VERSION + 1, LINK_STATUS_REQ, 0 }, w[16];
	struct link_frame f;

	link_put_u16(&raw[3], link_crc16(LINK_CRC_INIT, raw, 3));
	size_t n = link_cobs_encode(raw, sizeof(raw), w);
	CHECK_EQ(link_frame_decode(w, n, &f), LINK_ERR_VERSION);
	raw[0] = LINK_VERSION;
	link_put_u16(&raw[3], link_crc16(LINK_CRC_INIT, raw, 3));
	n = link_cobs_encode(raw, sizeof(raw), w);
	CHECK_EQ(link_frame_decode(w, n, &f), LINK_OK);
}

// Examples in docs/link-protocol.md
TEST(wire_example)
{
	static const uint8_t status_req[] = { 0x00, 0x06, 0x01, 0x01, 0x01, 0xbc, 0xd8, 0x00 };
	static const uint8_t start[] = { 0x00, 0x04, 0x01, 0x10, 0x02, 0x01, 0x01, 0x01, 0x01, 0x01, 0x03, 0x06, 0xae, 0x00 };
	static const uint8_t start_ok[] = { 0x00, 0x04, 0x01, 0x90, 0x02, 0x03, 0x2f, 0xec, 0x00 };
	uint8_t p[LINK_PAYLOAD_MAX], w[LINK_WIRE_MAX];
	struct link_start s = { 0 };

	CHECK_EQ(frame(LINK_STATUS_REQ, 1, NULL, 0, w), sizeof(status_req));
	CHECK(memcmp(w, status_req, sizeof(status_req)) == 0);
	CHECK_EQ(frame(LINK_START, 2, p, link_enc_start(&s, p), w), sizeof(start));
	CHECK(memcmp(w, start, sizeof(start)) == 0);
	CHECK_EQ(frame(LINK_START | LINK_REPLY, 2, p, link_enc_result(p, LINK_RES_OK), w), sizeof(start_ok));
	CHECK(memcmp(w, start_ok, sizeof(start_ok)) == 0);
}

// RS485 bursts may start with corrupted bytes; the leading delimiter resynchronises.
TEST(garbage_before_frame)
{
	uint8_t w[LINK_WIRE_MAX + 16];
	struct link_frame f;
	int errors;

	for (int i = 0; i < 11; i++)
		w[i] = (uint8_t)(0x81 + i * 13);
	size_t n = 11 + frame(LINK_PAUSE, 4, NULL, 0, &w[11]);
	CHECK_EQ(feed(w, n, &f, &errors), 1);
	CHECK_EQ(errors, 1);
	CHECK_EQ(f.type, LINK_PAUSE);
	CHECK_EQ(f.seq, 4);
}
