/* Meter list and readings: meter_list, meter_add, meter_delete, meter_set_all, readings, bus_scan. */

#include <string.h>

#include "command_handlers.h"
#include "meters.h"
#include "settings.h"
#include "telemetry.h"

/* Reads {"type":"electric","addr":12}. */
static const char *parse_meter(const cJSON *object, meter_t *meter)
{
    const cJSON *type = cJSON_GetObjectItemCaseSensitive(object, "type");
    const cJSON *address = cJSON_GetObjectItemCaseSensitive(object, "addr");
    meter_type_t parsed;

    if (!cJSON_IsString(type) || !meter_type_parse(type->valuestring, &parsed)) {
        return "\"type\" must be \"electric\" or \"water\"";
    }
    if (!cJSON_IsNumber(address) || address->valuedouble != (double)(int)address->valuedouble ||
        address->valueint < 0 || address->valueint > 255) {
        return "\"addr\" must be a whole number 2-247";
    }
    meter->type = (uint8_t)parsed;
    meter->address = (uint8_t)address->valueint;
    return NULL;
}

/* Checks, saves and applies a new meter list, then replies with it. */
static const char *apply(const meter_t meters[], size_t count, cJSON *reply)
{
    device_config_t updated = *settings();
    const char *problem = meter_list_check(meters, count);
    esp_err_t err;

    if (problem != NULL) {
        return problem;
    }
    memcpy(updated.meters, meters, count * sizeof(meter_t));
    updated.meter_count = count;
    meter_list_sort(updated.meters, updated.meter_count);
    err = settings_apply(&updated);
    if (err != ESP_OK) {
        return command_failure("saving the settings failed", err);
    }
    return command_add_meter_list(reply) ? NULL : "out of memory";
}

const char *cmd_meter_list(command_context_t *context, const cJSON *request, cJSON *reply)
{
    (void)context;
    (void)request;
    return command_add_meter_list(reply) ? NULL : "out of memory";
}

const char *cmd_meter_add(command_context_t *context, const cJSON *request, cJSON *reply)
{
    meter_t meters[METER_MAX_COUNT + 1];
    size_t count = settings()->meter_count;
    const char *problem;

    (void)context;
    memcpy(meters, settings()->meters, count * sizeof(meter_t));
    problem = parse_meter(request, &meters[count]);
    if (problem != NULL) {
        return problem;
    }
    if (meter_list_find(meters, count, meters[count].address) >= 0) {
        return "this address is already in the meter list";
    }
    return apply(meters, count + 1, reply);
}

const char *cmd_meter_delete(command_context_t *context, const cJSON *request, cJSON *reply)
{
    meter_t meters[METER_MAX_COUNT];
    size_t count = settings()->meter_count;
    const cJSON *address = cJSON_GetObjectItemCaseSensitive(request, "addr");
    int index;

    (void)context;
    if (!cJSON_IsNumber(address)) {
        return "\"addr\" must be a number";
    }
    memcpy(meters, settings()->meters, count * sizeof(meter_t));
    index = meter_list_find(meters, count, (unsigned)address->valueint);
    if (index < 0) {
        return "this address is not in the meter list";
    }
    memmove(&meters[index], &meters[index + 1], (count - (size_t)index - 1) * sizeof(meter_t));
    return apply(meters, count - 1, reply);
}

const char *cmd_meter_set_all(command_context_t *context, const cJSON *request, cJSON *reply)
{
    meter_t meters[METER_MAX_COUNT];
    const cJSON *list = cJSON_GetObjectItemCaseSensitive(request, "meters");
    const cJSON *item;
    size_t count = 0;

    (void)context;
    if (!cJSON_IsArray(list)) {
        return "\"meters\" must be a list such as [{\"type\":\"electric\",\"addr\":11}]";
    }
    if (cJSON_GetArraySize(list) > METER_MAX_COUNT) {
        return "too many meters: at most 32 per RS485 bus";
    }
    cJSON_ArrayForEach(item, list) {
        const char *problem = parse_meter(item, &meters[count]);
        if (problem != NULL) {
            return problem;
        }
        ++count;
    }
    return apply(meters, count, reply);
}

const char *cmd_readings(command_context_t *context, const cJSON *request, cJSON *reply)
{
    cJSON *array = telemetry_readings_json(settings()->meters, meters_readings(), settings()->meter_count);

    (void)context;
    (void)request;
    if (array == NULL || !cJSON_AddItemToObject(reply, "meters", array)) {
        cJSON_Delete(array);
        return "out of memory";
    }
    return NULL;
}

const char *cmd_bus_scan(command_context_t *context, const cJSON *request, cJSON *reply)
{
    (void)context;
    (void)request;
    (void)reply;
    return meters_rescan() == ESP_OK ? NULL : "RS485 is not available";
}
