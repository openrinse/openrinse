// HTTP server: OTA upload; devtools handlers
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "app.h"
#include "board.h"
#include "devtools.h"
#include "evlog.h"
#include "stm32_update.h"
#include "web.h"

#define RECV_TIMEOUTS_MAX	3	// consecutive httpd receive timeouts (recv_wait_timeout each) before abort

static httpd_handle_t srv;

// ---- OTA over HTTP ----

static esp_err_t ota_post(httpd_req_t *req)
{
	const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
	esp_ota_handle_t h;
	struct app_state a;
	const struct linkm_snapshot *s = &a.link;
	char buf[1024];
	int left = req->content_len, timeouts = 0;

	app_get(&a);
	if (stm32_update_busy())
		return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "STM32 update running");
	if (s->status_valid && s->st.state != LINK_ST_IDLE)
		return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "cycle running");
	if (!part || esp_ota_begin(part, OTA_WITH_SEQUENTIAL_WRITES, &h) != ESP_OK)
		return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "ota begin");
	while (left > 0) {
		int n = httpd_req_recv(req, buf, left < (int)sizeof(buf) ? left : (int)sizeof(buf));

		if (n == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < RECV_TIMEOUTS_MAX)
			continue;
		timeouts = 0;
		if (n <= 0 || esp_ota_write(h, buf, n) != ESP_OK) {
			esp_ota_abort(h);
			evlog_esp(EV_OTA_FAIL, req->content_len - left, 0);
			return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "ota write");
		}
		left -= n;
	}
	if (esp_ota_end(h) != ESP_OK || esp_ota_set_boot_partition(part) != ESP_OK) {
		evlog_esp(EV_OTA_FAIL, req->content_len, 1);
		return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "ota end");
	}
	evlog_esp(EV_OTA_WRITTEN, req->content_len, 0);
	httpd_resp_sendstr(req, "OK, rebooting\n");
	vTaskDelay(pdMS_TO_TICKS(500));
	esp_restart();
	return ESP_OK;
}

void web_start(void)
{
	httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
	httpd_uri_t ota = { .uri = "/ota", .method = HTTP_POST, .handler = ota_post };

	cfg.recv_wait_timeout = 10;
	cfg.core_id = CORE_NET;
	cfg.task_priority = PRIO_NET;
	ESP_ERROR_CHECK(httpd_start(&srv, &cfg));
	httpd_register_uri_handler(srv, &ota);
#ifdef CONFIG_OPENRINSE_DEVTOOLS
	devtools_http_register(srv);
#endif
}
