/* Water/electricity meter logger: reads the meters on the RS485 bus every poll interval, queues a
 * record of the readings and sends it to the MQTT broker; between cycles it runs commands from
 * the USB link and MQTT. Module overview in firmware/README.md. */

#include <stdint.h>

#include "commands.h"
#include "device.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "firmware_update.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "meters.h"
#include "network.h"
#include "ota_update.h"
#include "record_queue.h"
#include "records.h"
#include "settings.h"
#include "status_led.h"

/* Longest single wait between checks of the update and the configuration to publish. */
#define IDLE_SLICE_MS 1000
/* The same while an update downloads: how soon its end is noticed. */
#define BUSY_SLICE_MS 250

static const char *TAG = "LOGGER";

/* Until due_us: runs commands as they arrive and, when there is time, asks the listed meter
 * addresses one by one (each probe of an empty address takes the whole Modbus timeout). */
static void idle_until(int64_t due_us)
{
    for (;;) {
        int64_t now = esp_timer_get_time();

        firmware_update_poll();
        if (firmware_update_busy()) {
            /* Leave the connection to the download: no command, no message, no bus scan. */
            if (now >= due_us) {
                return;
            }
            int64_t wait_ms = (due_us - now + 999) / 1000;
            vTaskDelay(pdMS_TO_TICKS(wait_ms < BUSY_SLICE_MS ? wait_ms : BUSY_SLICE_MS));
            continue;
        }
        network_publish_config();
        if (now >= due_us) {
            return;
        }
        commands_run(0);
        if (meters_scan_step(due_us)) {
            continue;
        }
        int64_t wait_ms = (due_us - now + 999) / 1000;
        commands_run(wait_ms < IDLE_SLICE_MS ? (uint32_t)wait_ms : IDLE_SLICE_MS);
    }
}

static void run_cycle(void)
{
    int64_t start_us = esp_timer_get_time();
    int64_t interval_us = (int64_t)settings()->poll_ms * 1000;
    meters_tally_t tally;
    unsigned sent = 0;

    /* Without the queue a record is sent at once: not while an update downloads. */
    if (meters_read(&tally) && (!firmware_update_busy() || record_queue_ready())) {
        records_store();
    }
    status_led_cycle(tally.ok, tally.failed);
    if (!firmware_update_busy()) {
        records_heartbeat();
        /* Leave a fifth of the interval so a long backlog does not delay the next reading. */
        sent = records_send(start_us + interval_us * 4 / 5);
    }
    ESP_LOGI(TAG, "Cycle duration=%lld ms; meters=%u ok=%u failed=%u; records sent=%u pending=%lu",
             (long long)((esp_timer_get_time() - start_us) / 1000), (unsigned)settings()->meter_count, tally.ok,
             tally.failed, sent, (unsigned long)record_queue_pending());
    idle_until(start_us + interval_us);
}

void app_main(void)
{
    esp_err_t err = device_init();

    ESP_LOGI(TAG, "Starting %s firmware %s on ESP-IDF %s from partition %s", device_id(), device_firmware(),
             esp_get_idf_version(), ota_update_running_partition());
    firmware_update_boot();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS unavailable (%s): saved settings cannot be read", esp_err_to_name(err));
    }
    settings_init();
    err = status_led_init(network_led_state, settings_stall_ms());
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Status LEDs unavailable: %s", esp_err_to_name(err));
    }
    if (commands_init() != ESP_OK) {
        ESP_LOGE(TAG, "Out of memory");
        status_led_fault();
        return;
    }
    settings_log();
    meters_log_list();
    records_init();
    if (meters_init() != ESP_OK) {
        /* Keep running: the app and MQTT commands still work, and the LED shows the fault. */
        status_led_fault();
    }
    network_start();

    run_cycle();
    ESP_LOGI(TAG, "Main task stack headroom after first cycle: %u bytes", (unsigned)uxTaskGetStackHighWaterMark(NULL));
    for (;;) {
        run_cycle();
    }
}
