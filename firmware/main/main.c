#include <math.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "esp_app_desc.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#include "ddsu666.h"
#include "logger.h"
#include "meter_bus.h"
#include "modbus.h"
#include "mqtt.h"
#include "ota_update.h"
#include "record_queue.h"
#include "status_led.h"
#include "telemetry.h"
#include "usb_link.h"

/* 32 meters take about 4 KB of JSON. */
#define PAYLOAD_LIMIT 8192
#define ACK_TIMEOUT_MS 5000
#define COMMAND_QUEUE_LENGTH 8
/* Earlier than November 2023 means SNTP has not set the clock yet. */
#define CLOCK_VALID_AFTER 1700000000

typedef struct {
    command_source_t source;
    char *text;
} command_message_t;

logger_t logger;

static const char *TAG = "LOGGER";
/* Static: a record buffer this size does not fit on the main task stack. */
static char record[PAYLOAD_LIMIT + 1];
/* Sequence numbers while the queue partition is unavailable (restart from 0 every boot). */
static uint32_t unqueued_seq;
static QueueHandle_t commands;
static char response_topic[128];
static char config_topic[128];
static uint32_t config_published_for;   /* mqtt_connections() when the configuration was last published */

static void on_clock_set(struct timeval *tv)
{
    char ts[TELEMETRY_TS_LEN];

    telemetry_format_time(tv->tv_sec, ts);
    ESP_LOGI(TAG, "Clock set by SNTP: %s", ts);
}

static void start_sntp(void)
{
    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG(CONFIG_LOGGER_SNTP_SERVER);
    esp_err_t err;

    if (CONFIG_LOGGER_SNTP_SERVER[0] == '\0') {
        ESP_LOGW(TAG, "No SNTP server: records carry \"ts\": null");
        return;
    }
    config.sync_cb = on_clock_set;
    err = esp_netif_sntp_init(&config);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "SNTP start failed: %s", esp_err_to_name(err));
    }
}

static esp_err_t init_nvs(void)
{
    esp_err_t err = nvs_flash_init();

    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        err = nvs_flash_erase();
        if (err == ESP_OK) {
            err = nvs_flash_init();
        }
    }
    return err;
}

/* ---------------------------------------------------------------- commands */

static void post_command(command_source_t source, const char *json, size_t length)
{
    command_message_t message = {.source = source, .text = malloc(length + 1)};

    if (message.text == NULL) {
        ESP_LOGE(TAG, "Command dropped: out of memory");
        return;
    }
    memcpy(message.text, json, length);
    message.text[length] = '\0';
    if (xQueueSend(commands, &message, 0) != pdTRUE) {
        ESP_LOGW(TAG, "Command dropped: %d commands already waiting", COMMAND_QUEUE_LENGTH);
        free(message.text);
    }
}

static void on_usb_command(const char *json, size_t length)
{
    post_command(COMMAND_FROM_USB, json, length);
}

static void on_mqtt_command(const char *json, size_t length)
{
    post_command(COMMAND_FROM_MQTT, json, length);
}

static void reset_readings(void)
{
    memset(logger.readings, 0, sizeof(logger.readings));
    for (size_t index = 0; index < logger.config.meter_count; ++index) {
        logger.readings[index].status = logger.config.meters[index].type == METER_ELECTRIC ? "pending" : "unsupported";
    }
}

static void log_meters(void)
{
    ESP_LOGI(TAG, "Meter list: %u meter(s)", (unsigned)logger.config.meter_count);
    for (size_t index = 0; index < logger.config.meter_count; ++index) {
        ESP_LOGI(TAG, "  %s meter at address %u", meter_type_name(logger.config.meters[index].type),
                 logger.config.meters[index].address);
    }
}

static void publish_config_if_needed(void)
{
    char *document;
    esp_err_t err;

    if (config_topic[0] == '\0' || !mqtt_is_connected() ||
        (!logger.publish_config && config_published_for == mqtt_connections())) {
        return;
    }
    document = commands_config_document();
    if (document == NULL) {
        return;
    }
    err = mqtt_publish(config_topic, document, 1, true);
    telemetry_free(document);
    if (err == ESP_OK) {
        logger.publish_config = false;
        config_published_for = mqtt_connections();
    }
}

/* Runs a command, sends the reply back the way the command came, then carries out what the
 * command asked of the main loop. */
