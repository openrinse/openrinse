#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "psa/crypto.h"

#include "api.h"
#include "app.h"
#include "board.h"
#include "build_id.h"
#include "confirm.h"
#include "evlog.h"
#include "link_master.h"
#include "lock.h"
#include "settings.h"
#include "stm32_update.h"
#include "uistrings.h"
#include "sys.h"
#include "mqtt.h"
#include "update.h"
#include "wallclock.h"
#include "web.h"
#include "wifi.h"

static const char *TAG = "update";

#define TASK_STACK		8192	// mbedTLS handshake and esp_http_client on the update task
#define HEAP_MIN		(45 * 1024)	// one TLS session needs about 40 KB
#define HEAP_KEEP_MQTT		(70 * 1024)	// below: MQTT disconnected during download
#define CHUNK			1024
#define MANIFEST_MAX		2048
#define URL_MAX			(SETTING_STR_MAX + 1)
#define HTTP_TIMEOUT_MS		15000
#define HTTP_RX_BUF		1024
#define HTTP_TX_BUF		2048	// request line of a GitHub asset redirect: signed query of about 1 KB
#define REDIRECTS_MAX		5
#define MQTT_RELEASE_MS		1500	// MQTT disconnects on mqtt_pause() before the TLS session starts
#define INSTALL_DELAY_MS	1000	// HTTP reply and log entry out before the restart
#define FIRST_CHECK_US		(5 * 60 * 1000000LL)
#define RETRY_CHECK_US		(5 * 60 * 1000000LL)
#define SOURCE_CHECK_US		(10 * 1000000LL)	// after update source config change
#define CHECK_PERIOD_US		(24 * 3600 * 1000000LL)
#define DESC_OFFSET		(sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t))
#define HEAD_LEN		(DESC_OFFSET + sizeof(esp_app_desc_t))
#define GITHUB			"https://github.com/"
#define MANIFEST_NAME		"openrinse-manifest.json"

enum job { JOB_CHECK, JOB_DOWNLOAD };

static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static struct update_status st;
static esp_timer_handle_t check_timer;

// Image writer: owned by whoever moved the state to UPDATE_DOWNLOADING, read-only afterwards
static struct {
	const esp_partition_t *part;
	esp_ota_handle_t h;
	bool open;
	psa_hash_operation_t sha;
	uint8_t head[HEAD_LEN] __attribute__((aligned(4)));
	uint32_t size;			// expected size, 0: unknown
	uint32_t written;
	uint8_t fail;			// enum update_fail of the last error
	bool confirm;			// installed after physical confirmation
	char version[sizeof(((esp_app_desc_t *)0)->version)];
} w;

// ---- state ----

static void set_state(uint8_t state, const char *error)
{
	LOCKED(st.state = state; st.error = error);
	if (error)
		ESP_LOGW(TAG, "%s", error);
	app_changed();
}

static void set_progress(uint32_t done, uint32_t total)
{
	uint8_t p = total ? (uint64_t)done * 100 / total : 0;
	bool changed;

	LOCKED(changed = st.progress != p; st.progress = p);
	if (changed)
		app_changed();
}

static int machine_busy(void)
{
	if (stm32_update_busy())
		return UPDATE_ERR_STM32;
	if (linkm_cycle_running() || cmd_waiting(NULL))
		return UPDATE_ERR_CYCLE;
	return UPDATE_OK;
}

// Before an image is written: it could not be installed. A pending update is refused by claim()
static int write_refused(bool confirm)
{
	struct confirm_info c;
	int err = machine_busy();

	if (err)
		return err;
	if (!strcmp(sys_ota_state(), "pending"))
		return UPDATE_ERR_PENDING;
	confirm_get(&c);
	if (confirm && c.type != CONFIRM_NONE && c.type != CONFIRM_UPDATE)
		return UPDATE_ERR_CONFIRM;
	return UPDATE_OK;
}

static int claim(uint8_t state)
{
	bool ok = false;

	LOCKED(if (st.state == UPDATE_IDLE || st.state == UPDATE_ERROR) {
		st.state = state;
		st.progress = 0;
		st.error = NULL;
		ok = true;
	});
	if (!ok)
		return UPDATE_ERR_BUSY;
	app_changed();
	return UPDATE_OK;
}

