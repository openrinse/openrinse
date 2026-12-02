// ESP32 SPI flash through the ROM driver (SPI1), as the esptool flasher stub: no IDF flash driver in a pure RAM
// app. Streams: docs/installer.md, section stubby, Flash streams.
#include <string.h>

#include "esp32/rom/spi_flash.h"
#include "esp_rom_efuse.h"
#include "esp_rom_md5.h"
#include "esp_timer.h"
#include "miniz.h"
#include "soc/soc.h"
#include "soc/spi_reg.h"

#include "display.h"
#include "flash.h"
#include "link.h"
#include "proto.h"

#define SECTOR			0x1000u
#define BLOCK			0x10000u
#define PAGE			0x100u
#define STATUS_MASK		0xffffu
#define CLK_DIV			4		// 80 MHz APB / 4 = 20 MHz: plain read (0x03), no dummy cycles
#define SIZE_ID_MIN		0x14		// 1 MB
#define SIZE_ID_MAX		0x18		// 16 MB: 3-byte addresses in the ROM driver
#define RDID_TIMEOUT_US		100000

#define READ_WINDOW_MAX		64
#define ACK_TIMEOUT_US		5000000
#define DATA_TIMEOUT_US		10000000
#define IDLE_ACK_US		500000
#define ACK_RESEND		0x01

struct bar {
	uint8_t from, to;
};

static uint32_t flash_id, flash_size;
static uint32_t sector[SECTOR / 4];

static struct {
	bool active;
	struct bar bar;
	uint32_t start, pos, end;
	uint32_t erased;		// length of the erased run ending at pos
	uint32_t digest_from;
	unsigned chunk;			// data frames of the sector at pos already sent
	uint32_t sent, acked;		// stream frames
	uint8_t window;
	int64_t acked_at;
	md5_context_t md5;
} rd;

static struct {
	bool active;
	struct bar bar;
	uint32_t start, len;
	uint32_t compressed, received;
	uint32_t written;
	uint32_t erased_to;
	size_t fill;			// bytes in dict not yet written
	bool done;			// end of the deflate stream reached
	bool gap;
	int64_t data_at;		// last accepted frame
	int64_t busy_at;		// last frame received or acknowledge sent
	tinfl_decompressor inflator;
} wr;

// tinfl output window; flash writes take 32-bit aligned data
static uint32_t dict[TINFL_LZ_DICT_SIZE / 4];

static void bar_set(const struct bar *b, uint32_t done, uint32_t total)
{
	if (b->from != PROGRESS_NONE)
		display_progress(b->from + (uint64_t)(b->to - b->from) * done / total);
}

static bool erased(const uint32_t *p, size_t bytes)
{
	const uint8_t *b = (const uint8_t *)p;
	size_t i;

	for (i = 0; i < bytes / 4; i++) {
		if (p[i] != 0xffffffff)
			return false;
	}
	for (i *= 4; i < bytes; i++) {
		if (b[i] != 0xff)
			return false;
	}
	return true;
}

static int attach(void)
{
	int64_t start;
	uint32_t id;

	if (flash_size)
		return ST_OK;
	esp_rom_spiflash_attach(esp_rom_efuse_get_flash_gpio_info(), false);
	esp_rom_spiflash_config_clk(CLK_DIV, 1);
	REG_WRITE(SPI_W0_REG(1), 0);
	REG_WRITE(SPI_CMD_REG(1), SPI_FLASH_RDID);
	start = esp_timer_get_time();
	while (REG_READ(SPI_CMD_REG(1)) & SPI_FLASH_RDID) {
		if (esp_timer_get_time() - start > RDID_TIMEOUT_US)
			return ST_FLASH;
	}
	id = REG_READ(SPI_W0_REG(1)) & 0xffffff;
	if (id == 0 || id == 0xffffff)
		return ST_FLASH;
	flash_id = id;
	if (id >> 16 < SIZE_ID_MIN || id >> 16 > SIZE_ID_MAX)
		return ST_UNSUPPORTED;
	// ROM driver convention: manufacturer in bits 23..16 (the unlock patch tests it for ISSI)
	if (esp_rom_spiflash_config_param(__builtin_bswap32(id) >> 8, 1u << (id >> 16), BLOCK, SECTOR, PAGE,
					  STATUS_MASK))
		return ST_FLASH;
	flash_size = 1u << (id >> 16);
	return ST_OK;
}

static int range(uint32_t addr, uint32_t len, uint32_t align)
{
	int st = attach();

	if (st)
		return st;
	if (!len || addr % align || len % align || addr >= flash_size || len > flash_size - addr)
		return ST_BAD_REQUEST;
	return ST_OK;
}

static int unlock(void)
{
	static bool done;

	if (!done && esp_rom_spiflash_unlock())
		return ST_FLASH;
	done = true;
	return ST_OK;
}

