#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The meters on this logger's RS485 bus: a type and a Modbus address each. The logger does not
 * know rooms; the server maps (device_id, address) to a room.
 *
 * Address 1 is never configured: new meters leave the factory with it, and the logger gives a
 * new meter there the address of a configured electric meter that went silent. The manual of
 * the DDSU666 allows 32 devices per bus. */
#define METER_MAX_COUNT 32
#define METER_NEW_ADDRESS 1
#define METER_MIN_ADDRESS 2
#define METER_MAX_ADDRESS 247

typedef enum {
    METER_ELECTRIC = 0,
    METER_WATER = 1,
} meter_type_t;

typedef struct {
    uint8_t type;     /* meter_type_t */
    uint8_t address;
} meter_t;

/* Outcome of the last attempt to read a meter; meter_status_name() gives the word used in
 * records and command replies. */
typedef enum {
    METER_STATUS_PENDING = 0,      /* "pending": not read yet since the list changed or the boot */
    METER_STATUS_OK,               /* "ok" */
    METER_STATUS_SIMULATED,        /* "simulated": test build without meters */
    METER_STATUS_TIMEOUT,          /* "timeout": nothing answered */
    METER_STATUS_INVALID_RESPONSE, /* "invalid_response": garbled frame */
    METER_STATUS_REJECTED,         /* "rejected": Modbus exception */
    METER_STATUS_ERROR,            /* "error": any other failure */
    METER_STATUS_UNSUPPORTED,      /* "unsupported": no reading profile for this type yet */
} meter_status_t;

typedef struct {
    bool valid;
    double value;
} measurement_t;

/* Last reading of one meter. Electric meters fill voltage_v..energy_kwh, water meters
 * total_m3 and flow_m3h. */
typedef struct {
    meter_status_t status;
    bool assigned;         /* a new meter took this address during this cycle */
    measurement_t voltage_v;
    measurement_t current_a;
    measurement_t power_w;
    measurement_t energy_kwh;
    measurement_t total_m3;
    measurement_t flow_m3h;
} meter_reading_t;

/* "electric" or "water"; NULL for an unknown type. */
const char *meter_type_name(unsigned type);
/* "ok", "timeout", ...; "unknown" for a value outside meter_status_t. */
const char *meter_status_name(meter_status_t status);
/* The meter answered with values (real or simulated). */
bool meter_status_answered(meter_status_t status);
/* A read was attempted and failed (pending and unsupported meters were not attempted). */
bool meter_status_failed(meter_status_t status);
/* Accepts "electric" and "water". */
bool meter_type_parse(const char *name, meter_type_t *type);

/* NULL when the list is valid (at most METER_MAX_COUNT meters, known types, addresses
 * METER_MIN_ADDRESS-METER_MAX_ADDRESS, each address once); otherwise what is wrong. */
const char *meter_list_check(const meter_t meters[], size_t count);
/* Ascending address order, so records and responses list meters the same way every time. */
void meter_list_sort(meter_t meters[], size_t count);
/* Index of the meter at `address`, or -1. */
int meter_list_find(const meter_t meters[], size_t count, unsigned address);

/* Index of the only entry whose `missing` flag is set: -1 when none is, -2 when several are. */
int meter_only_missing(const bool missing[], size_t count);