static void handle_command(command_message_t *message)
{
    char *reply;

    /* Never log a password that a config_set carries. */
    ESP_LOGI(TAG, "Command over %s: %.120s", message->source == COMMAND_FROM_USB ? "USB" : "MQTT",
             strstr(message->text, "password") == NULL ? message->text : "(contains a password, not logged)");
    if (strstr(message->text, "\"ota\"") != NULL) {
        logger.ota_source = message->source;
    }
    reply = commands_run(message->text, message->source);
    free(message->text);
    if (reply != NULL) {
        if (message->source == COMMAND_FROM_USB) {
            usb_link_send(reply);
        } else if (response_topic[0] != '\0' && mqtt_publish(response_topic, reply, 1, false) != ESP_OK) {
            ESP_LOGW(TAG, "Command reply not sent over MQTT");
        }
        telemetry_free(reply);
    }
    if (logger.meters_changed) {
        logger.meters_changed = false;
        logger.rescan = logger.bus_ready;
        reset_readings();
        log_meters();
    }
    if (logger.rescan) {
        logger.rescan = false;
#if !CONFIG_LOGGER_FAKE_ELECTRIC
        meter_bus_scan_begin(logger.config.meters, logger.config.meter_count);
#endif
    }
    status_led_set_stall(3 * logger.config.poll_ms + 120000);
    publish_config_if_needed();
    if (logger.restart) {
        ESP_LOGW(TAG, "Restarting on request");
        /* Let the reply reach the PC or the broker first. */
        vTaskDelay(pdMS_TO_TICKS(1500));
        esp_restart();
    }
}

/* ---------------------------------------------------------------- readings */

const char *logger_reset_reason(void)
{
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON:
        return "power_on";
    case ESP_RST_EXT:
        return "external";
    case ESP_RST_SW:
        return "software";
    case ESP_RST_PANIC:
        return "panic";
    case ESP_RST_INT_WDT:
        return "interrupt_watchdog";
    case ESP_RST_TASK_WDT:
        return "task_watchdog";
    case ESP_RST_WDT:
        return "watchdog";
    case ESP_RST_DEEPSLEEP:
        return "deep_sleep";
    case ESP_RST_BROWNOUT:
        return "brownout";
    default:
        return "other";
    }
}

bool logger_clock(int64_t *epoch_s)
{
    time_t now = time(NULL);

    if (now < CLOCK_VALID_AFTER) {
        return false;
    }
    *epoch_s = (int64_t)now;
    return true;
}

int64_t logger_uptime_s(void)
{
    return esp_timer_get_time() / 1000000;
}

static void make_device_id(void)
{
    uint8_t mac[6] = {0};

    if (CONFIG_LOGGER_DEVICE_ID[0] != '\0') {
        snprintf(logger.device_id, sizeof(logger.device_id), "%s", CONFIG_LOGGER_DEVICE_ID);
        return;
    }
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(logger.device_id, sizeof(logger.device_id), "ESP32_%02X%02X%02X", mac[3], mac[4], mac[5]);
}

/* For the network LED: called from the LED task, so only cheap state queries. */
static status_net_t network_state(void)
{
    int rssi;

    if (!mqtt_configured()) {
        return STATUS_NET_OFFLINE;
    }
    if (mqtt_is_connected()) {
        return STATUS_NET_ONLINE;
    }
    return mqtt_wifi_rssi(&rssi) ? STATUS_NET_BROKER_CONNECTING : STATUS_NET_WIFI_CONNECTING;
}

#if CONFIG_LOGGER_FAKE_ELECTRIC
static measurement_t rounded(double value, double scale)
{
    return (measurement_t){.valid = true, .value = round(value * scale) / scale};
}

