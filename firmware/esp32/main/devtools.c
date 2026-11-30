#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_flash.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "psa/crypto.h"

#include "board.h"
#include "cart.h"
#include "confirm.h"
#include "devtools.h"
#include "evlog.h"
#include "link_image.h"
#include "link_master.h"
#include "settings.h"
#include "stm32.h"
#include "stm32_update.h"
#include "web.h"
#include "ui/input.h"

#define PRIO_DBG		(PRIO_NET + 1)
#define STM32_IMAGE_MAX		65536
#define UPD_POLL_MS		50
#define FLASH_SECTOR		4096u
#define HTTP_CHUNK		1024
#define DUMP_CHUNK		200
#define RECV_TIMEOUTS_MAX	3

// ---- STM32 debug text: RS485 receiver on UART2, TTL link build only ----

#ifndef CONFIG_OPENRINSE_LINK_RS485

static const char *TAG = "devtools";

#define PORT_DBG		4001
#define DBG_BAUD		115200
#define DBG_UART_BUF		2048
#define DBG_RING		4096u
#define DBG_LINE_MAX		192

static uint8_t ring[DBG_RING];
static uint8_t snapshot[DBG_RING];
static uint32_t ring_total;
static portMUX_TYPE ring_lock = portMUX_INITIALIZER_UNLOCKED;
static SemaphoreHandle_t client_lock;
static int dbg_client = -1;

static void ring_put(const uint8_t *p, int n)
{
	taskENTER_CRITICAL(&ring_lock);
	for (int i = 0; i < n; i++)
		ring[ring_total++ % DBG_RING] = p[i];
	taskEXIT_CRITICAL(&ring_lock);
}

static uint32_t ring_copy(uint8_t *dst, uint32_t *total)
{
	uint32_t n, start;

	taskENTER_CRITICAL(&ring_lock);
	*total = ring_total;
	n = ring_total < DBG_RING ? ring_total : DBG_RING;
	start = ring_total - n;
	for (uint32_t i = 0; i < n; i++)
		dst[i] = ring[(start + i) % DBG_RING];
	taskEXIT_CRITICAL(&ring_lock);
	return n;
}

static void client_send(const uint8_t *p, int n)
{
	xSemaphoreTake(client_lock, portMAX_DELAY);
	if (dbg_client >= 0 && send(dbg_client, p, n, MSG_DONTWAIT) < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
		close(dbg_client);
		dbg_client = -1;
	}
	xSemaphoreGive(client_lock);
}

static bool is_sep(char c)
{
	return c == ' ' || c == ':' || c == 0;
}

static bool has_word(const char *line, const char *w)
{
	size_t n = strlen(w);

	for (const char *p = line; (p = strstr(p, w)); p++)
		if ((p == line || is_sep(p[-1])) && is_sep(p[n]))
			return true;
	return false;
}

static bool get_val(const char *line, const char *key, uint32_t *v)
{
	size_t n = strlen(key);

	for (const char *p = line; (p = strstr(p, key)); p++) {
		if ((p == line || p[-1] == ' ') && p[n] == '=') {
			*v = strtoul(p + n + 1, NULL, 10);
			return true;
		}
	}
	return false;
}

// The RS485 path corrupts the first ~11 bytes of each burst, which can hit "dose det on". A line without
// "dose " but with det= and rinse= is taken as a dose line with possibly unknown pump and direction.
static void dose_line(const char *line)
{
	struct evlog_dose d = { .pump = EVLOG_PUMP_UNKNOWN, .on = EVLOG_DOSE_ON_UNKNOWN };
	const char *at;
	uint32_t v;

	if (!strstr(line, "dose ") && !(strstr(line, " det=") && strstr(line, " rinse=")))
		return;
	if (has_word(line, "det"))
		d.pump = EVLOG_PUMP_DET;
	else if (has_word(line, "rinse"))
		d.pump = EVLOG_PUMP_RINSE;
	if (has_word(line, "on"))
		d.on = 1;
	else if (has_word(line, "off") || get_val(line, "run_ms", &v))
		d.on = 0;
	get_val(line, "t", &d.t_us);
	get_val(line, "run_ms", &d.run_ms);
	if (get_val(line, "run_edges", &v))
		d.run_edges = v;
	if (get_val(line, "n", &v))
		d.edges = v;
	if (get_val(line, "lost", &v))
		d.flags |= EVLOG_DOSE_LOST;
	if (get_val(line, "dropped", &v))
		d.flags |= EVLOG_DOSE_DROPPED;
	if (has_word(line, "cut"))
		d.flags |= EVLOG_DOSE_CUT;
	if (has_word(line, "storm"))
		d.flags |= EVLOG_DOSE_STORM;
	if (has_word(line, "run_storm"))
		d.flags |= EVLOG_DOSE_RUN_STORM;
	at = strrchr(line, '@');
	if (at)
		d.last_edge_us = strtoul(at + 1, NULL, 10);
	evlog_dose(&d);
}