static int claim_writer(bool confirm)
{
	int err = write_refused(confirm);

	if (!err)
		err = claim(UPDATE_DOWNLOADING);
	if (!err)
		w.confirm = confirm;
	return err;
}

bool update_busy(void)
{
	uint8_t s;

	LOCKED(s = st.state);
	return s == UPDATE_DOWNLOADING || s == UPDATE_INSTALLING;
}

// ---- versions ----

const char *update_version(void)
{
	return esp_app_get_description()->version;
}

// MAJOR.MINOR.PATCH, each 0..255, as major << 16 | minor << 8 | patch; -1 if malformed
static int32_t version_num(const char *s)
{
	int32_t v = 0;

	for (int i = 0; i < 3; i++) {
		unsigned long n;
		char *end;

		if (!isdigit((unsigned char)*s))
			return -1;
		n = strtoul(s, &end, 10);
		if (n > 255 || *end != (i < 2 ? '.' : '\0'))
			return -1;
		v = v << 8 | (int32_t)n;
		s = end + 1;
	}
	return v;
}

// Newer version, or the same version with another build
static bool release_newer(const struct update_release *r)
{
	int32_t cur = version_num(update_version()), rel = version_num(r->version);

	if (rel != cur)
		return rel > cur;
	return r->build[0] && strtoul(r->build, NULL, 16) != OPENRINSE_BUILD_ID;
}

// ---- image writer ----

static const char *fail(uint8_t code, const char *msg)
{
	w.fail = code;
	return msg;
}

static const char *head_check(void)
{
	const esp_image_header_t *ih = (const esp_image_header_t *)w.head;
	const esp_app_desc_t *d = (const esp_app_desc_t *)(w.head + DESC_OFFSET);

	if (ih->magic != ESP_IMAGE_HEADER_MAGIC)
		return "not an ESP32 application image";
	if (ih->chip_id != CONFIG_IDF_FIRMWARE_CHIP_ID)
		return "image for another chip";
	if (d->magic_word != ESP_APP_DESC_MAGIC_WORD)
		return "no application description";
	if (strncmp(d->project_name, esp_app_get_description()->project_name, sizeof(d->project_name)))
		return "not an openrinse image";
	strlcpy(w.version, d->version, sizeof(w.version));
	return NULL;
}

static const char *writer_begin(uint32_t size)
{
	w.part = esp_ota_get_next_update_partition(NULL);
	w.size = size;
	w.written = 0;
	w.version[0] = 0;
	if (!w.part)
		return fail(UPDATE_FAIL_WRITE, "no update partition");
	if (size > w.part->size)
		return fail(UPDATE_FAIL_SIZE, "image larger than the partition");
	if (esp_ota_begin(w.part, OTA_WITH_SEQUENTIAL_WRITES, &w.h) != ESP_OK)
		return fail(UPDATE_FAIL_WRITE, "OTA begin failed");
	w.open = true;
	psa_crypto_init();
	w.sha = psa_hash_operation_init();
	psa_hash_setup(&w.sha, PSA_ALG_SHA_256);
	return NULL;
}

// The header is checked before the first byte is written
static const char *writer_write(const uint8_t *p, size_t n)
{
	const char *err;

	if (w.written < HEAD_LEN) {
		size_t k = n < HEAD_LEN - w.written ? n : HEAD_LEN - w.written;

		memcpy(w.head + w.written, p, k);
		if (w.written + k == HEAD_LEN && (err = head_check()))
			return fail(UPDATE_FAIL_IMAGE, err);
	}
	if (w.written + n > w.part->size || (w.size && w.written + n > w.size))
		return fail(UPDATE_FAIL_SIZE, "image larger than announced");
	if (esp_ota_write(w.h, p, n) != ESP_OK)
		return fail(UPDATE_FAIL_WRITE, "flash write failed");
	psa_hash_update(&w.sha, p, n);
	w.written += n;
	return NULL;
}

static void writer_abort(void)
{
	if (!w.open)
		return;
	esp_ota_abort(w.h);
	psa_hash_abort(&w.sha);
	w.open = false;
}

