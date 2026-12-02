// Host protocol: docs/installer.md, section stubby
#pragma once

#include <stddef.h>
#include <stdint.h>

#define PROTO_VERSION		2
#define FLASH_DATA_MAX		1024
#define PAYLOAD_MAX		(4 + FLASH_DATA_MAX)

enum msg_type {
	MSG_HELLO		= 0x01,
	MSG_SCREEN		= 0x02,
	MSG_ESP_RESET		= 0x03,
	MSG_BAUD		= 0x04,
	MSG_STM_ENTER		= 0x10,
	MSG_STM_READ		= 0x11,
	MSG_STM_WRITE		= 0x12,
	MSG_STM_ERASE		= 0x13,
	MSG_STM_OPTIONS		= 0x14,
	MSG_STM_RUN		= 0x15,
	MSG_FLASH_INFO		= 0x20,
	MSG_FLASH_READ		= 0x21,
	MSG_FLASH_ERASE		= 0x22,
	MSG_FLASH_WRITE		= 0x23,
	MSG_FLASH_MD5		= 0x24,
	// Stream frames: no response
	MSG_FLASH_DATA		= 0x30,
	MSG_FLASH_ERASED	= 0x31,
	MSG_FLASH_DIGEST	= 0x32,
	MSG_FLASH_ACK		= 0x33,
	MSG_FLASH_END		= 0x34,
	MSG_READY		= 0x7f,
	MSG_RESPONSE		= 0x80,
};

enum status {
	ST_OK,
	ST_BAD_REQUEST,
	ST_TIMEOUT,
	ST_NACK,
	ST_UNSUPPORTED,
	ST_FLASH,
	ST_DATA,
};

void host_send(uint8_t type, uint8_t seq, const uint8_t *p, size_t n);
