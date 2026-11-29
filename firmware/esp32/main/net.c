#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

#include "board.h"
#include "build_id.h"
#include "cart.h"
#include "config.h"
#include "cycles.h"
#include "devtools.h"
#include "evlog.h"
#include "link_master.h"
#include "net.h"
#include "secrets.h"
#include "stm32_update.h"
#include "sys.h"
#include "ui.h"
#include "wallclock.h"

static const char *TAG = "net";

#define PORT_CTRL		4000
#define CMD_TIMEOUT_MS		1000
#define LOG_DEFAULT		20
#define LOG_MAX			2000
#define CTRL_LINE_MAX		96
#define CTRL_ARGS_MAX		6
#define RECV_TIMEOUTS_MAX	3	// consecutive httpd receive timeouts (recv_wait_timeout each) before abort

static int client = -1;

static void out(const char *fmt, ...)
{
	char buf[256];
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	if (n > (int)sizeof(buf) - 1)
		n = sizeof(buf) - 1;
	if (n > 0 && client >= 0)
		send(client, buf, n, 0);
}

// ---- control commands ----

static const char *state_name(uint8_t s)
{
	static const char *const names[] = { "IDLE", "PREFILL", "RUNNING", "PAUSED", "CANCELLING" };

	return s < sizeof(names) / sizeof(names[0]) ? names[s] : "?";
}

static void print_menu(void)
{
	struct cycle_sel r;

	config_recent(&r);
	if (r.id == CYC_CUSTOM)
		out("menu recent=custom %u %u", r.minutes, r.temp_c);
	else
		out("menu recent=%s", cycle_get(r.id)->key);
	out(" fill=%s hidden_cycles=0x%03x\n", config_value_name(CONFIG_FILL, config_get(CONFIG_FILL)),
	    config_get(CONFIG_HIDDEN_CYCLES));
}

static void print_time(void)
{
	time_t now = time(NULL);
	struct tm tm;
	char ip[16];

	net_ip(ip, sizeof(ip));
	if (wallclock_local(now, &tm))
		out("time valid=1 local=%04d-%02d-%02d %02d:%02d:%02d unix=%lld wifi=%d ip=%s\n", tm.tm_year + 1900,
		    tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, (long long)now, net_wifi_up(), ip);
	else
		out("time valid=0 wifi=%d ip=%s\n", net_wifi_up(), ip);
}

static void print_status(void)
{
	struct linkm_snapshot s;
	struct stm32_upd_progress u;
	uint8_t hist[SYS_RESET_HIST_LEN];
	const struct linkm_stats *k = &s.stats;
	const struct link_status *st = &s.st;

	linkm_get(&s);
	stm32_update_progress(&u);
	sys_reset_history(hist);
	out("esp build=0x%08lx%s up=%lld heap=%lu min_heap=%lu boot=%u crash_boots=%lu safe=%d ota=%s app=%s ui=%d standby=%s log_dropped=%lu\n",
	    (unsigned long)OPENRINSE_BUILD_ID, OPENRINSE_BUILD_DIRTY ? "-dirty" : "",
	    esp_timer_get_time() / 1000000, (unsigned long)esp_get_free_heap_size(),
	    (unsigned long)esp_get_minimum_free_heap_size(), evlog_esp_boot(), (unsigned long)sys_crash_boots(),
	    sys_safe_mode(), sys_ota_state(), esp_ota_get_running_partition()->label, ui_running(),
	    ui_standby_state(), (unsigned long)evlog_dropped());
	print_time();
	out("esp reset reasons, newest first: %u %u %u %u %u %u %u %u\n", hist[0], hist[1], hist[2], hist[3],
	    hist[4], hist[5], hist[6], hist[7]);
	out("link up=%d incompatible=%d suspended=%d down_ms=%lu requests=%lu retries=%lu no_reply=%lu rx_errors=%lu losses=%lu "
	    "stm32_resets=%lu\n", s.up, s.incompatible, s.suspended, (unsigned long)s.down_ms, (unsigned long)k->requests,
	    (unsigned long)k->retries, (unsigned long)k->no_reply, (unsigned long)k->rx_errors,
	    (unsigned long)k->losses, (unsigned long)k->stm32_resets);
	if (s.status_valid)
		out("stm32 state=%s pause=%u recipe=%u(%s) phase=%u type=%u elapsed=%u/%u remaining=%u temp=%d setpoint=%u "
		    "inputs=0x%02x outputs=0x%04x fault=0x%02x flags=0x%02x log_head=%u\n",
		    state_name(st->state), st->pause_reason, st->recipe, cycle_recipe_name(st->recipe), st->phase, st->phase_type,
		    st->phase_elapsed_s, st->phase_total_s, st->remaining_s, st->temp_dc, st->setpoint_c,
		    st->inputs, st->outputs, st->fault, st->flags, st->log_head);
	print_menu();
	if (s.cmd_count)
		out("last command type=0x%02x result=%s\n", s.cmd_type, linkm_result_str(s.cmd_result));
	out("stm32 update state=%u step=%s percent=%u error=%s\n", u.state, stm32_update_step_str(u.step),
	    u.percent, u.err ? stm32_update_err_str(u.err) : "-");
}