static void line_put(const uint8_t *p, int n)
{
	static char line[DBG_LINE_MAX];
	static int len;

	for (int i = 0; i < n; i++) {
		if (p[i] == '\n' || p[i] == '\r') {
			line[len] = 0;
			if (len)
				dose_line(line);
			len = 0;
		} else if (len < DBG_LINE_MAX - 1) {
			line[len++] = p[i] ? p[i] : '.';
		}
	}
}

static void dbg_rx_task(void *arg)
{
	uint8_t buf[128];

	for (;;) {
		int n = uart_read_bytes(RS485_UART, buf, sizeof(buf), pdMS_TO_TICKS(20));

		if (n <= 0)
			continue;
		ring_put(buf, n);
		client_send(buf, n);
		line_put(buf, n);
	}
}

static void dbg_listen_task(void *arg)
{
	struct sockaddr_in a = {
		.sin_family = AF_INET,
		.sin_port = htons(PORT_DBG),
		.sin_addr.s_addr = htonl(INADDR_ANY),
	};
	int ls = socket(AF_INET, SOCK_STREAM, 0);
	int one = 1;

	setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	if (bind(ls, (struct sockaddr *)&a, sizeof(a)) || listen(ls, 1)) {
		ESP_LOGE(TAG, "debug port %d: %d", PORT_DBG, errno);
		vTaskDelete(NULL);
	}
	for (;;) {
		int c = accept(ls, NULL, NULL);

		if (c < 0)
			continue;
		setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
		xSemaphoreTake(client_lock, portMAX_DELAY);
		if (dbg_client >= 0)
			close(dbg_client);
		dbg_client = c;
		xSemaphoreGive(client_lock);
	}
}

// DE low: YD3082 driver off, receiver on. TX GPIO23 not assigned
static void dbg_start(void)
{
	uart_config_t cfg = {
		.baud_rate = DBG_BAUD,
		.data_bits = UART_DATA_8_BITS,
		.parity = UART_PARITY_DISABLE,
		.stop_bits = UART_STOP_BITS_1,
		.flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
		.source_clk = UART_SCLK_DEFAULT,
	};
	gpio_config_t de = {
		.pin_bit_mask = 1ULL << RS485_DE,
		.mode = GPIO_MODE_OUTPUT,
	};

	gpio_set_level(RS485_DE, 0);
	ESP_ERROR_CHECK(gpio_config(&de));
	ESP_ERROR_CHECK(uart_driver_install(RS485_UART, DBG_UART_BUF, 0, 0, NULL, 0));
	ESP_ERROR_CHECK(uart_param_config(RS485_UART, &cfg));
	ESP_ERROR_CHECK(uart_set_pin(RS485_UART, UART_PIN_NO_CHANGE, RS485_RX, UART_PIN_NO_CHANGE,
				     UART_PIN_NO_CHANGE));
	client_lock = xSemaphoreCreateMutex();
	xTaskCreatePinnedToCore(dbg_rx_task, "dbg_rx", 3072, NULL, PRIO_DBG, NULL, CORE_NET);
	xTaskCreatePinnedToCore(dbg_listen_task, "dbg_port", 3072, NULL, PRIO_NET, NULL, CORE_NET);
}

