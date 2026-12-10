#include "telemetry.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "cJSON.h"

static bool add_measurement(cJSON *object, const char *key, measurement_t reading)
{
    cJSON *value;

    if (reading.valid && isfinite(reading.value)) {
        value = cJSON_CreateNumber(reading.value);
    } else {
        value = cJSON_CreateNull();
    }
    if (value == NULL) {
        return false;
    }
    if (!cJSON_AddItemToObject(object, key, value)) {
        cJSON_Delete(value);
        return false;
    }
    return true;
}

static bool add_meter(cJSON *array, const meter_t *meter, const meter_reading_t *reading)
{
    cJSON *object = cJSON_CreateObject();
    const char *type = meter_type_name(meter->type);
    bool ok;

    if (object == NULL) {
        return false;
    }
    if (!cJSON_AddItemToArray(array, object)) {
        cJSON_Delete(object);
        return false;
    }
    ok = type != NULL && cJSON_AddStringToObject(object, "type", type) != NULL &&
         cJSON_AddNumberToObject(object, "addr", meter->address) != NULL &&
         cJSON_AddStringToObject(object, "status", meter_status_name(reading->status)) != NULL &&
         (!reading->assigned || cJSON_AddStringToObject(object, "event", "assigned") != NULL);
    if (!ok) {
        return false;
    }
    if (meter->type == METER_WATER) {
        return add_measurement(object, "total_m3", reading->total_m3) &&
               add_measurement(object, "flow_m3h", reading->flow_m3h);
    }
    return add_measurement(object, "voltage_v", reading->voltage_v) &&
           add_measurement(object, "current_a", reading->current_a) &&
           add_measurement(object, "power_w", reading->power_w) &&
           add_measurement(object, "energy_kwh", reading->energy_kwh);
}

static bool add_meters(cJSON *array, const meter_t meters[], const meter_reading_t readings[], size_t count)
{
    for (size_t index = 0; index < count; ++index) {
        if (!add_meter(array, &meters[index], &readings[index])) {
            return false;
        }
    }
    return true;
}

bool telemetry_add_string_or_null(cJSON *object, const char *key, const char *value)
{
    return (value != NULL ? cJSON_AddStringToObject(object, key, value) : cJSON_AddNullToObject(object, key)) != NULL;
}

/* An empty name is sent as null. */
static bool add_name(cJSON *object, const char *key, const char *value)
{
    return telemetry_add_string_or_null(object, key, value != NULL && value[0] != '\0' ? value : NULL);
}

/* Prints and frees `root`; NULL when printing fails or the text exceeds max_bytes. */
static char *finish(cJSON *root, size_t max_bytes)
{
    char *payload = cJSON_PrintUnformatted(root);

    cJSON_Delete(root);
    if (payload != NULL && strlen(payload) > max_bytes) {
        cJSON_free(payload);
        return NULL;
    }
    return payload;
}

void telemetry_format_time(int64_t epoch_s, char out[TELEMETRY_TS_LEN])
{
    time_t seconds = (time_t)epoch_s;
    struct tm utc;

    gmtime_r(&seconds, &utc);
    strftime(out, TELEMETRY_TS_LEN, "%Y-%m-%dT%H:%M:%SZ", &utc);
}

char *telemetry_record(const telemetry_meta_t *meta, const meter_t meters[], const meter_reading_t readings[],
                       size_t count, size_t max_bytes)
{
    cJSON *root;
    cJSON *array;
    bool ok;

    if (meta == NULL || meta->device_id == NULL || (count > 0 && (meters == NULL || readings == NULL)) ||
        count > METER_MAX_COUNT || max_bytes == 0) {
        return NULL;
    }
    root = cJSON_CreateObject();
    if (root == NULL) {
        return NULL;
    }
    ok = cJSON_AddStringToObject(root, "device_id", meta->device_id) != NULL &&
         add_name(root, "building", meta->building) && add_name(root, "station", meta->station) &&
         cJSON_AddNumberToObject(root, "seq", (double)meta->seq) != NULL &&
         cJSON_AddNumberToObject(root, "boot", (double)meta->boot) != NULL &&
         cJSON_AddNumberToObject(root, "uptime_s", (double)meta->uptime_s) != NULL &&
         telemetry_add_string_or_null(root, "ts", meta->ts);
    array = ok ? cJSON_AddArrayToObject(root, "meters") : NULL;
    if (array == NULL || !add_meters(array, meters, readings, count)) {
        cJSON_Delete(root);
        return NULL;
    }
    return finish(root, max_bytes);
}

cJSON *telemetry_readings_json(const meter_t meters[], const meter_reading_t readings[], size_t count)
{
    cJSON *array;

    if (count > METER_MAX_COUNT || (count > 0 && (meters == NULL || readings == NULL))) {
        return NULL;
    }
    array = cJSON_CreateArray();
    if (array != NULL && !add_meters(array, meters, readings, count)) {
        cJSON_Delete(array);
        return NULL;
    }
    return array;
}

cJSON *telemetry_meter_list_json(const meter_t meters[], size_t count)
{
    cJSON *array = cJSON_CreateArray();

    for (size_t index = 0; array != NULL && index < count; ++index) {
        cJSON *meter = cJSON_CreateObject();
        if (meter == NULL || !cJSON_AddItemToArray(array, meter) ||
            cJSON_AddStringToObject(meter, "type", meter_type_name(meters[index].type)) == NULL ||
            cJSON_AddNumberToObject(meter, "addr", meters[index].address) == NULL) {
            cJSON_Delete(array);
            return NULL;
        }
    }
    return array;
}

