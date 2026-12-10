#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

/* JSON commands from the USB link and from MQTT: {"id":..,"cmd":"..",...}.
 *
 * Both links queue what they receive; the main task runs the commands between read cycles, so
 * handlers need no locks, and sends each reply back the way its command came. The handlers are
 * in cmd_*.c; protocol in docs/giao-thuc-lenh.md. */

typedef enum {
    COMMAND_FROM_USB,
    COMMAND_FROM_MQTT,
} command_source_t;

/* Creates the queue and starts the USB link. */
esp_err_t commands_init(void);
/* Queues a command; any task. Dropped (and logged) when the queue is full. */
void commands_post(command_source_t source, const char *json, size_t length);
/* Waits up to wait_ms for a command, then runs every command waiting. Main task. */
void commands_run(uint32_t wait_ms);
/* Sends a message the way a command came; wait_ack: over MQTT, wait for the broker. */
void commands_send(command_source_t to, const char *json, bool wait_ack);
