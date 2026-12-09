#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "meter.h"
#include "telemetry.h"

/* Upkeep of the RS485 bus beyond reading the configured meters: checking which configured
 * addresses answer, and giving a new meter (factory address 1) the address of the electric meter
 * it replaces. Electric meters only: there is no water meter profile yet. Not thread-safe: use it
 * from the task that reads the meters. */

#define METER_BUS_MAX_FOUND METER_MAX_COUNT

typedef enum {
    METER_BUS_NEW_NONE,     /* nothing answers at address 1 */
    METER_BUS_NEW_WAITING,  /* a DDSU666 answers at address 1 and was not placed automatically */
    METER_BUS_NEW_GARBLED,  /* address 1 answers garbled: probably several new meters at once */
} meter_bus_new_t;

/* Starts a check of the addresses in the meter list, one probe each; with an empty list there
 * is nothing to check and the scan is done at once. Call it again whenever the meter list
 * changes: it also forgets which meters were silent. */
void meter_bus_scan_begin(const meter_t meters[], size_t count);
/* Probes further listed addresses while one more probe fits before deadline_us (esp_timer
 * time); returns true once every listed address has been asked. */
bool meter_bus_scan_continue(int64_t deadline_us);
bool meter_bus_scan_done(void);
/* Address the scan asks next; 0 when no scan is running. */
unsigned meter_bus_scan_next(void);
/* Listed addresses that answered (any frame, even garbled) and that stayed silent, ascending. */
size_t meter_bus_scan_found(const uint8_t **addresses);
size_t meter_bus_scan_missing(const uint8_t **addresses);

/* Call after each read cycle. Asks address 1; when a DDSU666 answers there, `assign` is set
 * and exactly one configured electric meter has timed out two cycles in a row (no other just
 * went silent, and its address stays silent when asked once more), moves the new meter to
 * that address and reads it into `readings`, marked with event "assigned". Returns the index
 * of the meter it filled, or -1. */
int meter_bus_handle_new(const meter_t meters[], meter_reading_t readings[], size_t count, bool assign);
meter_bus_new_t meter_bus_new_state(void);
/* "none", "waiting" or "garbled". */
const char *meter_bus_new_name(meter_bus_new_t state);
