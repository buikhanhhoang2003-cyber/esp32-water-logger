#include "device.h"

#include <stdio.h>
#include <sys/time.h>
#include <time.h>

#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif_sntp.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

/* Earlier than November 2023 means SNTP has not set the clock yet. */
#define CLOCK_VALID_AFTER 1700000000
/* Long enough for a reply over USB or MQTT to leave before the restart. */
#define RESTART_DELAY_MS 1500

static const char *TAG = "DEVICE";
static char id[33];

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

esp_err_t device_init(void)
{
    uint8_t mac[6] = {0};

    if (CONFIG_LOGGER_DEVICE_ID[0] != '\0') {
        snprintf(id, sizeof(id), "%s", CONFIG_LOGGER_DEVICE_ID);
    } else {
        esp_read_mac(mac, ESP_MAC_WIFI_STA);
        snprintf(id, sizeof(id), "ESP32_%02X%02X%02X", mac[3], mac[4], mac[5]);
    }
    return init_nvs();
}

const char *device_id(void)
{
    return id;
}

const char *device_firmware(void)
{
    return esp_app_get_description()->version;
}

const char *device_reset_reason(void)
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

int64_t device_uptime_s(void)
{
    return esp_timer_get_time() / 1000000;
}

static void on_clock_set(struct timeval *tv)
{
    char ts[TELEMETRY_TS_LEN];

    telemetry_format_time(tv->tv_sec, ts);
    ESP_LOGI(TAG, "Clock set by SNTP: %s", ts);
}

void device_clock_start(void)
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

bool device_clock(int64_t *epoch_s)
{
    time_t now = time(NULL);

    if (now < CLOCK_VALID_AFTER) {
        return false;
    }
    *epoch_s = (int64_t)now;
    return true;
}

bool device_clock_text(char ts[TELEMETRY_TS_LEN])
{
    int64_t now;

    if (!device_clock(&now)) {
        return false;
    }
    telemetry_format_time(now, ts);
    return true;
}

void device_restart(const char *why)
{
    ESP_LOGW(TAG, "Restarting: %s", why);
    vTaskDelay(pdMS_TO_TICKS(RESTART_DELAY_MS));
    esp_restart();
}
