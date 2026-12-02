// STM32 ROM bootloader client, USART protocol (AN3155)
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "driver/uart.h"

#define STM32_BOOT_BAUD		115200	// 8E1
#define STM32_BOOT_BLOCK	256	// largest READ and WRITE
#define STM32_BOOT_ERASE_MAX	64	// pages per erase request
#define STM32_BOOT_OPTIONS	0x1ffff800u
#define STM32_BOOT_OPTIONS_LEN	16

#define STM32_BOOT_CMD_GET	0x00
#define STM32_BOOT_CMD_GET_ID	0x02
#define STM32_BOOT_CMD_READ	0x11
#define STM32_BOOT_CMD_WRITE	0x31
#define STM32_BOOT_CMD_EXT_ERASE	0x44

enum stm32_boot_err {
	STM32_BOOT_OK,
	STM32_BOOT_BAD_ARG,
	STM32_BOOT_TIMEOUT,
	STM32_BOOT_NACK,
	STM32_BOOT_UNSUPPORTED,
};

struct stm32_boot_io {
	uart_port_t uart;		// set up by the caller: STM32_BOOT_BAUD, 8E1
	void (*boot0)(bool high);
	void (*reset)(void);		// NRST pulse; returns with NRST released
};

void stm32_boot_init(const struct stm32_boot_io *io);

// BOOT0 high, NRST pulse, autobaud sync
int stm32_boot_enter(void);
// list[0]: bootloader version, list[1..*n]: command codes
int stm32_boot_get(uint8_t *list, size_t size, size_t *n);
int stm32_boot_get_id(uint16_t *pid);
// len 1..STM32_BOOT_BLOCK
int stm32_boot_read(uint32_t addr, uint8_t *p, size_t len);
int stm32_boot_write(uint32_t addr, const uint8_t *p, size_t len);
// count 1..STM32_BOOT_ERASE_MAX
int stm32_boot_erase(const uint16_t *pages, size_t count);
int stm32_boot_mass_erase(void);
// The bootloader resets the STM32 to load the new option bytes; returns after a new sync
int stm32_boot_write_options(const uint8_t opt[STM32_BOOT_OPTIONS_LEN]);
