#include <stddef.h>
#include <string.h>

#include "driver/uart.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

#include "app.h"
#include "board.h"
#include "evlog.h"
#include "link_image.h"
#include "link_master.h"
#include "stm32.h"
#include "stm32_update.h"
#include "sys.h"

static const char *TAG = "stm32_update";

// AN3155
#define BL_SYNC			0x7f
#define BL_ACK			0x79
#define BL_NACK			0x1f
#define BL_GET			0x00
#define BL_READ			0x11
#define BL_WRITE		0x31
#define BL_EXT_ERASE		0x44
#define BL_BAUD			115200
#define BL_BLOCK		256

#define FLASH_BASE		0x08000000u
#define FLASH_PAGE		1024u
#define FLASH_MAX		65536u

#define ENTER_ATTEMPTS		3
#define SYNC_ATTEMPTS		3
#define BOOT_WAIT_MS		100
#define SYNC_MS			200
#define ACK_MS			1000
#define ERASE_MS		10000
#define SUSPEND_MS		1000
#define AUTO_ATTEMPTS		3

#define NVS_NS			"stm32_upd"

extern const uint8_t img_start[] asm("_binary_stm32_image_bin_start");
extern const uint8_t img_end[] asm("_binary_stm32_image_bin_end");

static TaskHandle_t task;
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static struct stm32_upd_progress prog;
static volatile bool busy;
static int attempts_cached = -1;
static uint32_t req_starts;
static uint32_t mismatch_logged_build;
static uint32_t mismatch_logged_ver = 0xffffffffu;

#define PROG(stmt)	do { taskENTER_CRITICAL(&lock); stmt; taskEXIT_CRITICAL(&lock); } while (0)

static struct link_image_record img_rec;
static bool img_valid;
static const uint8_t *src;
static uint32_t src_len;

static uint32_t image_crc(const uint8_t *p, size_t size)
{
	static const uint8_t zero[sizeof(img_rec.crc)];
	size_t at = LINK_IMAGE_RECORD_OFFSET + offsetof(struct link_image_record, crc);
	size_t rest = at + sizeof(zero);
	uint32_t crc;

	// zlib CRC-32 (tools/image_record.py)
	crc = esp_rom_crc32_le(0, p, at);
	crc = esp_rom_crc32_le(crc, zero, sizeof(zero));
	return esp_rom_crc32_le(crc, p + rest, size - rest);
}

static bool image_valid(const uint8_t *p, size_t size, struct link_image_record *rec)
{
	if (size < LINK_IMAGE_RECORD_OFFSET + sizeof(*rec) || size > FLASH_MAX)
		return false;
	memcpy(rec, p + LINK_IMAGE_RECORD_OFFSET, sizeof(*rec));
	return rec->magic == LINK_IMAGE_MAGIC && rec->format == LINK_IMAGE_FORMAT && rec->length == size &&
	       rec->crc == image_crc(p, size);
}

// Built for this board's link: protocol, transport and baud rate
static bool image_fits(const struct link_image_record *rec)
{
	return LINK_IMAGE_PROTO(rec->flags) == LINK_PROTO &&
	       ((rec->flags & LINK_IMAGE_RS485) != 0) == (LINK_UART == RS485_UART) &&
	       LINK_IMAGE_BAUD(rec->flags) == CONFIG_OPENRINSE_LINK_BAUD;
}

static void image_check(void)
{
	size_t size = img_end - img_start;

	if (size < LINK_IMAGE_RECORD_OFFSET + sizeof(img_rec)) {
		ESP_LOGW(TAG, "no STM32 image embedded");
		return;
	}
	img_valid = image_valid(img_start, size, &img_rec);
	if (!img_valid) {
		ESP_LOGE(TAG, "embedded STM32 image: record or CRC invalid");
	} else if (!image_fits(&img_rec)) {
		ESP_LOGE(TAG, "embedded STM32 image: protocol, link port or baud rate differ");
		img_valid = false;
	}
}

bool stm32_image_present(void)
{
	return img_valid;
}

const struct link_image_record *stm32_image_record(void)
{
	return img_valid ? &img_rec : NULL;
}

static uint32_t image_version(void)
{
	return img_rec.fw_major << 16 | img_rec.fw_minor << 8 | img_rec.fw_patch;
}

bool stm32_image_matches(const struct link_info *info)
{
	return info->proto == LINK_PROTO && info->image_crc == img_rec.crc;
}

// ---- ROM bootloader protocol ----

