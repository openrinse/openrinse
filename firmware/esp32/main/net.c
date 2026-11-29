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

#include "app.h"
#include "board.h"
#include "build_id.h"
#include "cart.h"
#include "commands.h"
#include "cycles.h"
#include "devtools.h"
#include "evlog.h"
#include "link_master.h"
#include "net.h"
#include "secrets.h"
#include "settings.h"
#include "stm32_update.h"
#include "sys.h"
#include "ui.h"
#include "wallclock.h"

static const char *TAG = "net";

#define PORT_CTRL		4000
#define CMD_WAIT_MS		10000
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

static const char *fill_name(uint8_t fill)
{
	const struct setting_def *d = settings_def(SET_FILL);

	return fill < SETTING_ENUM_MAX && d->names[fill] ? d->names[fill] : "?";
}

static void print_menu(void)
{
	struct cycle_sel r;

	settings_recent_cycle(&r);
	if (r.id == CYC_CUSTOM)
		out("menu recent=custom %u %u", r.minutes, r.temp_c);
	else
		out("menu recent=%s", cycle_get(r.id)->key);
	out(" fill=%s hidden_cycles=0x%03lx\n", fill_name(settings_get(SET_FILL)),
	    (unsigned long)settings_get(SET_HIDDEN_CYCLES));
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

static void print_command(void)
{
	static const char *const srcs[] = { "device", "control", "web", "mqtt" };
	struct cmd_done d;

	cmd_last(&d);
	out("settings seq=%lu store_errors=%lu\n", (unsigned long)settings_seq(),
	    (unsigned long)settings_store_errors());
	if (d.ticket)
		out("command last=%s src=%s result=%s link=%s ticket=%lu busy=%d\n", cmd_type_str(d.type),
		    d.src < sizeof(srcs) / sizeof(srcs[0]) ? srcs[d.src] : "?", cmd_res_str(d.res),
		    linkm_result_str(d.link_res), (unsigned long)d.ticket, cmd_busy());
}

// Unused stack in bytes; tasks not running are left out
static void print_stacks(void)
{
	static const char *const names[] = {
		"link", "cmd", "taskLVGL", "input", "tone", "stm32_update", "log", "settings", "ctrl", "httpd",
#ifdef CONFIG_OPENRINSE_DEVTOOLS
		"dbg_rx", "dbg_port",
#endif
		"tiT", "wifi", "sys_evt", "esp_timer",
	};
	char buf[240];
	size_t n = snprintf(buf, sizeof(buf), "stack");

	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]) && n < sizeof(buf); i++) {
		TaskHandle_t t = xTaskGetHandle(names[i]);

		if (t)
			n += snprintf(buf + n, sizeof(buf) - n, " %s=%u", names[i],
				      (unsigned)uxTaskGetStackHighWaterMark(t));
	}
	out("%s\n", buf);
}

static void print_status(void)
{
	struct app_state a;
	const struct linkm_snapshot *s = &a.link;
	const struct stm32_upd_progress *u = &a.upd;
	uint8_t hist[SYS_RESET_HIST_LEN];
	const struct linkm_stats *k = &s->stats;
	const struct link_status *st = &s->st;

	app_get(&a);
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
	    "stm32_resets=%lu\n", s->up, s->incompatible, s->suspended, (unsigned long)s->down_ms, (unsigned long)k->requests,
	    (unsigned long)k->retries, (unsigned long)k->no_reply, (unsigned long)k->rx_errors,
	    (unsigned long)k->losses, (unsigned long)k->stm32_resets);
	if (s->status_valid)
		out("stm32 state=%s pause=%u recipe=%u(%s) phase=%u type=%u elapsed=%u/%u remaining=%u temp=%d setpoint=%u "
		    "inputs=0x%02x outputs=0x%04x fault=0x%02x flags=0x%02x log_head=%u\n",
		    state_name(st->state), st->pause_reason, st->recipe, cycle_recipe_name(st->recipe), st->phase, st->phase_type,
		    st->phase_elapsed_s, st->phase_total_s, st->remaining_s, st->temp_dc, st->setpoint_c,
		    st->inputs, st->outputs, st->fault, st->flags, st->log_head);
	print_menu();
	print_command();
	print_stacks();
	if (s->cmd_count)
		out("last command type=0x%02x result=%s\n", s->cmd_type, linkm_result_str(s->cmd_result));
	out("stm32 update state=%u step=%s percent=%u error=%s\n", u->state, stm32_update_step_str(u->step),
	    u->percent, u->err ? stm32_update_err_str(u->err) : "-");
}

