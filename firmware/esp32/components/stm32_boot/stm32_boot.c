#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "stm32_boot.h"

#define BL_SYNC			0x7f
#define BL_ACK			0x79
#define BL_NACK			0x1f

#define ENTER_ATTEMPTS		3
#define SYNC_ATTEMPTS		3
#define BOOT_WAIT_MS		100
#define SYNC_MS			200
#define ACK_MS			1000
#define ERASE_MS		10000

static struct stm32_boot_io io;

void stm32_boot_init(const struct stm32_boot_io *cfg)
{
	io = *cfg;
}

static void bl_send(const uint8_t *p, size_t n)
{
	uart_write_bytes(io.uart, p, n);
}

static int bl_read(uint8_t *p, size_t n, int ms)
{
	return uart_read_bytes(io.uart, p, n, pdMS_TO_TICKS(ms)) == (int)n ? STM32_BOOT_OK : STM32_BOOT_TIMEOUT;
}

static int bl_ack(int ms)
{
	uint8_t b;

	if (bl_read(&b, 1, ms))
		return STM32_BOOT_TIMEOUT;
	return b == BL_ACK ? STM32_BOOT_OK : STM32_BOOT_NACK;
}

static int bl_cmd(uint8_t c)
{
	uint8_t f[2] = { c, (uint8_t)~c };

	bl_send(f, sizeof(f));
	return bl_ack(ACK_MS);
}

static uint8_t xor_sum(const uint8_t *p, size_t n)
{
	uint8_t x = 0;

	while (n--)
		x ^= *p++;
	return x;
}

static int bl_addr(uint32_t a)
{
	uint8_t f[5] = { a >> 24, a >> 16, a >> 8, a };

	f[4] = xor_sum(f, 4);
	bl_send(f, sizeof(f));
	return bl_ack(ACK_MS);
}

// A bootloader already synced answers NACK
static int bl_sync(void)
{
	for (int k = 0; k < SYNC_ATTEMPTS; k++) {
		uint8_t sync = BL_SYNC, b;

		bl_send(&sync, 1);
		if (bl_read(&b, 1, SYNC_MS) == STM32_BOOT_OK && (b == BL_ACK || b == BL_NACK))
			return STM32_BOOT_OK;
	}
	return STM32_BOOT_TIMEOUT;
}

int stm32_boot_enter(void)
{
	for (int i = 0; i < ENTER_ATTEMPTS; i++) {
		io.boot0(true);
		io.reset();
		vTaskDelay(pdMS_TO_TICKS(BOOT_WAIT_MS));
		uart_flush_input(io.uart);
		if (bl_sync() == STM32_BOOT_OK)
			return STM32_BOOT_OK;
	}
	return STM32_BOOT_TIMEOUT;
}

int stm32_boot_get(uint8_t *list, size_t size, size_t *n)
{
	uint8_t len;
	int err;

	err = bl_cmd(STM32_BOOT_CMD_GET);
	if (!err)
		err = bl_read(&len, 1, ACK_MS);
	if (err)
		return err;
	if ((size_t)len + 1 > size)
		return STM32_BOOT_UNSUPPORTED;
	err = bl_read(list, len + 1, ACK_MS);
	if (!err)
		err = bl_ack(ACK_MS);
	if (!err)
		*n = len;
	return err;
}

int stm32_boot_get_id(uint16_t *pid)
{
	uint8_t len, id[4];
	int err;

	err = bl_cmd(STM32_BOOT_CMD_GET_ID);
	if (!err)
		err = bl_read(&len, 1, ACK_MS);
	if (err)
		return err;
	if (len < 1 || (size_t)len + 1 > sizeof(id))
		return STM32_BOOT_UNSUPPORTED;
	err = bl_read(id, len + 1, ACK_MS);
	if (!err)
		err = bl_ack(ACK_MS);
	if (!err)
		*pid = id[0] << 8 | id[1];
	return err;
}

static int erase_send(const uint8_t *f, size_t n)
{
	int err;

	err = bl_cmd(STM32_BOOT_CMD_EXT_ERASE);
	if (err)
		return err;
	bl_send(f, n);
	return bl_ack(ERASE_MS);
}

int stm32_boot_erase(const uint16_t *pages, size_t count)
{
	uint8_t f[2 + 2 * STM32_BOOT_ERASE_MAX + 1];
	size_t n = 0;

	if (count < 1 || count > STM32_BOOT_ERASE_MAX)
		return STM32_BOOT_BAD_ARG;
	f[n++] = (count - 1) >> 8;
	f[n++] = count - 1;
	for (size_t i = 0; i < count; i++) {
		f[n++] = pages[i] >> 8;
		f[n++] = pages[i];
	}
	f[n] = xor_sum(f, n);
	return erase_send(f, n + 1);
}

int stm32_boot_mass_erase(void)
{
	static const uint8_t f[3] = { 0xff, 0xff, 0x00 };

	return erase_send(f, sizeof(f));
}

int stm32_boot_write(uint32_t addr, const uint8_t *p, size_t len)
{
	uint8_t f[1 + STM32_BOOT_BLOCK + 1];
	int err;

	if (len < 1 || len > STM32_BOOT_BLOCK)
		return STM32_BOOT_BAD_ARG;
	err = bl_cmd(STM32_BOOT_CMD_WRITE);
	if (!err)
		err = bl_addr(addr);
	if (err)
		return err;
	f[0] = len - 1;
	memcpy(f + 1, p, len);
	f[len + 1] = xor_sum(f, len + 1);
	bl_send(f, len + 2);
	return bl_ack(ACK_MS);
}

int stm32_boot_read(uint32_t addr, uint8_t *p, size_t len)
{
	uint8_t f[2] = { len - 1, (uint8_t)~(len - 1) };
	int err;

	if (len < 1 || len > STM32_BOOT_BLOCK)
		return STM32_BOOT_BAD_ARG;
	err = bl_cmd(STM32_BOOT_CMD_READ);
	if (!err)
		err = bl_addr(addr);
	if (err)
		return err;
	bl_send(f, sizeof(f));
	err = bl_ack(ACK_MS);
	if (err)
		return err;
	return bl_read(p, len, ACK_MS);
}

// AN3155 Write Memory: an option byte write ends with a system reset. BOOT0 is still high, so the STM32 restarts
// in the bootloader and needs a new sync; the reset pulses NRST.
int stm32_boot_write_options(const uint8_t opt[STM32_BOOT_OPTIONS_LEN])
{
	int err;

	err = stm32_boot_write(STM32_BOOT_OPTIONS, opt, STM32_BOOT_OPTIONS_LEN);
	if (err)
		return err;
	vTaskDelay(pdMS_TO_TICKS(BOOT_WAIT_MS));
	uart_flush_input(io.uart);
	if (bl_sync() == STM32_BOOT_OK)
		return STM32_BOOT_OK;
	return stm32_boot_enter();
}
