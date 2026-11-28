// STM32 image record: fixed position in the STM32 flash image, read by the ESP32 updater. link-protocol.md
#pragma once

#include <stdint.h>

#define LINK_IMAGE_RECORD_OFFSET	0xc0u		// after the vector table
#define LINK_IMAGE_MAGIC		0x5249524fu	// "ORIR"
#define LINK_IMAGE_FORMAT		1u

#define LINK_IMAGE_DIRTY		(1u << 0)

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