static const char *writer_end(const uint8_t *sha_expected)
{
	uint8_t sha[32];
	size_t n;

	if (w.written < HEAD_LEN) {
		writer_abort();
		return fail(UPDATE_FAIL_IMAGE, "image too short");
	}
	if (w.size && w.written != w.size) {
		writer_abort();
		return fail(UPDATE_FAIL_SIZE, "image incomplete");
	}
	w.open = false;
	if (psa_hash_finish(&w.sha, sha, sizeof(sha), &n) != PSA_SUCCESS) {
		esp_ota_abort(w.h);
		return fail(UPDATE_FAIL_WRITE, "hash failed");
	}
	if (esp_ota_end(w.h) != ESP_OK)
		return fail(UPDATE_FAIL_END, "image verification failed");
	if (sha_expected && memcmp(sha, sha_expected, sizeof(sha)))
		return fail(UPDATE_FAIL_SHA, "SHA-256 differs from the manifest");
	return NULL;
}

// ---- install ----

static void install(uint8_t src)
{
	int err = machine_busy();

	if (err) {
		set_state(UPDATE_ERROR, update_err_str(err));
		return;
	}
	if (esp_ota_set_boot_partition(w.part) != ESP_OK) {
		set_state(UPDATE_ERROR, "boot partition not set");
		return;
	}
	evlog_esp(EV_OTA_INSTALL, src, 0);
	set_state(UPDATE_INSTALLING, NULL);
	ESP_LOGW(TAG, "version %s installed, restarting", w.version);
	vTaskDelay(pdMS_TO_TICKS(INSTALL_DELAY_MS));
	esp_restart();
}

bool update_other_version(char *buf, size_t len)
{
	const esp_partition_t *p = esp_ota_get_next_update_partition(NULL);
	esp_ota_img_states_t s;
	esp_app_desc_t d;

	if (!p || esp_ota_get_partition_description(p, &d) != ESP_OK)
		return false;
	if (esp_ota_get_state_partition(p, &s) == ESP_OK && (s == ESP_OTA_IMG_INVALID || s == ESP_OTA_IMG_ABORTED))
		return false;
	strlcpy(buf, d.version, len);
	return true;
}

int update_switch_other(void)
{
	char version[sizeof(((esp_app_desc_t *)0)->version)];
	int err = machine_busy();

	if (err)
		return err;
	if (!update_other_version(version, sizeof(version)))
		return UPDATE_ERR_NO_IMAGE;
	err = claim(UPDATE_INSTALLING);
	if (err)
		return err;
	if (esp_ota_set_boot_partition(esp_ota_get_next_update_partition(NULL)) != ESP_OK) {
		set_state(UPDATE_ERROR, "boot partition not set");
		return UPDATE_ERR_NO_IMAGE;
	}
	evlog_esp(EV_OTA_INSTALL, UPDATE_SRC_SWITCH, 0);
	ESP_LOGW(TAG, "switch to version %s, restarting", version);
	return UPDATE_OK;
}

static void install_confirmed(bool confirmed, void *arg)
{
	struct confirm_info c;

	if (confirmed) {
		install((uintptr_t)arg);
		return;
	}
	confirm_get(&c);
	set_state(UPDATE_IDLE, c.last_result == CONFIRM_EXPIRED ? "confirmation expired" :
			       c.last_result == CONFIRM_CANCELLED ? "cancelled: cycle started" : "rejected on the device");
}

// Written and checked image: confirmation or install
static int written(uint8_t src)
{
	char detail[CONFIRM_DETAIL_MAX];
	int err;

	evlog_esp(EV_OTA_WRITTEN, w.written, src);
	ESP_LOGI(TAG, "version %s written, %lu B", w.version, (unsigned long)w.written);
	if (!w.confirm)
		return UPDATE_OK;
	snprintf(detail, sizeof(detail), str(S_UPDATE_VERSION), esp_app_get_description()->version, w.version);
	// before the request: a quick answer (cycle start) sets the next state
	set_state(UPDATE_CONFIRM, NULL);
	err = confirm_request(CONFIRM_UPDATE, detail, install_confirmed, (void *)(uintptr_t)src);
	if (err) {
		set_state(UPDATE_ERROR, confirm_err_str(err));
		return err == CONFIRM_ERR_CYCLE ? UPDATE_ERR_CYCLE : err == CONFIRM_ERR_BUSY ? UPDATE_ERR_CONFIRM :
		       UPDATE_ERR_MEMORY;
	}
	return UPDATE_OK;
}

