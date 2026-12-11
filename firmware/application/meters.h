#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "meter.h"

/* The meters of settings()->meters on the RS485 bus: reading them every cycle, giving a new
 * meter the address of the one it replaces, and checking the listed addresses in idle time.
 * Main task only. */

typedef struct {
    unsigned ok;        /* meters that answered */
    unsigned failed;    /* meters that were asked and did not answer properly */
} meters_tally_t;

/* What the bus upkeep sees, for heartbeats and the info command. */
typedef struct {
    const char *new_meter;      /* address 1: "none", "waiting" or "garbled" */
    bool scan_done;             /* every listed address has been asked */
    unsigned scan_next;         /* address asked next, 0 when no scan runs */
    const uint8_t *found;       /* listed addresses that answered the scan */
    size_t found_count;
    const uint8_t *missing;     /* listed addresses that stayed silent */
    size_t missing_count;
} meters_bus_state_t;

/* Starts the RS485 master. On failure the logger keeps running without readings. */
esp_err_t meters_init(void);
bool meters_bus_ready(void);
/* The meter list changed: forget old readings and check the new addresses. */
void meters_list_changed(void);
/* Ask every listed address again in idle time. ESP_ERR_INVALID_STATE without a bus. */
esp_err_t meters_rescan(void);

/* Reads every listed meter (one cycle) and handles a new meter at address 1. False when there
 * was nothing to read (no bus or no meters). */
bool meters_read(meters_tally_t *tally);
/* The last reading of settings()->meters[i]. */
const meter_reading_t *meters_readings(void);

/* Asks one more listed address if that fits before due_us (esp_timer time). False when no
 * scan is running or it would not fit: then there is time to wait instead. */
bool meters_scan_step(int64_t due_us);
void meters_bus_state(meters_bus_state_t *state);
void meters_log_list(void);
