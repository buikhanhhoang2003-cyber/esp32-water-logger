#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "status_led.h"

/* Wi-Fi, the broker connection and the topics, all of them <prefix>/<kind>/<device id> so that
 * a subscription to +/+/<id> sees everything of one logger:
 *   readings/<id> records (QoS 1, acknowledged)              heartbeat/<id> board state (QoS 0)
 *   status/<id>   online/offline (retained, last will)     config/<id>    settings (retained)
 *   cmd/<id>      commands in (to commands_post())         resp/<id>      command replies */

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
/* Sends a record to readings/<id>, returning once the broker acknowledged it. */
esp_err_t network_send_record(const char *payload);
/* Sends a heartbeat to heartbeat/<id> without waiting. */
esp_err_t network_send_heartbeat(const char *payload);

/* The settings changed: publish config/<id> again. */
void network_config_changed(void);
/* Publishes config/<id> when it changed or the broker connection is new. Main task. */
void network_publish_config(void);