static void write_failed(const char *msg)
{
	evlog_esp(EV_OTA_FAIL, w.written, w.fail);
	set_state(UPDATE_ERROR, msg);
}

// ---- HTTP client ----

static bool secure(const char *url)
{
	return !strncmp(url, "https://", 8);
}

static const char *manifest_url(char *buf, size_t len)
{
	char repo[SETTING_TEXT_MAX + 1];

	settings_get_str(SET_UPDATE_URL, buf, len);
	if (buf[0])
		return buf;
	settings_get_str(SET_UPDATE_REPO, repo, sizeof(repo));
	if (!repo[0])
		return NULL;
	snprintf(buf, len, GITHUB "%s/releases/latest/download/" MANIFEST_NAME, repo);
	return buf;
}

// Next to the manifest for update_url, release asset for update_repo
static void image_url(char *buf, size_t len, const struct update_release *r)
{
	char repo[SETTING_TEXT_MAX + 1];
	char *slash;

	settings_get_str(SET_UPDATE_URL, buf, len);
	if (buf[0] && (slash = strrchr(buf, '/'))) {
		slash[1] = 0;
		strlcat(buf, r->image, len);
		return;
	}
	settings_get_str(SET_UPDATE_REPO, repo, sizeof(repo));
	snprintf(buf, len, GITHUB "%s/releases/download/v%s/%s", repo, r->version, r->image);
}

bool update_release_url(char *buf, size_t len)
{
	char repo[SETTING_TEXT_MAX + 1], version[UPDATE_VERSION_MAX];

	settings_get_str(SET_UPDATE_URL, buf, len);
	settings_get_str(SET_UPDATE_REPO, repo, sizeof(repo));
	LOCKED(memcpy(version, st.release.version, sizeof(version)));
	if (buf[0] || !repo[0] || !version[0])
		return false;
	return (size_t)snprintf(buf, len, GITHUB "%s/releases/tag/v%s", repo, version) < len;
}

// GET with redirects, none from HTTPS to HTTP; status 200 and headers read. len: Content-Length, 0 if not given
static esp_http_client_handle_t http_open(const char *url, int64_t *len)
{
	esp_http_client_config_t cfg = {
		.url = url,
		.timeout_ms = HTTP_TIMEOUT_MS,
		.buffer_size = HTTP_RX_BUF,
		.buffer_size_tx = HTTP_TX_BUF,
		.crt_bundle_attach = esp_crt_bundle_attach,
		.disable_auto_redirect = true,
	};
	esp_http_client_handle_t c = esp_http_client_init(&cfg);

	for (int i = 0; c && i <= REDIRECTS_MAX; i++) {
		int status;

		if (esp_http_client_open(c, 0) != ESP_OK)
			break;
		*len = esp_http_client_fetch_headers(c);
		status = esp_http_client_get_status_code(c);
		if (status == 200 && *len >= 0)
			return c;
		if (*len < 0 || status < 301 || status > 308)
			break;
		esp_http_client_flush_response(c, NULL);
		if (esp_http_client_set_redirection(c) != ESP_OK)
			break;
		if (secure(url) && esp_http_client_get_transport_type(c) != HTTP_TRANSPORT_OVER_SSL)
			break;
		esp_http_client_close(c);
	}
	if (c)
		esp_http_client_cleanup(c);
	return NULL;
}

static void http_done(esp_http_client_handle_t c)
{
	esp_http_client_close(c);
	esp_http_client_cleanup(c);
}

// ---- manifest ----

static bool name_valid(const char *s)
{
	size_t n = strlen(s);

	if (!n || n >= UPDATE_IMAGE_MAX || s[0] == '.')
		return false;
	for (; *s; s++)
		if (!isalnum((unsigned char)*s) && !strchr("._-", *s))
			return false;
	return true;
}

static bool hex_decode(const char *s, uint8_t *out, size_t n)
{
	if (strlen(s) != 2 * n)
		return false;
	for (size_t i = 0; i < n; i++) {
		char byte[3] = { s[2 * i], s[2 * i + 1], 0 };
		char *end;

		out[i] = (uint8_t)strtoul(byte, &end, 16);
		if (!isxdigit((unsigned char)byte[0]) || *end)
			return false;
	}
	return true;
}

