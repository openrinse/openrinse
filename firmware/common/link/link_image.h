// STM32 image record: fixed position in the STM32 flash image, read by the ESP32 updater. link-protocol.md
#pragma once

#include <stdint.h>

#define LINK_IMAGE_RECORD_OFFSET	0xc0u		// after the vector table
#define LINK_IMAGE_MAGIC		0x5249524fu	// "ORIR"
#define LINK_IMAGE_FORMAT		1u

// flags
#define LINK_IMAGE_DIRTY		(1u << 0)
#define LINK_IMAGE_RS485		(1u << 1)	// link on the RS485 transceiver, else the TTL pair
#define LINK_IMAGE_PROTO(f)		(((f) >> 8) & 0xffu)	// LINK_PROTO
#define LINK_IMAGE_BAUD(f)		(((f) >> 16) * 100u)	// link baud rate
#define LINK_IMAGE_FLAGS(dirty, rs485, proto, baud) \
	((dirty ? LINK_IMAGE_DIRTY : 0u) | (rs485 ? LINK_IMAGE_RS485 : 0u) | (uint32_t)(proto) << 8 | \
	 (uint32_t)((baud) / 100u) << 16)

// Little-endian, as stored in flash
struct link_image_record {
	uint32_t magic;
	uint8_t format;
	uint8_t fw_major;
	uint8_t fw_minor;
	uint8_t fw_patch;
	uint32_t build_id;
	uint32_t flags;
	uint32_t length;	// image size [B], set after linking
	uint32_t crc;		// CRC-32 over the image with this field 0, set after linking
};

_Static_assert(sizeof(struct link_image_record) == 24, "image record layout");
