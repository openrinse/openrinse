#include "link_image.h"
#include "link_msg.h"
#include "version.h"

// length and crc are set by tools/image_record.py after linking
__attribute__((section(".image_record"), used))
static const struct link_image_record image_record = {
	.magic = LINK_IMAGE_MAGIC,
	.format = LINK_IMAGE_FORMAT,
	.fw_major = FW_VERSION_MAJOR,
	.fw_minor = FW_VERSION_MINOR,
	.fw_patch = FW_VERSION_PATCH,
	.build_id = OPENRINSE_BUILD_ID,
	.flags = LINK_IMAGE_FLAGS(OPENRINSE_BUILD_DIRTY, OPENRINSE_LINK_RS485, LINK_PROTO, OPENRINSE_LINK_BAUD),
};

uint32_t hw_image_crc(void)
{
	return ((const volatile struct link_image_record *)&image_record)->crc;
}
