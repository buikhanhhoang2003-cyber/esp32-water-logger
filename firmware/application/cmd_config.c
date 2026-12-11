/* Settings commands: config_get, config_set. */

#include <stdio.h>
#include <string.h>

#include "command_handlers.h"
#include "settings.h"

const char *cmd_config_get(command_context_t *context, const cJSON *request, cJSON *reply)
{
    const device_config_t *config = settings();
    cJSON *values = cJSON_AddObjectToObject(reply, "config");

    (void)context;
    (void)request;
    /* Passwords never leave the board: only whether one is set. */
    if (values == NULL || cJSON_AddStringToObject(values, "building", config->building) == NULL ||
        cJSON_AddStringToObject(values, "station", config->station) == NULL ||
        cJSON_AddNumberToObject(values, "poll_ms", config->poll_ms) == NULL ||
        cJSON_AddBoolToObject(values, "auto_assign", config->auto_assign) == NULL ||
        cJSON_AddStringToObject(values, "wifi_ssid", config->wifi_ssid) == NULL ||
        cJSON_AddBoolToObject(values, "wifi_password_set", config->wifi_password[0] != '\0') == NULL ||
        cJSON_AddStringToObject(values, "mqtt_uri", config->mqtt_uri) == NULL ||
        cJSON_AddStringToObject(values, "mqtt_user", config->mqtt_user) == NULL ||
        cJSON_AddBoolToObject(values, "mqtt_password_set", config->mqtt_password[0] != '\0') == NULL ||
        cJSON_AddBoolToObject(reply, "restart_required", settings_restart_required()) == NULL ||
        !command_add_meter_list(reply)) {
        return "out of memory";
    }
    return NULL;
}

/* Copies a string field when present; false when it is not a string or too long. */
static bool take_string(const cJSON *request, const char *key, char *target, size_t size, bool *present)
{
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(request, key);

    *present = value != NULL;
    if (value == NULL) {
        return true;
    }
    if (!cJSON_IsString(value) || strlen(value->valuestring) >= size) {
        return false;
    }
    snprintf(target, size, "%s", value->valuestring);
    return true;
}

/* Reads the Wi-Fi and broker fields; over USB only. */
static const char *take_network(const cJSON *request, device_config_t *updated)
{
    bool present;

    if (!take_string(request, "wifi_ssid", updated->wifi_ssid, sizeof(updated->wifi_ssid), &present)) {
        return "\"wifi_ssid\" must be a string of at most 32 characters";
    }
    if (!take_string(request, "wifi_password", updated->wifi_password, sizeof(updated->wifi_password), &present) ||
        (present && updated->wifi_password[0] != '\0' && strlen(updated->wifi_password) < 8)) {
        return "\"wifi_password\" must be empty (open network) or 8-63 characters";
    }
    if (!take_string(request, "mqtt_uri", updated->mqtt_uri, sizeof(updated->mqtt_uri), &present)) {
        return "\"mqtt_uri\" must be a string of at most 128 characters";
    }
    if (present && updated->mqtt_uri[0] != '\0' && strncmp(updated->mqtt_uri, "mqtt://", 7) != 0 &&
        strncmp(updated->mqtt_uri, "mqtts://", 8) != 0) {
        return "\"mqtt_uri\" must start with mqtt:// or mqtts://, e.g. mqtt://192.168.1.10:1883";
    }
    if (!take_string(request, "mqtt_user", updated->mqtt_user, sizeof(updated->mqtt_user), &present)) {
        return "\"mqtt_user\" must be a string of at most 64 characters";
    }
    if (!take_string(request, "mqtt_password", updated->mqtt_password, sizeof(updated->mqtt_password), &present)) {
        return "\"mqtt_password\" must be a string of at most 64 characters";
    }
    return NULL;
}

static bool has_network_fields(const cJSON *request)
{
    static const char *const keys[] = {"wifi_ssid", "wifi_password", "mqtt_uri", "mqtt_user", "mqtt_password"};

    for (size_t index = 0; index < sizeof(keys) / sizeof(keys[0]); ++index) {
        if (cJSON_GetObjectItemCaseSensitive(request, keys[index]) != NULL) {
            return true;
        }
    }
    return false;
}

const char *cmd_config_set(command_context_t *context, const cJSON *request, cJSON *reply)
{
    device_config_t updated = *settings();
    const cJSON *poll = cJSON_GetObjectItemCaseSensitive(request, "poll_ms");
    const cJSON *assign = cJSON_GetObjectItemCaseSensitive(request, "auto_assign");
    const char *problem;
    bool present;
    esp_err_t err;

    if (has_network_fields(request) && context->source != COMMAND_FROM_USB) {
        return "Wi-Fi and broker settings can only be changed over USB (Smart Home Monitor)";
    }
    if (!take_string(request, "building", updated.building, sizeof(updated.building), &present)) {
        return "\"building\" must be a string of at most 32 characters";
    }
    if (!take_string(request, "station", updated.station, sizeof(updated.station), &present)) {
        return "\"station\" must be a string of at most 32 characters";
    }
    problem = take_network(request, &updated);
    if (problem != NULL) {
        return problem;
    }
    if (poll != NULL) {
        if (!cJSON_IsNumber(poll) || poll->valuedouble < DEVICE_CONFIG_POLL_MIN_MS ||
            poll->valuedouble > DEVICE_CONFIG_POLL_MAX_MS) {
            return "\"poll_ms\" must be 2000-3600000";
        }
        updated.poll_ms = (uint32_t)poll->valuedouble;
    }
    if (assign != NULL) {
        if (!cJSON_IsBool(assign)) {
            return "\"auto_assign\" must be true or false";
        }
        updated.auto_assign = cJSON_IsTrue(assign);
    }
    err = settings_apply(&updated);
    if (err != ESP_OK) {
        return command_failure("saving the settings failed", err);
    }
    return cJSON_AddBoolToObject(reply, "restart_required", settings_restart_required()) != NULL ? NULL
                                                                                              : "out of memory";
}
