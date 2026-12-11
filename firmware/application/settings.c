#include "settings.h"

#include <string.h>

#include "esp_log.h"
#include "meters.h"
#include "network.h"
#include "status_led.h"

static const char *TAG = "SETTINGS";
static device_config_t current;
/* Wi-Fi and broker settings the network was started with. */
static device_config_t started;

esp_err_t settings_init(void)
{
    esp_err_t err = device_config_load(&current);

    /* ESP_ERR_INVALID_STATE: the saved meter list was invalid, device_config logged it. */
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "Saved settings unreadable (%s): using the defaults", esp_err_to_name(err));
    }
    started = current;
    return err;
}

const device_config_t *settings(void)
{
    return &current;
}

static bool meters_differ(const device_config_t *a, const device_config_t *b)
{
    return a->meter_count != b->meter_count ||
           memcmp(a->meters, b->meters, a->meter_count * sizeof(meter_t)) != 0;
}

esp_err_t settings_apply(const device_config_t *updated)
{
    bool meter_list_changed = meters_differ(&current, updated);
    esp_err_t err = device_config_save(updated);

    if (err != ESP_OK) {
        return err;
    }
    current = *updated;
    if (meter_list_changed) {
        meters_list_changed();
    }
    status_led_set_stall(settings_stall_ms());
    network_config_changed();
    return ESP_OK;
}

bool settings_restart_required(void)
{
    return device_config_network_differs(&started, &current);
}

esp_err_t settings_erase(void)
{
    return device_config_erase();
}

uint32_t settings_stall_ms(void)
{
    return 3 * current.poll_ms + 120000;
}

void settings_log(void)
{
    ESP_LOGI(TAG, "Building=%s station=%s poll=%lu ms Wi-Fi=\"%s\" broker=\"%s\"", current.building,
             current.station, (unsigned long)current.poll_ms, current.wifi_ssid, current.mqtt_uri);
}