static void bl_send(const uint8_t *p, size_t n)
{
	uart_write_bytes(STM_UART, p, n);
}

static int bl_read(uint8_t *p, size_t n, int ms)
{
	return uart_read_bytes(STM_UART, p, n, pdMS_TO_TICKS(ms)) == (int)n ? UPD_OK : UPD_ERR_TIMEOUT;
}

static int bl_ack(int ms)
{
	uint8_t b;

	if (bl_read(&b, 1, ms))
		return UPD_ERR_TIMEOUT;
	return b == BL_ACK ? UPD_OK : UPD_ERR_NACK;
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

static int bl_enter(void)
{
	for (int i = 0; i < ENTER_ATTEMPTS; i++) {
		stm32_boot0(true);
		stm32_reset();
		vTaskDelay(pdMS_TO_TICKS(BOOT_WAIT_MS));
		uart_flush_input(STM_UART);
		for (int k = 0; k < SYNC_ATTEMPTS; k++) {
			uint8_t sync = BL_SYNC, b;

			bl_send(&sync, 1);
			if (bl_read(&b, 1, SYNC_MS) == UPD_OK && (b == BL_ACK || b == BL_NACK))
				return UPD_OK;
		}
	}
	return UPD_ERR_TIMEOUT;
}

static int bl_check_commands(void)
{
	uint8_t n, list[32];
	bool erase = false, write = false, read = false;
	int err;

	err = bl_cmd(BL_GET);
	if (!err)
		err = bl_read(&n, 1, ACK_MS);
	if (err)
		return err;
	if (n + 1 > (int)sizeof(list))
		return UPD_ERR_UNSUPPORTED;
	err = bl_read(list, n + 1, ACK_MS);
	if (!err)
		err = bl_ack(ACK_MS);
	if (err)
		return err;
	for (int i = 1; i <= n; i++) {
		erase |= list[i] == BL_EXT_ERASE;
		write |= list[i] == BL_WRITE;
		read |= list[i] == BL_READ;
	}
	return erase && write && read ? UPD_OK : UPD_ERR_UNSUPPORTED;
}

static int bl_erase(unsigned pages)
{
	uint8_t f[2 + 2 * 64 + 1];
	size_t n = 0;
	int err;

	err = bl_cmd(BL_EXT_ERASE);
	if (err)
		return err;
	f[n++] = (pages - 1) >> 8;
	f[n++] = pages - 1;
	for (unsigned p = 0; p < pages; p++) {
		f[n++] = p >> 8;
		f[n++] = p;
	}
	f[n] = xor_sum(f, n);
	bl_send(f, n + 1);
	return bl_ack(ERASE_MS);
}

static int bl_write(uint32_t addr, const uint8_t *p, size_t len)
{
	uint8_t f[1 + BL_BLOCK + 1];
	int err;

	err = bl_cmd(BL_WRITE);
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

static int bl_read_mem(uint32_t addr, uint8_t *p, size_t len)
{
	uint8_t f[2] = { len - 1, (uint8_t)~(len - 1) };
	int err;

	err = bl_cmd(BL_READ);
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

// Image block at off, padded with 0xff to a multiple of 4 B
static size_t image_block(uint32_t off, uint8_t *buf)
{
	size_t n = src_len - off < BL_BLOCK ? src_len - off : BL_BLOCK;
	size_t padded = (n + 3) & ~3u;

	memcpy(buf, src + off, n);
	memset(buf + n, 0xff, padded - n);
	return padded;
}

static void step(uint8_t s, uint8_t percent)
{
	bool changed;

	PROG(changed = prog.step != s || prog.percent != percent; prog.step = s; prog.percent = percent);
	if (changed)
		app_changed();
}

static int write_block(uint32_t off, uint8_t *buf)
{
	return bl_write(FLASH_BASE + off, buf, image_block(off, buf));
}

static int verify_block(uint32_t off, uint8_t *buf, uint8_t *back)
{
	size_t n = image_block(off, buf);
	int err = bl_read_mem(FLASH_BASE + off, back, n);

	if (err)
		return err;
	return memcmp(buf, back, n) ? UPD_ERR_VERIFY : UPD_OK;
}

// The first block (vector table, image record) is written last, after all other blocks are verified. An
// interrupted update leaves erased vectors: the core locks up at reset instead of running a partial image, and
// the next update attempt starts from the ROM bootloader as usual.
static int program(void)
{
	uint32_t size = src_len;
	uint8_t buf[BL_BLOCK], back[BL_BLOCK];
	int err;

	step(UPD_STEP_ENTER, 0);
	err = bl_enter();
	if (err)
		return err;
	step(UPD_STEP_GET, 2);
	err = bl_check_commands();
	if (err)
		return err;
	step(UPD_STEP_ERASE, 5);
	err = bl_erase((size + FLASH_PAGE - 1) / FLASH_PAGE);
	if (err)
		return err;
	for (uint32_t off = BL_BLOCK; off < size; off += BL_BLOCK) {
		step(UPD_STEP_WRITE, 10 + 70 * off / size);
		err = write_block(off, buf);
		if (err)
			return err;
	}
	for (uint32_t off = BL_BLOCK; off < size; off += BL_BLOCK) {
		step(UPD_STEP_VERIFY, 80 + 20 * off / size);
		err = verify_block(off, buf, back);
		if (err)
			return err;
	}
	err = write_block(0, buf);
	if (!err)
		err = verify_block(0, buf, back);
	return err;
}

static void uart_bootloader_mode(bool on)
{
	uart_set_baudrate(STM_UART, on || STM_UART != LINK_UART ? BL_BAUD : CONFIG_OPENRINSE_LINK_BAUD);
	uart_set_parity(STM_UART, on ? UART_PARITY_EVEN : UART_PARITY_DISABLE);
	uart_flush_input(STM_UART);
}

// A START accepted between the request and the suspension counts as a running cycle. An incompatible STM32 is
// updated only from its reported idle state.
static bool stm32_idle(const struct linkm_snapshot *s, uint32_t starts)
{
	if (s->incompatible)
		return s->incompatible_state == LINK_ST_IDLE;
	if (!s->up)
		return s->down_ms >= STM32_LINK_DEAD_MS;
	if (s->status_valid && s->st.state != LINK_ST_IDLE)
		return false;
	return s->starts == starts;
}

static void run(uint32_t source, uint32_t starts)
{
	struct linkm_snapshot s;
	int64_t t0 = esp_timer_get_time();
	int err;

	evlog_esp(EV_UPDATE_START, src_len, source);
	step(UPD_STEP_SUSPEND, 0);
	if (!linkm_suspend(SUSPEND_MS)) {
		err = UPD_ERR_BUSY;
		goto fail;
	}
	linkm_get(&s);
	if (!stm32_idle(&s, starts)) {
		linkm_resume();
		err = UPD_ERR_CYCLE;
		goto fail;
	}
	uart_bootloader_mode(true);
	err = program();
	if (!err)
		step(UPD_STEP_RUN, 100);
	if (!err || prog.step < UPD_STEP_ERASE) {
		stm32_boot0(false);
		stm32_reset();
	}
	uart_bootloader_mode(false);
	linkm_resume();
	if (err)
		goto fail;
	evlog_esp(EV_UPDATE_OK, src_len, (uint32_t)((esp_timer_get_time() - t0) / 1000));
	ESP_LOGI(TAG, "STM32 updated, %lu B", (unsigned long)src_len);
	PROG(prog.state = UPD_DONE);
	app_changed();
	return;
fail:
	// After a failed erase or write BOOT0 stays high: the STM32 remains in the ROM bootloader, loads off
	ESP_LOGE(TAG, "failed in %s: %s", stm32_update_step_str(prog.step), stm32_update_err_str(err));
	evlog_esp(EV_UPDATE_FAIL, prog.step, err);
	PROG(prog.state = UPD_FAILED; prog.err = err; prog.err_step = prog.step);
	app_changed();
}

static void update_task(void *arg)
{
	for (;;) {
		uint32_t v;

		xTaskNotifyWait(0, ~0u, &v, portMAX_DELAY);
		run(v, req_starts);
		busy = false;
		app_changed();
	}
}

void stm32_update_init(void)
{
	image_check();
	xTaskCreatePinnedToCore(update_task, "stm32_update", 3072, NULL, PRIO_STM32_UPDATE, &task, CORE_APP);
}

static int request(const uint8_t *data, uint32_t len, uint32_t source)
{
	struct linkm_snapshot s;
	bool claimed = false;

	linkm_get(&s);
	if (!stm32_idle(&s, s.starts))
		return s.up || s.incompatible ? UPD_ERR_CYCLE : UPD_ERR_LINK;
	PROG(if (!busy) { busy = true; claimed = true; });
	if (!claimed)
		return UPD_ERR_BUSY;
	req_starts = s.starts;
	src = data;
	src_len = len;
	PROG(prog.state = UPD_RUNNING; prog.step = UPD_STEP_NONE; prog.percent = 0; prog.err = UPD_OK);
	app_changed();
	xTaskNotify(task, source, eSetValueWithOverwrite);
	return UPD_OK;
}

int stm32_update_request(bool manual)
{
	if (!img_valid)
		return UPD_ERR_NO_IMAGE;
	return request(img_start, img_rec.length, manual ? UPD_SRC_MANUAL : UPD_SRC_AUTO);
}


void stm32_update_progress(struct stm32_upd_progress *p)
{
	PROG(*p = prog);
}

bool stm32_update_busy(void)
{
	return busy;
}

// Automatic attempts per embedded image, kept across ESP restarts: a persistent failure does not erase the STM32
// flash at every boot
static unsigned attempts(void)
{
	nvs_handle_t h;
	uint32_t img = 0;
	uint8_t n = 0;

	if (attempts_cached >= 0)
		return (unsigned)attempts_cached;
	if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
		if (nvs_get_u32(h, "img", &img) != ESP_OK || img != img_rec.crc || nvs_get_u8(h, "n", &n) != ESP_OK)
			n = 0;
		nvs_close(h);
	}
	attempts_cached = n;
	return n;
}

static void attempts_set(uint8_t n)
{
	nvs_handle_t h;

	attempts_cached = n;
	if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK)
		return;
	nvs_set_u32(h, "img", img_rec.crc);
	nvs_set_u8(h, "n", n);
	nvs_commit(h);
	nvs_close(h);
}

// Embedded image written on a version mismatch, an incompatible protocol or a dead link. A plain mismatch waits
// while the ESP image is pending: the embedded image may belong to an image that is rolled back.
static void auto_update(bool repair)
{
	unsigned n = attempts();

	if (!img_valid || n >= AUTO_ATTEMPTS)
		return;
	if (!repair && !strcmp(sys_ota_state(), "pending"))
		return;
	if (stm32_update_request(false) == UPD_OK) {
		attempts_set((uint8_t)(n + 1));
		ESP_LOGI(TAG, "automatic update %u started", n + 1);
	}
}

void stm32_update_on_info(const struct link_info *info)
{
	uint32_t ver = info->fw_major << 16 | info->fw_minor << 8 | info->fw_patch;

	if (!img_valid)
		return;
	if (stm32_image_matches(info)) {
		if (attempts())
			attempts_set(0);
		return;
	}
	if (ver != mismatch_logged_ver || info->build_id != mismatch_logged_build) {
		mismatch_logged_ver = ver;
		mismatch_logged_build = info->build_id;
		evlog_esp(EV_STM32_MISMATCH, image_version(), img_rec.build_id);
	}
	auto_update(info->proto != LINK_PROTO);
}

void stm32_update_on_valid(void)
{
	struct linkm_snapshot s;

	linkm_get(&s);
	if (s.info_valid)
		stm32_update_on_info(&s.info);
}

void stm32_update_on_link_dead(void)
{
	auto_update(true);
}

const char *stm32_update_err_str(int err)
{
	static const char *const names[] = {
		[UPD_OK]		= "ok",
		[UPD_ERR_NO_IMAGE]	= "no valid image embedded",
		[UPD_ERR_BUSY]		= "busy",
		[UPD_ERR_CYCLE]		= "cycle running",
		[UPD_ERR_LINK]		= "link lost less than 30 s ago",
		[UPD_ERR_TIMEOUT]	= "timeout",
		[UPD_ERR_NACK]		= "NACK",
		[UPD_ERR_UNSUPPORTED]	= "bootloader command missing",
		[UPD_ERR_VERIFY]	= "verify mismatch",
	};

	return err >= 0 && err < (int)(sizeof(names) / sizeof(names[0])) ? names[err] : "?";
}

const char *stm32_update_step_str(int s)
{
	static const char *const names[] = {
		[UPD_STEP_NONE]		= "-",
		[UPD_STEP_SUSPEND]	= "suspend",
		[UPD_STEP_ENTER]	= "enter",
		[UPD_STEP_GET]		= "get",
		[UPD_STEP_ERASE]	= "erase",
		[UPD_STEP_WRITE]	= "write",
		[UPD_STEP_VERIFY]	= "verify",
		[UPD_STEP_RUN]		= "run",
	};

	return s >= 0 && s < (int)(sizeof(names) / sizeof(names[0])) ? names[s] : "?";
}
