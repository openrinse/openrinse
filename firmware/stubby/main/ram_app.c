// esp_driver_spi links these, but esp_mm and spi_flash leave them out of a pure RAM app
// (CONFIG_APP_BUILD_TYPE_PURE_RAM_APP). Results as in IDF for the ESP32: internal RAM is not cached
// (hal/esp32/cache_hal_esp32.c, esp_mm/esp_cache_msync.c); no PSRAM.
#include <stdbool.h>

#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_private/cache_utils.h"
#include "esp_private/esp_cache_private.h"

esp_err_t esp_cache_get_alignment(uint32_t heap_caps, size_t *out_alignment)
{
	*out_alignment = heap_caps & MALLOC_CAP_SPIRAM ? 4 : 0;
	return ESP_OK;
}

esp_err_t esp_cache_msync(void *addr, size_t size, int flags)
{
	return ESP_ERR_NOT_SUPPORTED;
}

bool spi_flash_cache_enabled(void)
{
	return false;
}
