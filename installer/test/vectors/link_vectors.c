// COBS, CRC-16 and stubby frame vectors from firmware/common/link/link.c for test/stubby.test.mjs.
// Regenerate from this folder: cc -I../../../firmware/common/link link_vectors.c ../../../firmware/common/link/link.c
//   -o <tmp>/link_vectors && <tmp>/link_vectors > link.json
#include <stdio.h>
#include <string.h>

#include "link.h"

static uint32_t rng = 12345;

static uint8_t next_byte(void)
{
	rng = rng * 1103515245u + 12345u;
	return (uint8_t)(rng >> 16);
}

static void hex(const uint8_t *p, size_t n)
{
	putchar('"');
	for (size_t i = 0; i < n; i++)
		printf("%02x", p[i]);
	putchar('"');
}

static size_t fill(uint8_t *p, int kind, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		switch (kind) {
		case 0: p[i] = 0; break;
		case 1: p[i] = (uint8_t)(i % 255 + 1); break;
		default: p[i] = next_byte() % 4 ? next_byte() : 0; break;
		}
	}
	return n;
}

// stubby raw frame: type, seq, payload, CRC-16 little endian; wire: 0x00, COBS, 0x00
static size_t stubby_frame(uint8_t type, uint8_t seq, const uint8_t *pl, size_t n, uint8_t *out)
{
	uint8_t raw[2 + 300 + 2];
	size_t len = 2 + n;

	raw[0] = type;
	raw[1] = seq;
	memcpy(&raw[2], pl, n);
	link_put_u16(&raw[len], link_crc16(LINK_CRC_INIT, raw, len));
	len += 2;
	out[0] = 0;
	len = 1 + link_cobs_encode(raw, len, &out[1]);
	out[len++] = 0;
	return len;
}

int main(void)
{
	static const struct { int kind; size_t n; } cases[] = {
		{ 0, 0 }, { 0, 1 }, { 0, 2 }, { 1, 1 }, { 1, 253 }, { 1, 254 }, { 1, 255 }, { 1, 300 }, { 1, 600 },
		{ 2, 5 }, { 2, 64 }, { 2, 257 }, { 2, 304 },
	};
	uint8_t in[600], enc[700], dec[700], wire[400];

	printf("{\n  \"cobs\": [\n");
	for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
		size_t n = fill(in, cases[c].kind, cases[c].n);
		size_t e = link_cobs_encode(in, n, enc);
		size_t d = link_cobs_decode(enc, e, dec, sizeof(dec));

		printf("    { \"data\": ");
		hex(in, n);
		printf(", \"cobs\": ");
		hex(enc, e);
		printf(", \"crc\": %u, \"roundtrip\": %s }%s\n", link_crc16(LINK_CRC_INIT, in, n),
		       d == n && !memcmp(in, dec, n) ? "true" : "false", c + 1 < sizeof(cases) / sizeof(cases[0]) ? "," : "");
	}
	printf("  ],\n  \"frames\": [\n");
	static const struct { uint8_t type, seq; int kind; size_t n; } frames[] = {
		{ 0x01, 1, 0, 0 }, { 0x81, 1, 2, 12 }, { 0x7f, 0, 1, 9 }, { 0x12, 200, 2, 260 }, { 0x91, 7, 2, 257 },
		{ 0x02, 255, 1, 300 },
	};
	for (size_t f = 0; f < sizeof(frames) / sizeof(frames[0]); f++) {
		size_t n = fill(in, frames[f].kind, frames[f].n);
		size_t w = stubby_frame(frames[f].type, frames[f].seq, in, n, wire);

		printf("    { \"type\": %u, \"seq\": %u, \"payload\": ", frames[f].type, frames[f].seq);
		hex(in, n);
		printf(", \"wire\": ");
		hex(wire, w);
		printf(" }%s\n", f + 1 < sizeof(frames) / sizeof(frames[0]) ? "," : "");
	}
	printf("  ]\n}\n");
	return 0;
}