static const char *json_str(const cJSON *j, const char *key)
{
	const cJSON *v = cJSON_GetObjectItemCaseSensitive(j, key);

	return cJSON_IsString(v) ? v->valuestring : NULL;
}

static const char *parse_manifest(const char *text, struct update_release *r)
{
	cJSON *j = cJSON_Parse(text);
	const cJSON *size = cJSON_GetObjectItemCaseSensitive(j, "size");
	const char *ver = json_str(j, "version"), *image = json_str(j, "image"), *sha = json_str(j, "sha256");
	const char *build = json_str(j, "build"), *notes = json_str(j, "notes");
	const char *err = NULL;

	memset(r, 0, sizeof(*r));
	if (!j)
		err = "manifest: not JSON";
	else if (!ver || strlen(ver) >= sizeof(r->version) || version_num(ver) < 0)
		err = "manifest: version";
	else if (!image || !name_valid(image))
		err = "manifest: image";
	else if (!cJSON_IsNumber(size) || size->valuedouble < HEAD_LEN || size->valuedouble > UINT32_MAX)
		err = "manifest: size";
	else if (sha && !hex_decode(sha, r->sha256, sizeof(r->sha256)))
		err = "manifest: sha256";
	else if (build && strlen(build) >= sizeof(r->build))
		err = "manifest: build";
	if (!err) {
		strlcpy(r->version, ver, sizeof(r->version));
		strlcpy(r->image, image, sizeof(r->image));
		strlcpy(r->build, build ? build : "", sizeof(r->build));
		strlcpy(r->notes, notes ? notes : "", sizeof(r->notes));
		r->size = size->valuedouble;
		r->has_sha = sha;
	}
	cJSON_Delete(j);
	return err;
}

static const char *fetch_manifest(const char *url, struct update_release *r)
{
	char *buf = malloc(MANIFEST_MAX);
	esp_http_client_handle_t c;
	const char *err = NULL;
	int got = 0, n = 0;
	int64_t len;

	if (!buf)
		return "out of memory";
	c = http_open(url, &len);
	if (!c) {
		free(buf);
		return "manifest not available";
	}
	while (got < MANIFEST_MAX - 1 && (n = esp_http_client_read(c, buf + got, MANIFEST_MAX - 1 - got)) > 0)
		got += n;
	http_done(c);
	if (n < 0)
		err = "manifest read failed";
	else if (got == MANIFEST_MAX - 1)
		err = "manifest too large";
	if (!err) {
		buf[got] = 0;
		err = parse_manifest(buf, r);
	}
	free(buf);
	return err;
}

// ---- jobs ----

static void check_job(void)
{
	struct update_release r;
	char url[URL_MAX];
	const char *err;
	bool newer;
	time_t now;

	if (!manifest_url(url, sizeof(url)))
		err = update_err_str(UPDATE_ERR_NO_SOURCE);
	else if (esp_get_free_heap_size() < HEAP_MIN)
		err = "not enough free memory";
	else
		err = fetch_manifest(url, &r);
	if (err) {
		set_state(UPDATE_ERROR, err);
		return;
	}
	newer = release_newer(&r);
	now = wallclock_valid() ? time(NULL) : 0;
	LOCKED(st.release = r; st.available = newer; st.last_check = now);
	ESP_LOGI(TAG, "release %s %s: %s", r.version, r.build, newer ? "available" : "not newer");
	set_state(UPDATE_IDLE, NULL);
}

static const char *download(const char *url, const struct update_release *r)
{
	uint8_t *buf = malloc(CHUNK);
	esp_http_client_handle_t c;
	const char *err;
	int64_t len;

	w.written = 0;
	if (!buf)
		return fail(UPDATE_FAIL_HTTP, "out of memory");
	c = http_open(url, &len);
	if (!c)
		err = fail(UPDATE_FAIL_HTTP, "image not available");
	else if (len && len != r->size)
		err = fail(UPDATE_FAIL_SIZE, "image size differs from the manifest");
	else
		err = writer_begin(r->size);
	while (!err && w.written < r->size) {
		int n = esp_http_client_read(c, (char *)buf, CHUNK);

		if (n <= 0)
			err = fail(UPDATE_FAIL_HTTP, "download interrupted");
		else
			err = writer_write(buf, n);
		set_progress(w.written, r->size);
	}
	if (c)
		http_done(c);
	free(buf);
	if (err)
		writer_abort();
	else
		err = writer_end(r->has_sha ? r->sha256 : NULL);
	return err;
}

