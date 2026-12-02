// stubby: RAM app for the web installer. Protocol: docs/installer.md, section stubby.
#include <stdbool.h>
#include <string.h>

#include "driver/uart.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/rtc_cntl_reg.h"

#include "build_id.h"
#include "display.h"
#include "flash.h"
#include "link.h"
#include "proto.h"
#include "stm.h"
#include "stm32_boot.h"

#define RAW_MAX			(2 + PAYLOAD_MAX + LINK_CRC_LEN)
#define COBS_MAX		(RAW_MAX + RAW_MAX / 254 + 1)

#define HOST_UART		UART_NUM_0
#define HOST_TX			1
#define HOST_RX			3
#define HOST_BAUD		115200
#define HOST_RX_BUF		(2 * FLASH_WRITE_WINDOW + 4096)
#define BAUD_CONFIRM_US		3000000
#define BAUD_CONFIRM_FRAMES	2

#define POLL_MS			10
#define RESET_DELAY_MS		50
#define PANEL_REINIT_US		150000	// as firmware/esp32/main/ui/display.c

static char version[48];
static uint8_t out[1 + PAYLOAD_MAX];	// status, response data
static size_t out_len;
static uint8_t stm_cmds[32];		// GET list of the last STM_ENTER
static size_t stm_cmds_n;
static bool stm_cmds_valid;
static int64_t baud_changed_at;
static unsigned baud_unconfirmed;	// valid frames still needed at the new rate

static void version_init(void)
{
	static const char hex[] = "0123456789abcdef";
	uint32_t id = OPENRINSE_BUILD_ID;
	char *p;

	strcpy(version, OPENRINSE_VERSION "+0x");
	p = version + strlen(version);
	for (int i = 28; i >= 0; i -= 4)
		*p++ = hex[id >> i & 0xf];
	strcpy(p, OPENRINSE_BUILD_DIRTY ? "-dirty" : "");
}

void host_send(uint8_t type, uint8_t seq, const uint8_t *p, size_t n)
{
	static uint8_t raw[RAW_MAX], wire[COBS_MAX + 2];
	size_t len;

	raw[0] = type;
	raw[1] = seq;
	memcpy(raw + 2, p, n);
	link_put_u16(raw + 2 + n, link_crc16(LINK_CRC_INIT, raw, 2 + n));
	wire[0] = 0;
	len = 1 + link_cobs_encode(raw, 2 + n + LINK_CRC_LEN, wire + 1);
	wire[len++] = 0;
	uart_write_bytes(HOST_UART, wire, len);
}

static void put(const void *p, size_t n)
{
	memcpy(out + 1 + out_len, p, n);
	out_len += n;
}

static int boot_status(int err)
{
	static const uint8_t map[] = {
		[STM32_BOOT_OK]			= ST_OK,
		[STM32_BOOT_BAD_ARG]		= ST_BAD_REQUEST,
		[STM32_BOOT_TIMEOUT]		= ST_TIMEOUT,
		[STM32_BOOT_NACK]		= ST_NACK,
		[STM32_BOOT_UNSUPPORTED]	= ST_UNSUPPORTED,
	};

	return err >= 0 && err < (int)sizeof(map) ? map[err] : ST_TIMEOUT;
}

// Without a command list (no STM_ENTER yet) the command is tried
static bool stm_has(uint8_t cmd)
{
	if (!stm_cmds_valid)
		return true;
	for (size_t i = 1; i <= stm_cmds_n; i++) {
		if (stm_cmds[i] == cmd)
			return true;
	}
	return false;
}

static int cmd_hello(const uint8_t *p, size_t n)
{
	uint8_t v = PROTO_VERSION;

	if (n)
		return ST_BAD_REQUEST;
	put(&v, 1);
	put(version, strlen(version));
	return ST_OK;
}

static int cmd_screen(const uint8_t *p, size_t n)
{
	if (n < 2 || p[0] > STYLE_ERROR || (p[1] > 100 && p[1] != PROGRESS_NONE))
		return ST_BAD_REQUEST;
	display_show(p[0], p[1], (const char *)p + 2, n - 2);
	return ST_OK;
}