/* Plausible single-phase values so Wi-Fi and MQTT can be tested without meters. */
static void simulate_electric(const meter_t meters[], meter_reading_t readings[], size_t count)
{
    static double energy_kwh[METER_MAX_COUNT];
    static int64_t last_us;
    int64_t now_us = esp_timer_get_time();
    double hours = last_us != 0 ? (double)(now_us - last_us) / 3.6e9 : 0.0;
    double t = (double)now_us / 1e6;

    last_us = now_us;
    for (size_t index = 0; index < count; ++index) {
        double phase = (double)index;
        double voltage = 229.0 + 3.0 * sin(t / 50.0 + phase);
        double current = 2.0 + 1.5 * sin(t / 35.0 + 2.0 * phase);
        double power = voltage * current * 0.95;
        meter_reading_t *reading = &readings[index];

        if (meters[index].type != METER_ELECTRIC) {
            continue;
        }
        if (energy_kwh[index] == 0.0) {
            energy_kwh[index] = 100.0 + 25.0 * phase;
        }
        energy_kwh[index] += power / 1000.0 * hours;
        reading->status = "simulated";
        reading->voltage_v = rounded(voltage, 10);
        reading->current_a = rounded(current, 1000);
        reading->power_w = rounded(power, 10);
        reading->energy_kwh = rounded(energy_kwh[index], 100);
    }
}
#endif

static void read_meters(const meter_t meters[], meter_reading_t readings[], size_t count)
{
#if CONFIG_LOGGER_FAKE_ELECTRIC
    simulate_electric(meters, readings, count);
#else
    /* Electric meters are CHINT DDSU666; there is no water meter profile yet, so water meters
     * stay "unsupported". A failing meter only marks its own reading; one that did not answer
     * last cycle gets a single attempt, so absent meters cost little bus time. */
    for (size_t index = 0; index < count; ++index) {
        meter_reading_t *reading = &readings[index];
        bool silent = reading->status != NULL && strcmp(reading->status, "timeout") == 0;

        reading->event = NULL;
        if (meters[index].type == METER_ELECTRIC) {
            ddsu666_read(meters[index].address, silent ? 0 : CONFIG_LOGGER_RETRIES, reading);
        } else {
            reading->status = "unsupported";
        }
    }
#endif
}

static void tally(const char *status, unsigned *ok, unsigned *failed)
{
    if (strcmp(status, "ok") == 0 || strcmp(status, "simulated") == 0) {
        ++*ok;
    } else if (strcmp(status, "unsupported") != 0 && strcmp(status, "pending") != 0) {
        ++*failed;
    }
}

/* Turns this cycle's readings into a record and queues it; without a queue partition the
 * record is sent right away and lost if the broker does not acknowledge it. */
static void store_record(const meter_t meters[], const meter_reading_t readings[], size_t count)
{
    char ts[TELEMETRY_TS_LEN];
    int64_t now;
    esp_err_t err;
    telemetry_meta_t meta = {
        .device_id = logger.device_id,
        .building = logger.config.building,
        .station = logger.config.station,
        .seq = record_queue_ready() ? record_queue_next_seq() : unqueued_seq++,
        .boot = record_queue_boot(),
        .uptime_s = logger_uptime_s(),
    };

    if (logger_clock(&now)) {
        telemetry_format_time(now, ts);
        meta.ts = ts;
    }
    char *payload = telemetry_serialize(&meta, meters, readings, count, PAYLOAD_LIMIT);
    if (payload == NULL) {
        ESP_LOGE(TAG, "Telemetry serialization failed or payload too large");
        return;
    }
    if (record_queue_ready()) {
        err = record_queue_push(payload);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Record %lu not stored: %s", (unsigned long)meta.seq, esp_err_to_name(err));
        }
    } else {
        err = mqtt_publish_acked(CONFIG_LOGGER_MQTT_TOPIC, payload, CONFIG_LOGGER_MQTT_QOS, ACK_TIMEOUT_MS);
        if (err == ESP_OK) {
            status_led_sent();
        } else {
            ESP_LOGW(TAG, "Record %lu dropped (no queue, not acknowledged): %s",
                     (unsigned long)meta.seq, esp_err_to_name(err));
        }
    }
    telemetry_free(payload);
}

/* Sends queued records oldest first; each leaves the queue only once the broker acknowledged
 * it. Stops when the queue is empty, MQTT is down, a record is not acknowledged or the
 * deadline has passed. */