static void print_info(void)
{
	const struct link_image_record *img = stm32_image_record();
	struct app_state a;
	const struct linkm_snapshot *s = &a.link;

	app_get(&a);
	if (s->info_valid)
		out("stm32 version=%u->%u->%u proto=%u build=0x%08lx reset_cause=%u boot_count=%u uptime_ms=%lu "
		    "rx_rejected=%u\n", s->info.fw_major, s->info.fw_minor, s->info.fw_patch, s->info.proto,
		    (unsigned long)s->info.build_id, s->info.reset_cause, s->info.boot_count,
		    (unsigned long)s->info.uptime_ms, s->info.rx_errors);
	else
		out("stm32 info not available\n");
	if (img)
		out("embedded version=%u->%u->%u build=0x%08lx%s size=%lu crc=0x%08lx match=%s\n", img->fw_major,
		    img->fw_minor, img->fw_patch, (unsigned long)img->build_id,
		    img->flags & LINK_IMAGE_DIRTY ? "-dirty" : "", (unsigned long)img->length,
		    (unsigned long)img->crc, !s->info_valid ? "unknown" : stm32_image_matches(&s->info) ? "yes" : "no");
	else
		out("embedded image: none or invalid\n");
}

static void print_rec(const struct evlog_rec *r, void *arg)
{
	char buf[200];

	evlog_format(r, buf, sizeof(buf));
	out("%s", buf);
}

static void print_result(int res, const struct cmd_done *d)
{
	if (res == CMD_OK || res == CMD_ERR_LINK)
		out("%s %s\n", res == CMD_OK ? "OK" : "ERR", linkm_result_str(d->link_res));
	else
		out("ERR %s\n", cmd_res_str(res));
}

static void run_link(const struct cmd_req *rq)
{
	struct cmd_done d;

	print_result(cmd_run(rq, CMD_SRC_CONTROL, CMD_WAIT_MS, &d), &d);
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
	struct cmd_req rq = { .type = CMD_START };
	struct cycle_sel *sel = &rq.start.sel;
	const struct cart_start *cs;
	struct cmd_done d;
	int id, next = 1, res;

	rq.start.fill = settings_get(SET_FILL);
	settings_recent_cycle(sel);
	id = sel->id;
	if (argc >= 2 && !is_fill(argv[1])) {
		id = cycle_find(argv[1]);
		next = 2;
		if (id == CYC_CUSTOM) {
			int min = parse_u8(argv[2]), temp = parse_u8(argv[3]);

			if (min < 0 || temp < 0 || !custom_valid((uint8_t)min, (uint8_t)temp)) {
				out("ERR custom: minutes 15 20 25 30 40 50 60 70 80 100 120, temp 30 40 50 60 70\n");
				return;
			}
			sel->minutes = (uint8_t)min;
			sel->temp_c = (uint8_t)temp;
			next = 4;
		}
	}
	if (argc > next && is_fill(argv[next]))
		rq.start.fill = !strcmp(argv[next], "yv") ? LINK_FILL_YV : LINK_FILL_NV;
	else if (argc > next)
		id = -1;
	if (id < 0 || argc > next + 1) {
		out("ERR usage: " START_USAGE "\n");
		return;
	}
	sel->id = (uint8_t)id;
	res = cmd_run(&rq, CMD_SRC_CONTROL, CMD_WAIT_MS, &d);
	if (res == CMD_ERR_REMOTE_START) {
		out("ERR remote start disabled: enable with config remote_start on or in device settings\n");
		return;
	}
	if (res == CMD_ERR_CART) {
		out("ERR cassette: %s\n", cart_res_str(d.cart_res));
		return;
	}
	if (res != CMD_OK && res != CMD_ERR_LINK) {
		print_result(res, &d);
		return;
	}
	cs = &d.start;
	out("cycle %s duration=%u s max_temp=%u fill=%s\n", cycle_get(sel->id)->name, cycle_duration_s(sel),
	    cycle_max_temp(sel), fill_name(rq.start.fill));
	out("cart use=%s count=%u dosing=%s prime=%d purge=%d\n", cart_use_str(cs->use), cs->ci.count,
	    cs->dosing ? "on" : "off", !!(cs->flags & LINK_START_PRIME), !!(cs->flags & LINK_START_PURGE));
	print_result(res, &d);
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
	struct cmd_req rq = { .type = CMD_CART_READ };
	struct cmd_done d;
	int res;

	if (arg && !strcmp(arg, "refill")) {
		rq.type = CMD_CART_REFILL;
	} else if (arg) {
		out("ERR usage: cart [refill]\n");
		return;
	}
	res = cmd_run(&rq, CMD_SRC_CONTROL, CMD_WAIT_MS, &d);
	if (res == CMD_ERR_CART) {
		out("ERR %s\n", cart_res_str(d.cart_res));
		return;
	}
	if (res != CMD_OK) {
		print_result(res, &d);
		return;
	}
	if (rq.type == CMD_CART_READ)
		print_cart(&d.ci);
	else
		out("count=%u\n", d.ci.count);
	out("OK cart\n");
}

