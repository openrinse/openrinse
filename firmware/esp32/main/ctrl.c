// TCP control port 4000: one client, text commands
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

#include "app.h"
#include "auth.h"
#include "board.h"
#include "cart.h"
#include "commands.h"
#include "confirm.h"
#include "ctrl.h"
#include "cycles.h"
#include "evlog.h"
#include "link_master.h"
#include "mqtt.h"
#include "settings.h"
#include "status.h"
#include "stm32_update.h"
#include "sys.h"
#include "ui.h"
#include "update.h"
#include "wallclock.h"
#include "wifi.h"

static const char *TAG = "ctrl";

#define PORT_CTRL		4000
#define CMD_WAIT_MS		10000
#define LOG_DEFAULT		20
#define LOG_MAX			2000
#define CTRL_LINE_MAX		224	// config attention_melody <SETTING_STR_MAX>
#define CTRL_ARGS_MAX		6
#define AUTH_FAILS_MAX		3
#define CTRL_STACK		5120	// PBKDF2 contexts in auth_check()
#define IDLE_S			600	// one client at a time: an idle one is dropped
#define SEND_S			10

static int client = -1;

struct session {
	uint32_t auth_seq;	// auth_seq() when authed was set
	bool authed;
	uint8_t fails;
};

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
	char hidden[SETTING_STR_MAX + 1];

	settings_recent_cycle(&r);
	if (r.id == CYC_CUSTOM)
		out("menu recent=custom %u %u", r.minutes, r.temp_c);
	else
		out("menu recent=%s", cycle_get(r.id)->key);
	settings_format(SET_HIDDEN_CYCLES, hidden, sizeof(hidden));
	out(" fill=%s hidden_cycles=%s\n", fill_name(settings_get(SET_FILL)), hidden);
}

static void print_time(void)
{
	time_t now = time(NULL);
	struct tm tm;
	char ip[16];

	wifi_ip(ip, sizeof(ip));
	if (wallclock_local(now, &tm))
		out("time valid=1 local=%04d-%02d-%02d %02d:%02d:%02d unix=%lld wifi=%d ip=%s\n", tm.tm_year + 1900,
		    tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, (long long)now, wifi_up(), ip);
	else
		out("time valid=0 wifi=%d ip=%s\n", wifi_up(), ip);
}

static void print_wifi(void)
{
	static const char *const states[] = { "no_ssid", "connecting", "connected" };
	struct wifi_info wi;
	char ip[16];

	wifi_info(&wi);
	wifi_ip(ip, sizeof(ip));
	out("wifi state=%s mode=%s ssid=%s rssi=%d ip=%s host=%s failures=%u ap_clients=%u\n",
	    wi.state < sizeof(states) / sizeof(states[0]) ? states[wi.state] : "?", wi.portal ? "portal" : "station",
	    wi.ssid[0] ? wi.ssid : "-", wi.rssi, ip, wifi_hostname(), wi.failures, wi.ap_clients);
}

static void cmd_wifi(const char *arg)
{
	if (!arg) {
		print_wifi();
	} else if (!strcmp(arg, "setup")) {
		wifi_portal_request();
		out("OK setup access point %s, " WIFI_SETUP_URL "\n", wifi_hostname());
	} else {
		out("ERR usage: wifi [setup]\n");
	}
}