static void print_info(void)
{
	const struct link_image_record *img = stm32_image_record();
	struct linkm_snapshot s;

	linkm_get(&s);
	if (s.info_valid)
		out("stm32 version=%u.%u.%u proto=%u build=0x%08lx reset_cause=%u boot_count=%u uptime_ms=%lu "
		    "rx_rejected=%u\n", s.info.fw_major, s.info.fw_minor, s.info.fw_patch, s.info.proto,
		    (unsigned long)s.info.build_id, s.info.reset_cause, s.info.boot_count,
		    (unsigned long)s.info.uptime_ms, s.info.rx_errors);
	else
		out("stm32 info not available\n");
	if (img)
		out("embedded version=%u.%u.%u build=0x%08lx%s size=%lu crc=0x%08lx match=%s\n", img->fw_major,
		    img->fw_minor, img->fw_patch, (unsigned long)img->build_id,
		    img->flags & LINK_IMAGE_DIRTY ? "-dirty" : "", (unsigned long)img->length,
		    (unsigned long)img->crc, !s.info_valid ? "unknown" : stm32_image_matches(&s.info) ? "yes" : "no");
	else
		out("embedded image: none or invalid\n");
}

static void print_rec(const struct evlog_rec *r, void *arg)
{
	char buf[200];

	evlog_format(r, buf, sizeof(buf));
	out("%s", buf);
}

static void link_cmd(uint8_t type, const uint8_t *p, uint8_t len)
{
	int res = linkm_command(type, p, len, CMD_TIMEOUT_MS);

	out("%s %s\n", res == LINK_RES_OK ? "OK" : "ERR", linkm_result_str(res));
}

#define START_USAGE	"start [nv|yv] | start daily|express|glass|eco|eco2|intensive|fruit|maintenance|flush [nv|yv] | " \
			"start custom <minutes> <temp> [nv|yv]"

// Decimal 0..255; -1 otherwise
static int parse_u8(const char *s)
{
	char *end;
	unsigned long v;

	if (!s)
		return -1;
	v = strtoul(s, &end, 10);
	return *s && !*end && v <= 255 ? (int)v : -1;
}

static bool is_fill(const char *arg)
{
	return !strcmp(arg, "nv") || !strcmp(arg, "yv");
}

