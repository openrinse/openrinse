// Link frame layer shared by the STM32 power board and the ESP32 display board.
// Wire format: docs/link-protocol.md.
//
// Raw frame: version, type, sequence, payload (0..LINK_PAYLOAD_MAX), CRC-16/CCITT-FALSE (little-endian).
// On the wire the raw frame is COBS encoded and enclosed in 0x00 delimiters; the leading delimiter ends any
// garbage received before the frame.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LINK_VERSION		1
#define LINK_HDR_LEN		3
#define LINK_CRC_LEN		2
#define LINK_PAYLOAD_MAX	48
#define LINK_RAW_MIN		(LINK_HDR_LEN + LINK_CRC_LEN)
#define LINK_RAW_MAX		(LINK_HDR_LEN + LINK_PAYLOAD_MAX + LINK_CRC_LEN)
#define LINK_COBS_MAX		(LINK_RAW_MAX + LINK_RAW_MAX / 254 + 1)
#define LINK_WIRE_MAX		(LINK_COBS_MAX + 2)

#define LINK_CRC_INIT		0xffffu

struct link_frame {
	uint8_t type;
	uint8_t seq;
	uint8_t len;
	uint8_t payload[LINK_PAYLOAD_MAX];
};

enum link_err {
	LINK_OK,
	LINK_ERR_COBS,
	LINK_ERR_SHORT,
	LINK_ERR_LONG,
	LINK_ERR_CRC,
	LINK_ERR_VERSION,
};

// Receive accumulator; a frame longer than LINK_COBS_MAX is dropped up to the next delimiter.
struct link_rx {
	uint8_t buf[LINK_COBS_MAX];
	uint8_t len;
	bool overflow;
};

uint16_t link_crc16(uint16_t crc, const uint8_t *p, size_t n);

// out must hold n + n / 254 + 1 bytes. Returns the encoded length.
size_t link_cobs_encode(const uint8_t *in, size_t n, uint8_t *out);

// Returns the decoded length, 0 on malformed input or if the result exceeds max.
size_t link_cobs_decode(const uint8_t *in, size_t n, uint8_t *out, size_t max);

// Returns the wire length including both delimiters, 0 if f->len > LINK_PAYLOAD_MAX.
size_t link_frame_encode(const struct link_frame *f, uint8_t out[LINK_WIRE_MAX]);

// cobs: one encoded frame without delimiter.
enum link_err link_frame_decode(const uint8_t *cobs, size_t n, struct link_frame *f);

void link_rx_reset(struct link_rx *rx);

// Feeds one received byte. Returns true at a delimiter that ends a non-empty frame; *err tells whether *f
// holds a valid frame.
bool link_rx_push(struct link_rx *rx, uint8_t b, struct link_frame *f, enum link_err *err);

static inline void link_put_u16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static inline void link_put_u32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static inline uint16_t link_get_u16(const uint8_t *p)
{
	return (uint16_t)(p[0] | (p[1] << 8));
}

static inline uint32_t link_get_u32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
