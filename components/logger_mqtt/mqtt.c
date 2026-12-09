#include "mqtt.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_wifi_default.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "mqtt_client.h"
#include "sdkconfig.h"

#define KEEPALIVE_S 30
#define ACK_QUEUE_LENGTH 8
#define SCAN_MAX_APS 20

static const char *TAG = "MQTT";
static esp_mqtt_client_handle_t client;
static esp_netif_t *sta_netif;
static esp_event_handler_instance_t wifi_handler;
static esp_event_handler_instance_t ip_handler;
static bool wifi_initialized;
static bool wifi_started;
static bool mqtt_started;
static bool broker_configured;
static atomic_bool connected;
static atomic_bool stopping;
static atomic_bool scanning;
static atomic_uint connections;
static QueueHandle_t acks;          /* msg_id of every acknowledged publish */
static mqtt_command_handler_t command_handler;
static char ssid[33];
static char client_id[33];
static char status_topic[128];
static char command_topic[128];
static char online_message[96];
static char offline_message[96];
/* A command message being put together from MQTT_EVENT_DATA fragments. */
static char command[MQTT_COMMAND_MAX + 1];
static bool command_wanted;

static const char *disconnect_hint(uint8_t reason)
{
    switch (reason) {
    case WIFI_REASON_NO_AP_FOUND:
        return "SSID not found: check the name and range, and that the network has 2.4 GHz (ESP32 has no 5 GHz)";
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
        return "authentication failed: check the Wi-Fi password";
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
        return "network security not supported: use WPA2/WPA3-Personal, not Enterprise";
    case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
    case WIFI_REASON_BEACON_TIMEOUT:
        return "signal too weak or lost";
    case WIFI_REASON_ASSOC_LEAVE:
        return "left the network on request";
    default:
        return "see wifi_err_reason_t in esp_wifi_types_generic.h";
    }
}

static void on_wifi(void *arg, esp_event_base_t base, int32_t event_id, void *data)
{
    (void)arg;
    if (atomic_load(&stopping)) {
        return;
    }
    if (base == WIFI_EVENT && (event_id == WIFI_EVENT_STA_START ||
                               event_id == WIFI_EVENT_STA_DISCONNECTED)) {
        if (event_id == WIFI_EVENT_STA_DISCONNECTED) {
            const wifi_event_sta_disconnected_t *event = data;
            if (!atomic_load(&scanning)) {
                ESP_LOGW(TAG, "Wi-Fi not connected, reason %u: %s", event->reason, disconnect_hint(event->reason));
            }
        }
        /* No SSID: the driver only runs for scans. During a scan mqtt_wifi_scan() reconnects. */
        if (ssid[0] == '\0' || atomic_load(&scanning)) {
            return;
        }
        ESP_LOGW(TAG, "Wi-Fi connecting to \"%s\"", ssid);
        esp_err_t err = esp_wifi_connect();
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Wi-Fi connect request failed: %s", esp_err_to_name(err));
        }
    } else if (base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ESP_LOGI(TAG, "Wi-Fi connected");
    }
}

static esp_err_t start_wifi(const mqtt_settings_t *settings)
{
    esp_err_t err;
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    wifi_config_t wifi = {0};
    const char *password = settings->wifi_password != NULL ? settings->wifi_password : "";

    if (strlen(ssid) > 32 || strlen(password) > 63) {
        return ESP_ERR_INVALID_ARG;
    }
    sta_netif = esp_netif_create_default_wifi_sta();
    if (sta_netif == NULL) {
        return ESP_ERR_NO_MEM;
    }
    err = esp_wifi_init(&init);
    if (err != ESP_OK) {
        return err;
    }
    wifi_initialized = true;
    /* The driver warns ten times a second while the network is out of range; on_wifi logs the
     * reason of every failed attempt instead. */
    esp_log_level_set("wifi", ESP_LOG_ERROR);
    err = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL, &wifi_handler);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi, NULL, &ip_handler);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err != ESP_OK) {
        return err;
    }
    if (ssid[0] != '\0') {
        memcpy(wifi.sta.ssid, ssid, strlen(ssid));
        memcpy(wifi.sta.password, password, strlen(password));
        err = esp_wifi_set_config(WIFI_IF_STA, &wifi);
        if (err != ESP_OK) {
            return err;
        }
    }
    err = esp_wifi_start();
    wifi_started = (err == ESP_OK);
    return err;
}