static void download_job(void)
{
	struct update_release r;
	char url[URL_MAX];
	const char *err;

	LOCKED(r = st.release);
	if (esp_get_free_heap_size() < HEAP_KEEP_MQTT) {
		mqtt_pause(true);
		vTaskDelay(pdMS_TO_TICKS(MQTT_RELEASE_MS));
	}
	image_url(url, sizeof(url), &r);
	ESP_LOGI(TAG, "download %s, free heap %lu B", url, (unsigned long)esp_get_free_heap_size());
	if (esp_get_free_heap_size() < HEAP_MIN)
		err = fail(UPDATE_FAIL_HTTP, "not enough free memory");
	else
		err = download(url, &r);
	ESP_LOGI(TAG, "minimum free heap %lu B", (unsigned long)esp_get_minimum_free_heap_size());
	mqtt_pause(false);
	if (err) {
		write_failed(err);
		return;
	}
	if (written(UPDATE_SRC_DOWNLOAD) == UPDATE_OK && !w.confirm)
		install(UPDATE_SRC_DOWNLOAD);
}

static void update_task(void *arg)
{
	if ((uintptr_t)arg == JOB_CHECK)
		check_job();
	else
		download_job();
	vTaskDelete(NULL);
}

static int start_job(enum job job)
{
	if (xTaskCreatePinnedToCore(update_task, "update", TASK_STACK, (void *)(uintptr_t)job, PRIO_TLS, NULL,
				    CORE_NET) == pdPASS)
		return UPDATE_OK;
	set_state(UPDATE_ERROR, update_err_str(UPDATE_ERR_MEMORY));
	return UPDATE_ERR_MEMORY;
}

int update_check(void)
{
	char url[URL_MAX];
	int err;

	if (!manifest_url(url, sizeof(url)))
		return UPDATE_ERR_NO_SOURCE;
	if (!wifi_up())
		return UPDATE_ERR_NO_WIFI;
	err = claim(UPDATE_CHECKING);
	return err ? err : start_job(JOB_CHECK);
}

int update_install(bool local)
{
	char url[URL_MAX];
	bool available;
	int err;

	LOCKED(available = st.available);
	if (!available || !manifest_url(url, sizeof(url)))
		return UPDATE_ERR_NO_RELEASE;
	err = claim_writer(!local && !secure(url) && settings_get(SET_UPDATE_CONFIRM));
	return err ? err : start_job(JOB_DOWNLOAD);
}

void update_source_changed(void)
{
	LOCKED(st.available = false; memset(&st.release, 0, sizeof(st.release)); st.last_check = 0);
	if (check_timer && esp_timer_restart(check_timer, SOURCE_CHECK_US) != ESP_OK)
		esp_timer_start_once(check_timer, SOURCE_CHECK_US);
	app_changed();
}

static void periodic(void *arg)
{
	char url[URL_MAX];
	int64_t next = CHECK_PERIOD_US;
	int err;

	if (settings_get(SET_UPDATE_CHECK) && manifest_url(url, sizeof(url))) {
		err = update_check();
		if (err == UPDATE_ERR_NO_WIFI || err == UPDATE_ERR_BUSY || err == UPDATE_ERR_MEMORY)
			next = RETRY_CHECK_US;
	}
	esp_timer_start_once(check_timer, next);
}

void update_start(void)
{
	const esp_timer_create_args_t t = { .callback = periodic, .name = "upd_check" };

	if (esp_timer_create(&t, &check_timer) == ESP_OK)
		esp_timer_start_once(check_timer, FIRST_CHECK_US);
}

void update_get(struct update_status *s)
{
	LOCKED(*s = st);
}

void update_summary(struct update_summary *s)
{
	LOCKED(s->state = st.state; s->progress = st.progress; s->available = st.available; s->error = st.error;
	       memcpy(s->version, st.release.version, sizeof(s->version));
	       memcpy(s->build, st.release.build, sizeof(s->build)));
}

