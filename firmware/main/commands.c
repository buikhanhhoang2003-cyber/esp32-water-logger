#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_system.h"
#include "logger.h"
#include "meter_bus.h"
#include "mqtt.h"
#include "ota_update.h"
#include "record_queue.h"
#include "sdkconfig.h"

#define SCAN_MAX_NETWORKS 20

/* A handler fills `reply` and returns NULL, or returns why the command failed. */
typedef const char *(*handler_t)(const cJSON *request, cJSON *reply);

typedef struct {
    const char *name;
    handler_t handler;
    bool usb_only;
} command_t;

static char error_text[96];

static const char *saved_failed(esp_err_t err)
{
    snprintf(error_text, sizeof(error_text), "saving the settings failed: %s", esp_err_to_name(err));
    return error_text;
}

static bool add_string_or_null(cJSON *object, const char *key, const char *value)
{
    return (value != NULL ? cJSON_AddStringToObject(object, key, value) : cJSON_AddNullToObject(object, key)) != NULL;
}

static cJSON *meter_list_json(const meter_t meters[], size_t count)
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

static bool add_meter_list(cJSON *reply, const device_config_t *config)
{
    cJSON *array = meter_list_json(config->meters, config->meter_count);

    if (array == NULL) {
        return false;
    }
    if (!cJSON_AddItemToObject(reply, "meters", array)) {
        cJSON_Delete(array);
        return false;
    }
    return true;
}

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

/* Checks, saves and applies a new meter list. */
static const char *apply_meters(const meter_t meters[], size_t count)
{
    device_config_t updated = logger.config;
    const char *problem = meter_list_check(meters, count);
    esp_err_t err;

    if (problem != NULL) {
        return problem;
    }
    memcpy(updated.meters, meters, count * sizeof(meter_t));
    updated.meter_count = count;
    meter_list_sort(updated.meters, updated.meter_count);
    err = device_config_save(&updated);
    if (err != ESP_OK) {
        return saved_failed(err);
    }
    logger.config = updated;
    logger.meters_changed = true;
    logger.publish_config = true;
    return NULL;
}

/* ---------------------------------------------------------------- commands */