static void dbg_dump(void (*out)(const char *fmt, ...))
{
	uint32_t total, n = ring_copy(snapshot, &total);

	for (uint32_t off = 0; off < n; off += DUMP_CHUNK)
		out("%.*s", (int)(n - off < DUMP_CHUNK ? n - off : DUMP_CHUNK), snapshot + off);
	out("\nOK dbg bytes=%lu shown=%lu\n", (unsigned long)total, (unsigned long)n);
}

#else

static void dbg_start(void)
{
}

static void dbg_dump(void (*out)(const char *fmt, ...))
{
	out("ERR debug text disabled: link on RS485\n");
}

#endif

// ---- control port ----

bool devtools_cmd(int argc, char **argv, void (*out)(const char *fmt, ...))
{
	// boards without an STM32 never reach the automatic validity condition (link up)
	if (argc >= 2 && !strcmp(argv[0], "ota") && !strcmp(argv[1], "valid")) {
		out("%s\n", esp_ota_mark_app_valid_cancel_rollback() == ESP_OK ? "OK ota valid" : "ERR ota valid");
		return true;
	}
	if (argc >= 3 && !strcmp(argv[0], "cart") && !strcmp(argv[1], "count")) {
		uint8_t v = strtoul(argv[2], NULL, 10) ^ CART_COUNT_XOR;
		int res = linkm_cart_write(CART_ADDR_BLOCK, &v, 1, 1000);

		out("%s %s\n", res == LINK_RES_OK ? "OK" : "ERR", linkm_result_str(res));
		return true;
	}
	if (argc >= 3 && !strcmp(argv[0], "cart") && !strcmp(argv[1], "force")) {
		static const char *const names[] = { "none", "prime", "purge", "both" };
		static const uint8_t flags[] = { 0, LINK_START_PRIME, LINK_START_PURGE,
						 LINK_START_PRIME | LINK_START_PURGE };

		for (unsigned i = 0; i < 4; i++) {
			if (!strcmp(argv[2], names[i])) {
				cart_force_flags(flags[i]);
				out("OK next dosing start adds %s\n", names[i]);
				return true;
			}
		}
		out("ERR usage: cart force prime|purge|both|none\n");
		return true;
	}
	if (!strcmp(argv[0], "dbg")) {
		dbg_dump(out);
		return true;
	}
	if (argc >= 2 && !strcmp(argv[0], "stm32") && !strcmp(argv[1], "stall")) {
		uint8_t op = LINK_DBG_STALL;
		int res = linkm_command(LINK_DEBUG, &op, 1, 500);

		out("%s %s\n", res == LINK_RES_OK ? "OK" : "ERR", linkm_result_str(res));
		return true;
	}
	if (argc >= 2 && !strcmp(argv[0], "key")) {
		static const char *const names[] = {
			[KEY_PREV] = "prev", [KEY_NEXT] = "next", [KEY_OK] = "ok", [KEY_BACK] = "back",
		};

		for (uint8_t k = 0; k < sizeof(names) / sizeof(names[0]); k++) {
			if (names[k] && !strcmp(argv[1], names[k])) {
				input_inject(k);
				out("OK key %s\n", names[k]);
				return true;
			}
		}
		out("ERR usage: key prev|next|ok|back\n");
		return true;
	}
	if (argc >= 2 && !strcmp(argv[0], "service")) {
		static const char *const names[LINK_OUT_COUNT] = {
			[LINK_OUT_WASH_PUMP] = "wash", [LINK_OUT_DRAIN_PUMP] = "drain", [LINK_OUT_FILL_PUMP] = "fill",
			[LINK_OUT_INLET_VALVE] = "valve", [LINK_OUT_DOSE_DETERGENT] = "det",
			[LINK_OUT_DOSE_RINSE] = "rinse", [LINK_OUT_DOOR_RELEASE] = "door",
		};
		struct link_service sv = { .output = LINK_OUT_NONE };
		uint8_t p[8];
		int res;

		for (int i = 0; i < LINK_OUT_COUNT; i++)
			if (names[i] && !strcmp(argv[1], names[i]))
				sv.output = i;
		if (sv.output != LINK_OUT_NONE) {
			sv.ms = argc >= 3 ? strtoul(argv[2], NULL, 10) : 0;
		} else if (strcmp(argv[1], "stop")) {
			out("ERR usage: service wash|drain|fill|valve|det|rinse|door <ms> | service stop\n");
			return true;
		}
		res = linkm_command(LINK_SERVICE_OUTPUT, p, link_enc_service(&sv, p), 500);
		out("%s %s\n", res == LINK_RES_OK ? "OK" : "ERR", linkm_result_str(res));
		return true;
	}
	if (argc >= 2 && !strcmp(argv[0], "stm32") && !strcmp(argv[1], "run")) {
		if (stm32_update_busy()) {
			out("ERR STM32 update running\n");
		} else {
			stm32_boot0(false);
			stm32_reset();
			out("OK run\n");
		}
		return true;
	}
	return false;
}

