#include "link.h"

#include <string.h>

uint16_t link_crc16(uint16_t crc, const uint8_t *p, size_t n)
{
	while (n--) {
		crc ^= (uint16_t)(*p++ << 8);
		for (int i = 0; i < 8; i++)
			crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
	}
	return crc;
}

size_t link_cobs_encode(const uint8_t *in, size_t n, uint8_t *out)
{
	size_t code_pos = 0;
	size_t o = 1;
	uint8_t code = 1;

	for (size_t i = 0; i < n; i++) {
		if (in[i] == 0) {
			out[code_pos] = code;
			code_pos = o++;
			code = 1;
			continue;
		}
		out[o++] = in[i];
		if (++code == 0xff) {
			out[code_pos] = code;
			code_pos = o++;
			code = 1;
		}
	}
	out[code_pos] = code;
	return o;
}

size_t link_cobs_decode(const uint8_t *in, size_t n, uint8_t *out, size_t max)
{
	size_t i = 0;
	size_t o = 0;

	while (i < n) {
		uint8_t code = in[i++];

		if (code == 0)
			return 0;
		for (uint8_t k = 1; k < code; k++) {
			if (i >= n || in[i] == 0 || o >= max)
				return 0;
			out[o++] = in[i++];
		}
		if (code != 0xff && i < n) {
			if (o >= max)
				return 0;
			out[o++] = 0;
		}
	}
	return o;
}

size_t link_frame_encode(const struct link_frame *f, uint8_t out[LINK_WIRE_MAX])
{
	uint8_t raw[LINK_RAW_MAX];
	size_t n;

	if (f->len > LINK_PAYLOAD_MAX)
		return 0;
	raw[0] = LINK_VERSION;
	raw[1] = f->type;
	raw[2] = f->seq;
	memcpy(&raw[LINK_HDR_LEN], f->payload, f->len);
	n = LINK_HDR_LEN + f->len;
	link_put_u16(&raw[n], link_crc16(LINK_CRC_INIT, raw, n));
	n += LINK_CRC_LEN;

	out[0] = 0;
	n = 1 + link_cobs_encode(raw, n, &out[1]);
	out[n++] = 0;
	return n;
}

enum link_err link_frame_decode(const uint8_t *cobs, size_t n, struct link_frame *f)
{
	uint8_t raw[LINK_RAW_MAX + 1];
	size_t len;

	if (n > LINK_COBS_MAX)
		return LINK_ERR_LONG;
	len = link_cobs_decode(cobs, n, raw, sizeof(raw));
	if (len == 0)
		return LINK_ERR_COBS;
	if (len < LINK_RAW_MIN)
		return LINK_ERR_SHORT;
	if (len > LINK_RAW_MAX)
		return LINK_ERR_LONG;
	len -= LINK_CRC_LEN;
	if (link_crc16(LINK_CRC_INIT, raw, len) != link_get_u16(&raw[len]))
		return LINK_ERR_CRC;
	if (raw[0] != LINK_VERSION)
		return LINK_ERR_VERSION;

	f->type = raw[1];
	f->seq = raw[2];
	f->len = (uint8_t)(len - LINK_HDR_LEN);
	memcpy(f->payload, &raw[LINK_HDR_LEN], f->len);
	return LINK_OK;
}

void link_rx_reset(struct link_rx *rx)
{
	rx->len = 0;
	rx->overflow = false;
}

bool link_rx_push(struct link_rx *rx, uint8_t b, struct link_frame *f, enum link_err *err)
{
	if (b != 0) {
		if (rx->len < sizeof(rx->buf))
			rx->buf[rx->len++] = b;
		else
			rx->overflow = true;
		return false;
	}
	if (rx->overflow) {
		link_rx_reset(rx);
		*err = LINK_ERR_LONG;
		return true;
	}
	if (rx->len == 0)
		return false;
	*err = link_frame_decode(rx->buf, rx->len, f);
	link_rx_reset(rx);
	return true;
}