// Erases from *pos up to at least `to`; 64 KB blocks where one fits below `end`
static int erase_to(uint32_t *pos, uint32_t to, uint32_t end)
{
	while (*pos < to) {
		if (!(*pos % BLOCK) && end - *pos >= BLOCK) {
			if (esp_rom_spiflash_erase_block(*pos / BLOCK))
				return ST_FLASH;
			*pos += BLOCK;
		} else {
			if (esp_rom_spiflash_erase_sector(*pos / SECTOR))
				return ST_FLASH;
			*pos += SECTOR;
		}
	}
	return ST_OK;
}

static int md5_range(uint32_t addr, uint32_t len, uint8_t digest[FLASH_MD5_LEN])
{
	md5_context_t ctx;

	esp_rom_md5_init(&ctx);
	while (len) {
		uint32_t n = len < SECTOR ? len : SECTOR;

		if (esp_rom_spiflash_read(addr, sector, n))
			return ST_FLASH;
		esp_rom_md5_update(&ctx, sector, n);
		addr += n;
		len -= n;
	}
	esp_rom_md5_final(digest, &ctx);
	return ST_OK;
}

int flash_info(uint32_t *id, uint32_t *size)
{
	int st = attach();

	*id = flash_id;
	*size = flash_size;
	return st;
}

int flash_erase(uint32_t addr, uint32_t len, uint8_t bar_from, uint8_t bar_to)
{
	struct bar b = { bar_from, bar_to };
	uint32_t pos = addr;
	int st = range(addr, len, SECTOR);

	if (!st)
		st = unlock();
	while (!st && pos < addr + len) {
		st = erase_to(&pos, pos + 1, addr + len);
		bar_set(&b, pos - addr, len);
	}
	return st;
}

int flash_md5(uint32_t addr, uint32_t len, uint8_t digest[FLASH_MD5_LEN])
{
	int st = range(addr, len, 1);

	return st ? st : md5_range(addr, len, digest);
}

static void stream_send(uint8_t type, uint8_t seq, uint32_t offset, const uint8_t *p, size_t n)
{
	static uint8_t buf[PAYLOAD_MAX];

	link_put_u32(buf, offset);
	memcpy(buf + 4, p, n);
	host_send(type, seq, buf, 4 + n);
}

// ---- Read stream ----

static void read_send(uint8_t type, uint32_t offset, const uint8_t *p, size_t n)
{
	stream_send(type, rd.sent++, offset, p, n);
}

static void read_end(uint8_t st)
{
	rd.active = false;
	host_send(MSG_FLASH_END, rd.sent, &st, 1);
}

static void read_flush_erased(void)
{
	uint8_t len[4];

	if (!rd.erased)
		return;
	link_put_u32(len, rd.erased);
	read_send(MSG_FLASH_ERASED, rd.pos - rd.erased, len, sizeof(len));
	rd.erased = 0;
}

static void read_sector_done(void)
{
	uint8_t digest[4 + FLASH_MD5_LEN];

	rd.pos += SECTOR;
	rd.chunk = 0;
	bar_set(&rd.bar, rd.pos - rd.start, rd.end - rd.start);
	if (rd.pos % BLOCK && rd.pos != rd.end)
		return;
	read_flush_erased();
	link_put_u32(digest, rd.pos - rd.digest_from);
	esp_rom_md5_final(digest + 4, &rd.md5);
	read_send(MSG_FLASH_DIGEST, rd.digest_from, digest, sizeof(digest));
	esp_rom_md5_init(&rd.md5);
	rd.digest_from = rd.pos;
	if (rd.pos == rd.end)
		read_end(ST_OK);
}

static bool read_step(void)
{
	if (rd.sent - rd.acked >= rd.window) {
		if (esp_timer_get_time() - rd.acked_at > ACK_TIMEOUT_US)
			read_end(ST_TIMEOUT);
		return false;
	}
	if (!rd.chunk) {
		if (esp_rom_spiflash_read(rd.pos, sector, SECTOR)) {
			read_end(ST_FLASH);
			return false;
		}
		esp_rom_md5_update(&rd.md5, sector, SECTOR);
		if (erased(sector, SECTOR)) {
			rd.erased += SECTOR;
			read_sector_done();
			return rd.active;
		}
		read_flush_erased();
	}
	read_send(MSG_FLASH_DATA, rd.pos + rd.chunk * FLASH_DATA_MAX, (uint8_t *)sector + rd.chunk * FLASH_DATA_MAX,
		  FLASH_DATA_MAX);
	if (++rd.chunk == SECTOR / FLASH_DATA_MAX)
		read_sector_done();
	return rd.active;
}

int flash_read_begin(uint32_t addr, uint32_t len, uint8_t window, uint8_t bar_from, uint8_t bar_to)
{
	int st = range(addr, len, SECTOR);

	if (st)
		return st;
	if (window < 1 || window > READ_WINDOW_MAX)
		return ST_BAD_REQUEST;
	memset(&rd, 0, sizeof(rd));
	rd.bar = (struct bar){ bar_from, bar_to };
	rd.start = rd.pos = rd.digest_from = addr;
	rd.end = addr + len;
	rd.window = window;
	rd.acked_at = esp_timer_get_time();
	esp_rom_md5_init(&rd.md5);
	rd.active = true;
	return ST_OK;
}

// ---- Write stream ----

