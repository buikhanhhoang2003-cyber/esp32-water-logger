#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "meter.h"
#include "telemetry.h"

/* Upkeep of the RS485 bus beyond reading the configured meters: finding devices nobody
 * configured, and giving a new meter (factory address 1) the address of the position it
 * replaces. Electric meters only: there is no water meter profile yet. */

#define METER_BUS_MAX_FOUND 32

typedef enum {
    METER_BUS_NEW_NONE,     /* nothing answers at address 1 */
    METER_BUS_NEW_WAITING,  /* a DDSU666 answers at address 1 and was not placed automatically */
    METER_BUS_NEW_GARBLED,  /* address 1 answers garbled: probably several new meters at once */
} meter_bus_new_t;

/* Starts a sweep of addresses 2-99 except the configured electric meters. */
void meter_bus_scan_begin(const room_address_t rooms[], size_t count);
/* Probes further addresses while one more probe fits before deadline_us (esp_timer time);
 * returns true once the sweep is complete. */
bool meter_bus_scan_continue(int64_t deadline_us);
bool meter_bus_scan_done(void);
/* Addresses that answered during the sweep, in ascending order. */
size_t meter_bus_scan_found(const uint8_t **addresses);

/* Call after each read cycle. Asks address 1; when a DDSU666 answers there, `assign` is set
 * and exactly one position's electric meter has timed out two cycles in a row (no other just
 * went silent, and its address stays silent when asked once more), moves the new meter to
 * that address and reads it into `readings`, marked with event "assigned". Returns the index
 * of the room it filled, or -1. */
int meter_bus_handle_new(const room_address_t rooms[], room_reading_t readings[], size_t count, bool assign);
meter_bus_new_t meter_bus_new_state(void);
/* "none", "waiting" or "garbled". */
const char *meter_bus_new_name(meter_bus_new_t state);