static int cmd_stm_enter(const uint8_t *p, size_t n)
{
	uint16_t pid;
	uint8_t id[2];
	int err;

	if (n)
		return ST_BAD_REQUEST;
	stm_cmds_valid = false;
	err = stm32_boot_enter();
	if (!err)
		err = stm32_boot_get(stm_cmds, sizeof(stm_cmds), &stm_cmds_n);
	if (err)
		return boot_status(err);
	stm_cmds_valid = true;
	err = stm32_boot_get_id(&pid);
	if (err)
		return boot_status(err);
	link_put_u16(id, pid);
	put(&stm_cmds[0], 1);
	put(id, sizeof(id));
	put(&stm_cmds[1], stm_cmds_n);
	return ST_OK;
}

static int cmd_stm_read(const uint8_t *p, size_t n)
{
	uint16_t len;
	int err;

	if (n != 6)
		return ST_BAD_REQUEST;
	len = link_get_u16(p + 4);
	if (len < 1 || len > STM32_BOOT_BLOCK)
		return ST_BAD_REQUEST;
	if (!stm_has(STM32_BOOT_CMD_READ))
		return ST_UNSUPPORTED;
	err = stm32_boot_read(link_get_u32(p), out + 1, len);
	if (err)
		return boot_status(err);
	out_len = len;
	return ST_OK;
}

static int cmd_stm_write(const uint8_t *p, size_t n)
{
	if (n < 4 + 4 || n > 4 + STM32_BOOT_BLOCK || (n - 4) % 4)
		return ST_BAD_REQUEST;
	if (!stm_has(STM32_BOOT_CMD_WRITE))
		return ST_UNSUPPORTED;
	return boot_status(stm32_boot_write(link_get_u32(p), p + 4, n - 4));
}

static int cmd_stm_erase(const uint8_t *p, size_t n)
{
	uint16_t pages[STM32_BOOT_ERASE_MAX];
	uint16_t count;

	if (n < 2)
		return ST_BAD_REQUEST;
	count = link_get_u16(p);
	if (count == 0xffff ? n != 2 : count < 1 || count > STM32_BOOT_ERASE_MAX || n != 2 + 2u * count)
		return ST_BAD_REQUEST;
	if (!stm_has(STM32_BOOT_CMD_EXT_ERASE))
		return ST_UNSUPPORTED;
	if (count == 0xffff)
		return boot_status(stm32_boot_mass_erase());
	for (unsigned i = 0; i < count; i++)
		pages[i] = link_get_u16(p + 2 + 2 * i);
	return boot_status(stm32_boot_erase(pages, count));
}

static int cmd_stm_options(const uint8_t *p, size_t n)
{
	if (n != STM32_BOOT_OPTIONS_LEN)
		return ST_BAD_REQUEST;
	if (!stm_has(STM32_BOOT_CMD_WRITE))
		return ST_UNSUPPORTED;
	return boot_status(stm32_boot_write_options(p));
}

static int cmd_stm_run(const uint8_t *p, size_t n)
{
	if (n)
		return ST_BAD_REQUEST;
	stm_cmds_valid = false;
	stm_run();
	return ST_OK;
}

static bool bar_valid(const uint8_t *p)
{
	return (p[0] == PROGRESS_NONE && p[1] == PROGRESS_NONE) || (p[0] <= p[1] && p[1] <= 100);
}

static int cmd_baud(const uint8_t *p, size_t n)
{
	static const uint32_t rates[] = { 115200, 230400, 460800, 921600 };

	if (n != 4)
		return ST_BAD_REQUEST;
	for (size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
		if (link_get_u32(p) == rates[i])
			return ST_OK;
	}
	return ST_BAD_REQUEST;
}

// Applied after the response. The host sends its second frame only after an answer to the first: two valid
// frames show that both directions work at the new rate. Without them the change is undone.
static void baud_set(uint32_t rate)
{
	uart_wait_tx_done(HOST_UART, pdMS_TO_TICKS(100));
	uart_set_baudrate(HOST_UART, rate);
	uart_flush_input(HOST_UART);
	baud_changed_at = esp_timer_get_time();
	baud_unconfirmed = rate != HOST_BAUD ? BAUD_CONFIRM_FRAMES : 0;
}

