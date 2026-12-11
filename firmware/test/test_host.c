/* Host test of the meter list and the record/heartbeat JSON (no ESP32 needed). From the repo root,
 * in Linux or WSL (IDF = path to esp-idf, for its cJSON):
 *
 *   gcc -std=gnu17 -Wall -Wextra -I firmware/hardware/meter -I firmware/middleware/telemetry -I $IDF/components/json/cJSON \
 *       firmware/test/test_host.c firmware/hardware/meter/meter.c firmware/middleware/telemetry/telemetry.c \
 *       $IDF/components/json/cJSON/cJSON.c -lm -o /tmp/test_host && /tmp/test_host
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "meter.h"
#include "telemetry.h"

static void test_meter_list(void)
{
    meter_t meters[METER_MAX_COUNT + 1];
    meter_type_t type;

    assert(meter_type_parse("electric", &type) && type == METER_ELECTRIC);
    assert(meter_type_parse("water", &type) && type == METER_WATER);
    assert(!meter_type_parse("gas", &type) && !meter_type_parse(NULL, &type));
    assert(strcmp(meter_type_name(METER_WATER), "water") == 0 && meter_type_name(7) == NULL);

    assert(meter_list_check(meters, 0) == NULL);
    meters[0] = (meter_t){METER_ELECTRIC, 12};
    meters[1] = (meter_t){METER_WATER, 51};
    meters[2] = (meter_t){METER_ELECTRIC, 11};
    assert(meter_list_check(meters, 3) == NULL);
    meter_list_sort(meters, 3);
    assert(meters[0].address == 11 && meters[1].address == 12 && meters[2].address == 51);
    assert(meters[2].type == METER_WATER);
    assert(meter_list_find(meters, 3, 12) == 1 && meter_list_find(meters, 3, 13) == -1);

    meters[1].address = 11;
    assert(meter_list_check(meters, 3) != NULL);  /* twice */
    meters[1].address = 1;
    assert(meter_list_check(meters, 3) != NULL);  /* kept for new meters */
    meters[1].address = 0;
    assert(meter_list_check(meters, 3) != NULL);
    meters[1].address = 248;
    assert(meter_list_check(meters, 3) != NULL);
    meters[1] = (meter_t){5, 20};
    assert(meter_list_check(meters, 3) != NULL);  /* unknown type */

    for (unsigned index = 0; index <= METER_MAX_COUNT; ++index) {
        meters[index] = (meter_t){METER_ELECTRIC, (uint8_t)(2 + index)};
    }
    assert(meter_list_check(meters, METER_MAX_COUNT) == NULL);
    assert(meter_list_check(meters, METER_MAX_COUNT + 1) != NULL);

    bool missing[3] = {false, true, false};
    assert(meter_only_missing(missing, 3) == 1);
    missing[2] = true;
    assert(meter_only_missing(missing, 3) == -2);
    missing[1] = missing[2] = false;
    assert(meter_only_missing(missing, 3) == -1);

    assert(strcmp(meter_status_name(METER_STATUS_PENDING), "pending") == 0);
    assert(strcmp(meter_status_name(METER_STATUS_INVALID_RESPONSE), "invalid_response") == 0);
    assert(strcmp(meter_status_name((meter_status_t)99), "unknown") == 0);
    assert(meter_status_answered(METER_STATUS_SIMULATED) && !meter_status_answered(METER_STATUS_TIMEOUT));
    assert(meter_status_failed(METER_STATUS_REJECTED) && !meter_status_failed(METER_STATUS_UNSUPPORTED));
    assert(!meter_status_failed(METER_STATUS_PENDING) && !meter_status_failed(METER_STATUS_OK));
}