static unsigned drain_queue(int64_t deadline_us)
{
    unsigned sent = 0;
    int64_t now = 0;
    bool clock = logger_clock(&now);
    int64_t uptime = logger_uptime_s();

    while (record_queue_ready() && mqtt_is_connected() && esp_timer_get_time() < deadline_us) {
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
        err = mqtt_publish_acked(CONFIG_LOGGER_MQTT_TOPIC, timed != NULL ? timed : record,
                                 CONFIG_LOGGER_MQTT_QOS, ACK_TIMEOUT_MS);
        telemetry_free(timed);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Record %lu not acknowledged, kept for retry: %s", (unsigned long)seq, esp_err_to_name(err));
            break;
        }
        err = record_queue_pop();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Record %lu sent but not removed from the queue: %s",
                     (unsigned long)seq, esp_err_to_name(err));
            break;
        }
        ++sent;
        status_led_sent();
    }
    return sent;
}

static bool send_heartbeat(void)
{
    char ts[TELEMETRY_TS_LEN];
    int64_t now;
    esp_err_t err;
    telemetry_heartbeat_t heartbeat = {
        .device_id = logger.device_id,
        .building = logger.config.building,
        .station = logger.config.station,
        .firmware = esp_app_get_description()->version,
        .reset_reason = logger_reset_reason(),
        .boot = record_queue_boot(),
        .uptime_s = logger_uptime_s(),
        .free_heap = esp_get_free_heap_size(),
        .min_free_heap = esp_get_minimum_free_heap_size(),
        .queue_pending = record_queue_pending(),
        .queue_dropped = record_queue_dropped(),
    };

    if (logger_clock(&now)) {
        telemetry_format_time(now, ts);
        heartbeat.ts = ts;
    }
    heartbeat.rssi_valid = mqtt_wifi_rssi(&heartbeat.rssi);
#if !CONFIG_LOGGER_FAKE_ELECTRIC
    heartbeat.new_meter = meter_bus_new_name(meter_bus_new_state());
    heartbeat.scan_done = meter_bus_scan_done();
    heartbeat.scan_found_count = meter_bus_scan_found(&heartbeat.scan_found);
    heartbeat.scan_missing_count = meter_bus_scan_missing(&heartbeat.scan_missing);
#endif
    char *payload = telemetry_heartbeat(&heartbeat, logger.config.meters, logger.readings,
                                        logger.config.meter_count, PAYLOAD_LIMIT);
    if (payload == NULL) {
        ESP_LOGE(TAG, "Heartbeat serialization failed");
        return false;
    }
    err = mqtt_publish(CONFIG_LOGGER_MQTT_HEARTBEAT_TOPIC, payload, 0, false);
    telemetry_free(payload);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Heartbeat not sent: %s", esp_err_to_name(err));
        return false;
    }
    return true;
}

static void send_to(command_source_t source, const char *json)
{
    if (source == COMMAND_FROM_USB) {
        usb_link_send(json);
    } else if (response_topic[0] != '\0') {
        mqtt_publish_acked(response_topic, json, 1, ACK_TIMEOUT_MS);
    }
}

/* Reports how a firmware update ended to whoever asked for it; restarts into a written one. */
static void check_ota(void)
{
    static ota_update_state_t reported = OTA_UPDATE_IDLE;
    ota_update_state_t state = ota_update_state();
    char json[200];

    if (state == reported) {
        return;
    }
    reported = state;
    if (state != OTA_UPDATE_DONE && state != OTA_UPDATE_FAILED) {
        return;
    }
    snprintf(json, sizeof(json), "{%s%s%s\"cmd\":\"ota\",\"event\":\"%s\",\"ok\":%s%s%s%s}",
             logger.ota_id[0] != '\0' ? "\"id\":" : "", logger.ota_id, logger.ota_id[0] != '\0' ? "," : "",
             state == OTA_UPDATE_DONE ? "done" : "failed", state == OTA_UPDATE_DONE ? "true" : "false",
             state == OTA_UPDATE_FAILED ? ",\"error\":\"" : "", state == OTA_UPDATE_FAILED ? ota_update_error() : "",
             state == OTA_UPDATE_FAILED ? "\"" : "");
    send_to(logger.ota_source, json);
    if (state == OTA_UPDATE_DONE) {
        ESP_LOGW(TAG, "Restarting into the new firmware");
        vTaskDelay(pdMS_TO_TICKS(1500));
        esp_restart();
    }
}

/* A firmware update not confirmed yet: confirm it once the logger works (broker reached when
 * one is configured, a read cycle done), or roll back when it does not in time. */
