#include <string.h>

#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/constant_time.h"
#include "mbedtls/platform_util.h"
#include "nvs.h"
#include "psa/crypto.h"

#include "app.h"
#include "auth.h"
#include "evlog.h"

static const char *TAG = "auth";

#define NVS_NS			"auth"
#define NVS_KEY			"pw"
#define SALT_LEN		16
#define HASH_LEN		32
#define ITERATIONS		2000	// target 100..300 ms per verify; time logged at the first derivation
#define FAIL_DELAY_MS		1000

struct stored {
	uint32_t iterations;
	uint8_t salt[SALT_LEN];
	uint8_t hash[HASH_LEN];
};

static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static struct stored pw;
static bool is_set;
static uint32_t seq;
static bool timed;

#define LOCKED(stmt)	do { taskENTER_CRITICAL(&lock); stmt; taskEXIT_CRITICAL(&lock); } while (0)

static bool derive(const char *pass, const struct stored *p, uint8_t out[HASH_LEN])
{
	psa_key_derivation_operation_t op = PSA_KEY_DERIVATION_OPERATION_INIT;
	int64_t t0 = esp_timer_get_time();
	bool ok;

	ok = psa_key_derivation_setup(&op, PSA_ALG_PBKDF2_HMAC(PSA_ALG_SHA_256)) == PSA_SUCCESS &&
	     psa_key_derivation_input_integer(&op, PSA_KEY_DERIVATION_INPUT_COST, p->iterations) == PSA_SUCCESS &&
	     psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_SALT, p->salt, SALT_LEN) == PSA_SUCCESS &&
	     psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_PASSWORD, (const uint8_t *)pass,
					    strlen(pass)) == PSA_SUCCESS &&
	     psa_key_derivation_output_bytes(&op, out, HASH_LEN) == PSA_SUCCESS;
	psa_key_derivation_abort(&op);
	if (!timed) {
		timed = true;
		ESP_LOGI(TAG, "PBKDF2 %lu iterations: %lld ms", (unsigned long)p->iterations,
			 (esp_timer_get_time() - t0) / 1000);
	}
	return ok;
}

static bool length_ok(const char *pass)
{
	size_t n = strnlen(pass, AUTH_PASS_MAX + 1);

	return n >= AUTH_PASS_MIN && n <= AUTH_PASS_MAX;
}

static void changed(bool set)
{
	LOCKED(seq++);
	evlog_esp(EV_AUTH_CHANGE, set, 0);
	app_changed();
}

void auth_init(void)
{
	struct stored p;
	size_t len = sizeof(p);
	nvs_handle_t h;

	if (psa_crypto_init() != PSA_SUCCESS)
		ESP_LOGE(TAG, "psa_crypto_init failed");
	if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK)
		return;
	if (nvs_get_blob(h, NVS_KEY, &p, &len) == ESP_OK && len == sizeof(p) && p.iterations) {
		pw = p;
		is_set = true;
	}
	nvs_close(h);
}

bool auth_is_set(void)
{
	bool v;

	LOCKED(v = is_set);
	return v;
}

bool auth_set(const char *pass)
{
	struct stored p = { .iterations = ITERATIONS };
	nvs_handle_t h;
	esp_err_t err;

	if (!length_ok(pass))
		return false;
	esp_fill_random(p.salt, SALT_LEN);
	if (!derive(pass, &p, p.hash))
		return false;
	err = nvs_open(NVS_NS, NVS_READWRITE, &h);
	if (err == ESP_OK) {
		err = nvs_set_blob(h, NVS_KEY, &p, sizeof(p));
		if (err == ESP_OK)
			err = nvs_commit(h);
		nvs_close(h);
	}
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "store: %s", esp_err_to_name(err));
		return false;
	}
	LOCKED(pw = p; is_set = true);
	mbedtls_platform_zeroize(&p, sizeof(p));
	changed(true);
	return true;
}

void auth_clear(void)
{
	nvs_handle_t h;

	if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
		nvs_erase_key(h, NVS_KEY);
		nvs_commit(h);
		nvs_close(h);
	}
	LOCKED(memset(&pw, 0, sizeof(pw)); is_set = false);
	changed(false);
}

bool auth_check(const char *pass)
{
	struct stored p;
	uint8_t hash[HASH_LEN];
	bool set, ok;

	LOCKED(p = pw; set = is_set);
	if (!set || !length_ok(pass))
		return false;
	ok = derive(pass, &p, hash) && !mbedtls_ct_memcmp(hash, p.hash, HASH_LEN);
	mbedtls_platform_zeroize(hash, sizeof(hash));
	mbedtls_platform_zeroize(&p, sizeof(p));
	return ok;
}

uint32_t auth_seq(void)
{
	uint32_t v;

	LOCKED(v = seq);
	return v;
}

void auth_failed(uint8_t src, uint32_t ip)
{
	evlog_esp(EV_AUTH_FAIL, src, ip);
	vTaskDelay(pdMS_TO_TICKS(FAIL_DELAY_MS));
}
