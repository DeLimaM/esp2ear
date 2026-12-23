#include "settings.h"

#include <string.h>

#include "esp_check.h"
#include "nvs.h"
#include "nvs_flash.h"

#define LEVEL_DEFAULT (-32) /* -12 dB */

static nvs_handle_t store;
static bool known;
static uint8_t set_id[ASHA_ID_BYTES];
static volatile int8_t level = LEVEL_DEFAULT;

void settings_load(void)
{
    esp_err_t outcome = nvs_flash_init();
    if (outcome == ESP_ERR_NVS_NO_FREE_PAGES || outcome == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        outcome = nvs_flash_init();
    }
    ESP_ERROR_CHECK(outcome);
    ESP_ERROR_CHECK(nvs_open("asha", NVS_READWRITE, &store));
    size_t size = sizeof set_id;
    known = nvs_get_blob(store, "set", set_id, &size) == ESP_OK && size == sizeof set_id;
    int8_t stored;
    if (nvs_get_i8(store, "level", &stored) == ESP_OK)
        level = stored;
}

bool settings_set_id(uint8_t id[ASHA_ID_BYTES])
{
    memcpy(id, set_id, sizeof set_id);
    return known;
}

void settings_store_set_id(const uint8_t id[ASHA_ID_BYTES])
{
    known = id != NULL;
    if (known) {
        memcpy(set_id, id, sizeof set_id);
        nvs_set_blob(store, "set", set_id, sizeof set_id);
    } else {
        nvs_erase_key(store, "set");
    }
    nvs_commit(store);
}

int8_t settings_level(void)
{
    return level;
}

void settings_set_level(int8_t value)
{
    level = value;
    nvs_set_i8(store, "level", value);
    nvs_commit(store);
}
