#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "telemetry.h"

/* This board: identity, firmware, clock and restart. */

/* Sets the device ID (menuconfig, or ESP32_XXXXXX from the MAC) and initializes NVS. */
esp_err_t device_init(void);
/* MQTT client ID and name in every record. */
const char *device_id(void);
/* Version from firmware/version.txt, e.g. "V01.00.00". */
const char *device_firmware(void);
/* Why the board last started: "power_on", "software", "panic", ... */
const char *device_reset_reason(void);
int64_t device_uptime_s(void);

/* Starts SNTP (when a server is configured); the clock is valid once it answered. */
void device_clock_start(void);
/* Wall-clock time; false while SNTP has not set the clock. */
bool device_clock(int64_t *epoch_s);
/* The current time as "2026-12-09T03:00:00Z"; false (and ts untouched) while the clock is not set. */
bool device_clock_text(char ts[TELEMETRY_TS_LEN]);

/* Waits a moment so a reply can still leave the board, then restarts. */
void device_restart(const char *why) __attribute__((noreturn));