static const char *cmd_info(const cJSON *request, cJSON *reply)
{
    char ts[TELEMETRY_TS_LEN];
    char ip[16];
    int64_t now;
    int rssi;
    const uint8_t *found;
    const uint8_t *missing;
    size_t found_count = meter_bus_scan_found(&found);
    size_t missing_count = meter_bus_scan_missing(&missing);
    bool wifi_up = mqtt_wifi_rssi(&rssi);
    cJSON *wifi;
    cJSON *broker;
    cJSON *queue;
    cJSON *bus;
    cJSON *scan;

    (void)request;
    if (logger_clock(&now)) {
        telemetry_format_time(now, ts);
    }
    if (cJSON_AddStringToObject(reply, "device_id", logger.device_id) == NULL ||
        cJSON_AddStringToObject(reply, "firmware", esp_app_get_description()->version) == NULL ||
        cJSON_AddStringToObject(reply, "idf", esp_get_idf_version()) == NULL ||
        cJSON_AddStringToObject(reply, "building", logger.config.building) == NULL ||
        cJSON_AddStringToObject(reply, "station", logger.config.station) == NULL ||
        cJSON_AddNumberToObject(reply, "uptime_s", (double)logger_uptime_s()) == NULL ||
        cJSON_AddNumberToObject(reply, "boot", record_queue_boot()) == NULL ||
        cJSON_AddStringToObject(reply, "reset_reason", logger_reset_reason()) == NULL ||
        !add_string_or_null(reply, "ts", logger_clock(&now) ? ts : NULL) ||
        cJSON_AddNumberToObject(reply, "free_heap", esp_get_free_heap_size()) == NULL ||
        cJSON_AddNumberToObject(reply, "min_free_heap", esp_get_minimum_free_heap_size()) == NULL ||
        cJSON_AddNumberToObject(reply, "meter_count", (double)logger.config.meter_count) == NULL) {
        return "out of memory";
    }
    wifi = cJSON_AddObjectToObject(reply, "wifi");
    if (wifi == NULL || cJSON_AddStringToObject(wifi, "ssid", logger.config.wifi_ssid) == NULL ||
        cJSON_AddBoolToObject(wifi, "connected", wifi_up) == NULL ||
        (wifi_up ? cJSON_AddNumberToObject(wifi, "rssi", rssi) : cJSON_AddNullToObject(wifi, "rssi")) == NULL ||
        !add_string_or_null(wifi, "ip", mqtt_wifi_ip(ip) ? ip : NULL)) {
        return "out of memory";
    }
    broker = cJSON_AddObjectToObject(reply, "mqtt");
    if (broker == NULL || cJSON_AddStringToObject(broker, "uri", logger.config.mqtt_uri) == NULL ||
        cJSON_AddBoolToObject(broker, "configured", mqtt_configured()) == NULL ||
        cJSON_AddBoolToObject(broker, "connected", mqtt_is_connected()) == NULL) {
        return "out of memory";
    }
    queue = cJSON_AddObjectToObject(reply, "queue");
    if (queue == NULL || cJSON_AddBoolToObject(queue, "ready", record_queue_ready()) == NULL ||
        cJSON_AddNumberToObject(queue, "pending", record_queue_pending()) == NULL ||
        cJSON_AddNumberToObject(queue, "dropped", record_queue_dropped()) == NULL ||
        cJSON_AddNumberToObject(queue, "next_seq", record_queue_next_seq()) == NULL) {
        return "out of memory";
    }
    bus = cJSON_AddObjectToObject(reply, "bus");
    scan = bus != NULL ? cJSON_AddObjectToObject(bus, "scan") : NULL;
    if (scan == NULL || cJSON_AddBoolToObject(bus, "ready", logger.bus_ready) == NULL ||
        cJSON_AddStringToObject(bus, "new_meter", meter_bus_new_name(meter_bus_new_state())) == NULL ||
        cJSON_AddBoolToObject(scan, "done", meter_bus_scan_done()) == NULL ||
        cJSON_AddNumberToObject(scan, "next", meter_bus_scan_next()) == NULL ||
        !telemetry_add_addresses(scan, "found", found, found_count) ||
        !telemetry_add_addresses(scan, "missing", missing, missing_count)) {
        return "out of memory";
    }
    uint32_t written;
    uint32_t total;
    cJSON *ota = cJSON_AddObjectToObject(reply, "ota");
    ota_update_progress(&written, &total);
    if (ota == NULL || cJSON_AddStringToObject(ota, "state", ota_update_state_name(ota_update_state())) == NULL ||
        cJSON_AddNumberToObject(ota, "written", written) == NULL ||
        cJSON_AddNumberToObject(ota, "total", total) == NULL ||
        cJSON_AddStringToObject(ota, "error", ota_update_error()) == NULL ||
        cJSON_AddStringToObject(ota, "partition", ota_update_running_partition()) == NULL ||
        cJSON_AddBoolToObject(ota, "pending_verify", ota_update_pending_verify()) == NULL) {
        return "out of memory";
    }
    return NULL;
}

static const char *cmd_config_get(const cJSON *request, cJSON *reply)
{
    const device_config_t *config = &logger.config;
    cJSON *settings = cJSON_AddObjectToObject(reply, "config");

    (void)request;
    /* Passwords never leave the board: only whether one is set. */
    if (settings == NULL || cJSON_AddStringToObject(settings, "building", config->building) == NULL ||
        cJSON_AddStringToObject(settings, "station", config->station) == NULL ||
        cJSON_AddNumberToObject(settings, "poll_ms", config->poll_ms) == NULL ||
        cJSON_AddBoolToObject(settings, "auto_assign", config->auto_assign) == NULL ||
        cJSON_AddStringToObject(settings, "wifi_ssid", config->wifi_ssid) == NULL ||
        cJSON_AddBoolToObject(settings, "wifi_password_set", config->wifi_password[0] != '\0') == NULL ||
        cJSON_AddStringToObject(settings, "mqtt_uri", config->mqtt_uri) == NULL ||
        cJSON_AddStringToObject(settings, "mqtt_user", config->mqtt_user) == NULL ||
        cJSON_AddBoolToObject(settings, "mqtt_password_set", config->mqtt_password[0] != '\0') == NULL ||
        cJSON_AddBoolToObject(reply, "restart_required", logger.network_pending) == NULL ||
        !add_meter_list(reply, config)) {
        return "out of memory";
    }
    return NULL;
}

/* Copies a string field when present; returns false when it is not a string or too long. */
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

