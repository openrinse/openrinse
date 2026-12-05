#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "lwip/sockets.h"

#include "auth.h"
#include "portal.h"
#include "web.h"
#include "wifi.h"

static const char *TAG = "portal";

#define SCAN_MAX		16
#define BODY_MAX		640
#define FIELD_ENC(n)		((n) * 3 + 1)	// percent-encoded, NUL
#define HOST_MAX		64

static const char page_head[] =
	"<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
	"<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><title>openrinse setup</title><style>"
	"body{font-family:sans-serif;margin:1em auto;max-width:28em;padding:0 1em}"
	"label{display:block;margin-top:1em}"
	"input,select,button{display:block;width:100%;padding:.5em;margin-top:.3em;box-sizing:border-box;font-size:1em}"
	"</style></head><body><h1>Wi-Fi setup</h1><p>Device ";

static const char page_form[] =
	"</p><form method=\"post\" action=\"/setup\">"
	"<label>Networks<select id=\"list\"><option value=\"\">-</option></select></label>"
	"<button type=\"button\" id=\"scan\">Scan</button>"
	"<label>SSID<input name=\"ssid\" id=\"ssid\" maxlength=\"32\" required></label>"
	"<label>Wi-Fi password<input name=\"pass\" type=\"password\" maxlength=\"63\"></label>";

static const char page_webpass[] =
	"<label>Web password, optional, 8 to 63 characters"
	"<input name=\"webpass\" type=\"password\" minlength=\"8\" maxlength=\"63\"></label>";

static const char page_tail[] =
	"<button>Save</button></form><script>"
	"var l=document.getElementById('list'),b=document.getElementById('scan');"
	"l.onchange=function(){if(l.value)document.getElementById('ssid').value=l.value};"
	"b.onclick=function(){b.disabled=true;b.textContent='Scanning';"
	"fetch('/setup/scan').then(function(r){if(!r.ok)throw 0;return r.json()}).then(function(a){l.length=1;"
	"a.forEach(function(n){l.add(new Option(n.ssid+' ('+n.rssi+' dBm'+(n.open?', open':'')+')',n.ssid))});"
	"b.textContent='Scan ('+a.length+')';b.disabled=false})"
	".catch(function(){b.textContent='Scan failed, retry';b.disabled=false})};"
	"</script></body></html>";

static const char page_end[] = "<p><a href=\"/setup\">Back</a></p></body></html>";

struct setup_form {
	char body[BODY_MAX + 1];
	char ssid[FIELD_ENC(WIFI_SSID_MAX)];
	char pass[FIELD_ENC(WIFI_PASS_MAX)];
	char webpass[FIELD_ENC(AUTH_PASS_MAX)];
};

// ---- request origin ----

static uint32_t local_ip4(int fd)
{
	struct sockaddr_storage ss;
	socklen_t n = sizeof(ss);
	const struct sockaddr_in6 *s6 = (const struct sockaddr_in6 *)&ss;
	static const uint8_t v4mapped[12] = { [10] = 0xff, [11] = 0xff };
	uint32_t ip = 0;

	if (getsockname(fd, (struct sockaddr *)&ss, &n))
		return 0;
	if (ss.ss_family == AF_INET)
		ip = ((const struct sockaddr_in *)&ss)->sin_addr.s_addr;
	else if (ss.ss_family == AF_INET6 && !memcmp(s6->sin6_addr.s6_addr, v4mapped, sizeof(v4mapped)))
		memcpy(&ip, &s6->sin6_addr.s6_addr[12], sizeof(ip));
	return ip;
}

static bool from_ap(httpd_req_t *req)
{
	uint32_t ap = wifi_ap_ip_addr();

	return ap && local_ip4(httpd_req_to_sockfd(req)) == ap;
}

