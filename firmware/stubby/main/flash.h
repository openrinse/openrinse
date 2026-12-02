// ESP32 SPI flash through the ROM driver; read and write streams of the host protocol
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FLASH_MD5_LEN		16
#define FLASH_WRITE_WINDOW	8192	// compressed bytes the host may send beyond the last acknowledged one

// All functions return enum status. bar_from, bar_to: progress bar range of the operation, PROGRESS_NONE: unchanged.
int flash_info(uint32_t *id, uint32_t *size);
int flash_erase(uint32_t addr, uint32_t len, uint8_t bar_from, uint8_t bar_to);
int flash_md5(uint32_t addr, uint32_t len, uint8_t digest[FLASH_MD5_LEN]);
int flash_read_begin(uint32_t addr, uint32_t len, uint8_t window, uint8_t bar_from, uint8_t bar_to);
int flash_write_begin(uint32_t addr, uint32_t len, uint32_t compressed, uint8_t bar_from, uint8_t bar_to);

void flash_stream_frame(uint8_t type, const uint8_t *p, size_t n);
void flash_stream_abort(void);
// Returns true if the next call has work to do without waiting for the host
bool flash_stream_poll(void);