static const char *config_set(const cJSON *request, cJSON *reply, bool network_allowed)
{
    static const char *const network_keys[] = {"wifi_ssid", "wifi_password", "mqtt_uri", "mqtt_user", "mqtt_password"};
    device_config_t updated = logger.config;
    const cJSON *poll = cJSON_GetObjectItemCaseSensitive(request, "poll_ms");
    const cJSON *assign = cJSON_GetObjectItemCaseSensitive(request, "auto_assign");
    bool present;
    bool changed_network;
    esp_err_t err;

    for (size_t index = 0; index < sizeof(network_keys) / sizeof(network_keys[0]); ++index) {
        if (!network_allowed && cJSON_GetObjectItemCaseSensitive(request, network_keys[index]) != NULL) {
            return "Wi-Fi and broker settings can only be changed over USB (Smart Home Monitor)";
        }
    }
    if (!take_string(request, "building", updated.building, sizeof(updated.building), &present)) {
        return "\"building\" must be a string of at most 32 characters";
    }
    if (!take_string(request, "station", updated.station, sizeof(updated.station), &present)) {
        return "\"station\" must be a string of at most 32 characters";
    }
    if (!take_string(request, "wifi_ssid", updated.wifi_ssid, sizeof(updated.wifi_ssid), &present)) {
        return "\"wifi_ssid\" must be a string of at most 32 characters";
    }
    if (!take_string(request, "wifi_password", updated.wifi_password, sizeof(updated.wifi_password), &present) ||
        (present && updated.wifi_password[0] != '\0' && strlen(updated.wifi_password) < 8)) {
        return "\"wifi_password\" must be empty (open network) or 8-63 characters";
    }
    if (!take_string(request, "mqtt_uri", updated.mqtt_uri, sizeof(updated.mqtt_uri), &present)) {
        return "\"mqtt_uri\" must be a string of at most 128 characters";
    }
    if (present && updated.mqtt_uri[0] != '\0' && strncmp(updated.mqtt_uri, "mqtt://", 7) != 0 &&
        strncmp(updated.mqtt_uri, "mqtts://", 8) != 0) {
        return "\"mqtt_uri\" must start with mqtt:// or mqtts://, e.g. mqtt://192.168.1.10:1883";
    }
    if (!take_string(request, "mqtt_user", updated.mqtt_user, sizeof(updated.mqtt_user), &present)) {
        return "\"mqtt_user\" must be a string of at most 64 characters";
    }
    if (!take_string(request, "mqtt_password", updated.mqtt_password, sizeof(updated.mqtt_password), &present)) {
        return "\"mqtt_password\" must be a string of at most 64 characters";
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
    changed_network = device_config_network_differs(&logger.config, &updated);
    err = device_config_save(&updated);
    if (err != ESP_OK) {
        return saved_failed(err);
    }
    logger.config = updated;
    logger.network_pending = logger.network_pending || changed_network;
    logger.publish_config = true;
    if (cJSON_AddBoolToObject(reply, "restart_required", logger.network_pending) == NULL) {
        return "out of memory";
    }
    return NULL;
}

static const char *cmd_config_set_usb(const cJSON *request, cJSON *reply)
{
    return config_set(request, reply, true);
}

static const char *cmd_config_set_mqtt(const cJSON *request, cJSON *reply)
{
    return config_set(request, reply, false);
}

static const char *cmd_meter_list(const cJSON *request, cJSON *reply)
{
    (void)request;
    return add_meter_list(reply, &logger.config) ? NULL : "out of memory";
}

static const char *cmd_meter_add(const cJSON *request, cJSON *reply)
{
    meter_t meters[METER_MAX_COUNT + 1];
    size_t count = logger.config.meter_count;
    const char *problem;

    memcpy(meters, logger.config.meters, count * sizeof(meter_t));
    problem = parse_meter(request, &meters[count]);
    if (problem != NULL) {
        return problem;
    }
    if (meter_list_find(meters, count, meters[count].address) >= 0) {
        return "this address is already in the meter list";
    }
    problem = apply_meters(meters, count + 1);
    if (problem != NULL) {
        return problem;
    }
    return add_meter_list(reply, &logger.config) ? NULL : "out of memory";
}

static const char *cmd_meter_delete(const cJSON *request, cJSON *reply)
{
    meter_t meters[METER_MAX_COUNT];
    size_t count = logger.config.meter_count;
    const cJSON *address = cJSON_GetObjectItemCaseSensitive(request, "addr");
    int index;
    const char *problem;

    if (!cJSON_IsNumber(address)) {
        return "\"addr\" must be a number";
    }
    memcpy(meters, logger.config.meters, count * sizeof(meter_t));
    index = meter_list_find(meters, count, (unsigned)address->valueint);
    if (index < 0) {
        return "this address is not in the meter list";
    }
    memmove(&meters[index], &meters[index + 1], (count - (size_t)index - 1) * sizeof(meter_t));
    problem = apply_meters(meters, count - 1);
    if (problem != NULL) {
        return problem;
    }
    return add_meter_list(reply, &logger.config) ? NULL : "out of memory";
}

static const char *cmd_meter_set_all(const cJSON *request, cJSON *reply)
{
    meter_t meters[METER_MAX_COUNT];
    const cJSON *list = cJSON_GetObjectItemCaseSensitive(request, "meters");
    const cJSON *item;
    size_t count = 0;
    const char *problem;

    if (!cJSON_IsArray(list)) {
        return "\"meters\" must be a list such as [{\"type\":\"electric\",\"addr\":11}]";
    }
    if (cJSON_GetArraySize(list) > METER_MAX_COUNT) {
        return "too many meters: at most 32 per RS485 bus";
    }
    cJSON_ArrayForEach(item, list) {
        problem = parse_meter(item, &meters[count]);
        if (problem != NULL) {
            return problem;
        }
        ++count;
    }
    problem = apply_meters(meters, count);
    if (problem != NULL) {
        return problem;
    }
    return add_meter_list(reply, &logger.config) ? NULL : "out of memory";
}

static const char *cmd_readings(const cJSON *request, cJSON *reply)
{
    cJSON *array = telemetry_meters_json(logger.config.meters, logger.readings, logger.config.meter_count);

    (void)request;
    if (array == NULL) {
        return "out of memory";
    }
    if (!cJSON_AddItemToObject(reply, "meters", array)) {
        cJSON_Delete(array);
        return "out of memory";
    }
    return NULL;
}

static const char *cmd_bus_scan(const cJSON *request, cJSON *reply)
{
    (void)request;
    (void)reply;
    if (!logger.bus_ready) {
        return "RS485 is not available";
    }
    logger.rescan = true;
    return NULL;
}

static const char *cmd_wifi_scan(const cJSON *request, cJSON *reply)
{
    static mqtt_ap_t networks[SCAN_MAX_NETWORKS];
    size_t count = 0;
    cJSON *array;
    esp_err_t err;

    (void)request;
    err = mqtt_wifi_scan(networks, SCAN_MAX_NETWORKS, &count);
    if (err != ESP_OK) {
        snprintf(error_text, sizeof(error_text), "Wi-Fi scan failed: %s", esp_err_to_name(err));
        return error_text;
    }
    array = cJSON_AddArrayToObject(reply, "networks");
    for (size_t index = 0; array != NULL && index < count; ++index) {
        cJSON *network = cJSON_CreateObject();
        if (network == NULL || !cJSON_AddItemToArray(array, network) ||
            cJSON_AddStringToObject(network, "ssid", networks[index].ssid) == NULL ||
            cJSON_AddNumberToObject(network, "rssi", networks[index].rssi) == NULL ||
            cJSON_AddNumberToObject(network, "channel", networks[index].channel) == NULL ||
            cJSON_AddStringToObject(network, "auth", networks[index].auth) == NULL) {
            return "out of memory";
        }
    }
    return array != NULL ? NULL : "out of memory";
}

static bool parse_sha256(const char *text, uint8_t digest[32])
{
    if (text == NULL || strlen(text) != 64) {
        return false;
    }
    for (size_t index = 0; index < 32; ++index) {
        unsigned value;
        if (sscanf(text + 2 * index, "%2x", &value) != 1) {
            return false;
        }
        digest[index] = (uint8_t)value;
    }
    return true;
}

/* {"cmd":"ota","url":"https://server/fw/water_logger.bin","sha256":"<64 hex>"}: replies at once;
 * the main loop reports the end with {"cmd":"ota","event":"done"|"failed"} under the same id. */
static const char *cmd_ota(const cJSON *request, cJSON *reply)
{
    const cJSON *url = cJSON_GetObjectItemCaseSensitive(request, "url");
    const cJSON *sha = cJSON_GetObjectItemCaseSensitive(request, "sha256");
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(request, "id");
    uint8_t digest[32];
    esp_err_t err;

    if (!cJSON_IsString(url) || (strncmp(url->valuestring, "http://", 7) != 0 &&
                                 strncmp(url->valuestring, "https://", 8) != 0)) {
        return "\"url\" must be an http:// or https:// address of the .bin file";
    }
    if (!cJSON_IsString(sha) || !parse_sha256(sha->valuestring, digest)) {
        return "\"sha256\" must be the 64 hex digits of the .bin file's SHA-256";
    }
    err = ota_update_start(url->valuestring, digest);
    if (err == ESP_ERR_INVALID_STATE) {
        return "an update is already running or waiting for the restart";
    }
    if (err != ESP_OK) {
        snprintf(error_text, sizeof(error_text), "update not started: %s", esp_err_to_name(err));
        return error_text;
    }
    logger.ota_id[0] = '\0';
    if (cJSON_IsNumber(id) || cJSON_IsString(id)) {
        char *text = cJSON_PrintUnformatted(id);
        if (text != NULL && strlen(text) < sizeof(logger.ota_id)) {
            snprintf(logger.ota_id, sizeof(logger.ota_id), "%s", text);
        }
        cJSON_free(text);
    }
    if (cJSON_AddBoolToObject(reply, "started", true) == NULL) {
        return "out of memory";
    }
    return NULL;
}

static const char *cmd_restart(const cJSON *request, cJSON *reply)
{
    (void)request;
    (void)reply;
    logger.restart = true;
    return NULL;
}

static const char *cmd_factory_reset(const cJSON *request, cJSON *reply)
{
    esp_err_t err = device_config_erase();

    (void)request;
    (void)reply;
    if (err != ESP_OK) {
        snprintf(error_text, sizeof(error_text), "erasing the settings failed: %s", esp_err_to_name(err));
        return error_text;
    }
    logger.restart = true;
    return NULL;
}

static const command_t command_table[] = {
    {"info", cmd_info, false},
    {"config_get", cmd_config_get, false},
    {"config_set", cmd_config_set_usb, true},
    {"meter_list", cmd_meter_list, false},
    {"meter_add", cmd_meter_add, false},
    {"meter_delete", cmd_meter_delete, false},
    {"meter_set_all", cmd_meter_set_all, false},
    {"readings", cmd_readings, false},
    {"bus_scan", cmd_bus_scan, false},
    {"wifi_scan", cmd_wifi_scan, true},
    {"restart", cmd_restart, false},
    {"factory_reset", cmd_factory_reset, true},
    {"ota", cmd_ota, false},
};

char *commands_run(const char *json, command_source_t source)
{
    cJSON *request = cJSON_Parse(json);
    cJSON *reply = cJSON_CreateObject();
    const cJSON *id = request != NULL ? cJSON_GetObjectItemCaseSensitive(request, "id") : NULL;
    const cJSON *name = request != NULL ? cJSON_GetObjectItemCaseSensitive(request, "cmd") : NULL;
    const char *error = NULL;
    handler_t handler = NULL;
    char *text = NULL;

    if (reply == NULL) {
        cJSON_Delete(request);
        return NULL;
    }
    /* The reply echoes "id" and "cmd" so the sender can match it to its request. */
    if (cJSON_IsNumber(id) || cJSON_IsString(id)) {
        cJSON_AddItemToObject(reply, "id", cJSON_Duplicate(id, false));
    }
    if (cJSON_IsString(name)) {
        cJSON_AddStringToObject(reply, "cmd", name->valuestring);
    }
    if (!cJSON_IsObject(request)) {
        error = "not a JSON object";
    } else if (!cJSON_IsString(name)) {
        error = "missing \"cmd\"";
    } else {
        for (size_t index = 0; index < sizeof(command_table) / sizeof(command_table[0]); ++index) {
            if (strcmp(name->valuestring, command_table[index].name) == 0) {
                handler = command_table[index].handler;
                if (source == COMMAND_FROM_MQTT && command_table[index].usb_only) {
                    /* config_set exists over MQTT too, without the network settings. */
                    handler = handler == cmd_config_set_usb ? cmd_config_set_mqtt : NULL;
                    error = handler == NULL ? "only available over USB (Smart Home Monitor)" : NULL;
                }
                break;
            }
        }
        if (handler == NULL && error == NULL) {
            error = "unknown command";
        }
    }
    if (error == NULL) {
        error = handler(request, reply);
    }
    if (cJSON_AddBoolToObject(reply, "ok", error == NULL) != NULL &&
        (error == NULL || cJSON_AddStringToObject(reply, "error", error) != NULL)) {
        text = cJSON_PrintUnformatted(reply);
    }
    cJSON_Delete(reply);
    cJSON_Delete(request);
    return text;
}

char *commands_config_document(void)
{
    cJSON *root = cJSON_CreateObject();
    char *text = NULL;

    if (root == NULL) {
        return NULL;
    }
    if (cJSON_AddStringToObject(root, "device_id", logger.device_id) != NULL &&
        cJSON_AddStringToObject(root, "firmware", esp_app_get_description()->version) != NULL &&
        cJSON_AddStringToObject(root, "building", logger.config.building) != NULL &&
        cJSON_AddStringToObject(root, "station", logger.config.station) != NULL &&
        cJSON_AddNumberToObject(root, "poll_ms", logger.config.poll_ms) != NULL &&
        cJSON_AddBoolToObject(root, "auto_assign", logger.config.auto_assign) != NULL &&
        add_meter_list(root, &logger.config)) {
        text = cJSON_PrintUnformatted(root);
    }
    cJSON_Delete(root);
    return text;
}
