#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "meter.h"

/* JSON documents the logger sends: records, heartbeats and the pieces command replies reuse.
 * Pure encoding, no I/O, so it also builds and runs on a PC (firmware/test/test_host.c). */

/* "2026-10-10T04:44:10Z" plus the terminating NUL. */
#define TELEMETRY_TS_LEN 21

/* Identifies one record; the server drops duplicates by (device ID from the topic, seq).
 * Records and heartbeats carry no device ID: their topic ends in it. */
typedef struct {
    const char *building;  /* NULL or "": the record carries "building": null */
    const char *station;   /* the same for "station" */
    uint32_t seq;
    uint32_t boot;
    int64_t uptime_s;
    const char *ts;       /* ISO-8601 UTC time of the measurement; NULL while the clock is not set */
} telemetry_meta_t;

typedef struct {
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

/* Callers release every returned string with telemetry_free(). NULL on error or when larger
 * than max_bytes.
 *
 * Record: {"building","station","seq","boot","uptime_s","ts",
 *          "meters":[{"type":"electric","addr":11,"status":"ok","voltage_v":..,"current_a":..,
 *                     "power_w":..,"energy_kwh":..},
 *                    {"type":"water","addr":51,"status":"unsupported","total_m3":null,"flow_m3h":null}]} */
char *telemetry_record(const telemetry_meta_t *meta, const meter_t meters[], const meter_reading_t readings[],
                       size_t count, size_t max_bytes);
char *telemetry_heartbeat(const telemetry_heartbeat_t *heartbeat, const meter_t meters[],
                          const meter_reading_t readings[], size_t count, size_t max_bytes);
/* A record queued before the clock was set carries "ts": null. If it was made during the
 * current boot, its measurement time follows from its uptime: returns the record with "ts"
 * filled in, or NULL when nothing can or needs to be changed. */
char *telemetry_fill_ts(const char *record, uint32_t boot, int64_t uptime_now_s, int64_t now_epoch_s,
                        size_t max_bytes);
void telemetry_free(char *payload);

/* Building blocks for command replies; NULL / false when out of memory. */
/* The "meters" array of a record: readings with values. */
cJSON *telemetry_readings_json(const meter_t meters[], const meter_reading_t readings[], size_t count);
/* The meter list without readings: [{"type":"electric","addr":11}, ...]. */
cJSON *telemetry_meter_list_json(const meter_t meters[], size_t count);
/* Adds `key`: [addresses...] to object. */
bool telemetry_add_addresses(cJSON *object, const char *key, const uint8_t addresses[], size_t count);
/* Adds `key`: value, or `key`: null when value is NULL. */
bool telemetry_add_string_or_null(cJSON *object, const char *key, const char *value);