static void print_mqtt(void)
{
	struct mqtt_info mi;

	mqtt_info(&mi);
	out("mqtt state=%s%s uri=%s sent=%lu received=%lu error=%s\n", mqtt_state_str(mi.state),
	    mi.paused ? " paused" : "", mi.uri[0] ? mi.uri : "-", (unsigned long)mi.sent,
	    (unsigned long)mi.received, mi.error[0] ? mi.error : "-");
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

static void print_stack(const char *name, unsigned free_b, void *arg)
{
	out(" %s=%u", name, free_b);
}

static void print_stacks(void)
{
	out("stack");
	sys_stacks(print_stack, NULL);
	out("\n");
}

static void print_status(void)
{
	struct app_state a;
	const struct linkm_snapshot *s = &a.link;
	const struct stm32_upd_progress *u = &a.upd;
	uint8_t hist[SYS_RESET_HIST_LEN];
	char build[STATUS_BUILD_MAX];
	const struct linkm_stats *k = &s->stats;
	const struct link_status *st = &s->st;

	app_get(&a);
	sys_reset_history(hist);
	status_build(build, sizeof(build));
	out("esp version=%s build=%s up=%lld heap=%lu min_heap=%lu boot=%u crash_boots=%lu safe=%d ota=%s app=%s ui=%d standby=%s log_dropped=%lu\n",
	    update_version(), build, esp_timer_get_time() / 1000000, (unsigned long)esp_get_free_heap_size(),
	    (unsigned long)esp_get_minimum_free_heap_size(), evlog_esp_boot(), (unsigned long)sys_crash_boots(),
	    sys_safe_mode(), sys_ota_state(), esp_ota_get_running_partition()->label, ui_running(),
	    ui_standby_state(), (unsigned long)evlog_dropped());
	print_time();
	print_wifi();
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
	out("cart use=%s count=%u dosing=%s prime=%d purge=%d dose=%u/%u %%\n", cart_use_str(cs->use), cs->ci.count,
	    cs->dosing ? "on" : "off", !!(cs->flags & LINK_START_PRIME), !!(cs->flags & LINK_START_PURGE),
	    cs->dose_pct[0], cs->dose_pct[1]);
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

	if (arg && !strcmp(arg, "rewind")) {
		rq.type = CMD_CART_REWIND;
	} else if (arg) {
		out("ERR usage: cart [rewind]\n");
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

static void print_confirm(void)
{
	struct confirm_info c;

	confirm_get(&c);
	if (c.type != CONFIRM_NONE)
		out("confirm type=%s detail=\"%s\" remaining_s=%u\n", confirm_type_str(c.type), c.detail, c.remaining_s);
	else
		out("confirm none\n");
	out("confirm last type=%s result=%s\n", confirm_type_str(c.last_type), confirm_result_str(c.last_result));
}

static void print_update(void)
{
	struct update_status *s = malloc(sizeof(*s));
	const struct update_release *r;
	char build[STATUS_BUILD_MAX];

	if (!s) {
		out("ERR out of memory\n");
		return;
	}
	update_get(s);
	r = &s->release;
	status_build(build, sizeof(build));
	out("update version=%s build=%s state=%s progress=%u downloading=%d error=%s last_check=%lld\n",
	    update_version(), build, update_state_str(s->b.state),
	    s->b.progress, s->b.downloading, s->error ? s->error : "-", (long long)s->last_check);
	if (r->version[0])
		out("release version=%s build=%s image=%s size=%lu sha256=%s newer=%d notes=\"%.96s\"\n", r->version,
		    r->build[0] ? r->build : "-", r->image, (unsigned long)r->size, r->has_sha ? "yes" : "no",
		    s->available, r->notes);
	free(s);
}

static void cmd_update(const char *arg)
{
	int err;

	if (!arg) {
		print_update();
		print_confirm();
		return;
	}
	if (!strcmp(arg, "check"))
		err = update_check();
	else if (!strcmp(arg, "install"))
		err = update_install();
	else {
		out("ERR usage: update [check|install]\n");
		return;
	}
	if (err)
		out("ERR %s\n", update_err_str(err));
	else
		out("OK update %s started, state in update\n", arg);
}

// Value forms from the schema; ntp also accepts "dhcp" for empty
static void config_usage(const char *prefix, const char *suffix)
{
	out("%sconfig [", prefix);
	for (int id = 0; id < SET_COUNT; id++) {
		const struct setting_def *d = settings_def(id);

		if (d->access & SETTING_INTERNAL)
			continue;
		out("%s ", d->name);
		switch (d->type) {
		case SETTING_BOOL:
			out("on|off");
			break;
		case SETTING_ENUM:
			for (unsigned v = 0; v <= d->max && v < SETTING_ENUM_MAX; v++)
				out("%s%s", v ? "|" : "", d->names[v]);
			break;
		case SETTING_UINT:
			out("%lu..%lu", (unsigned long)d->min, (unsigned long)d->max);
			break;
		case SETTING_MASK:
			out("<key>,...");
			break;
		case SETTING_STRING:
			out("%s", id == SET_NTP ? "dhcp|<server>" : d->hint == S_SET_MELODY_HINT ? "<rtttl>|off" : "<text>");
			break;
		}
		out(" | ");
	}
	out("cycle <name> on|off]%s", suffix);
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
	enum setting_type type;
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
	type = settings_def(id)->type;
	if ((id == SET_NTP && !strcmp(val, "dhcp")) ||
	    ((type == SETTING_STRING || type == SETTING_MASK) && !strcmp(val, "\"\"")))
		val = "";
	err = settings_parse(id, val, SETTING_SRC_NETWORK);
	if (err == SETTINGS_ERR_VALUE)
		config_usage("ERR usage: ", "\n");
	else if (err == SETTINGS_ERR_CONFIRM)
		out("OK %s=%s waits for confirmation on the device\n", key, val);
	else if (err)
		out("ERR %s\n", settings_err_str(err));
	else
		out("OK %s=%s%s\n", key, settings_def(id)->access & SETTING_SECRET && val[0] ? SETTING_SECRET_SHOWN : val,
		    settings_def(id)->access & SETTING_BOOT ? ", applied after reboot" : "");
}

static void cmd_led(int argc, char **argv)
{
	uint32_t rgb = strcmp(argv[1], "auto") ? strtoul(argv[1], NULL, 16) : 0;
	struct cmd_req rq = {
		.type = CMD_LED,
		.led = {
			.mode = strcmp(argv[1], "auto") ? LINK_LED_FIXED : LINK_LED_AUTO,
			.brightness = argc >= 3 ? (uint8_t)atoi(argv[2]) : 255,
			.fade_ms = argc >= 4 ? (uint16_t)atoi(argv[3]) : 0,
			.level = { (uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb },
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
	out("auth <password> (first line once a password is set) | passwd <password>|off | ");
	out("status | log [n] | " START_USAGE " | pause | resume | cancel | cart | cart rewind | ");
	out("stm32 info | stm32 update | update [check|install] | confirm | wifi [setup] | mqtt | ");
	config_usage("", "");
	out(" | ui | standby | wake | pattern [off] | led auto|<rrggbb> [brightness] [fade_ms] | ");
	out("sound start|finish|fault|attention|<rtttl> | reboot\n");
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
	} else if (!strcmp(argv[0], "update")) {
		cmd_update(argv[1]);
	} else if (!strcmp(argv[0], "confirm")) {
		print_confirm();
	} else if (!strcmp(argv[0], "cart")) {
		cmd_cart(argv[1]);
	} else if (!strcmp(argv[0], "wifi")) {
		cmd_wifi(argv[1]);
	} else if (!strcmp(argv[0], "mqtt")) {
		print_mqtt();
	} else if (!strcmp(argv[0], "config")) {
		cmd_config(argv);
	} else if (!strcmp(argv[0], "ui")) {
		char buf[256];

		ui_status(buf, sizeof(buf));
		out("%s", buf);
	} else if (!strcmp(argv[0], "standby")) {
		out("%s\n", ui_standby() ? "OK standby" : "ERR not on an idle screen or UI not running");
	} else if (!strcmp(argv[0], "led") && argc >= 2) {
		cmd_led(argc, argv);
	} else if (!strcmp(argv[0], "pattern")) {
		bool on = !argv[1] || strcmp(argv[1], "off");

		out("%s\n", ui_pattern(on) ? (on ? "OK pattern on" : "OK pattern off") : "ERR UI not running");
	} else if (!strcmp(argv[0], "sound") && argc >= 2) {
		out("%s\n", ui_sound(argv[1]) ? "OK sound" : "ERR usage: sound start|finish|fault|attention|<rtttl>");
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


static uint32_t peer_ip(int c)
{
	struct sockaddr_in a;
	socklen_t len = sizeof(a);

	return getpeername(c, (struct sockaddr *)&a, &len) || a.sin_family != AF_INET ? 0 : a.sin_addr.s_addr;
}

static void session_open(struct session *ss)
{
	ss->auth_seq = auth_seq();
	ss->authed = !auth_is_set();
	ss->fails = 0;
}

// A password set or deleted during the session applies at once
static bool session_authed(struct session *ss)
{
	if (ss->auth_seq != auth_seq())
		session_open(ss);
	return ss->authed;
}

static const char *arg_rest(const char *line, const char *word)
{
	size_t n = strlen(word);

	return !strncmp(line, word, n) && line[n] == ' ' ? line + n + 1 : NULL;
}

static void cmd_auth(struct session *ss, const char *pass)
{
	uint32_t seq = auth_seq();

	if (!auth_is_set()) {
		out("OK auth, no password set\n");
	} else if (auth_check(pass)) {
		ss->auth_seq = seq;
		ss->authed = true;
		ss->fails = 0;
		out("OK auth\n");
	} else {
		ss->fails++;
		auth_failed(CMD_SRC_CONTROL, peer_ip(client));
		out("ERR auth failed\n");
	}
}

static void cmd_passwd(const char *pass)
{
	if (!strcmp(pass, "off")) {
		auth_clear();
		out("OK passwd off\n");
	} else if (strlen(pass) < AUTH_PASS_MIN || strlen(pass) > AUTH_PASS_MAX)
		out("ERR password length %d..%d\n", AUTH_PASS_MIN, AUTH_PASS_MAX);
	else if (!auth_set(pass))
		out("ERR password not stored\n");
	else
		out("OK passwd\n");
}

// auth and passwd take the rest of the line: passwords may contain spaces
static void session_line(struct session *ss, char *line)
{
	const char *pass = arg_rest(line, "auth");
	bool authed = session_authed(ss);

	if (pass) {
		cmd_auth(ss, pass);
	} else if (!authed) {
		out("ERR auth required\n");
	} else if ((pass = arg_rest(line, "passwd"))) {
		cmd_passwd(pass);
		ss->auth_seq = auth_seq();
	} else {
		cmd(line);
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
	struct timeval idle = { .tv_sec = IDLE_S }, send_to = { .tv_sec = SEND_S };
	int ls = socket(AF_INET, SOCK_STREAM, 0);
	int one = 1;
	char line[CTRL_LINE_MAX];

	if (ls < 0 || setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)) ||
	    bind(ls, (struct sockaddr *)&a, sizeof(a)) || listen(ls, 1)) {
		ESP_LOGE(TAG, "control port %d: %d", PORT_CTRL, errno);
		if (ls >= 0)
			close(ls);
		vTaskDelete(NULL);
	}
	for (;;) {
		int c = accept(ls, NULL, NULL);
		struct session ss;
		bool overlong = false;
		int len = 0;

		if (c < 0)
			continue;
		setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
		setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &idle, sizeof(idle));
		setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &send_to, sizeof(send_to));
		keepalive(c);
		client = c;
		session_open(&ss);
		out("openrinse ready\n");
		while (ss.fails < AUTH_FAILS_MAX) {
			char ch;

			if (recv(c, &ch, 1, 0) <= 0)
				break;
			if (ch == '\n' || ch == '\r') {
				line[len] = 0;
				if (overlong)
					out("ERR line longer than %d characters\n", CTRL_LINE_MAX - 1);
				else if (len)
					session_line(&ss, line);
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

void ctrl_start(void)
{
	xTaskCreatePinnedToCore(ctrl_task, "ctrl", CTRL_STACK, NULL, PRIO_NET, NULL, CORE_NET);
}