// ---- HTTP ----

static int recv_some(httpd_req_t *req, void *buf, size_t n)
{
	int r;

	for (int timeouts = 0; timeouts < RECV_TIMEOUTS_MAX; timeouts++) {
		r = httpd_req_recv(req, buf, n);
		if (r != HTTPD_SOCK_ERR_TIMEOUT)
			break;
	}
	return r;
}

static esp_err_t reply(httpd_req_t *req, const char *status, const char *fmt, ...)
{
	char buf[160];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	httpd_resp_set_status(req, status);
	return httpd_resp_sendstr(req, buf);
}

struct stm32_upload {
	int len;
	uint8_t img[];
};

// Confirm task: the image is held until the update has finished
static void stm32_confirmed(bool confirmed, void *arg)
{
	struct stm32_upload *up = arg;
	int err = confirmed ? stm32_update_request_image(up->img, up->len) : UPD_OK;

	if (err)
		ESP_LOGW("devtools", "STM32 image refused: %s", stm32_update_err_str(err));
	while (confirmed && !err && stm32_update_busy())
		vTaskDelay(pdMS_TO_TICKS(UPD_POLL_MS));
	free(up);
}

static esp_err_t stm32_confirm(httpd_req_t *req, struct stm32_upload *up, const struct link_image_record *rec)
{
	char detail[CONFIRM_DETAIL_MAX];
	int err;

	snprintf(detail, sizeof(detail), "%u.%u.%u 0x%08lx, %d B", rec->fw_major, rec->fw_minor, rec->fw_patch,
		 (unsigned long)rec->build_id, up->len);
	err = confirm_request(CONFIRM_STM32_IMAGE, detail, stm32_confirmed, up);
	if (err) {
		free(up);
		return reply(req, "409 Conflict", "ERR %s\n", confirm_err_str(err));
	}
	return reply(req, "202 Accepted", "OK confirm on the device; result in status and log\n");
}

// POST /stm32: STM32 image with image record, written through the ROM bootloader instead of the embedded one.
// With update_confirm on the update starts after the device confirmation and the reply does not wait for it.
static esp_err_t stm32_post(httpd_req_t *req)
{
	struct link_image_record rec;
	struct stm32_upd_progress p;
	struct stm32_upload *up;
	int len = req->content_len;
	uint8_t *img;
	int err;

	if (len < (int)(LINK_IMAGE_RECORD_OFFSET + sizeof(rec)) || len > STM32_IMAGE_MAX)
		return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "size");
	up = malloc(sizeof(*up) + len);
	if (!up)
		return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory");
	up->len = len;
	img = up->img;
	for (int off = 0; off < len;) {
		int n = recv_some(req, img + off, len - off);

		if (n <= 0) {
			free(up);
			return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "receive");
		}
		off += n;
	}
	memcpy(&rec, img + LINK_IMAGE_RECORD_OFFSET, sizeof(rec));
	if (rec.magic != LINK_IMAGE_MAGIC) {
		free(up);
		return reply(req, "400 Bad Request", "ERR %s\n", stm32_update_err_str(UPD_ERR_IMAGE));
	}
	if (settings_get(SET_UPDATE_CONFIRM))
		return stm32_confirm(req, up, &rec);
	err = stm32_update_request_image(img, len);
	if (err) {
		free(up);
		return reply(req, "409 Conflict", "ERR %s\n", stm32_update_err_str(err));
	}
	while (stm32_update_busy())
		vTaskDelay(pdMS_TO_TICKS(UPD_POLL_MS));
	free(up);
	stm32_update_progress(&p);
	if (p.state != UPD_DONE)
		return reply(req, "500 Internal Server Error", "ERR step=%s error=%s verify=%s\n",
			     stm32_update_step_str(p.err_step), stm32_update_err_str(p.err),
			     p.err_step == UPD_STEP_VERIFY ? stm32_update_err_str(p.err) : "not reached");
	return reply(req, "200 OK", "OK size=%d version=%u.%u.%u build=0x%08lx%s verify=ok\n", len, rec.fw_major,
		     rec.fw_minor, rec.fw_patch, (unsigned long)rec.build_id,
		     rec.flags & LINK_IMAGE_DIRTY ? "-dirty" : "");
}

