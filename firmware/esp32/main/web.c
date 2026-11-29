// HTTP server: OTA upload; devtools handlers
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

static const char *TAG = "web";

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

struct route {
	web_handler_t handler;
	bool auth;
};

static struct route routes[WEB_ROUTES_MAX];
static unsigned route_count;

// Placeholder until access control (M3): every request passes
bool web_authorised(httpd_req_t *req)
{
	return true;
}

static esp_err_t dispatch(httpd_req_t *req)
{
	const struct route *r = req->user_ctx;

	if (r->auth && !web_authorised(req)) {
		httpd_resp_set_status(req, "401 Unauthorized");
		httpd_resp_set_hdr(req, "WWW-Authenticate", "Basic realm=\"openrinse\"");
		return httpd_resp_sendstr(req, "authorisation required\n");
	}
	return r->handler(req);
}

void web_register(const char *uri, httpd_method_t method, web_handler_t handler, bool auth)
{
	httpd_uri_t u = { .uri = uri, .method = method, .handler = dispatch };
	struct route *r;

	if (route_count == WEB_ROUTES_MAX) {
		ESP_LOGE(TAG, "route table full: %s", uri);
		return;
	}
	r = &routes[route_count++];
	r->handler = handler;
	r->auth = auth;
	u.user_ctx = r;
	if (httpd_register_uri_handler(srv, &u) != ESP_OK)
		ESP_LOGE(TAG, "register %s failed", uri);
}

httpd_handle_t web_server(void)
{
	return srv;
}

void web_start(void)
{
	httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();

	cfg.recv_wait_timeout = 10;
	cfg.core_id = CORE_NET;
	cfg.task_priority = PRIO_NET;
	cfg.max_uri_handlers = WEB_ROUTES_MAX;
	cfg.uri_match_fn = httpd_uri_match_wildcard;
	ESP_ERROR_CHECK(httpd_start(&srv, &cfg));
	web_register("/ota", HTTP_POST, ota_post, true);
#ifdef CONFIG_OPENRINSE_DEVTOOLS
	devtools_http_register();
#endif
}