static void check_baud(void)
{
	if (baud_unconfirmed && esp_timer_get_time() - baud_changed_at > BAUD_CONFIRM_US)
		baud_set(HOST_BAUD);
}

static int cmd_flash_info(const uint8_t *p, size_t n)
{
	uint32_t id, size;
	uint8_t r[8];
	int st;

	if (n)
		return ST_BAD_REQUEST;
	st = flash_info(&id, &size);
	if (st)
		return st;
	link_put_u32(r, id);
	link_put_u32(r + 4, size);
	put(r, sizeof(r));
	return ST_OK;
}

static int cmd_flash_read(const uint8_t *p, size_t n)
{
	if (n != 11 || !bar_valid(p + 9))
		return ST_BAD_REQUEST;
	return flash_read_begin(link_get_u32(p), link_get_u32(p + 4), p[8], p[9], p[10]);
}

static int cmd_flash_erase(const uint8_t *p, size_t n)
{
	if (n != 10 || !bar_valid(p + 8))
		return ST_BAD_REQUEST;
	return flash_erase(link_get_u32(p), link_get_u32(p + 4), p[8], p[9]);
}

static int cmd_flash_write(const uint8_t *p, size_t n)
{
	uint8_t window[2];
	int st;

	if (n != 14 || !bar_valid(p + 12))
		return ST_BAD_REQUEST;
	st = flash_write_begin(link_get_u32(p), link_get_u32(p + 4), link_get_u32(p + 8), p[12], p[13]);
	link_put_u16(window, FLASH_WRITE_WINDOW);
	put(window, sizeof(window));
	return st;
}

static int cmd_flash_md5(const uint8_t *p, size_t n)
{
	if (n != 8)
		return ST_BAD_REQUEST;
	out_len = FLASH_MD5_LEN;
	return flash_md5(link_get_u32(p), link_get_u32(p + 4), out + 1);
}

// System reset: esp_restart() is a CPU reset, after which the ROM stays silent and does not re-enter download mode
static void esp_reset(void)
{
	uart_wait_tx_done(HOST_UART, pdMS_TO_TICKS(100));
	vTaskDelay(pdMS_TO_TICKS(RESET_DELAY_MS));
	REG_WRITE(RTC_CNTL_OPTIONS0_REG, RTC_CNTL_SW_SYS_RST);
	for (;;)
		;
}

static void request(uint8_t type, uint8_t seq, const uint8_t *p, size_t n)
{
	int st;

	if (type >= MSG_FLASH_DATA && type <= MSG_FLASH_END) {
		flash_stream_frame(type, p, n);
		return;
	}
	flash_stream_abort();
	out_len = 0;
	switch (type) {
	case MSG_HELLO:
		st = cmd_hello(p, n);
		break;
	case MSG_SCREEN:
		st = cmd_screen(p, n);
		break;
	case MSG_ESP_RESET:
		st = n ? ST_BAD_REQUEST : ST_OK;
		break;
	case MSG_BAUD:
		st = cmd_baud(p, n);
		break;
	case MSG_STM_ENTER:
		st = cmd_stm_enter(p, n);
		break;
	case MSG_STM_READ:
		st = cmd_stm_read(p, n);
		break;
	case MSG_STM_WRITE:
		st = cmd_stm_write(p, n);
		break;
	case MSG_STM_ERASE:
		st = cmd_stm_erase(p, n);
		break;
	case MSG_STM_OPTIONS:
		st = cmd_stm_options(p, n);
		break;
	case MSG_STM_RUN:
		st = cmd_stm_run(p, n);
		break;
	case MSG_FLASH_INFO:
		st = cmd_flash_info(p, n);
		break;
	case MSG_FLASH_READ:
		st = cmd_flash_read(p, n);
		break;
	case MSG_FLASH_ERASE:
		st = cmd_flash_erase(p, n);
		break;
	case MSG_FLASH_WRITE:
		st = cmd_flash_write(p, n);
		break;
	case MSG_FLASH_MD5:
		st = cmd_flash_md5(p, n);
		break;
	default:
		st = ST_BAD_REQUEST;
		break;
	}
	if (st != ST_OK)
		out_len = 0;
	out[0] = st;
	host_send(type | MSG_RESPONSE, seq, out, 1 + out_len);
	if (st != ST_OK)
		return;
	if (type == MSG_ESP_RESET)
		esp_reset();
	if (type == MSG_BAUD)
		baud_set(link_get_u32(p));
}