static void cmd_stm32(const char *arg)
{
	struct cmd_req rq = { .type = CMD_STM32_UPDATE };
	struct cmd_done d;
	int res;

	if (arg && !strcmp(arg, "info")) {
		print_info();
	} else if (arg && !strcmp(arg, "update")) {
		res = cmd_run(&rq, CMD_SRC_CONTROL, CMD_WAIT_MS, &d);
		if (res == CMD_OK)
			out("OK update started, progress in status\n");
		else if (res == CMD_ERR_UPDATE)
			out("ERR %s\n", stm32_update_err_str(d.upd_err));
		else
			print_result(res, &d);
	} else {
		out("ERR usage: stm32 info|update\n");
	}
}

// Value forms from the schema; ntp also accepts "dhcp" for empty
static void config_usage(const char *prefix, const char *suffix)
{
	char buf[200];
	size_t n = snprintf(buf, sizeof(buf), "%sconfig [", prefix);

	for (int id = 0; id < SET_COUNT && n < sizeof(buf); id++) {
		const struct setting_def *d = settings_def(id);

		if (d->access & SETTING_INTERNAL)
			continue;
		n += snprintf(buf + n, sizeof(buf) - n, "%s ", d->name);
		if (n >= sizeof(buf))
			break;
		switch (d->type) {
		case SETTING_BOOL:
			n += snprintf(buf + n, sizeof(buf) - n, "on|off");
			break;
		case SETTING_ENUM:
			for (unsigned v = 0; v <= d->max && v < SETTING_ENUM_MAX && n < sizeof(buf); v++)
				n += snprintf(buf + n, sizeof(buf) - n, "%s%s", v ? "|" : "", d->names[v]);
			break;
		case SETTING_UINT:
			n += snprintf(buf + n, sizeof(buf) - n, "%lu..%lu", (unsigned long)d->min,
				      (unsigned long)d->max);
			break;
		case SETTING_MASK:
			n += snprintf(buf + n, sizeof(buf) - n, "<mask>");
			break;
		case SETTING_STRING:
			n += snprintf(buf + n, sizeof(buf) - n, "%s", id == SET_NTP ? "dhcp|<server>" : "<text>");
			break;
		}
		if (n < sizeof(buf))
			n += snprintf(buf + n, sizeof(buf) - n, " | ");
	}
	out("%scycle <name> on|off]%s", buf, suffix);
}

static void print_config(void)
{
	char v[SETTING_STR_MAX + 1];

	for (int id = 0; id < SET_COUNT; id++) {
		if (settings_def(id)->access & SETTING_INTERNAL)
			continue;
		settings_format(id, v, sizeof(v));
		out("%s=%s\n", settings_def(id)->name, v);
	}
	out("visible_cycles=");
	for (int i = 0, n = 0; i < CYC_COUNT; i++)
		if (settings_cycle_visible(i))
			out("%s%s", n++ ? "," : "", cycle_get(i)->key);
	out("\nOK config\n");
}

static void cmd_config_cycle(const char *name, const char *val)
{
	int id = name ? cycle_find(name) : -1;
	uint32_t mask = settings_get(SET_HIDDEN_CYCLES);
	int err;

	if (id < 0 || !val || (strcmp(val, "on") && strcmp(val, "off"))) {
		config_usage("ERR usage: ", "\n");
		return;
	}
	if (!strcmp(val, "on"))
		mask &= ~(1u << id);
	else
		mask |= 1u << id;
	if (mask > settings_def(SET_HIDDEN_CYCLES)->max) {
		out("ERR at least one cycle must stay visible\n");
		return;
	}
	err = settings_set(SET_HIDDEN_CYCLES, mask, SETTING_SRC_NETWORK);
	if (err)
		out("ERR %s\n", settings_err_str(err));
	else
		out("OK cycle %s=%s\n", name, val);
}

