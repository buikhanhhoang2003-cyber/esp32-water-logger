#include "network.h"

#include <stdio.h>

#include "cJSON.h"
#include "commands.h"
#include "device.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "mqtt_link.h"
#include "sdkconfig.h"
#include "settings.h"
#include "telemetry.h"
#include "wifi_link.h"

#define ACK_TIMEOUT_MS 5000
#define TOPIC_MAX 128

static const char *TAG = "NETWORK";
static bool configured;
static char records_topic[TOPIC_MAX];
static char heartbeat_topic[TOPIC_MAX];
static char response_topic[TOPIC_MAX];
static char config_topic[TOPIC_MAX];
static bool config_changed = true;
static uint32_t config_published_for;   /* mqtt_link_connections() when config/<id> was last published */

/* "<prefix>/<device id>", or "" when the prefix is empty (that topic is switched off). */
static void device_topic(char topic[TOPIC_MAX], const char *prefix)
{
    topic[0] = '\0';
    if (prefix[0] != '\0') {
        snprintf(topic, TOPIC_MAX, "%s/%s", prefix, device_id());
    }
}

static void on_command(const char *json, size_t length)
{
    commands_post(COMMAND_FROM_MQTT, json, length);
}

static esp_err_t start_mqtt(const device_config_t *config)
{
    static char status_topic[TOPIC_MAX];
    static char command_topic[TOPIC_MAX];
    static char online[96];
    static char offline[96];
    mqtt_link_config_t link = {
        .uri = config->mqtt_uri,
        .client_id = device_id(),
        .username = config->mqtt_user,
        .password = config->mqtt_password,
        .status_topic = status_topic,
        .online_message = online,
        .offline_message = offline,
        .command_topic = command_topic,
        .on_command = on_command,
        .reconnect_ms = CONFIG_LOGGER_MQTT_RECONNECT_MS,
    };

    device_topic(records_topic, CONFIG_LOGGER_MQTT_TOPIC);
    device_topic(heartbeat_topic, CONFIG_LOGGER_MQTT_HEARTBEAT_TOPIC);
    device_topic(status_topic, CONFIG_LOGGER_MQTT_STATUS_TOPIC);
    device_topic(command_topic, CONFIG_LOGGER_MQTT_COMMAND_TOPIC);
    device_topic(response_topic, CONFIG_LOGGER_MQTT_RESPONSE_TOPIC);
    device_topic(config_topic, CONFIG_LOGGER_MQTT_CONFIG_TOPIC);
    snprintf(online, sizeof(online), "{\"device_id\":\"%s\",\"online\":true}", device_id());
    snprintf(offline, sizeof(offline), "{\"device_id\":\"%s\",\"online\":false}", device_id());
    return mqtt_link_start(&link);
}

esp_err_t network_start(void)
{
    const device_config_t *config = settings();
    esp_err_t err = esp_netif_init();

    if (CONFIG_LOGGER_MQTT_TOPIC[0] == '\0') {
        ESP_LOGE(TAG, "MQTT telemetry topic is empty; records cannot be sent (Water logger menu)");
    }
    if (err == ESP_OK) {
        err = esp_event_loop_create_default();
    }
    if (err == ESP_OK) {
        err = wifi_link_start(config->wifi_ssid, config->wifi_password);
    }
    configured = config->wifi_ssid[0] != '\0' && config->mqtt_uri[0] != '\0';
    if (err == ESP_OK && !configured) {
        ESP_LOGW(TAG, "No %s configured; records stay in the queue",
                 config->wifi_ssid[0] == '\0' ? "Wi-Fi network" : "broker");
    } else if (err == ESP_OK) {
        err = start_mqtt(config);
    }
    if (err != ESP_OK) {
        configured = false;
        ESP_LOGW(TAG, "Network/MQTT startup failed; records stay in the queue: %s", esp_err_to_name(err));
        return err;
    }
    if (config->wifi_ssid[0] != '\0') {
        device_clock_start();
    }
    return ESP_OK;
}

bool network_configured(void)
{
    return configured;
}

bool network_online(void)
{
    return mqtt_link_connected();
}

status_net_t network_led_state(void)
{
    int rssi;

    if (!configured) {
        return STATUS_NET_OFFLINE;
    }
    if (mqtt_link_connected()) {
        return STATUS_NET_ONLINE;
    }
    return wifi_link_rssi(&rssi) ? STATUS_NET_BROKER_CONNECTING : STATUS_NET_WIFI_CONNECTING;
}

esp_err_t network_reply(const char *json, bool wait_ack)
{
    if (response_topic[0] == '\0') {
        return ESP_ERR_INVALID_STATE;
    }
    return wait_ack ? mqtt_link_publish_acked(response_topic, json, 1, ACK_TIMEOUT_MS)
                    : mqtt_link_publish(response_topic, json, 1, false);
}

esp_err_t network_send_record(const char *payload)
{
    if (records_topic[0] == '\0') {
        return ESP_ERR_INVALID_STATE;
    }
    return mqtt_link_publish_acked(records_topic, payload, CONFIG_LOGGER_MQTT_QOS, ACK_TIMEOUT_MS);
}

esp_err_t network_send_heartbeat(const char *payload)
{
    if (heartbeat_topic[0] == '\0') {
        return ESP_ERR_INVALID_STATE;
    }
    return mqtt_link_publish(heartbeat_topic, payload, 0, false);
}

void network_config_changed(void)
{
    config_changed = true;
}

/* Settings without passwords and the meter list: what the server needs to know. */
static char *config_document(void)
{
    const device_config_t *config = settings();
    cJSON *root = cJSON_CreateObject();
    cJSON *meters = telemetry_meter_list_json(config->meters, config->meter_count);
    char *text = NULL;

    if (root != NULL && meters != NULL && cJSON_AddStringToObject(root, "device_id", device_id()) != NULL &&
        cJSON_AddStringToObject(root, "firmware", device_firmware()) != NULL &&
        cJSON_AddStringToObject(root, "building", config->building) != NULL &&
        cJSON_AddStringToObject(root, "station", config->station) != NULL &&
        cJSON_AddNumberToObject(root, "poll_ms", config->poll_ms) != NULL &&
        cJSON_AddBoolToObject(root, "auto_assign", config->auto_assign) != NULL &&
        cJSON_AddItemToObject(root, "meters", meters)) {
        meters = NULL;
        text = cJSON_PrintUnformatted(root);
    }
    cJSON_Delete(meters);
    cJSON_Delete(root);
    return text;
}

void network_publish_config(void)
{
    char *document;

    if (config_topic[0] == '\0' || !mqtt_link_connected() ||
        (!config_changed && config_published_for == mqtt_link_connections())) {
        return;
    }
    document = config_document();
    if (document == NULL) {
        return;
    }
    if (mqtt_link_publish(config_topic, document, 1, true) == ESP_OK) {
        config_changed = false;
        config_published_for = mqtt_link_connections();
    }
    cJSON_free(document);
}