static uint32_t flash_size(void)
{
	uint32_t size = 0;

	esp_flash_get_size(NULL, &size);
	return size;
}

// POST /flash?addr=0x...: range erased in 4 KB sectors, written, read back; reply is the SHA-256 of the
// written range. Running app partition refused.
static esp_err_t flash_post(httpd_req_t *req)
{
	const esp_partition_t *run = esp_ota_get_running_partition();
	psa_hash_operation_t op = PSA_HASH_OPERATION_INIT;
	uint32_t addr, len = req->content_len;
	uint8_t buf[HTTP_CHUNK], sha[32];
	char q[32], val[16], hex[65];
	size_t sha_len;

	if (httpd_req_get_url_query_str(req, q, sizeof(q)) != ESP_OK ||
	    httpd_query_key_value(q, "addr", val, sizeof(val)) != ESP_OK)
		return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "addr");
	addr = strtoul(val, NULL, 0);
	if (addr % FLASH_SECTOR || !len || addr + len > flash_size() || addr + len < addr)
		return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "range");
	if (addr < run->address + run->size && addr + len > run->address)
		return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "overlaps running app");
	if (esp_flash_erase_region(NULL, addr, (len + FLASH_SECTOR - 1) / FLASH_SECTOR * FLASH_SECTOR) != ESP_OK)
		return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "erase");
	for (uint32_t off = 0; off < len;) {
		int n = recv_some(req, buf, len - off < sizeof(buf) ? len - off : sizeof(buf));

		if (n <= 0 || esp_flash_write(NULL, buf, addr + off, n) != ESP_OK)
			return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "write");
		off += n;
	}
	psa_crypto_init();
	psa_hash_setup(&op, PSA_ALG_SHA_256);
	for (uint32_t off = 0; off < len; off += sizeof(buf)) {
		uint32_t n = len - off < sizeof(buf) ? len - off : sizeof(buf);

		if (esp_flash_read(NULL, buf, addr + off, n) != ESP_OK) {
			psa_hash_abort(&op);
			return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "read");
		}
		psa_hash_update(&op, buf, n);
	}
	if (psa_hash_finish(&op, sha, sizeof(sha), &sha_len) != PSA_SUCCESS)
		return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "hash");
	for (int i = 0; i < 32; i++)
		sprintf(hex + 2 * i, "%02x", sha[i]);
	return httpd_resp_sendstr(req, hex);
}

static esp_err_t restart_post(httpd_req_t *req)
{
	if (stm32_update_busy())
		return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "STM32 update running");
	httpd_resp_sendstr(req, "OK, restarting\n");
	vTaskDelay(pdMS_TO_TICKS(500));
	esp_restart();
	return ESP_OK;
}

void devtools_http_register(void)
{
	web_register("/stm32", HTTP_POST, stm32_post, true);
	web_register("/flash", HTTP_POST, flash_post, true);
	web_register("/restart", HTTP_POST, restart_post, true);
}

void devtools_start(void)
{
	dbg_start();
}
