#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "meter.h"

/* Settings that can change without building new firmware, kept in the "devcfg" namespace of
 * the default NVS partition. A setting never saved takes its value from the Water logger menu
 * (sdkconfig), so a board flashed with a filled-in sdkconfig works without the app.
 *
 * Wi-Fi and broker settings are only changed over USB (Smart Home Monitor); the meter list,
 * building, station, poll interval and automatic assignment also over MQTT.
 *
 * building + station name the board for people (e.g. "building_1" / "T1-01"); the device ID from
 * the MAC address stays the technical identity (MQTT client ID, topics), so a typo here cannot make
 * two boards collide on the broker. */

#define DEVICE_CONFIG_BUILDING_MAX 32
#define DEVICE_CONFIG_STATION_MAX 32
#define DEVICE_CONFIG_SSID_MAX 32
#define DEVICE_CONFIG_WIFI_PASSWORD_MAX 63
#define DEVICE_CONFIG_URI_MAX 128
#define DEVICE_CONFIG_USER_MAX 64
#define DEVICE_CONFIG_MQTT_PASSWORD_MAX 64
#define DEVICE_CONFIG_POLL_MIN_MS 2000
#define DEVICE_CONFIG_POLL_MAX_MS 3600000

typedef struct {
    char building[DEVICE_CONFIG_BUILDING_MAX + 1];
    char station[DEVICE_CONFIG_STATION_MAX + 1];
    char wifi_ssid[DEVICE_CONFIG_SSID_MAX + 1];
    char wifi_password[DEVICE_CONFIG_WIFI_PASSWORD_MAX + 1];
    char mqtt_uri[DEVICE_CONFIG_URI_MAX + 1];
    char mqtt_user[DEVICE_CONFIG_USER_MAX + 1];
    char mqtt_password[DEVICE_CONFIG_MQTT_PASSWORD_MAX + 1];
    uint32_t poll_ms;
    bool auto_assign;
    size_t meter_count;
    meter_t meters[METER_MAX_COUNT];   /* ascending address order */
} device_config_t;

/* Values from the Water logger menu, empty meter list. */
void device_config_defaults(device_config_t *config);
/* Defaults overridden by whatever was saved. Call after nvs_flash_init(). A saved meter list
 * that fails meter_list_check() is ignored (empty list) and reported as ESP_ERR_INVALID_STATE;
 * config is filled in either way. */
esp_err_t device_config_load(device_config_t *config);
/* Saves every setting; nothing is written when the meter list is invalid. */
esp_err_t device_config_save(const device_config_t *config);
/* Forgets every saved setting: the next load returns the defaults. */
esp_err_t device_config_erase(void);

/* True when Wi-Fi or broker settings differ, i.e. applying b needs a restart. */
bool device_config_network_differs(const device_config_t *a, const device_config_t *b);
