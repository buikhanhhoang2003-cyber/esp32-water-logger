#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

/* One MQTT client connection to the broker, reconnecting on its own.
 *
 * On every connection it publishes `online_message` retained to `status_topic` (the broker
 * publishes `offline_message` there as the last will) and subscribes to `command_topic`, whose
 * messages go to `on_command`. Needs a network: start it after wifi_link_start(). */

#define MQTT_LINK_MESSAGE_MAX 4096

/* Called from the MQTT task with one complete message (NUL-terminated). Keep it short: copy the
 * text and hand it to another task. */
typedef void (*mqtt_link_handler_t)(const char *payload, size_t length);

typedef struct {
    const char *uri;              /* mqtt://host:port or mqtts://... */
    const char *client_id;
    const char *username;         /* NULL or "": no login */
    const char *password;
    const char *status_topic;     /* NULL or "": no online/offline status */
    const char *online_message;
    const char *offline_message;
    const char *command_topic;    /* NULL or "": no subscription */
    mqtt_link_handler_t on_command;
    uint32_t reconnect_ms;
} mqtt_link_config_t;

/* The strings are copied. */
esp_err_t mqtt_link_start(const mqtt_link_config_t *config);
bool mqtt_link_connected(void);
/* Successful connections since start: changes on every reconnect. */
uint32_t mqtt_link_connections(void);

/* Queues the message and returns; never blocks, so it may be called from any task. */
esp_err_t mqtt_link_publish(const char *topic, const char *payload, int qos, bool retain);
/* QoS 1/2: ESP_OK only once the broker acknowledged the message (PUBACK/PUBCOMP),
 * ESP_ERR_TIMEOUT when it did not within timeout_ms. QoS 0: ESP_OK once written to the socket.
 * Call from one task at a time. */
esp_err_t mqtt_link_publish_acked(const char *topic, const char *payload, int qos, uint32_t timeout_ms);
