#include "mqtt_link.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "mqtt_client.h"

#define KEEPALIVE_S 30
#define ACK_QUEUE_LENGTH 8
#define TOPIC_MAX 128

static const char *TAG = "MQTT";
static esp_mqtt_client_handle_t client;
static atomic_bool connected;
static atomic_uint connections;
static QueueHandle_t acks;          /* msg_id of every acknowledged publish */
static mqtt_link_handler_t command_handler;
static char client_id[33];
static char status_topic[TOPIC_MAX];
static char command_topic[TOPIC_MAX];
static char online_message[128];
/* A command message being put together from MQTT_EVENT_DATA fragments. */
static char command[MQTT_LINK_MESSAGE_MAX + 1];
static bool command_wanted;

static void on_data(esp_mqtt_event_handle_t event)
{
    if (command_handler == NULL) {
        return;
    }
    if (event->current_data_offset == 0) {
        command_wanted = event->topic_len == (int)strlen(command_topic) &&
                         memcmp(event->topic, command_topic, (size_t)event->topic_len) == 0;
        if (command_wanted && event->total_data_len > MQTT_LINK_MESSAGE_MAX) {
            ESP_LOGW(TAG, "Command of %d bytes ignored: at most %d", event->total_data_len, MQTT_LINK_MESSAGE_MAX);
            command_wanted = false;
        }
    }
    if (!command_wanted || event->current_data_offset + event->data_len > MQTT_LINK_MESSAGE_MAX) {
        return;
    }
    memcpy(command + event->current_data_offset, event->data, (size_t)event->data_len);
    if (event->current_data_offset + event->data_len == event->total_data_len) {
        command[event->total_data_len] = '\0';
        command_wanted = false;
        command_handler(command, (size_t)event->total_data_len);
    }
}

static void on_event(void *arg, esp_event_base_t base, int32_t event_id, void *data)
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

static bool copy(char *target, size_t size, const char *value)
{
    value = value != NULL ? value : "";
    return snprintf(target, size, "%s", value) < (int)size;
}

esp_err_t mqtt_link_start(const mqtt_link_config_t *settings)
{
    esp_mqtt_client_config_t config = {0};
    esp_err_t err;

    if (settings == NULL || settings->uri == NULL || settings->client_id == NULL ||
        !copy(client_id, sizeof(client_id), settings->client_id) ||
        !copy(status_topic, sizeof(status_topic), settings->status_topic) ||
        !copy(command_topic, sizeof(command_topic), settings->command_topic) ||
        !copy(online_message, sizeof(online_message), settings->online_message)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (client != NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    command_handler = settings->on_command;
    acks = xQueueCreate(ACK_QUEUE_LENGTH, sizeof(int));
    if (acks == NULL) {
        return ESP_ERR_NO_MEM;
    }
    if (status_topic[0] != '\0') {
        /* esp-mqtt copies the last will. */
        config.session.last_will.topic = status_topic;
        config.session.last_will.msg = settings->offline_message;
        config.session.last_will.qos = 1;
        config.session.last_will.retain = 1;
    }
    config.broker.address.uri = settings->uri;
    config.broker.verification.crt_bundle_attach = esp_crt_bundle_attach;
    config.credentials.client_id = client_id;
    config.credentials.username = settings->username;
    config.credentials.authentication.password = settings->password;
    config.session.keepalive = KEEPALIVE_S;
    config.network.reconnect_timeout_ms = (int)settings->reconnect_ms;
    /* Commands such as a full meter list arrive in one piece. */
    config.buffer.size = 2048;
    /* Unacknowledged records live in the flash queue; the outbox only holds messages in flight. */
    config.outbox.limit = 8192;
    client = esp_mqtt_client_init(&config);
    if (client == NULL) {
        ESP_LOGE(TAG, "Client initialization failed; check broker URI, configuration, and available memory");
        err = ESP_FAIL;
        goto fail;
    }
    err = esp_mqtt_client_register_event(client, ESP_EVENT_ANY_ID, on_event, NULL);
    if (err == ESP_OK) {
        err = esp_mqtt_client_start(client);
    }
    if (err == ESP_OK) {
        return ESP_OK;
    }

fail:
    if (client != NULL) {
        esp_mqtt_client_destroy(client);
        client = NULL;
    }
    vQueueDelete(acks);
    acks = NULL;
    return err;
}

bool mqtt_link_connected(void)
{
    return client != NULL && atomic_load(&connected);
}

uint32_t mqtt_link_connections(void)
{
    return atomic_load(&connections);
}

static esp_err_t publish_error(int result)
{
    return result == -2 ? ESP_ERR_NO_MEM : ESP_FAIL;
}

static esp_err_t check_publish(const char *topic, const char *payload, int qos)
{
    if (topic == NULL || topic[0] == '\0' || payload == NULL || qos < 0 || qos > 2) {
        return ESP_ERR_INVALID_ARG;
    }
    return mqtt_link_connected() ? ESP_OK : ESP_ERR_INVALID_STATE;
}

esp_err_t mqtt_link_publish(const char *topic, const char *payload, int qos, bool retain)
{
    esp_err_t err = check_publish(topic, payload, qos);
    int msg_id;

    if (err != ESP_OK) {
        return err;
    }
    /* store=true: without it esp-mqtt refuses to enqueue QoS 0 messages (returns -1). */
    msg_id = esp_mqtt_client_enqueue(client, topic, payload, (int)strlen(payload), qos, retain ? 1 : 0, true);
    return msg_id < 0 ? publish_error(msg_id) : ESP_OK;
}

esp_err_t mqtt_link_publish_acked(const char *topic, const char *payload, int qos, uint32_t timeout_ms)
{
    esp_err_t err = check_publish(topic, payload, qos);
    TickType_t deadline;
    int msg_id;
    int acked;

    if (err != ESP_OK) {
        return err;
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
