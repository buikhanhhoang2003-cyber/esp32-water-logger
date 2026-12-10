#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "status_led.h"

/* Wi-Fi, the broker connection and the per-device topics:
 *   status/<id>   online/offline (retained, last will)     config/<id>   settings (retained)
 *   cmd/<id>      commands in (to commands_post())         resp/<id>     command replies
 * Records and heartbeats go to fixed topics (records.c). */

/* Starts Wi-Fi with the saved settings and, when a broker is set, the MQTT client and SNTP.
 * A failure leaves the logger offline: records stay in the queue. */
esp_err_t network_start(void);
/* A Wi-Fi network and a broker are set, so the logger is meant to be online. */
bool network_configured(void);
bool network_online(void);
/* For the network LED: cheap, called from the LED task. */
status_net_t network_led_state(void);

/* Sends a command reply to resp/<id>; wait_ack: return only once the broker acknowledged it. */
esp_err_t network_reply(const char *json, bool wait_ack);
/* Publishes `payload` to `topic`, waiting for the broker's acknowledgement (records). */
esp_err_t network_publish_acked(const char *topic, const char *payload, int qos);
/* Publishes without waiting (heartbeats). */
esp_err_t network_publish(const char *topic, const char *payload, int qos);

/* The settings changed: publish config/<id> again. */
void network_config_changed(void);
/* Publishes config/<id> when it changed or the broker connection is new. Main task. */
void network_publish_config(void);