static void check_new_firmware(bool cycle_done)
{
    static bool pending = true;

    if (!pending) {
        return;
    }
    if (!ota_update_pending_verify()) {
        pending = false;
        return;
    }
    if (cycle_done && (!mqtt_configured() || mqtt_is_connected())) {
        ota_update_mark_valid();
        pending = false;
    } else if (logger_uptime_s() > OTA_UPDATE_VERIFY_S) {
        ota_update_rollback();
    }
}

/* Until due_us: runs commands as they arrive and asks the listed addresses one at a time. */
static void wait_for_next_cycle(int64_t due_us)
{
    command_message_t message;

    for (;;) {
        int64_t now = esp_timer_get_time();

        publish_config_if_needed();
        check_ota();
        check_new_firmware(true);
        if (now >= due_us) {
            return;
        }
#if !CONFIG_LOGGER_FAKE_ELECTRIC
        int64_t probe_us = (int64_t)modbus_attempt_ms() * 1000;
        if (logger.bus_ready && meter_bus_scan_next() != 0 && now + probe_us < due_us) {
            /* A probe of an empty address blocks for the whole Modbus timeout: answer every
             * waiting command first, so an app sending several at once is not kept waiting. */
            while (xQueueReceive(commands, &message, 0) == pdTRUE) {
                handle_command(&message);
            }
            meter_bus_scan_continue(now + probe_us + 1000);
            continue;
        }
#endif
        int64_t wait_ms = (due_us - now + 999) / 1000;
        TickType_t wait = pdMS_TO_TICKS(wait_ms < 1000 ? wait_ms : 1000);
        if (xQueueReceive(commands, &message, wait > 0 ? wait : 1) == pdTRUE) {
            handle_command(&message);
        }
    }
}

static void run_cycle(void)
{
    static bool heartbeat_sent;
    static int64_t heartbeat_us;
    const meter_t *meters = logger.config.meters;
    meter_reading_t *readings = logger.readings;
    size_t count = logger.config.meter_count;
    int64_t start_us = esp_timer_get_time();
    /* Leave a fifth of the interval so a long backlog does not delay the next reading. */
    int64_t deadline_us = start_us + (int64_t)logger.config.poll_ms * 800;
    unsigned ok = 0;
    unsigned failed = 0;
    unsigned sent;

    if (logger.bus_ready && count > 0) {
        read_meters(meters, readings, count);
#if !CONFIG_LOGGER_FAKE_ELECTRIC
        meter_bus_handle_new(meters, readings, count, logger.config.auto_assign);
#endif
        for (size_t index = 0; index < count; ++index) {
            tally(readings[index].status, &ok, &failed);
        }
        store_record(meters, readings, count);
    }
    status_led_cycle(ok, failed);
    if (CONFIG_LOGGER_MQTT_HEARTBEAT_TOPIC[0] != '\0' && mqtt_is_connected() &&
        (!heartbeat_sent || start_us - heartbeat_us >= (int64_t)CONFIG_LOGGER_HEARTBEAT_S * 1000000)) {
        if (send_heartbeat()) {
            heartbeat_sent = true;
            heartbeat_us = start_us;
        }
    }
    sent = drain_queue(deadline_us);
    ESP_LOGI(TAG, "Cycle duration=%lld ms; meters=%u ok=%u failed=%u; records sent=%u pending=%lu",
             (long long)((esp_timer_get_time() - start_us) / 1000), (unsigned)count, ok, failed, sent,
             (unsigned long)record_queue_pending());
    wait_for_next_cycle(start_us + (int64_t)logger.config.poll_ms * 1000);
}

static void start_network(void)
{
    mqtt_settings_t settings = {
        .device_id = logger.device_id,
        .wifi_ssid = logger.config.wifi_ssid,
        .wifi_password = logger.config.wifi_password,
        .mqtt_uri = logger.config.mqtt_uri,
        .mqtt_user = logger.config.mqtt_user,
        .mqtt_password = logger.config.mqtt_password,
    };
    esp_err_t err = esp_netif_init();

    if (err == ESP_OK) {
        err = esp_event_loop_create_default();
    }
    if (err == ESP_OK) {
        err = mqtt_init(&settings, on_mqtt_command);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Network/MQTT startup failed; records stay in the queue: %s", esp_err_to_name(err));
        return;
    }
    if (logger.config.wifi_ssid[0] != '\0') {
        start_sntp();
    }
    if (CONFIG_LOGGER_MQTT_RESPONSE_TOPIC[0] != '\0') {
        snprintf(response_topic, sizeof(response_topic), "%s/%s", CONFIG_LOGGER_MQTT_RESPONSE_TOPIC, logger.device_id);
    }
    if (CONFIG_LOGGER_MQTT_CONFIG_TOPIC[0] != '\0') {
        snprintf(config_topic, sizeof(config_topic), "%s/%s", CONFIG_LOGGER_MQTT_CONFIG_TOPIC, logger.device_id);
    }
}

