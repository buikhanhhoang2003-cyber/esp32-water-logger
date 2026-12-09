#include "device_config.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "nvs.h"
#include "sdkconfig.h"

#define NAMESPACE "devcfg"

static const char *TAG = "CONFIG";

static void copy(char *target, size_t size, const char *source)
{
    snprintf(target, size, "%s", source != NULL ? source : "");
}

void device_config_defaults(device_config_t *config)
{
    memset(config, 0, sizeof(*config));
    copy(config->building, sizeof(config->building), CONFIG_LOGGER_BUILDING_ID);
    copy(config->station, sizeof(config->station), CONFIG_LOGGER_STATION_ID);
    copy(config->wifi_ssid, sizeof(config->wifi_ssid), CONFIG_LOGGER_WIFI_SSID);
    copy(config->wifi_password, sizeof(config->wifi_password), CONFIG_LOGGER_WIFI_PASSWORD);
    copy(config->mqtt_uri, sizeof(config->mqtt_uri), CONFIG_LOGGER_MQTT_URI);
    copy(config->mqtt_user, sizeof(config->mqtt_user), CONFIG_LOGGER_MQTT_USER);
    copy(config->mqtt_password, sizeof(config->mqtt_password), CONFIG_LOGGER_MQTT_PASSWORD);
    config->poll_ms = CONFIG_LOGGER_POLL_MS;
#if CONFIG_LOGGER_AUTO_ASSIGN
    config->auto_assign = true;
#endif
}

static void load_string(nvs_handle_t handle, const char *key, char *target, size_t size)
{
    char saved[DEVICE_CONFIG_URI_MAX + 1];
    size_t length = sizeof(saved);

    if (size > sizeof(saved)) {
        return;
    }
    /* Into a scratch buffer: a failed read must not leave the default half overwritten. */
    if (nvs_get_str(handle, key, saved, &length) == ESP_OK && length <= size) {
        memcpy(target, saved, length);
    }
}

esp_err_t device_config_load(device_config_t *config)
{
    nvs_handle_t handle;
    meter_t meters[METER_MAX_COUNT];
    size_t length = sizeof(meters);
    uint32_t poll_ms;
    uint8_t flag;
    esp_err_t err;
    esp_err_t result = ESP_OK;

    device_config_defaults(config);
    err = nvs_open(NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;  /* nothing saved yet */
    }
    if (err != ESP_OK) {
        return err;
    }
    load_string(handle, "building", config->building, sizeof(config->building));
    load_string(handle, "station", config->station, sizeof(config->station));
    load_string(handle, "wifi_ssid", config->wifi_ssid, sizeof(config->wifi_ssid));
    load_string(handle, "wifi_pass", config->wifi_password, sizeof(config->wifi_password));
    load_string(handle, "mqtt_uri", config->mqtt_uri, sizeof(config->mqtt_uri));
    load_string(handle, "mqtt_user", config->mqtt_user, sizeof(config->mqtt_user));
    load_string(handle, "mqtt_pass", config->mqtt_password, sizeof(config->mqtt_password));
    if (nvs_get_u32(handle, "poll_ms", &poll_ms) == ESP_OK && poll_ms >= DEVICE_CONFIG_POLL_MIN_MS &&
        poll_ms <= DEVICE_CONFIG_POLL_MAX_MS) {
        config->poll_ms = poll_ms;
    }
    if (nvs_get_u8(handle, "auto_assign", &flag) == ESP_OK) {
        config->auto_assign = flag != 0;
    }
    err = nvs_get_blob(handle, "meters", meters, &length);
    if (err == ESP_OK) {
        size_t count = length / sizeof(meter_t);
        if (length % sizeof(meter_t) == 0 && meter_list_check(meters, count) == NULL) {
            memcpy(config->meters, meters, length);
            config->meter_count = count;
            meter_list_sort(config->meters, config->meter_count);
        } else {
            ESP_LOGE(TAG, "Saved meter list is invalid; starting with no meters");
            result = ESP_ERR_INVALID_STATE;
        }
    } else if (err != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGE(TAG, "Saved meter list unreadable (%s); starting with no meters", esp_err_to_name(err));
        result = ESP_ERR_INVALID_STATE;
    }
    nvs_close(handle);
    return result;
}

esp_err_t device_config_save(const device_config_t *config)
{
    nvs_handle_t handle;
    esp_err_t err;

    if (config == NULL || meter_list_check(config->meters, config->meter_count) != NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    err = nvs_open(NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }
    /* Each step runs only while the previous ones succeeded. */
    err = nvs_set_str(handle, "building", config->building);
    err = err == ESP_OK ? nvs_set_str(handle, "station", config->station) : err;
    err = err == ESP_OK ? nvs_set_str(handle, "wifi_ssid", config->wifi_ssid) : err;
    err = err == ESP_OK ? nvs_set_str(handle, "wifi_pass", config->wifi_password) : err;
    err = err == ESP_OK ? nvs_set_str(handle, "mqtt_uri", config->mqtt_uri) : err;
    err = err == ESP_OK ? nvs_set_str(handle, "mqtt_user", config->mqtt_user) : err;
    err = err == ESP_OK ? nvs_set_str(handle, "mqtt_pass", config->mqtt_password) : err;
    err = err == ESP_OK ? nvs_set_u32(handle, "poll_ms", config->poll_ms) : err;
    err = err == ESP_OK ? nvs_set_u8(handle, "auto_assign", config->auto_assign ? 1 : 0) : err;
    if (err == ESP_OK) {
        if (config->meter_count > 0) {
            err = nvs_set_blob(handle, "meters", config->meters, config->meter_count * sizeof(meter_t));
        } else {
            /* No saved list loads as an empty one. */
            err = nvs_erase_key(handle, "meters");
            err = err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : err;
        }
    }
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}

esp_err_t device_config_erase(void)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NAMESPACE, NVS_READWRITE, &handle);

    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_erase_all(handle);
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}

bool device_config_network_differs(const device_config_t *a, const device_config_t *b)
{
    return strcmp(a->wifi_ssid, b->wifi_ssid) != 0 || strcmp(a->wifi_password, b->wifi_password) != 0 ||
           strcmp(a->mqtt_uri, b->mqtt_uri) != 0 || strcmp(a->mqtt_user, b->mqtt_user) != 0 ||
           strcmp(a->mqtt_password, b->mqtt_password) != 0;
}