static void cmd_start(int argc, char **argv)
{
	struct cycle_sel sel;
	struct cart_start cs;
	enum cart_res res;
	uint8_t fill = config_get(CONFIG_FILL);
	int id, next = 1;

	config_recent(&sel);
	id = sel.id;
	if (argc >= 2 && !is_fill(argv[1])) {
		id = cycle_find(argv[1]);
		next = 2;
		if (id == CYC_CUSTOM) {
			int min = parse_u8(argv[2]), temp = parse_u8(argv[3]);

			if (min < 0 || temp < 0 || !custom_valid((uint8_t)min, (uint8_t)temp)) {
				out("ERR custom: minutes 15 20 25 30 40 50 60 70 80 100 120, temp 30 40 50 60 70\n");
				return;
			}
			sel.minutes = (uint8_t)min;
			sel.temp_c = (uint8_t)temp;
			next = 4;
		}
	}
	if (argc > next && is_fill(argv[next]))
		fill = !strcmp(argv[next], "yv") ? LINK_FILL_YV : LINK_FILL_NV;
	else if (argc > next)
		id = -1;
	if (id < 0 || argc > next + 1) {
		out("ERR usage: " START_USAGE "\n");
		return;
	}
	sel.id = (uint8_t)id;
	if (!config_get(CONFIG_REMOTE_START)) {
		evlog_esp(EV_REMOTE_REFUSED, sel.id, 0);
		out("ERR remote start disabled: enable with config remote_start on or in device settings\n");
		return;
	}
	res = cart_start(&sel, fill, &cs);
	if (res != CART_OK) {
		out("ERR cassette: %s\n", cart_res_str(res));
		return;
	}
	out("cycle %s duration=%u s max_temp=%u fill=%s\n", cycle_get(sel.id)->name, cycle_duration_s(&sel),
	    cycle_max_temp(&sel), config_value_name(CONFIG_FILL, fill));
	out("cart use=%s count=%u dosing=%s prime=%d purge=%d\n", cart_use_str(cs.use), cs.ci.count,
	    cs.dosing ? "on" : "off", !!(cs.flags & LINK_START_PRIME), !!(cs.flags & LINK_START_PURGE));
	out("%s %s\n", cs.link_res == LINK_RES_OK ? "OK" : "ERR", linkm_result_str(cs.link_res));
}

static void print_cart(const struct cart_info *ci)
{
	char full[4] = "?";

	if (!ci->present) {
		out("cart present=0\n");
		return;
	}
	if (ci->full)
		snprintf(full, sizeof(full), "%u", ci->full);
	out("cart present=1 type=%s count=%u full=%s guid=%s\n", ci->name[0] ? ci->name : "-", ci->count, full,
	    ci->guid[0] ? ci->guid : "-");
	out("cart 0x%02x:", CART_ADDR_BLOCK);
	for (int i = 0; i < CART_BLOCK_LEN; i++)
		out(" %02x", ci->block[i]);
	out("\n");
}

static void cmd_cart(const char *arg)
{
	struct cart_info ci;
	enum cart_res res;

	if (!arg) {
		res = cart_read(&ci);
		if (res == CART_OK)
			print_cart(&ci);
	} else if (!strcmp(arg, "refill")) {
		res = cart_refill(&ci, CONFIG_SRC_NETWORK);
		if (res == CART_OK)
			out("count=%u\n", ci.count);
	} else {
		out("ERR usage: cart [refill]\n");
		return;
	}
	if (res == CART_OK)
		out("OK cart\n");
	else
		out("ERR %s\n", cart_res_str(res));
}

static void cmd_stm32(const char *arg)
{
	int err;

	if (arg && !strcmp(arg, "info")) {
		print_info();
	} else if (arg && !strcmp(arg, "update")) {
		err = stm32_update_request(true);
		if (err)
			out("ERR %s\n", stm32_update_err_str(err));
		else
			out("OK update started, progress in status\n");
	} else {
		out("ERR usage: stm32 info|update\n");
	}
}

#define CONFIG_USAGE	"remote_start|dose_without_cassette on|off | fill nv|yv | standby_s 0..86400 | " \
			"hidden_cycles <mask> | cycle <name> on|off | tz <POSIX TZ> | ntp dhcp|<server>"