static void test_record(void)
{
    meter_t meters[2] = {{METER_ELECTRIC, 11}, {METER_WATER, 51}};
    meter_reading_t readings[2] = {
        {.status = METER_STATUS_OK, .assigned = true, .voltage_v = {true, 229.6}, .current_a = {true, 2.315},
         .power_w = {true, 486.2}, .energy_kwh = {false, 0}},
        {.status = METER_STATUS_UNSUPPORTED},
    };
    telemetry_meta_t meta = {.building = "B1", .station = "T1-01", .seq = 7, .boot = 3, .uptime_s = 42,
                             .ts = "2026-12-09T03:00:00Z"};
    char *text = telemetry_record(&meta, meters, readings, 2, 4096);
    cJSON *root = cJSON_Parse(text);
    cJSON *list = cJSON_GetObjectItem(root, "meters");
    cJSON *electric = cJSON_GetArrayItem(list, 0);
    cJSON *water = cJSON_GetArrayItem(list, 1);

    printf("record: %s\n", text);
    assert(root != NULL && cJSON_GetArraySize(list) == 2);
    assert(strcmp(cJSON_GetObjectItem(root, "building")->valuestring, "B1") == 0);
    assert(strcmp(cJSON_GetObjectItem(root, "station")->valuestring, "T1-01") == 0);
    assert(cJSON_GetObjectItem(root, "seq")->valueint == 7);
    assert(cJSON_GetObjectItem(root, "device_id") == NULL);  /* the topic names the device */
    assert(strcmp(cJSON_GetObjectItem(electric, "type")->valuestring, "electric") == 0);
    assert(cJSON_GetObjectItem(electric, "addr")->valueint == 11);
    assert(strcmp(cJSON_GetObjectItem(electric, "event")->valuestring, "assigned") == 0);
    assert(cJSON_GetObjectItem(electric, "power_w")->valuedouble == 486.2);
    assert(cJSON_IsNull(cJSON_GetObjectItem(electric, "energy_kwh")));
    assert(cJSON_GetObjectItem(electric, "total_m3") == NULL);
    assert(strcmp(cJSON_GetObjectItem(water, "status")->valuestring, "unsupported") == 0);
    assert(cJSON_IsNull(cJSON_GetObjectItem(water, "total_m3")) && cJSON_GetObjectItem(water, "voltage_v") == NULL);
    assert(cJSON_GetObjectItem(water, "event") == NULL);
    cJSON_Delete(root);
    telemetry_free(text);

    meta.building = "";
    meta.station = NULL;
    meta.ts = NULL;
    text = telemetry_record(&meta, meters, readings, 0, 4096);
    root = cJSON_Parse(text);
    assert(cJSON_IsNull(cJSON_GetObjectItem(root, "building")) && cJSON_IsNull(cJSON_GetObjectItem(root, "ts")));
    assert(cJSON_IsNull(cJSON_GetObjectItem(root, "station")));
    assert(cJSON_GetArraySize(cJSON_GetObjectItem(root, "meters")) == 0);
    cJSON_Delete(root);
    telemetry_free(text);

    assert(telemetry_record(&meta, meters, readings, 2, 50) == NULL);  /* too large */

    /* 32 electric meters with every value fit in the firmware's 8 KB limit. */
    meter_t many[METER_MAX_COUNT];
    meter_reading_t full[METER_MAX_COUNT];
    for (unsigned index = 0; index < METER_MAX_COUNT; ++index) {
        many[index] = (meter_t){METER_ELECTRIC, (uint8_t)(100 + index)};
        full[index] = (meter_reading_t){.status = METER_STATUS_INVALID_RESPONSE, .voltage_v = {true, 229.61},
                                        .current_a = {true, 12.345}, .power_w = {true, 2830.5},
                                        .energy_kwh = {true, 123456.78}};
    }
    meta.building = "building_with_a_long_name_123456";
    meta.ts = "2026-12-09T03:00:00Z";
    text = telemetry_record(&meta, many, full, METER_MAX_COUNT, 8192);
    assert(text != NULL);
    printf("32 meters: %zu bytes\n", strlen(text));
    telemetry_free(text);
}

static void test_heartbeat_and_fill(void)
{
    meter_t meters[1] = {{METER_ELECTRIC, 14}};
    meter_reading_t readings[1] = {{.status = METER_STATUS_TIMEOUT}};
    uint8_t found[2] = {11, 30};
    uint8_t missing[1] = {14};
    telemetry_heartbeat_t heartbeat = {.building = "B", .firmware = "1.0", .new_meter = "none",
                                       .scan_done = true, .scan_found = found, .scan_found_count = 2,
                                       .scan_missing = missing, .scan_missing_count = 1};
    char *text = telemetry_heartbeat(&heartbeat, meters, readings, 1, 4096);
    cJSON *root = cJSON_Parse(text);
    cJSON *meter = cJSON_GetArrayItem(cJSON_GetObjectItem(root, "meters"), 0);

    printf("heartbeat: %s\n", text);
    assert(cJSON_GetObjectItem(meter, "addr")->valueint == 14);
    assert(cJSON_GetObjectItem(root, "device_id") == NULL);
    assert(strcmp(cJSON_GetObjectItem(meter, "status")->valuestring, "timeout") == 0);
    assert(cJSON_GetArraySize(cJSON_GetObjectItem(cJSON_GetObjectItem(root, "scan"), "found")) == 2);
    assert(cJSON_GetArrayItem(cJSON_GetObjectItem(cJSON_GetObjectItem(root, "scan"), "missing"), 0)->valueint == 14);
    cJSON_Delete(root);
    telemetry_free(text);

    char *filled = telemetry_fill_ts("{\"boot\":3,\"uptime_s\":40,\"ts\":null,\"meters\":[]}",
                                     3, 100, 1765249260, 4096);
    assert(filled != NULL && strstr(filled, "\"ts\":\"2025-12-09T03:00:00Z\"") != NULL);
    telemetry_free(filled);
    assert(telemetry_fill_ts("{\"boot\":2,\"uptime_s\":40,\"ts\":null}", 3, 100, 1765249260, 4096) == NULL);
}

int main(void)
{
    test_meter_list();
    test_record();
    test_heartbeat_and_fill();
    puts("all host tests passed");
    return 0;
}
