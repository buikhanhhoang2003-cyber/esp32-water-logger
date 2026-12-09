#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "meter.h"

/* "2026-10-10T04:44:10Z" plus the terminating NUL. */
#define TELEMETRY_TS_LEN 21

typedef struct {
    bool valid;
    double value;
} measurement_t;

/* Last reading of one meter. Electric meters fill voltage_v..energy_kwh, water meters
 * total_m3 and flow_m3h. */
typedef struct {
    const char *status;   /* "ok", "timeout", ..., "unsupported" (no profile for this type yet) */
    const char *event;    /* "assigned": a new meter took this address during this cycle; else NULL */
    measurement_t voltage_v;
    measurement_t current_a;
    measurement_t power_w;
    measurement_t energy_kwh;
    measurement_t total_m3;
    measurement_t flow_m3h;
} meter_reading_t;

/* Identifies one record; the server drops duplicates by (device_id, seq). */
typedef struct {
    const char *device_id;
    const char *building;  /* NULL or "": the record carries "building": null */
    const char *station;   /* the same for "station" */
    uint32_t seq;
    uint32_t boot;
    int64_t uptime_s;
    const char *ts;       /* ISO-8601 UTC time of the measurement; NULL while the clock is not set */
} telemetry_meta_t;

typedef struct {
    const char *device_id;
    const char *building;
    const char *station;
    const char *firmware;
    const char *ts;
    const char *reset_reason;
    uint32_t boot;
    int64_t uptime_s;
    bool rssi_valid;
    int rssi;
    uint32_t free_heap;
    uint32_t min_free_heap;
    uint32_t queue_pending;
    uint32_t queue_dropped;
    const char *new_meter;        /* what answers at address 1: "none", "waiting" or "garbled" */
    bool scan_done;               /* every listed address has been asked */
    const uint8_t *scan_found;    /* listed addresses that answered the scan */
    size_t scan_found_count;
    const uint8_t *scan_missing;  /* listed addresses that stayed silent */
    size_t scan_missing_count;
} telemetry_heartbeat_t;

void telemetry_format_time(int64_t epoch_s, char out[TELEMETRY_TS_LEN]);
/* Adds `key`: [addresses...] to object; false when out of memory. */
bool telemetry_add_addresses(cJSON *object, const char *key, const uint8_t addresses[], size_t count);

/* Callers release every returned string with telemetry_free(). NULL on error or when larger
 * than max_bytes.
 *
 * Record: {"device_id","building","station","seq","boot","uptime_s","ts",
 *          "meters":[{"type":"electric","addr":11,"status":"ok","voltage_v":..,"current_a":..,
 *                     "power_w":..,"energy_kwh":..},
 *                    {"type":"water","addr":51,"status":"unsupported","total_m3":null,"flow_m3h":null}]} */
char *telemetry_serialize(const telemetry_meta_t *meta, const meter_t meters[],
                          const meter_reading_t readings[], size_t count, size_t max_bytes);
char *telemetry_heartbeat(const telemetry_heartbeat_t *heartbeat, const meter_t meters[],
                          const meter_reading_t readings[], size_t count, size_t max_bytes);

/* The "meters" array of a record, for command responses. NULL when out of memory. */
cJSON *telemetry_meters_json(const meter_t meters[], const meter_reading_t readings[], size_t count);

/* A record queued before the clock was set carries "ts": null. If it was made during the
 * current boot, its measurement time follows from its uptime: returns the record with "ts"
 * filled in, or NULL when nothing can or needs to be changed. */
char *telemetry_fill_ts(const char *record, uint32_t boot, int64_t uptime_now_s, int64_t now_epoch_s,
                        size_t max_bytes);

void telemetry_free(char *payload);