// Frames failing COBS or CRC are dropped without a response
static void frame(const uint8_t *cobs, size_t n)
{
	static uint8_t raw[RAW_MAX];
	size_t len = link_cobs_decode(cobs, n, raw, sizeof(raw));

	if (len < 2 + LINK_CRC_LEN)
		return;
	len -= LINK_CRC_LEN;
	if (link_crc16(LINK_CRC_INIT, raw, len) != link_get_u16(raw + len))
		return;
	if (baud_unconfirmed)
		baud_unconfirmed--;
	request(raw[0], raw[1], raw + 2, len - 2);
}

static void rx(uint8_t b)
{
	static uint8_t buf[COBS_MAX];
	static size_t len;
	static bool overflow;

	if (b) {
		if (len < sizeof(buf))
			buf[len++] = b;
		else
			overflow = true;
		return;
	}
	if (len && !overflow)
		frame(buf, len);
	len = 0;
	overflow = false;
}

static void host_init(void)
{
	uart_config_t cfg = {
		.baud_rate = HOST_BAUD,
		.data_bits = UART_DATA_8_BITS,
		.parity = UART_PARITY_DISABLE,
		.stop_bits = UART_STOP_BITS_1,
		.flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
		.source_clk = UART_SCLK_DEFAULT,
	};

	ESP_ERROR_CHECK(uart_driver_install(HOST_UART, HOST_RX_BUF, 0, 0, NULL, 0));
	ESP_ERROR_CHECK(uart_param_config(HOST_UART, &cfg));
	ESP_ERROR_CHECK(uart_set_pin(HOST_UART, HOST_TX, HOST_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
	uart_flush_input(HOST_UART);
}

// An NRST pulse also resets the panel
static void check_nrst(void)
{
	static uint32_t seen;
	static int64_t since;
	static bool pending;
	uint32_t n = stm_nrst_count();

	if (n != seen) {
		seen = n;
		since = esp_timer_get_time();
		pending = true;
	}
	if (pending && stm_nrst_high() && esp_timer_get_time() - since > PANEL_REINIT_US) {
		pending = false;
		display_reinit();
	}
}

void app_main(void)
{
	static const char connected[] = "Connected";
	uint8_t ready[1 + sizeof(version)] = { PROTO_VERSION };

	// CONFIG_ESP_CONSOLE_NONE leaves the ROM printf channel on UART0 (esp_rom_printf, ESP_ERROR_CHECK)
	esp_rom_install_channel_putc(1, NULL);
	version_init();
	stm_init();
	display_init();
	display_show(STYLE_NORMAL, PROGRESS_NONE, connected, sizeof(connected) - 1);
	host_init();
	memcpy(ready + 1, version, strlen(version));
	host_send(MSG_READY, 0, ready, 1 + strlen(version));

	for (;;) {
		uint8_t buf[128];
		int n = uart_read_bytes(HOST_UART, buf, 1, flash_stream_poll() ? 0 : pdMS_TO_TICKS(POLL_MS));
		size_t more;

		if (n == 1 && uart_get_buffered_data_len(HOST_UART, &more) == ESP_OK && more)
			n += uart_read_bytes(HOST_UART, buf + 1, more < sizeof(buf) - 1 ? more : sizeof(buf) - 1, 0);
		for (int i = 0; i < n; i++)
			rx(buf[i]);
		check_nrst();
		check_baud();
	}
}