static void on_data(esp_mqtt_event_handle_t event)
{
    if (command_handler == NULL) {
        return;
    }
    if (event->current_data_offset == 0) {
        command_wanted = event->topic_len == (int)strlen(command_topic) &&
                         memcmp(event->topic, command_topic, (size_t)event->topic_len) == 0;
        if (command_wanted && event->total_data_len > MQTT_COMMAND_MAX) {
            ESP_LOGW(TAG, "Command of %d bytes ignored: at most %d", event->total_data_len, MQTT_COMMAND_MAX);
            command_wanted = false;
        }
    }
    if (!command_wanted || event->current_data_offset + event->data_len > MQTT_COMMAND_MAX) {
        return;
    }
    memcpy(command + event->current_data_offset, event->data, (size_t)event->data_len);
    if (event->current_data_offset + event->data_len == event->total_data_len) {
        command[event->total_data_len] = '\0';
        command_wanted = false;
        command_handler(command, (size_t)event->total_data_len);
    }
}

static void on_mqtt(void *arg, esp_event_base_t base, int32_t event_id, void *data)
{
    esp_mqtt_event_handle_t event = data;

    (void)arg;
    (void)base;
    if (event_id == MQTT_EVENT_CONNECTED) {
        atomic_store(&connected, true);
        atomic_fetch_add(&connections, 1);
        ESP_LOGI(TAG, "Connected as %s", client_id);
        if (status_topic[0] != '\0' &&
            esp_mqtt_client_enqueue(event->client, status_topic, online_message, 0, 1, 1, true) < 0) {
            ESP_LOGW(TAG, "Online status not queued");
        }
        if (command_topic[0] != '\0' && command_handler != NULL &&
            esp_mqtt_client_subscribe(event->client, command_topic, 1) < 0) {
            ESP_LOGW(TAG, "Subscription to %s failed", command_topic);
        }
    } else if (event_id == MQTT_EVENT_DISCONNECTED || event_id == MQTT_EVENT_ERROR) {
        atomic_store(&connected, false);
        ESP_LOGW(TAG, "Disconnected, event=%ld", (long)event_id);
    } else if (event_id == MQTT_EVENT_PUBLISHED && acks != NULL) {
        xQueueSend(acks, &event->msg_id, 0);
    } else if (event_id == MQTT_EVENT_DATA) {
        on_data(event);
    }
}