static void print_config(void)
{
	for (int k = 0; k < CONFIG_COUNT; k++) {
		if (config_max(k) == 1)
			out("%s=%s\n", config_name(k), config_value_name(k, config_get(k)));
		else
			out("%s=%u\n", config_name(k), config_get(k));
	}
	for (int k = 0; k < CONFIG_STR_COUNT; k++)
		out("%s=%s\n", config_str_name(k), config_str(k));
	out("visible_cycles=");
	for (int i = 0, n = 0; i < CYC_COUNT; i++)
		if (config_cycle_visible(i))
			out("%s%s", n++ ? "," : "", cycle_get(i)->key);
	out("\nOK config\n");
}

static void cmd_config_cycle(const char *name, const char *val)
{
	int id = name ? cycle_find(name) : -1;
	unsigned mask = config_get(CONFIG_HIDDEN_CYCLES);

	if (id < 0 || !val || (strcmp(val, "on") && strcmp(val, "off"))) {
		out("ERR usage: config [" CONFIG_USAGE "]\n");
		return;
	}
	if (!strcmp(val, "on"))
		mask &= ~(1u << id);
	else
		mask |= 1u << id;
	if (mask > config_max(CONFIG_HIDDEN_CYCLES))
		out("ERR at least one cycle must stay visible\n");
	else if (config_set(CONFIG_HIDDEN_CYCLES, mask, CONFIG_SRC_NETWORK) != ESP_OK)
		out("ERR not stored\n");
	else
		out("OK cycle %s=%s\n", name, val);
}

static void cmd_config(int argc, char **argv)
{
	const char *key = argv[1], *val = argv[2];
	unsigned v;
	char *end;
	int k;

	if (!key) {
		print_config();
		return;
	}
	if (!strcmp(key, "cycle")) {
		cmd_config_cycle(argv[2], argv[3]);
		return;
	}
	if (!strcmp(key, "tz")) {
		if (!val || !wallclock_tz_valid(val))
			goto usage;
		if (config_set_str(CONFIG_TZ, val) != ESP_OK) {
			out("ERR not stored\n");
			return;
		}
		wallclock_tz_apply(val);
		out("OK tz=%s\n", val);
		return;
	}
	if (!strcmp(key, "ntp")) {
		const char *server = val && strcmp(val, "dhcp") ? val : "";

		if (!val || !wallclock_server_valid(server))
			goto usage;
		if (config_set_str(CONFIG_NTP, server) != ESP_OK) {
			out("ERR not stored\n");
			return;
		}
		out("OK ntp=%s, applied after reboot\n", server[0] ? server : "dhcp");
		return;
	}
	for (k = 0; k < CONFIG_COUNT && strcmp(key, config_name(k)); k++)
		;
	if (k == CONFIG_COUNT || !val)
		goto usage;
	if (config_max(k) == 1) {
		if (!strcmp(val, config_value_name(k, 1)))
			v = 1;
		else if (!strcmp(val, config_value_name(k, 0)))
			v = 0;
		else
			goto usage;
	} else {
		v = strtoul(val, &end, 0);
		if (*end || end == val || v > config_max(k))
			goto usage;
	}
	if (config_set(k, v, CONFIG_SRC_NETWORK) != ESP_OK)
		out("ERR not stored\n");
	else
		out("OK %s=%s\n", key, val);
	return;
usage:
	out("ERR usage: config [" CONFIG_USAGE "]\n");
}