// Setup access point clients need no password; station side requests do once one is set
static bool allowed(httpd_req_t *req)
{
	if (from_ap(req) || web_authorised(req))
		return true;
	httpd_resp_set_status(req, "401 Unauthorized");
	httpd_resp_set_hdr(req, "WWW-Authenticate", "Basic realm=\"openrinse\"");
	httpd_resp_sendstr(req, "authorisation required\n");
	return false;
}

// ---- pages ----

static esp_err_t send_parts(httpd_req_t *req, const char *const *parts, int n)
{
	httpd_resp_set_type(req, "text/html");
	httpd_resp_set_hdr(req, "Cache-Control", "no-store");
	for (int i = 0; i < n; i++)
		if (parts[i] && httpd_resp_sendstr_chunk(req, parts[i]) != ESP_OK)
			return ESP_FAIL;
	return httpd_resp_sendstr_chunk(req, NULL);
}

static esp_err_t setup_get(httpd_req_t *req)
{
	const char *parts[] = { page_head, wifi_hostname(), page_form, auth_is_set() ? NULL : page_webpass, page_tail };

	if (!allowed(req))
		return ESP_OK;
	return send_parts(req, parts, sizeof(parts) / sizeof(parts[0]));
}

static void json_escape(char *out, size_t len, const char *s)
{
	size_t n = 0;

	for (; *s && n + 7 < len; s++) {
		unsigned char c = *s;

		if (c < 0x20)
			n += snprintf(out + n, len - n, "\\u%04x", c);
		else if (c == '"' || c == '\\')
			n += snprintf(out + n, len - n, "\\%c", c);
		else
			out[n++] = c;
	}
	out[n] = 0;
}

static esp_err_t scan_get(httpd_req_t *req)
{
	struct wifi_scan_ap *aps;
	char esc[WIFI_SSID_MAX * 6 + 1], item[sizeof(esc) + 48];
	int n;

	if (!allowed(req))
		return ESP_OK;
	aps = calloc(SCAN_MAX, sizeof(*aps));
	n = aps ? wifi_scan(aps, SCAN_MAX) : -1;
	if (n < 0) {
		free(aps);
		return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "scan failed");
	}
	httpd_resp_set_type(req, "application/json");
	httpd_resp_set_hdr(req, "Cache-Control", "no-store");
	httpd_resp_sendstr_chunk(req, "[");
	for (int i = 0; i < n; i++) {
		json_escape(esc, sizeof(esc), aps[i].ssid);
		snprintf(item, sizeof(item), "%s{\"ssid\":\"%s\",\"rssi\":%d,\"open\":%s}", i ? "," : "", esc,
			 aps[i].rssi, aps[i].open ? "true" : "false");
		httpd_resp_sendstr_chunk(req, item);
	}
	free(aps);
	httpd_resp_sendstr_chunk(req, "]");
	return httpd_resp_sendstr_chunk(req, NULL);
}