// ---- upload ----

static esp_err_t upload_reply(httpd_req_t *req, const char *status, const char *state, const char *err)
{
	cJSON *j;

	if (err)
		return api_send_error(req, status, err);
	j = cJSON_CreateObject();
	cJSON_AddBoolToObject(j, "ok", true);
	cJSON_AddStringToObject(j, "state", state);
	return api_send_json(req, j, status);
}

static const char *receive(httpd_req_t *req)
{
	char buf[CHUNK];
	int left = req->content_len;
	const char *err = writer_begin(left);

	while (!err && left > 0) {
		int n = left < (int)sizeof(buf) ? left : (int)sizeof(buf);

		if (!web_recv(req, buf, n)) {
			err = fail(UPDATE_FAIL_WRITE, "receive failed");
			break;
		}
		err = writer_write((uint8_t *)buf, n);
		left -= n;
		set_progress(req->content_len - left, req->content_len);
	}
	if (err) {
		writer_abort();
		return err;
	}
	return writer_end(NULL);
}

static esp_err_t update_upload(httpd_req_t *req)
{
	const char *msg;
	int err;

	if (req->content_len <= 0)
		return upload_reply(req, "400 Bad Request", NULL, "empty body");
	err = claim_writer(settings_get(SET_UPDATE_CONFIRM));
	if (err)
		return upload_reply(req, "409 Conflict", NULL, update_err_str(err));
	msg = receive(req);
	if (msg) {
		write_failed(msg);
		return upload_reply(req, w.fail == UPDATE_FAIL_WRITE ? "500 Internal Server Error" :
					       "400 Bad Request", NULL, msg);
	}
	err = written(UPDATE_SRC_UPLOAD);
	if (err)
		return upload_reply(req, "409 Conflict", NULL, update_err_str(err));
	if (w.confirm)
		return upload_reply(req, "202 Accepted", "confirm", NULL);
	upload_reply(req, "200 OK", "installing", NULL);
	install(UPDATE_SRC_UPLOAD);
	return ESP_OK;
}

// ---- REST ----

static cJSON *release_json(const struct update_release *r)
{
	cJSON *o = cJSON_CreateObject();

	cJSON_AddStringToObject(o, "version", r->version);
	cJSON_AddStringToObject(o, "build", r->build);
	cJSON_AddStringToObject(o, "image", r->image);
	cJSON_AddNumberToObject(o, "size", r->size);
	cJSON_AddStringToObject(o, "notes", r->notes);
	return o;
}

static esp_err_t update_get_handler(httpd_req_t *req)
{
	struct update_status *s = malloc(sizeof(*s));
	cJSON *j;
	char build[UPDATE_BUILD_MAX];

	if (!s)
		return api_send_error(req, "500 Internal Server Error", "out of memory");
	update_get(s);
	snprintf(build, sizeof(build), "0x%08lx", (unsigned long)OPENRINSE_BUILD_ID);
	j = cJSON_CreateObject();
	cJSON_AddStringToObject(j, "version", update_version());
	cJSON_AddStringToObject(j, "build", build);
	cJSON_AddBoolToObject(j, "dirty", OPENRINSE_BUILD_DIRTY);
	cJSON_AddItemToObject(j, "available", s->available ? release_json(&s->release) : cJSON_CreateNull());
	cJSON_AddStringToObject(j, "state", update_state_str(s->state));
	cJSON_AddNumberToObject(j, "progress", s->progress);
	if (s->error)
		cJSON_AddStringToObject(j, "error", s->error);
	else
		cJSON_AddNullToObject(j, "error");
	if (s->last_check)
		cJSON_AddNumberToObject(j, "last_check", (double)s->last_check);
	else
		cJSON_AddNullToObject(j, "last_check");
	free(s);
	return api_send_json(req, j, NULL);
}

static const char *err_status(int err)
{
	switch (err) {
	case UPDATE_ERR_NO_SOURCE:
	case UPDATE_ERR_NO_RELEASE:
		return "400 Bad Request";
	case UPDATE_ERR_MEMORY:
		return "500 Internal Server Error";
	default:
		return "409 Conflict";
	}
}

