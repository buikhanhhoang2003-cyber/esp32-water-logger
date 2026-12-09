#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

/* Wi-Fi and the MQTT client.
 *
 * The Wi-Fi driver always starts, so networks can be scanned before any is configured; it
 * connects when an SSID is set. The MQTT client starts when an SSID and a broker URI are set.
 * device_id is the MQTT client ID and names the per-device topics:
 *   <status topic>/<device_id>    retained {"online":true} on connect, {"online":false} as last will
 *   <command topic>/<device_id>   subscribed: each message is passed to the command handler */

typedef struct {
    const char *device_id;
    const char *wifi_ssid;
    const char *wifi_password;
    const char *mqtt_uri;
    const char *mqtt_user;
    const char *mqtt_password;
} mqtt_settings_t;

/* Called from the MQTT task with one complete command message (NUL-terminated). Keep it short:
 * copy the text and hand it to another task. */
typedef void (*mqtt_command_handler_t)(const char *json, size_t length);

#define MQTT_COMMAND_MAX 4096

typedef struct {
    char ssid[33];
    int8_t rssi;
    uint8_t channel;
    const char *auth;   /* "open", "wpa2", "wpa3", ... */
} mqtt_ap_t;

esp_err_t mqtt_init(const mqtt_settings_t *settings, mqtt_command_handler_t on_command);
/* An SSID and a broker URI are set, so the logger is meant to be online. */
bool mqtt_configured(void);
bool mqtt_is_connected(void);
/* Number of successful broker connections since start: changes on every reconnect. */
uint32_t mqtt_connections(void);

/* QoS 1/2: returns ESP_OK only once the broker acknowledged the message (PUBACK/PUBCOMP),
 * ESP_ERR_TIMEOUT when it did not within timeout_ms. QoS 0: ESP_OK once written to the
 * socket. Call from one task at a time. */
esp_err_t mqtt_publish_acked(const char *topic, const char *payload, int qos, uint32_t timeout_ms);
/* Fire and forget. */
esp_err_t mqtt_publish(const char *topic, const char *payload, int qos, bool retain);

/* Signal strength of the access point; false while Wi-Fi is not connected. */
bool mqtt_wifi_rssi(int *rssi);
/* Dotted IPv4 address; false while there is none. */
bool mqtt_wifi_ip(char out[16]);
/* Blocking scan (a few seconds), strongest networks first. Interrupts a connection attempt in
 * progress and resumes it afterwards; an established connection stays up. */
esp_err_t mqtt_wifi_scan(mqtt_ap_t aps[], size_t capacity, size_t *count);
void mqtt_deinit(void);
