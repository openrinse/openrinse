// HTTP server: route table, Basic auth; API and update handlers
#include <string.h>
#include <strings.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "lwip/sockets.h"
#include "mbedtls/base64.h"
#include "mbedtls/platform_util.h"
#include "psa/crypto.h"

#include "api.h"
#include "auth.h"
#include "board.h"
#include "commands.h"
#include "update.h"
#include "web.h"

static const char *TAG = "web";

#define RECV_TIMEOUTS_MAX	3
#define AUTH_HDR_MAX		160	// "Basic " and base64 of user:password; longer headers are refused
#define AUTH_DEC_MAX		120
#define HDR_HASH_LEN		32
#define WEB_STACK		6144	// PBKDF2 (PSA key derivation and MAC contexts) and cJSON on the httpd task
#define WEB_SOCKETS		5	// browsers open several connections; LRU purge closes the oldest

static httpd_handle_t srv;
static portMUX_TYPE cache_lock = portMUX_INITIALIZER_UNLOCKED;
static struct {
	bool valid;
	uint32_t seq;
	uint8_t hash[HDR_HASH_LEN];
} cache;

struct route {
	web_handler_t handler;
	unsigned flags;
};

static struct route routes[WEB_ROUTES_MAX];
static unsigned route_count;

// IPv4 of the peer, also from an IPv4-mapped IPv6 address; 0 if unknown
static uint32_t peer_ip(httpd_req_t *req)
{
	struct sockaddr_storage a;
	socklen_t len = sizeof(a);
	uint32_t ip = 0;

	if (getpeername(httpd_req_to_sockfd(req), (struct sockaddr *)&a, &len))
		return 0;
	if (a.ss_family == AF_INET)
		ip = ((struct sockaddr_in *)&a)->sin_addr.s_addr;
#if LWIP_IPV6
	else if (a.ss_family == AF_INET6)
		memcpy(&ip, &((struct sockaddr_in6 *)&a)->sin6_addr.s6_addr[12], sizeof(ip));
#endif
	return ip;
}

// Password part of a Basic credential, in buf; NULL if malformed
static const char *basic_password(const char *hdr, char *buf, size_t len)
{
	size_t n;
	char *colon;

	if (strncasecmp(hdr, "Basic ", 6))
		return NULL;
	hdr += 6;
	if (mbedtls_base64_decode((unsigned char *)buf, len - 1, &n, (const unsigned char *)hdr, strlen(hdr)))
		return NULL;
	buf[n] = 0;
	colon = memchr(buf, ':', n);
	return colon && strlen(buf) == n ? colon + 1 : NULL;
}

static bool cache_hit(const uint8_t *hash, uint32_t seq)
{
	bool hit;

	taskENTER_CRITICAL(&cache_lock);
	hit = cache.valid && cache.seq == seq && !memcmp(cache.hash, hash, HDR_HASH_LEN);
	taskEXIT_CRITICAL(&cache_lock);
	return hit;
}

static void cache_store(const uint8_t *hash, uint32_t seq)
{
	taskENTER_CRITICAL(&cache_lock);
	memcpy(cache.hash, hash, HDR_HASH_LEN);
	cache.seq = seq;
	cache.valid = true;
	taskEXIT_CRITICAL(&cache_lock);
}

static bool credential_ok(const char *hdr, uint32_t seq)
{
	uint8_t hash[HDR_HASH_LEN];
	char dec[AUTH_DEC_MAX];
	const char *pass;
	size_t n;
	bool ok;

	if (psa_hash_compute(PSA_ALG_SHA_256, (const uint8_t *)hdr, strlen(hdr), hash, sizeof(hash), &n) != PSA_SUCCESS)
		return false;
	if (cache_hit(hash, seq))
		return true;
	pass = basic_password(hdr, dec, sizeof(dec));
	ok = pass && auth_check(pass);
	mbedtls_platform_zeroize(dec, sizeof(dec));
	if (ok)
		cache_store(hash, seq);
	return ok;
}

bool web_authorised(httpd_req_t *req)
{
	uint32_t seq = auth_seq();
	char hdr[AUTH_HDR_MAX];
	size_t n;
	bool ok;

	if (!auth_is_set())
		return true;
	n = httpd_req_get_hdr_value_len(req, "Authorization");
	if (!n)
		return false;
	ok = n < sizeof(hdr) && httpd_req_get_hdr_value_str(req, "Authorization", hdr, sizeof(hdr)) == ESP_OK &&
	     credential_ok(hdr, seq);
	mbedtls_platform_zeroize(hdr, sizeof(hdr));
	if (!ok)
		auth_failed(CMD_SRC_WEB, peer_ip(req));
	return ok;
}

bool web_recv(httpd_req_t *req, char *buf, int len)
{
	int got = 0, timeouts = 0;

	while (got < len) {
		int n = httpd_req_recv(req, buf + got, len - got);

		if (n == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < RECV_TIMEOUTS_MAX)
			continue;
		if (n <= 0)
			return false;
		got += n;
	}
	return true;
}

// Cross-site form posts cannot set this type without a CORS preflight, which is not answered
static bool json_type(httpd_req_t *req)
{
	char t[32] = "";

	return httpd_req_get_hdr_value_str(req, "Content-Type", t, sizeof(t)) != ESP_ERR_NOT_FOUND &&
	       !strncmp(t, "application/json", 16);
}

static esp_err_t dispatch(httpd_req_t *req)
{
	const struct route *r = req->user_ctx;

	httpd_resp_set_hdr(req, "X-Frame-Options", "DENY");
	httpd_resp_set_hdr(req, "Content-Security-Policy", "frame-ancestors 'none'");
	httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
	if ((r->flags & WEB_AUTH) && !web_authorised(req)) {
		httpd_resp_set_status(req, "401 Unauthorized");
		httpd_resp_set_hdr(req, "WWW-Authenticate", "Basic realm=\"openrinse\"");
		return httpd_resp_sendstr(req, "authorisation required\n");
	}
	if ((r->flags & WEB_JSON) && !json_type(req))
		return api_send_error(req, "415 Unsupported Media Type", "Content-Type application/json required");
	return r->handler(req);
}

void web_register(const char *uri, httpd_method_t method, web_handler_t handler, unsigned flags)
{
	httpd_uri_t u = { .uri = uri, .method = method, .handler = dispatch };
	struct route *r;

	if (route_count == WEB_ROUTES_MAX) {
		ESP_LOGE(TAG, "route table full: %s", uri);
		return;
	}
	r = &routes[route_count++];
	r->handler = handler;
	r->flags = flags;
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
	cfg.stack_size = WEB_STACK;
	cfg.max_open_sockets = WEB_SOCKETS;
	cfg.lru_purge_enable = true;
	ESP_ERROR_CHECK(httpd_start(&srv, &cfg));
	update_register();
	api_register();
}