static esp_err_t job_reply(httpd_req_t *req, int err)
{
	cJSON *j;

	if (err)
		return api_send_error(req, err_status(err), update_err_str(err));
	j = cJSON_CreateObject();
	cJSON_AddBoolToObject(j, "ok", true);
	return api_send_json(req, j, NULL);
}

static esp_err_t check_post(httpd_req_t *req)
{
	return job_reply(req, update_check());
}

static esp_err_t install_post(httpd_req_t *req)
{
	return job_reply(req, update_install(false));
}

// Cross-site form posts cannot send this type without a CORS preflight
static esp_err_t upload_post(httpd_req_t *req)
{
	char t[32] = "";

	if (httpd_req_get_hdr_value_str(req, "Content-Type", t, sizeof(t)) != ESP_OK ||
	    strncmp(t, "application/octet-stream", 24))
		return api_send_error(req, "415 Unsupported Media Type", "Content-Type application/octet-stream required");
	return update_upload(req);
}

static esp_err_t confirm_get_handler(httpd_req_t *req)
{
	struct confirm_info c;
	cJSON *j = cJSON_CreateObject();

	confirm_get(&c);
	if (c.type != CONFIRM_NONE)
		cJSON_AddStringToObject(j, "type", confirm_type_str(c.type));
	else
		cJSON_AddNullToObject(j, "type");
	cJSON_AddStringToObject(j, "detail", c.detail);
	cJSON_AddNumberToObject(j, "remaining_s", c.remaining_s);
	cJSON_AddBoolToObject(j, "safe_mode", sys_safe_mode());
	return api_send_json(req, j, NULL);
}

void update_register(void)
{
	web_register("/api/update", HTTP_GET, update_get_handler, WEB_AUTH);
	web_register("/api/update/check", HTTP_POST, check_post, WEB_AUTH | WEB_JSON);
	web_register("/api/update/install", HTTP_POST, install_post, WEB_AUTH | WEB_JSON);
	web_register("/api/update/upload", HTTP_POST, upload_post, WEB_AUTH);
	web_register("/api/confirm", HTTP_GET, confirm_get_handler, WEB_AUTH);
}

// ---- settings and texts ----

// owner/repository
bool update_repo_valid(const char *s)
{
	const char *slash = strchr(s, '/');

	if (!*s)
		return true;
	if (!slash || slash == s || !slash[1] || strchr(slash + 1, '/'))
		return false;
	for (; *s; s++)
		if (!isalnum((unsigned char)*s) && !strchr("/._-", *s))
			return false;
	return true;
}

bool update_url_valid(const char *s)
{
	if (!*s)
		return true;
	if (strncmp(s, "http://", 7) && strncmp(s, "https://", 8))
		return false;
	for (; *s; s++)
		if (*s <= ' ' || *s > '~')
			return false;
	return true;
}

const char *update_err_str(int err)
{
	static const char *const names[] = {
		[UPDATE_OK] = "OK",
		[UPDATE_ERR_BUSY] = "update busy",
		[UPDATE_ERR_CYCLE] = "cycle running or start waiting",
		[UPDATE_ERR_STM32] = "STM32 update running",
		[UPDATE_ERR_PENDING] = "running image not yet marked valid",
		[UPDATE_ERR_CONFIRM] = "another confirmation is pending",
		[UPDATE_ERR_NO_SOURCE] = "no update source: set update_repo or update_url",
		[UPDATE_ERR_NO_RELEASE] = "no newer release known",
		[UPDATE_ERR_NO_WIFI] = "no network connection",
		[UPDATE_ERR_MEMORY] = "out of memory",
		[UPDATE_ERR_NO_IMAGE] = "no other firmware",
	};

	return (unsigned)err < sizeof(names) / sizeof(names[0]) ? names[err] : "?";
}

const char *update_state_str(int state)
{
	static const char *const names[] = {
		[UPDATE_IDLE] = "idle", [UPDATE_CHECKING] = "checking", [UPDATE_DOWNLOADING] = "downloading",
		[UPDATE_CONFIRM] = "confirm", [UPDATE_INSTALLING] = "installing", [UPDATE_ERROR] = "error",
	};

	return (unsigned)state < sizeof(names) / sizeof(names[0]) ? names[state] : "?";
}