static void cmd_config(char **argv)
{
	const char *key = argv[1], *val = argv[2];
	int id, err;

	if (!key) {
		print_config();
		return;
	}
	if (!strcmp(key, "cycle")) {
		cmd_config_cycle(argv[2], argv[3]);
		return;
	}
	id = settings_find(key);
	if (id < 0 || !val) {
		config_usage("ERR usage: ", "\n");
		return;
	}
	err = settings_parse(id, id == SET_NTP && !strcmp(val, "dhcp") ? "" : val, SETTING_SRC_NETWORK);
	if (err == SETTINGS_ERR_VALUE)
		config_usage("ERR usage: ", "\n");
	else if (err)
		out("ERR %s\n", settings_err_str(err));
	else
		out("OK %s=%s%s\n", key, val, settings_def(id)->access & SETTING_BOOT ? ", applied after reboot" : "");
}

static void cmd_led(int argc, char **argv)
{
	struct cmd_req rq = {
		.type = CMD_LED,
		.led = {
			.mode = strcmp(argv[1], "auto") ? LINK_LED_FIXED : LINK_LED_AUTO,
			.rgb = strcmp(argv[1], "auto") ? (uint8_t)atoi(argv[1]) : 0,
			.brightness = argc >= 3 ? (uint8_t)atoi(argv[2]) : 255,
			.fade_ms = argc >= 4 ? (uint16_t)atoi(argv[3]) : 0,
		},
	};

	run_link(&rq);
}

static void cmd_reboot(void)
{
	struct cmd_req rq = { .type = CMD_REBOOT };
	struct cmd_done d;
	int res = cmd_run(&rq, CMD_SRC_CONTROL, CMD_WAIT_MS, &d);

	if (res == CMD_OK)
		out("OK reboot\n");
	else
		print_result(res, &d);
}

static void print_help(void)
{
	out("status | log [n] | " START_USAGE " | pause | resume | cancel | cart | cart refill | ");
	out("stm32 info | stm32 update | ");
	config_usage("", "");
	out(" | ui | standby | wake | pattern [off] | led auto|<rgb> [brightness] [fade_ms] | reboot\n");
#ifdef CONFIG_OPENRINSE_DEVTOOLS
	out("devtools: " DEVTOOLS_HELP "\n");
#endif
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
		run_link(&(struct cmd_req){ .type = CMD_PAUSE });
	} else if (!strcmp(argv[0], "resume")) {
		run_link(&(struct cmd_req){ .type = CMD_RESUME });
	} else if (!strcmp(argv[0], "cancel")) {
		run_link(&(struct cmd_req){ .type = CMD_CANCEL });
	} else if (!strcmp(argv[0], "stm32")) {
		cmd_stm32(argv[1]);
	} else if (!strcmp(argv[0], "cart")) {
		cmd_cart(argv[1]);
	} else if (!strcmp(argv[0], "config")) {
		cmd_config(argv);
	} else if (!strcmp(argv[0], "ui")) {
		char buf[160];

		ui_status(buf, sizeof(buf));
		out("%s", buf);
	} else if (!strcmp(argv[0], "standby")) {
		out("%s\n", ui_standby() ? "OK standby" : "ERR not on an idle screen or UI not running");
	} else if (!strcmp(argv[0], "led") && argc >= 2) {
		cmd_led(argc, argv);
	} else if (!strcmp(argv[0], "pattern")) {
		bool on = !argv[1] || strcmp(argv[1], "off");

		out("%s\n", ui_pattern(on) ? (on ? "OK pattern on" : "OK pattern off") : "ERR UI not running");
	} else if (!strcmp(argv[0], "wake")) {
		out("%s\n", ui_wake() ? "OK wake" : "ERR UI not running");
	} else if (!strcmp(argv[0], "reboot")) {
		cmd_reboot();
	} else if (!strcmp(argv[0], "help")) {
		print_help();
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

uint32_t net_ip_addr(void)
{
	return ip_addr;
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
		if (ip_addr) {
			ip_addr = 0;
			app_changed();
		}
		esp_wifi_connect();
	} else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
		ip_event_got_ip_t *e = data;

		ip_addr = e->ip_info.ip.addr;
		app_changed();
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