esp_err_t mqtt_init(const mqtt_settings_t *settings, mqtt_command_handler_t on_command)
{
    esp_err_t err;
    esp_mqtt_client_config_t config = {0};
    const char *device_id = settings != NULL ? settings->device_id : NULL;

    if (device_id == NULL || device_id[0] == '\0' || strlen(device_id) >= sizeof(client_id)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (client != NULL || sta_netif != NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    atomic_store(&stopping, false);
    snprintf(ssid, sizeof(ssid), "%s", settings->wifi_ssid != NULL ? settings->wifi_ssid : "");
    snprintf(client_id, sizeof(client_id), "%s", device_id);
    command_handler = on_command;
    broker_configured = ssid[0] != '\0' && settings->mqtt_uri != NULL && settings->mqtt_uri[0] != '\0';
    err = start_wifi(settings);
    if (err != ESP_OK) {
        goto fail;
    }
    if (!broker_configured) {
        ESP_LOGW(TAG, "No %s configured; records stay in the queue", ssid[0] == '\0' ? "Wi-Fi network" : "broker");
        return ESP_OK;
    }
    if (CONFIG_LOGGER_MQTT_STATUS_TOPIC[0] != '\0') {
        snprintf(status_topic, sizeof(status_topic), "%s/%s", CONFIG_LOGGER_MQTT_STATUS_TOPIC, device_id);
        snprintf(online_message, sizeof(online_message), "{\"device_id\":\"%s\",\"online\":true}", device_id);
        snprintf(offline_message, sizeof(offline_message), "{\"device_id\":\"%s\",\"online\":false}", device_id);
        config.session.last_will.topic = status_topic;
        config.session.last_will.msg = offline_message;
        config.session.last_will.qos = 1;
        config.session.last_will.retain = 1;
    }
    if (CONFIG_LOGGER_MQTT_COMMAND_TOPIC[0] != '\0') {
        snprintf(command_topic, sizeof(command_topic), "%s/%s", CONFIG_LOGGER_MQTT_COMMAND_TOPIC, device_id);
    }
    acks = xQueueCreate(ACK_QUEUE_LENGTH, sizeof(int));
    if (acks == NULL) {
        err = ESP_ERR_NO_MEM;
        goto fail;
    }
    config.broker.address.uri = settings->mqtt_uri;
    config.broker.verification.crt_bundle_attach = esp_crt_bundle_attach;
    config.credentials.client_id = client_id;
    config.credentials.username = settings->mqtt_user;
    config.credentials.authentication.password = settings->mqtt_password;
    config.session.keepalive = KEEPALIVE_S;
    config.network.reconnect_timeout_ms = CONFIG_LOGGER_MQTT_RECONNECT_MS;
    /* Commands such as a full meter list arrive in one piece. */
    config.buffer.size = 2048;
    /* Unacknowledged records live in the flash queue; the outbox only holds messages in flight. */
    config.outbox.limit = 8192;
    client = esp_mqtt_client_init(&config);
    if (client == NULL) {
        ESP_LOGE(TAG, "MQTT client initialization failed; check broker URI, configuration, and available memory");
        err = ESP_FAIL;
        goto fail;
    }
    err = esp_mqtt_client_register_event(client, ESP_EVENT_ANY_ID, on_mqtt, NULL);
    if (err != ESP_OK) {
        goto fail;
    }
    err = esp_mqtt_client_start(client);
    if (err != ESP_OK) {
        goto fail;
    }
    mqtt_started = true;
    return ESP_OK;

fail:
    mqtt_deinit();
    return err;
}

bool mqtt_configured(void)
{
    return broker_configured;
}

bool mqtt_is_connected(void)
{
    return client != NULL && atomic_load(&connected);
}

uint32_t mqtt_connections(void)
{
    return atomic_load(&connections);
}

static esp_err_t publish_error(int result)
{
    return result == -2 ? ESP_ERR_NO_MEM : ESP_FAIL;
}

esp_err_t mqtt_publish_acked(const char *topic, const char *payload, int qos, uint32_t timeout_ms)
{
    TickType_t deadline;
    int msg_id;
    int acked;

    if (topic == NULL || topic[0] == '\0' || payload == NULL || qos < 0 || qos > 2) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!mqtt_is_connected()) {
        return ESP_ERR_INVALID_STATE;
    }
    /* Acknowledgements of earlier publishes that timed out are of no use any more. */
    xQueueReset(acks);
    msg_id = esp_mqtt_client_publish(client, topic, payload, (int)strlen(payload), qos, 0);
    if (msg_id < 0) {
        return publish_error(msg_id);
    }
    if (qos == 0) {
        return ESP_OK;
    }
    deadline = xTaskGetTickCount() + pdMS_TO_TICKS(timeout_ms);
    for (;;) {
        TickType_t remaining = deadline - xTaskGetTickCount();
        if ((int32_t)remaining <= 0 || xQueueReceive(acks, &acked, remaining) != pdTRUE) {
            return ESP_ERR_TIMEOUT;
        }
        if (acked == msg_id) {
            return ESP_OK;
        }
    }
}

esp_err_t mqtt_publish(const char *topic, const char *payload, int qos, bool retain)
{
    int msg_id;

    if (topic == NULL || topic[0] == '\0' || payload == NULL || qos < 0 || qos > 2) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!mqtt_is_connected()) {
        return ESP_ERR_INVALID_STATE;
    }
    /* store=true: without it esp-mqtt refuses to enqueue QoS 0 messages (returns -1). */
    msg_id = esp_mqtt_client_enqueue(client, topic, payload, (int)strlen(payload), qos, retain ? 1 : 0, true);
    return msg_id < 0 ? publish_error(msg_id) : ESP_OK;
}

bool mqtt_wifi_rssi(int *rssi)
{
    wifi_ap_record_t ap;

    if (rssi == NULL || !wifi_started || esp_wifi_sta_get_ap_info(&ap) != ESP_OK) {
        return false;
    }
    *rssi = ap.rssi;
    return true;
}