void app_main(void)
{
    esp_err_t err;

    make_device_id();
    ESP_LOGI(TAG, "Starting %s firmware %s on ESP-IDF %s from partition %s", logger.device_id,
             esp_app_get_description()->version, esp_get_idf_version(), ota_update_running_partition());
    if (ota_update_pending_verify()) {
        ESP_LOGW(TAG, "New firmware on trial: it must reach the broker and finish a read cycle within %d s, "
                      "or the previous firmware comes back", OTA_UPDATE_VERIFY_S);
    }
    err = init_nvs();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS unavailable (%s): saved settings cannot be read", esp_err_to_name(err));
    }
    err = device_config_load(&logger.config);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "Saved settings unreadable (%s): using the defaults", esp_err_to_name(err));
    }
    /* Stall limit: long enough for a cycle in which every meter times out and a backlog drains. */
    err = status_led_init(network_state, 3 * logger.config.poll_ms + 120000);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Status LEDs unavailable: %s", esp_err_to_name(err));
    }
    commands = xQueueCreate(COMMAND_QUEUE_LENGTH, sizeof(command_message_t));
    if (commands == NULL) {
        ESP_LOGE(TAG, "Out of memory");
        status_led_fault();
        return;
    }
    err = usb_link_start(on_usb_command);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "USB command channel unavailable: %s", esp_err_to_name(err));
    }
    ESP_LOGI(TAG, "Building=%s station=%s poll=%lu ms Wi-Fi=\"%s\" broker=\"%s\"", logger.config.building,
             logger.config.station,
             (unsigned long)logger.config.poll_ms, logger.config.wifi_ssid, logger.config.mqtt_uri);
    log_meters();
    if (CONFIG_LOGGER_MQTT_TOPIC[0] == '\0') {
        ESP_LOGE(TAG, "MQTT telemetry topic is empty; records cannot be sent (Water logger menu)");
    }
    err = record_queue_init(CONFIG_LOGGER_QUEUE_CAPACITY);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Record queue: boot=%lu pending=%lu next seq=%lu capacity=%d",
                 (unsigned long)record_queue_boot(), (unsigned long)record_queue_pending(),
                 (unsigned long)record_queue_next_seq(), CONFIG_LOGGER_QUEUE_CAPACITY);
    } else {
        ESP_LOGE(TAG, "Record queue unavailable (%s): records are sent directly and lost while offline; "
                      "flash the partition table (dev.bat flash)", esp_err_to_name(err));
    }
    err = modbus_init();
    logger.bus_ready = err == ESP_OK;
    if (!logger.bus_ready) {
        /* Keep running: the app and MQTT commands still work, and the LED shows the fault. */
        ESP_LOGE(TAG, "RS485 initialization failed: %s", esp_err_to_name(err));
        status_led_fault();
    }
    start_network();
    reset_readings();
#if CONFIG_LOGGER_FAKE_ELECTRIC
    ESP_LOGW(TAG, "Electric readings are SIMULATED (test option); water meters are not read");
#else
    ESP_LOGI(TAG, "Electric meters read as CHINT DDSU666; no water meter profile yet");
    ESP_LOGI(TAG, "New meters at address 1 %s", logger.config.auto_assign
                                                    ? "take the address of the only silent electric meter"
                                                    : "are reported, not assigned (automatic assignment off)");
    if (logger.bus_ready) {
        meter_bus_scan_begin(logger.config.meters, logger.config.meter_count);
    }
#endif
    for (unsigned cycle = 0;; ++cycle) {
        run_cycle();
        if (cycle == 0) {
            ESP_LOGI(TAG, "Main task stack headroom after first cycle: %u bytes",
                     (unsigned)uxTaskGetStackHighWaterMark(NULL));
        }
    }
}
