#pragma once

#include <stdint.h>

#include "esp_err.h"

/* Records of the meter readings and heartbeats, to the broker.
 *
 * A record goes into the flash queue first and leaves it only once the broker acknowledged it,
 * so nothing is lost while offline or across a power cut. Main task only. */

/* Opens the queue. Without it records are sent directly and lost while offline. */
esp_err_t records_init(void);
/* Queues a record of this cycle's readings. */
void records_store(void);
/* Sends queued records, oldest first, until the queue is empty, the broker does not acknowledge,
 * or deadline_us (esp_timer time) passes. Returns how many were sent. */
unsigned records_send(int64_t deadline_us);
/* Sends a heartbeat when the last one is CONFIG_LOGGER_HEARTBEAT_S old. */
void records_heartbeat(void);
