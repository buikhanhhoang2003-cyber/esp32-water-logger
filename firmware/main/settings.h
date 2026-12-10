#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "device_config.h"
#include "esp_err.h"

/* The configuration the logger runs with: loaded from NVS at start, changed by commands.
 * Main task only. */

/* Loads the saved settings (defaults from menuconfig for what was never saved). Needs NVS. */
esp_err_t settings_init(void);
const device_config_t *settings(void);
/* Saves `updated` and runs with it from now on: a new meter list is read from the next cycle,
 * the retained configuration is published again. Wi-Fi and broker settings take effect after a
 * restart (settings_restart_required()). Nothing changes when saving fails. */
esp_err_t settings_apply(const device_config_t *updated);
/* Saved Wi-Fi or broker settings differ from the ones the board started with. */
bool settings_restart_required(void);
/* Forgets the saved settings; they apply after a restart. */
esp_err_t settings_erase(void);
/* How long a read cycle may take before the system LED shows a fault: long enough for a cycle
 * in which every meter times out and a backlog drains. */
uint32_t settings_stall_ms(void);
void settings_log(void);