static void write_ack(uint8_t flags)
{
	wr.busy_at = esp_timer_get_time();
	stream_send(MSG_FLASH_ACK, 0, wr.received, &flags, 1);
}

static void write_end(uint8_t st)
{
	uint8_t p[1 + FLASH_MD5_LEN] = { st };

	wr.active = false;
	if (st == ST_OK)
		st = p[0] = md5_range(wr.start, wr.len, p + 1);
	host_send(MSG_FLASH_END, 0, p, st == ST_OK ? sizeof(p) : 1);
}

static int write_flush(void)
{
	uint8_t *data = (uint8_t *)dict;
	uint32_t addr = wr.start + wr.written;
	size_t n = wr.fill;
	int st;

	wr.fill = 0;
	if (n > wr.len - wr.written)
		return ST_DATA;
	st = erase_to(&wr.erased_to, addr + n, (wr.start + wr.len + SECTOR - 1) & ~(SECTOR - 1));
	if (st)
		return st;
	memset(data + n, 0xff, -n & 3);
	for (size_t off = 0; off < n; off += SECTOR) {
		size_t m = n - off < SECTOR ? n - off : SECTOR;

		if (erased(dict + off / 4, m))
			continue;
		if (esp_rom_spiflash_write(addr + off, dict + off / 4, (m + 3) & ~3u))
			return ST_FLASH;
	}
	wr.written += n;
	bar_set(&wr.bar, wr.written, wr.len);
	return ST_OK;
}

static int write_inflate(const uint8_t *p, size_t n)
{
	uint32_t flags = TINFL_FLAG_PARSE_ZLIB_HEADER;
	tinfl_status status;

	if (wr.received + n < wr.compressed)
		flags |= TINFL_FLAG_HAS_MORE_INPUT;
	do {
		size_t in = n, out = sizeof(dict) - wr.fill;
		int st;

		status = tinfl_decompress(&wr.inflator, p, &in, (uint8_t *)dict, (uint8_t *)dict + wr.fill, &out,
					  flags);
		p += in;
		n -= in;
		wr.fill += out;
		if (status < TINFL_STATUS_DONE)
			return ST_DATA;
		if (wr.fill == sizeof(dict) || status == TINFL_STATUS_DONE) {
			st = write_flush();
			if (st)
				return st;
		}
	} while (status == TINFL_STATUS_HAS_MORE_OUTPUT || (n && status != TINFL_STATUS_DONE));
	wr.done = status == TINFL_STATUS_DONE;
	return n ? ST_DATA : ST_OK;
}

static void write_data(const uint8_t *p, size_t n)
{
	int st;

	wr.busy_at = esp_timer_get_time();
	if (n < 4 + 1 || link_get_u32(p) != wr.received) {
		if (!wr.gap)
			write_ack(ACK_RESEND);
		wr.gap = true;
		return;
	}
	wr.gap = false;
	p += 4;
	n -= 4;
	st = wr.done || n > wr.compressed - wr.received ? ST_DATA : write_inflate(p, n);
	if (st) {
		write_end(st);
		return;
	}
	wr.received += n;
	write_ack(0);
	wr.data_at = wr.busy_at;
}

static bool write_poll(void)
{
	int64_t now = esp_timer_get_time();

	if (now - wr.data_at > DATA_TIMEOUT_US)
		write_end(ST_TIMEOUT);
	else if (now - wr.busy_at > IDLE_ACK_US)
		write_ack(ACK_RESEND);
	return false;
}

int flash_write_begin(uint32_t addr, uint32_t len, uint32_t compressed, uint8_t bar_from, uint8_t bar_to)
{
	int st = range(addr, len, 1);

	if (!st && (addr % SECTOR || !compressed))
		st = ST_BAD_REQUEST;
	if (!st)
		st = unlock();
	if (st)
		return st;
	memset(&wr, 0, sizeof(wr));
	wr.bar = (struct bar){ bar_from, bar_to };
	wr.start = wr.erased_to = addr;
	wr.len = len;
	wr.compressed = compressed;
	wr.data_at = wr.busy_at = esp_timer_get_time();
	tinfl_init(&wr.inflator);
	wr.active = true;
	return ST_OK;
}

// ---- Stream dispatch ----

void flash_stream_frame(uint8_t type, const uint8_t *p, size_t n)
{
	if (rd.active && type == MSG_FLASH_ACK && n == 4) {
		uint32_t count = link_get_u32(p);

		if (count - rd.acked <= rd.sent - rd.acked) {
			rd.acked = count;
			rd.acked_at = esp_timer_get_time();
		}
	} else if (wr.active && type == MSG_FLASH_DATA) {
		write_data(p, n);
	} else if (wr.active && type == MSG_FLASH_END) {
		write_end(wr.done && wr.received == wr.compressed && wr.written == wr.len ? ST_OK : ST_DATA);
	}
}

void flash_stream_abort(void)
{
	rd.active = false;
	wr.active = false;
}

bool flash_stream_poll(void)
{
	if (rd.active)
		return read_step();
	if (wr.active)
		return write_poll();
	return false;
}