static int hex(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	c |= 0x20;
	return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

// application/x-www-form-urlencoded, in place
static void url_decode(char *s)
{
	char *o = s;

	for (; *s; s++) {
		int h, l;

		if (*s == '+') {
			*o++ = ' ';
		} else if (*s == '%' && (h = hex(s[1])) >= 0 && (l = hex(s[2])) >= 0) {
			*o++ = h << 4 | l;
			s += 2;
		} else {
			*o++ = *s;
		}
	}
	*o = 0;
}

static bool field(const char *body, const char *key, char *val, size_t len)
{
	esp_err_t err = httpd_query_key_value(body, key, val, len);

	if (err == ESP_ERR_NOT_FOUND) {
		val[0] = 0;
		return true;
	}
	if (err != ESP_OK)
		return false;
	url_decode(val);
	return true;
}

static const char *form_check(struct setup_form *f, bool offer_webpass)
{
	size_t n;

	if (!field(f->body, "ssid", f->ssid, sizeof(f->ssid)) || !field(f->body, "pass", f->pass, sizeof(f->pass)) ||
	    !field(f->body, "webpass", f->webpass, sizeof(f->webpass)))
		return "field too long";
	n = strlen(f->ssid);
	if (n < 1 || n > WIFI_SSID_MAX)
		return "SSID: 1 to 32 characters";
	if (!wifi_pass_valid(f->pass))
		return "Wi-Fi password: empty or 8 to 63 characters";
	n = strlen(f->webpass);
	if (offer_webpass && n && (n < AUTH_PASS_MIN || n > AUTH_PASS_MAX))
		return "web password: 8 to 63 characters";
	return NULL;
}

static esp_err_t send_saved(httpd_req_t *req, const char *webpass_res)
{
	const char *parts[] = {
		page_head, wifi_hostname(),
		"</p><p>Saved. The device connects to the network. The setup access point closes once connected, "
		"at most after 5 minutes.</p><p>Address after connecting: http://",
		wifi_hostname(), ".local</p>", webpass_res, page_end,
	};

	return send_parts(req, parts, sizeof(parts) / sizeof(parts[0]));
}

// The form post is not covered by the JSON type check of the API: a cross-site post carries a foreign Origin.
// Requests without Origin (non-browser clients) pass.
static bool same_origin(httpd_req_t *req)
{
	char origin[HOST_MAX + 8], host[HOST_MAX];

	if (!httpd_req_get_hdr_value_len(req, "Origin"))
		return true;
	return httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof(origin)) == ESP_OK &&
	       httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) == ESP_OK &&
	       !strncmp(origin, "http://", 7) && !strcmp(origin + 7, host);
}

static esp_err_t setup_post(httpd_req_t *req)
{
	bool offer_webpass = !auth_is_set(), ap = from_ap(req);
	const char *webpass_res = NULL, *err;
	struct setup_form *f;

	if (!allowed(req))
		return ESP_OK;
	if (!same_origin(req))
		return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "cross-site request");
	if (req->content_len > BODY_MAX)
		return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "request too long");
	f = calloc(1, sizeof(*f));
	if (!f)
		return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
	if (!web_recv(req, f->body, req->content_len)) {
		free(f);
		return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "request incomplete");
	}
	err = form_check(f, offer_webpass);
	if (!err && offer_webpass && f->webpass[0])
		webpass_res = auth_set(f->webpass) ? "<p>Web password set.</p>" : "<p>Web password not stored.</p>";
	if (!err && !wifi_credentials_set(f->ssid, f->pass, ap ? WIFI_CRED_AP : WIFI_CRED_STATION))
		err = "Wi-Fi settings not stored";
	memset(f, 0, sizeof(*f));
	free(f);
	if (err)
		return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, err);
	ESP_LOGI(TAG, "credentials saved from %s", ap ? "access point" : "station");
	return send_saved(req, webpass_res);
}

// ---- captive detection ----

static esp_err_t redirect_or_404(httpd_req_t *req)
{
	if (!from_ap(req))
		return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, NULL);
	httpd_resp_set_status(req, "302 Found");
	httpd_resp_set_hdr(req, "Location", WIFI_SETUP_URL);
	httpd_resp_set_hdr(req, "Cache-Control", "no-store");
	return httpd_resp_send(req, NULL, 0);
}

static esp_err_t not_found(httpd_req_t *req, httpd_err_code_t code)
{
	return redirect_or_404(req);
}

void portal_register(void)
{
	static const char *const probes[] = {
		"/generate_204", "/hotspot-detect.html", "/connecttest.txt", "/ncsi.txt",
	};

	web_register("/setup", HTTP_GET, setup_get, 0);
	web_register("/setup", HTTP_POST, setup_post, 0);
	web_register("/setup/scan", HTTP_GET, scan_get, 0);
	for (size_t i = 0; i < sizeof(probes) / sizeof(probes[0]); i++)
		web_register(probes[i], HTTP_GET, redirect_or_404, 0);
	httpd_register_err_handler(web_server(), HTTPD_404_NOT_FOUND, not_found);
}
