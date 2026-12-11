/* Commands about the board itself: info, wifi_scan, ota, restart, factory_reset. */

#include <stdio.h>
#include <string.h>

#include "command_handlers.h"
#include "device.h"
#include "esp_system.h"
#include "firmware_update.h"
#include "meters.h"
#include "network.h"
#include "ota_update.h"
#include "record_queue.h"
#include "settings.h"
#include "telemetry.h"
#include "wifi_link.h"

#define SCAN_MAX_NETWORKS 20

static bool add_board(cJSON *reply)
{
    const device_config_t *config = settings();
    char ts[TELEMETRY_TS_LEN];

    return cJSON_AddStringToObject(reply, "device_id", device_id()) != NULL &&
           cJSON_AddStringToObject(reply, "firmware", device_firmware()) != NULL &&
           cJSON_AddStringToObject(reply, "idf", esp_get_idf_version()) != NULL &&
           cJSON_AddStringToObject(reply, "building", config->building) != NULL &&
           cJSON_AddStringToObject(reply, "station", config->station) != NULL &&
           cJSON_AddNumberToObject(reply, "uptime_s", (double)device_uptime_s()) != NULL &&
           cJSON_AddNumberToObject(reply, "boot", record_queue_boot()) != NULL &&
           cJSON_AddStringToObject(reply, "reset_reason", device_reset_reason()) != NULL &&
           telemetry_add_string_or_null(reply, "ts", device_clock_text(ts) ? ts : NULL) &&
           cJSON_AddNumberToObject(reply, "free_heap", esp_get_free_heap_size()) != NULL &&
           cJSON_AddNumberToObject(reply, "min_free_heap", esp_get_minimum_free_heap_size()) != NULL &&
           cJSON_AddNumberToObject(reply, "meter_count", (double)config->meter_count) != NULL;
}

static bool add_network(cJSON *reply)
{
    const device_config_t *config = settings();
    cJSON *wifi = cJSON_AddObjectToObject(reply, "wifi");
    cJSON *broker = cJSON_AddObjectToObject(reply, "mqtt");
    char ip[16];
    int rssi;
    bool connected = wifi_link_rssi(&rssi);

    return wifi != NULL && broker != NULL && cJSON_AddStringToObject(wifi, "ssid", config->wifi_ssid) != NULL &&
           cJSON_AddBoolToObject(wifi, "connected", connected) != NULL &&
           (connected ? cJSON_AddNumberToObject(wifi, "rssi", rssi) : cJSON_AddNullToObject(wifi, "rssi")) != NULL &&
           telemetry_add_string_or_null(wifi, "ip", wifi_link_ip(ip) ? ip : NULL) &&
           cJSON_AddStringToObject(broker, "uri", config->mqtt_uri) != NULL &&
           cJSON_AddBoolToObject(broker, "configured", network_configured()) != NULL &&
           cJSON_AddBoolToObject(broker, "connected", network_online()) != NULL;
}

static bool add_queue(cJSON *reply)
{
    cJSON *queue = cJSON_AddObjectToObject(reply, "queue");

    return queue != NULL && cJSON_AddBoolToObject(queue, "ready", record_queue_ready()) != NULL &&
           cJSON_AddNumberToObject(queue, "pending", record_queue_pending()) != NULL &&
           cJSON_AddNumberToObject(queue, "dropped", record_queue_dropped()) != NULL &&
           cJSON_AddNumberToObject(queue, "next_seq", record_queue_next_seq()) != NULL;
}

static bool add_bus(cJSON *reply)
{
    cJSON *bus = cJSON_AddObjectToObject(reply, "bus");
    cJSON *scan = bus != NULL ? cJSON_AddObjectToObject(bus, "scan") : NULL;
    meters_bus_state_t state;

    meters_bus_state(&state);
    return scan != NULL && cJSON_AddBoolToObject(bus, "ready", meters_bus_ready()) != NULL &&
           cJSON_AddStringToObject(bus, "new_meter", state.new_meter) != NULL &&
           cJSON_AddBoolToObject(scan, "done", state.scan_done) != NULL &&
           cJSON_AddNumberToObject(scan, "next", state.scan_next) != NULL &&
           telemetry_add_addresses(scan, "found", state.found, state.found_count) &&
           telemetry_add_addresses(scan, "missing", state.missing, state.missing_count);
}

static bool add_ota(cJSON *reply)
{
    cJSON *ota = cJSON_AddObjectToObject(reply, "ota");
    uint32_t written;
    uint32_t total;

    ota_update_progress(&written, &total);
    return ota != NULL && cJSON_AddStringToObject(ota, "state", ota_update_state_name(ota_update_state())) != NULL &&
           cJSON_AddNumberToObject(ota, "written", written) != NULL &&
           cJSON_AddNumberToObject(ota, "total", total) != NULL &&
           cJSON_AddStringToObject(ota, "error", ota_update_error()) != NULL &&
           cJSON_AddStringToObject(ota, "partition", ota_update_running_partition()) != NULL &&
           cJSON_AddBoolToObject(ota, "pending_verify", ota_update_pending_verify()) != NULL;
}

const char *cmd_info(command_context_t *context, const cJSON *request, cJSON *reply)
{
    (void)context;
    (void)request;
    return add_board(reply) && add_network(reply) && add_queue(reply) && add_bus(reply) && add_ota(reply)
               ? NULL
               : "out of memory";
}

const char *cmd_wifi_scan(command_context_t *context, const cJSON *request, cJSON *reply)
{
    static wifi_link_ap_t networks[SCAN_MAX_NETWORKS];
    size_t count = 0;
    cJSON *array;
    esp_err_t err;

    (void)context;
    (void)request;
    err = wifi_link_scan(networks, SCAN_MAX_NETWORKS, &count);
    if (err != ESP_OK) {
        return command_failure("Wi-Fi scan failed", err);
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
 * firmware_update reports the end with {"cmd":"ota","event":"done"|"failed"} under the same id. */
const char *cmd_ota(command_context_t *context, const cJSON *request, cJSON *reply)
{
    const cJSON *url = cJSON_GetObjectItemCaseSensitive(request, "url");
    const cJSON *sha = cJSON_GetObjectItemCaseSensitive(request, "sha256");
    uint8_t digest[32];
    esp_err_t err;

    if (!cJSON_IsString(url) ||
        (strncmp(url->valuestring, "http://", 7) != 0 && strncmp(url->valuestring, "https://", 8) != 0)) {
        return "\"url\" must be an http:// or https:// address of the .bin file";
    }
    if (!cJSON_IsString(sha) || !parse_sha256(sha->valuestring, digest)) {
        return "\"sha256\" must be the 64 hex digits of the .bin file's SHA-256";
    }
    err = firmware_update_start(url->valuestring, digest, context->source, context->id);
    if (err == ESP_ERR_INVALID_STATE) {
        return "an update is already running or waiting for the restart";
    }
    if (err != ESP_OK) {
        return command_failure("update not started", err);
    }
    return cJSON_AddBoolToObject(reply, "started", true) != NULL ? NULL : "out of memory";
}

const char *cmd_restart(command_context_t *context, const cJSON *request, cJSON *reply)
{
    (void)request;
    (void)reply;
    context->restart = true;
    return NULL;
}

const char *cmd_factory_reset(command_context_t *context, const cJSON *request, cJSON *reply)
{
    esp_err_t err = settings_erase();

    (void)request;
    (void)reply;
    if (err != ESP_OK) {
        return command_failure("erasing the settings failed", err);
    }
    context->restart = true;
    return NULL;
}