bool mqtt_wifi_ip(char out[16])
{
    esp_netif_ip_info_t info;

    if (sta_netif == NULL || esp_netif_get_ip_info(sta_netif, &info) != ESP_OK || info.ip.addr == 0) {
        return false;
    }
    snprintf(out, 16, IPSTR, IP2STR(&info.ip));
    return true;
}

static const char *auth_name(wifi_auth_mode_t mode)
{
    switch (mode) {
    case WIFI_AUTH_OPEN:
        return "open";
    case WIFI_AUTH_WEP:
        return "wep";
    case WIFI_AUTH_WPA_PSK:
        return "wpa";
    case WIFI_AUTH_WPA2_PSK:
        return "wpa2";
    case WIFI_AUTH_WPA_WPA2_PSK:
        return "wpa_wpa2";
    case WIFI_AUTH_WPA3_PSK:
        return "wpa3";
    case WIFI_AUTH_WPA2_WPA3_PSK:
        return "wpa2_wpa3";
    case WIFI_AUTH_WPA2_ENTERPRISE:
    case WIFI_AUTH_WPA3_ENT_192:
        return "enterprise";
    default:
        return "other";
    }
}

esp_err_t mqtt_wifi_scan(mqtt_ap_t aps[], size_t capacity, size_t *count)
{
    static wifi_ap_record_t records[SCAN_MAX_APS];
    wifi_scan_config_t scan = {.show_hidden = false};
    wifi_ap_record_t current;
    uint16_t number = SCAN_MAX_APS;
    bool associated;
    esp_err_t err;

    if (aps == NULL || count == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *count = 0;
    if (!wifi_started) {
        return ESP_ERR_INVALID_STATE;
    }
    associated = esp_wifi_sta_get_ap_info(&current) == ESP_OK;
    atomic_store(&scanning, true);
    if (!associated && ssid[0] != '\0') {
        /* A connection attempt in progress blocks the scan. */
        esp_wifi_disconnect();
        vTaskDelay(pdMS_TO_TICKS(200));
    }
    err = esp_wifi_scan_start(&scan, true);
    if (err == ESP_ERR_WIFI_STATE) {
        vTaskDelay(pdMS_TO_TICKS(500));
        err = esp_wifi_scan_start(&scan, true);
    }
    if (err == ESP_OK) {
        err = esp_wifi_scan_get_ap_records(&number, records);
    }
    atomic_store(&scanning, false);
    if (!associated && ssid[0] != '\0') {
        esp_wifi_connect();
    }
    if (err != ESP_OK) {
        return err;
    }
    /* The driver sorts by signal strength; the same SSID from several access points shows once. */
    for (uint16_t index = 0; index < number && *count < capacity; ++index) {
        bool seen = records[index].ssid[0] == '\0';
        for (size_t earlier = 0; !seen && earlier < *count; ++earlier) {
            seen = strcmp(aps[earlier].ssid, (const char *)records[index].ssid) == 0;
        }
        if (seen) {
            continue;
        }
        mqtt_ap_t *ap = &aps[(*count)++];
        snprintf(ap->ssid, sizeof(ap->ssid), "%s", (const char *)records[index].ssid);
        ap->rssi = records[index].rssi;
        ap->channel = records[index].primary;
        ap->auth = auth_name(records[index].authmode);
    }
    return ESP_OK;
}

void mqtt_deinit(void)
{
    atomic_store(&stopping, true);
    atomic_store(&connected, false);
    if (client != NULL) {
        if (mqtt_started) {
            esp_err_t err = esp_mqtt_client_stop(client);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "MQTT stop failed: %s", esp_err_to_name(err));
            }
            mqtt_started = false;
        }
        esp_mqtt_client_destroy(client);
        client = NULL;
    }
    if (wifi_started) {
        esp_wifi_stop();
        wifi_started = false;
    }
    if (ip_handler != NULL) {
        esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, ip_handler);
        ip_handler = NULL;
    }
    if (wifi_handler != NULL) {
        esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_handler);
        wifi_handler = NULL;
    }
    if (wifi_initialized) {
        esp_wifi_deinit();
        wifi_initialized = false;
    }
    if (sta_netif != NULL) {
        esp_netif_destroy_default_wifi(sta_netif);
        sta_netif = NULL;
    }
    if (acks != NULL) {
        vQueueDelete(acks);
        acks = NULL;
    }
}