static bool add_meter_status(cJSON *array, const meter_t *meter, meter_status_t status)
{
    cJSON *object = cJSON_CreateObject();
    const char *type = meter_type_name(meter->type);

    if (object == NULL) {
        return false;
    }
    if (type == NULL || cJSON_AddStringToObject(object, "type", type) == NULL ||
        cJSON_AddNumberToObject(object, "addr", meter->address) == NULL ||
        cJSON_AddStringToObject(object, "status", meter_status_name(status)) == NULL ||
        !cJSON_AddItemToArray(array, object)) {
        cJSON_Delete(object);
        return false;
    }
    return true;
}

bool telemetry_add_addresses(cJSON *object, const char *key, const uint8_t addresses[], size_t count)
{
    cJSON *array = cJSON_AddArrayToObject(object, key);

    for (size_t index = 0; array != NULL && index < count; ++index) {
        cJSON *address = cJSON_CreateNumber(addresses[index]);
        if (address == NULL || !cJSON_AddItemToArray(array, address)) {
            cJSON_Delete(address);
            return false;
        }
    }
    return array != NULL;
}

char *telemetry_heartbeat(const telemetry_heartbeat_t *heartbeat, const meter_t meters[],
                          const meter_reading_t readings[], size_t count, size_t max_bytes)
{
    cJSON *root;
    cJSON *scan;
    cJSON *array;
    bool ok;

    if (heartbeat == NULL || heartbeat->device_id == NULL || (count > 0 && (meters == NULL || readings == NULL)) ||
        count > METER_MAX_COUNT || (heartbeat->scan_found == NULL && heartbeat->scan_found_count != 0) ||
        (heartbeat->scan_missing == NULL && heartbeat->scan_missing_count != 0) ||
        max_bytes == 0) {
        return NULL;
    }
    root = cJSON_CreateObject();
    if (root == NULL) {
        return NULL;
    }
    ok = cJSON_AddStringToObject(root, "device_id", heartbeat->device_id) != NULL &&
         add_name(root, "building", heartbeat->building) && add_name(root, "station", heartbeat->station) &&
         telemetry_add_string_or_null(root, "firmware", heartbeat->firmware) &&
         telemetry_add_string_or_null(root, "ts", heartbeat->ts) &&
         cJSON_AddNumberToObject(root, "uptime_s", (double)heartbeat->uptime_s) != NULL &&
         cJSON_AddNumberToObject(root, "boot", (double)heartbeat->boot) != NULL &&
         telemetry_add_string_or_null(root, "reset_reason", heartbeat->reset_reason) &&
         (heartbeat->rssi_valid ? cJSON_AddNumberToObject(root, "rssi", heartbeat->rssi)
                                : cJSON_AddNullToObject(root, "rssi")) != NULL &&
         cJSON_AddNumberToObject(root, "free_heap", heartbeat->free_heap) != NULL &&
         cJSON_AddNumberToObject(root, "min_free_heap", heartbeat->min_free_heap) != NULL &&
         cJSON_AddNumberToObject(root, "queue_pending", heartbeat->queue_pending) != NULL &&
         cJSON_AddNumberToObject(root, "queue_dropped", heartbeat->queue_dropped) != NULL &&
         telemetry_add_string_or_null(root, "new_meter", heartbeat->new_meter);
    scan = ok ? cJSON_AddObjectToObject(root, "scan") : NULL;
    ok = scan != NULL && cJSON_AddBoolToObject(scan, "done", heartbeat->scan_done) != NULL &&
         telemetry_add_addresses(scan, "found", heartbeat->scan_found, heartbeat->scan_found_count) &&
         telemetry_add_addresses(scan, "missing", heartbeat->scan_missing, heartbeat->scan_missing_count);
    array = ok ? cJSON_AddArrayToObject(root, "meters") : NULL;
    for (size_t index = 0; array != NULL && index < count; ++index) {
        if (!add_meter_status(array, &meters[index], readings[index].status)) {
            array = NULL;
        }
    }
    if (array == NULL) {
        cJSON_Delete(root);
        return NULL;
    }
    return finish(root, max_bytes);
}

char *telemetry_fill_ts(const char *record, uint32_t boot, int64_t uptime_now_s, int64_t now_epoch_s,
                        size_t max_bytes)
{
    char ts[TELEMETRY_TS_LEN];
    cJSON *root;
    cJSON *current;
    cJSON *record_boot;
    cJSON *record_uptime;
    cJSON *replacement;

    /* Cheap pre-check: most records already carry a time and need no parsing. */
    if (record == NULL || strstr(record, "\"ts\":null") == NULL) {
        return NULL;
    }
    root = cJSON_Parse(record);
    if (root == NULL) {
        return NULL;
    }
    current = cJSON_GetObjectItemCaseSensitive(root, "ts");
    record_boot = cJSON_GetObjectItemCaseSensitive(root, "boot");
    record_uptime = cJSON_GetObjectItemCaseSensitive(root, "uptime_s");
    if (!cJSON_IsNull(current) || !cJSON_IsNumber(record_boot) || !cJSON_IsNumber(record_uptime) ||
        (uint32_t)record_boot->valuedouble != boot || record_uptime->valuedouble > (double)uptime_now_s) {
        cJSON_Delete(root);
        return NULL;
    }
    telemetry_format_time(now_epoch_s - (uptime_now_s - (int64_t)record_uptime->valuedouble), ts);
    replacement = cJSON_CreateString(ts);
    if (replacement == NULL || !cJSON_ReplaceItemInObjectCaseSensitive(root, "ts", replacement)) {
        cJSON_Delete(replacement);
        cJSON_Delete(root);
        return NULL;
    }
    return finish(root, max_bytes);
}

void telemetry_free(char *payload)
{
    cJSON_free(payload);
}