static void cmd(char *line)
{
	char *argv[CTRL_ARGS_MAX] = { NULL };
	char *save;
	int argc = 0;

	for (char *t = strtok_r(line, " \t", &save); t; t = strtok_r(NULL, " \t", &save)) {
		if (argc == CTRL_ARGS_MAX) {
			out("ERR too many arguments\n");
			return;
		}
		argv[argc++] = t;
	}
	if (!argc)
		return;
#ifdef CONFIG_OPENRINSE_DEVTOOLS
	if (devtools_cmd(argc, argv, out))
		return;
#endif

	if (!strcmp(argv[0], "status")) {
		print_status();
	} else if (!strcmp(argv[0], "log")) {
		int n = argv[1] ? atoi(argv[1]) : LOG_DEFAULT;

		evlog_each_latest(n > 0 && n <= LOG_MAX ? n : LOG_DEFAULT, print_rec, NULL);
		out("OK log\n");
	} else if (!strcmp(argv[0], "start")) {
		cmd_start(argc, argv);
	} else if (!strcmp(argv[0], "pause")) {
		link_cmd(LINK_PAUSE, NULL, 0);
	} else if (!strcmp(argv[0], "resume")) {
		link_cmd(LINK_RESUME, NULL, 0);
	} else if (!strcmp(argv[0], "cancel")) {
		link_cmd(LINK_CANCEL, NULL, 0);
	} else if (!strcmp(argv[0], "stm32")) {
		cmd_stm32(argv[1]);
	} else if (!strcmp(argv[0], "cart")) {
		cmd_cart(argv[1]);
	} else if (!strcmp(argv[0], "config")) {
		cmd_config(argc, argv);
	} else if (!strcmp(argv[0], "ui")) {
		char buf[160];

		ui_status(buf, sizeof(buf));
		out("%s", buf);
	} else if (!strcmp(argv[0], "standby")) {
		out("%s\n", ui_standby() ? "OK standby" : "ERR not on an idle screen or UI not running");
	} else if (!strcmp(argv[0], "led") && argc >= 2) {
		// led auto|<rgb 0..7> [brightness 0..255] [fade_ms]
		struct link_led l = {
			.mode = strcmp(argv[1], "auto") ? LINK_LED_FIXED : LINK_LED_AUTO,
			.rgb = strcmp(argv[1], "auto") ? (uint8_t)atoi(argv[1]) : 0,
			.brightness = argc >= 3 ? (uint8_t)atoi(argv[2]) : 255,
			.fade_ms = argc >= 4 ? (uint16_t)atoi(argv[3]) : 0,
		};
		uint8_t p[LINK_LED_LEN];

		link_cmd(LINK_LED, p, link_enc_led_ext(&l, p));
	} else if (!strcmp(argv[0], "pattern")) {
		bool on = !argv[1] || strcmp(argv[1], "off");

		out("%s\n", ui_pattern(on) ? (on ? "OK pattern on" : "OK pattern off") : "ERR UI not running");
	} else if (!strcmp(argv[0], "wake")) {
		out("%s\n", ui_wake() ? "OK wake" : "ERR UI not running");
	} else if (!strcmp(argv[0], "reboot")) {
		if (stm32_update_busy()) {
			out("ERR STM32 update running\n");
			return;
		}
		out("OK reboot\n");
		vTaskDelay(pdMS_TO_TICKS(300));
		esp_restart();
	} else if (!strcmp(argv[0], "help")) {
		out("status | log [n] | " START_USAGE " | pause | resume | cancel | cart | cart refill | "
		    "stm32 info | stm32 update | config [" CONFIG_USAGE "] | ui | standby | wake | pattern [off] | reboot\n");
#ifdef CONFIG_OPENRINSE_DEVTOOLS
		out("devtools: " DEVTOOLS_HELP "\n");
#endif
	} else {
		out("ERR unknown command %s\n", argv[0]);
	}
}

// A half-open connection (client asleep or out of range) is closed after about 45 s
static void keepalive(int s)
{
	int on = 1, idle = 30, intvl = 5, cnt = 3;

	setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on));
	setsockopt(s, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
	setsockopt(s, IPPROTO_TCP, TCP_KEEPINTVL, &intvl, sizeof(intvl));
	setsockopt(s, IPPROTO_TCP, TCP_KEEPCNT, &cnt, sizeof(cnt));
}

