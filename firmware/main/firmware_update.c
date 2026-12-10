#include "firmware_update.h"

#include <stdio.h>
#include <string.h>

#include "device.h"
#include "esp_log.h"
#include "network.h"
#include "ota_update.h"
#include "wifi_link.h"

static const char *TAG = "FIRMWARE";
static command_source_t requested_by;
static char request_id[24];

void firmware_update_boot(void)
{
    if (ota_update_pending_verify()) {
        ESP_LOGW(TAG, "New firmware on trial: it must reach the broker and finish a read cycle within %d s, "
                      "or the previous firmware comes back", OTA_UPDATE_VERIFY_S);
    }
}

esp_err_t firmware_update_start(const char *url, const uint8_t sha256[32], command_source_t source,
                                const char *id)
{
    esp_err_t err = ota_update_start(url, sha256);

    if (err == ESP_OK) {
        requested_by = source;
        snprintf(request_id, sizeof(request_id), "%s", id != NULL && sizeof(request_id) > strlen(id) ? id : "");
        wifi_link_full_speed(true);
        ESP_LOGW(TAG, "Downloading an update: nothing is sent and no command runs until it ends; "
                      "meters are still read and records queued");
    }
    return err;
}

/* Tells whoever asked how the update ended. */
static void report(ota_update_state_t state)
{
    char json[200];
    bool done = state == OTA_UPDATE_DONE;

    snprintf(json, sizeof(json), "{%s%s%s\"cmd\":\"ota\",\"event\":\"%s\",\"ok\":%s%s%s%s}",
             request_id[0] != '\0' ? "\"id\":" : "", request_id, request_id[0] != '\0' ? "," : "",
             done ? "done" : "failed", done ? "true" : "false", done ? "" : ",\"error\":\"",
             done ? "" : ota_update_error(), done ? "" : "\"");
    commands_send(requested_by, json, true);
}

static void check_update(void)
{
    static ota_update_state_t reported = OTA_UPDATE_IDLE;
    ota_update_state_t state = ota_update_state();

    if (state == reported) {
        return;
    }
    reported = state;
    if (state != OTA_UPDATE_DONE && state != OTA_UPDATE_FAILED) {
        return;
    }
    if (state == OTA_UPDATE_FAILED) {
        wifi_link_full_speed(false);
    }
    report(state);
    if (state == OTA_UPDATE_DONE) {
        device_restart("into the new firmware");
    }
}

static void check_trial(void)
{
    static bool pending = true;

    if (!pending) {
        return;
    }
    if (!ota_update_pending_verify()) {
        pending = false;
        return;
    }
    /* Called between read cycles, so one has been done. */
    if (!network_configured() || network_online()) {
        ota_update_mark_valid();
        pending = false;
    } else if (device_uptime_s() > OTA_UPDATE_VERIFY_S) {
        ota_update_rollback();
    }
}

bool firmware_update_busy(void)
{
    return ota_update_state() == OTA_UPDATE_RUNNING;
}

void firmware_update_poll(void)
{
    check_update();
    check_trial();
}
