#include "records.h"

#include <stdbool.h>

#include "device.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "meters.h"
#include "network.h"
#include "record_queue.h"
#include "sdkconfig.h"
#include "settings.h"
#include "status_led.h"
#include "telemetry.h"
#include "wifi_link.h"

/* 32 meters take about 4 KB of JSON. */
#define PAYLOAD_LIMIT 8192

static const char *TAG = "RECORDS";
/* Static: a record buffer this size does not fit on the main task stack. */
static char record[PAYLOAD_LIMIT + 1];
/* Sequence numbers while the queue partition is unavailable (restart from 0 every boot). */
static uint32_t unqueued_seq;

esp_err_t records_init(void)
{
    esp_err_t err = record_queue_init(CONFIG_LOGGER_QUEUE_CAPACITY);

    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Record queue: boot=%lu pending=%lu next seq=%lu capacity=%d",
                 (unsigned long)record_queue_boot(), (unsigned long)record_queue_pending(),
                 (unsigned long)record_queue_next_seq(), CONFIG_LOGGER_QUEUE_CAPACITY);
    } else {
        ESP_LOGE(TAG, "Record queue unavailable (%s): records are sent directly and lost while offline; "
                      "flash the partition table (dev.bat flash)", esp_err_to_name(err));
    }
    return err;
}

/* Without a queue partition the record is sent right away and lost if the broker does not
 * acknowledge it. */
void records_store(void)
{
    const device_config_t *config = settings();
    char ts[TELEMETRY_TS_LEN];
    esp_err_t err;
    telemetry_meta_t meta = {
        .device_id = device_id(),
        .building = config->building,
        .station = config->station,
        .seq = record_queue_ready() ? record_queue_next_seq() : unqueued_seq++,
        .boot = record_queue_boot(),
        .uptime_s = device_uptime_s(),
        .ts = device_clock_text(ts) ? ts : NULL,
    };
    char *payload = telemetry_record(&meta, config->meters, meters_readings(), config->meter_count, PAYLOAD_LIMIT);

    if (payload == NULL) {
        ESP_LOGE(TAG, "Serialization failed or payload too large");
        return;
    }
    if (record_queue_ready()) {
        err = record_queue_push(payload);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Record %lu not stored: %s", (unsigned long)meta.seq, esp_err_to_name(err));
        }
    } else {
        err = network_publish_acked(CONFIG_LOGGER_MQTT_TOPIC, payload, CONFIG_LOGGER_MQTT_QOS);
        if (err == ESP_OK) {
            status_led_sent();
        } else {
            ESP_LOGW(TAG, "Record %lu dropped (no queue, not acknowledged): %s", (unsigned long)meta.seq,
                     esp_err_to_name(err));
        }
    }
    telemetry_free(payload);
}

unsigned records_send(int64_t deadline_us)
{
    unsigned sent = 0;
    int64_t now = 0;
    bool clock = device_clock(&now);
    int64_t uptime = device_uptime_s();

    while (record_queue_ready() && network_online() && esp_timer_get_time() < deadline_us) {
        uint32_t seq;
        esp_err_t err = record_queue_peek(record, sizeof(record), &seq);

        if (err != ESP_OK) {
            if (err != ESP_ERR_NOT_FOUND) {
                ESP_LOGE(TAG, "Queue read failed: %s", esp_err_to_name(err));
            }
            break;
        }
        /* Recorded before SNTP set the clock: derive its time from the uptime it carries. */
        char *timed = clock ? telemetry_fill_ts(record, record_queue_boot(), uptime, now, PAYLOAD_LIMIT) : NULL;
        err = network_publish_acked(CONFIG_LOGGER_MQTT_TOPIC, timed != NULL ? timed : record, CONFIG_LOGGER_MQTT_QOS);
        telemetry_free(timed);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Record %lu not acknowledged, kept for retry: %s", (unsigned long)seq, esp_err_to_name(err));
            break;
        }
        err = record_queue_pop();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Record %lu sent but not removed from the queue: %s", (unsigned long)seq,
                     esp_err_to_name(err));
            break;
        }
        ++sent;
        status_led_sent();
    }
    return sent;
}

static bool send_heartbeat(void)
{
    const device_config_t *config = settings();
    char ts[TELEMETRY_TS_LEN];
    meters_bus_state_t bus;
    esp_err_t err;
    telemetry_heartbeat_t heartbeat = {
        .device_id = device_id(),
        .building = config->building,
        .station = config->station,
        .firmware = device_firmware(),
        .ts = device_clock_text(ts) ? ts : NULL,
        .reset_reason = device_reset_reason(),
        .boot = record_queue_boot(),
        .uptime_s = device_uptime_s(),
        .free_heap = esp_get_free_heap_size(),
        .min_free_heap = esp_get_minimum_free_heap_size(),
        .queue_pending = record_queue_pending(),
        .queue_dropped = record_queue_dropped(),
    };

    heartbeat.rssi_valid = wifi_link_rssi(&heartbeat.rssi);
    meters_bus_state(&bus);
    heartbeat.new_meter = bus.new_meter;
    heartbeat.scan_done = bus.scan_done;
    heartbeat.scan_found = bus.found;
    heartbeat.scan_found_count = bus.found_count;
    heartbeat.scan_missing = bus.missing;
    heartbeat.scan_missing_count = bus.missing_count;
    char *payload = telemetry_heartbeat(&heartbeat, config->meters, meters_readings(), config->meter_count,
                                        PAYLOAD_LIMIT);
    if (payload == NULL) {
        ESP_LOGE(TAG, "Heartbeat serialization failed");
        return false;
    }
    err = network_publish(CONFIG_LOGGER_MQTT_HEARTBEAT_TOPIC, payload, 0);
    telemetry_free(payload);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Heartbeat not sent: %s", esp_err_to_name(err));
        return false;
    }
    return true;
}

void records_heartbeat(void)
{
    static bool sent_once;
    static int64_t sent_us;
    int64_t now = esp_timer_get_time();

    if (CONFIG_LOGGER_MQTT_HEARTBEAT_TOPIC[0] == '\0' || !network_online() ||
        (sent_once && now - sent_us < (int64_t)CONFIG_LOGGER_HEARTBEAT_S * 1000000)) {
        return;
    }
    if (send_heartbeat()) {
        sent_once = true;
        sent_us = now;
    }
}