static void ctrl_task(void *arg)
{
	struct sockaddr_in a = {
		.sin_family = AF_INET,
		.sin_port = htons(PORT_CTRL),
		.sin_addr.s_addr = htonl(INADDR_ANY),
	};
	int ls = socket(AF_INET, SOCK_STREAM, 0);
	int one = 1;
	char line[CTRL_LINE_MAX];

	setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	if (bind(ls, (struct sockaddr *)&a, sizeof(a)) || listen(ls, 1)) {
		ESP_LOGE(TAG, "control port %d: %d", PORT_CTRL, errno);
		vTaskDelete(NULL);
	}
	for (;;) {
		int c = accept(ls, NULL, NULL);
		bool overlong = false;
		int len = 0;

		if (c < 0)
			continue;
		setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
		keepalive(c);
		client = c;
		out("openrinse ready\n");
		for (;;) {
			char ch;

			if (recv(c, &ch, 1, 0) <= 0)
				break;
			if (ch == '\n' || ch == '\r') {
				line[len] = 0;
				if (overlong)
					out("ERR line longer than %d characters\n", CTRL_LINE_MAX - 1);
				else if (len)
					cmd(line);
				len = 0;
				overlong = false;
			} else if (len < (int)sizeof(line) - 1) {
				line[len++] = ch;
			} else {
				overlong = true;
			}
		}
		client = -1;
		close(c);
	}
}

// ---- OTA over HTTP ----

static esp_err_t ota_post(httpd_req_t *req)
{
	const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
	esp_ota_handle_t h;
	struct linkm_snapshot s;
	char buf[1024];
	int left = req->content_len, timeouts = 0;

	linkm_get(&s);
	if (stm32_update_busy())
		return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "STM32 update running");
	if (s.status_valid && s.st.state != LINK_ST_IDLE)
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

static void http_start(void)
{
	httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
	httpd_handle_t srv;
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

// ---- Wi-Fi ----

static volatile uint32_t ip_addr;

bool net_wifi_up(void)
{
	return ip_addr != 0;
}

void net_ip(char *buf, size_t len)
{
	esp_ip4_addr_t a = { .addr = ip_addr };

	if (a.addr)
		snprintf(buf, len, IPSTR, IP2STR(&a));
	else
		snprintf(buf, len, "-");
}

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
	if (base == WIFI_EVENT && (id == WIFI_EVENT_STA_START || id == WIFI_EVENT_STA_DISCONNECTED)) {
		ip_addr = 0;
		esp_wifi_connect();
	} else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
		ip_event_got_ip_t *e = data;

		ip_addr = e->ip_info.ip.addr;
		ESP_LOGI(TAG, "ip " IPSTR, IP2STR(&e->ip_info.ip));
		wallclock_net_up();
	}
}

static void wifi_start(void)
{
	wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
	wifi_config_t cfg = { 0 };
	esp_netif_t *netif;

	ESP_ERROR_CHECK(esp_netif_init());
	ESP_ERROR_CHECK(esp_event_loop_create_default());
	netif = esp_netif_create_default_wifi_sta();
	esp_netif_set_hostname(netif, CONFIG_OPENRINSE_HOSTNAME);
	ESP_ERROR_CHECK(esp_wifi_init(&init));
	esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL);
	esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL);
	strncpy((char *)cfg.sta.ssid, WIFI_SSID, sizeof(cfg.sta.ssid));
	strncpy((char *)cfg.sta.password, WIFI_PASS, sizeof(cfg.sta.password));
	ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
	ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &cfg));
	ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
	wallclock_init();
	ESP_ERROR_CHECK(esp_wifi_start());
}

void net_start(void)
{
	wifi_start();
	http_start();
	xTaskCreatePinnedToCore(ctrl_task, "ctrl", 4096, NULL, PRIO_NET, NULL, CORE_NET);
#ifdef CONFIG_OPENRINSE_DEVTOOLS
	devtools_start();
#endif
}
