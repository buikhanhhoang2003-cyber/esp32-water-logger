#include "meters.h"

#include <math.h>
#include <string.h>

#include "ddsu666.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "meter_bus.h"
#include "modbus.h"
#include "sdkconfig.h"
#include "settings.h"

static const char *TAG = "METERS";
static bool bus_ready;
static meter_reading_t readings[METER_MAX_COUNT];

static void reset_readings(void)
{
    const device_config_t *config = settings();

    memset(readings, 0, sizeof(readings));
    for (size_t index = 0; index < config->meter_count; ++index) {
        readings[index].status =
            config->meters[index].type == METER_ELECTRIC ? METER_STATUS_PENDING : METER_STATUS_UNSUPPORTED;
    }
}

static void start_scan(void)
{
#if !CONFIG_LOGGER_FAKE_ELECTRIC
    if (bus_ready) {
        meter_bus_scan_begin(settings()->meters, settings()->meter_count);
    }
#endif
}

esp_err_t meters_init(void)
{
    esp_err_t err = modbus_init();

    bus_ready = err == ESP_OK;
    if (!bus_ready) {
        ESP_LOGE(TAG, "RS485 initialization failed: %s", esp_err_to_name(err));
    }
    reset_readings();
#if CONFIG_LOGGER_FAKE_ELECTRIC
    ESP_LOGW(TAG, "Electric readings are SIMULATED (test option); water meters are not read");
#else
    ESP_LOGI(TAG, "Electric meters read as CHINT DDSU666; no water meter profile yet");
    ESP_LOGI(TAG, "New meters at address 1 %s", settings()->auto_assign
                                                    ? "take the address of the only silent electric meter"
                                                    : "are reported, not assigned (automatic assignment off)");
#endif
    start_scan();
    return err;
}

bool meters_bus_ready(void)
{
    return bus_ready;
}

void meters_list_changed(void)
{
    reset_readings();
    meters_log_list();
    start_scan();
}

esp_err_t meters_rescan(void)
{
    if (!bus_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    start_scan();
    return ESP_OK;
}

#if CONFIG_LOGGER_FAKE_ELECTRIC
static measurement_t rounded(double value, double scale)
{
    return (measurement_t){.valid = true, .value = round(value * scale) / scale};
}

/* Plausible single-phase values so Wi-Fi and MQTT can be tested without meters. */
static void simulate(const meter_t meters[], size_t count)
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
        reading->status = METER_STATUS_SIMULATED;
        reading->voltage_v = rounded(voltage, 10);
        reading->current_a = rounded(current, 1000);
        reading->power_w = rounded(power, 10);
        reading->energy_kwh = rounded(energy_kwh[index], 100);
    }
}
#else
/* Electric meters are CHINT DDSU666; there is no water meter profile yet, so water meters stay
 * "unsupported". A failing meter only marks its own reading; one that did not answer last cycle
 * gets a single attempt, so absent meters cost little bus time. */
static void read_all(const meter_t meters[], size_t count)
{
    for (size_t index = 0; index < count; ++index) {
        meter_reading_t *reading = &readings[index];
        bool silent = reading->status == METER_STATUS_TIMEOUT;

        reading->assigned = false;
        if (meters[index].type == METER_ELECTRIC) {
            ddsu666_read(meters[index].address, silent ? 0 : CONFIG_LOGGER_RETRIES, reading);
        } else {
            reading->status = METER_STATUS_UNSUPPORTED;
        }
    }
}
#endif

bool meters_read(meters_tally_t *tally)
{
    const device_config_t *config = settings();

    *tally = (meters_tally_t){0};
    if (!bus_ready || config->meter_count == 0) {
        return false;
    }
#if CONFIG_LOGGER_FAKE_ELECTRIC
    simulate(config->meters, config->meter_count);
#else
    read_all(config->meters, config->meter_count);
    meter_bus_handle_new(config->meters, readings, config->meter_count, config->auto_assign);
#endif
    for (size_t index = 0; index < config->meter_count; ++index) {
        if (meter_status_answered(readings[index].status)) {
            ++tally->ok;
        } else if (meter_status_failed(readings[index].status)) {
            ++tally->failed;
        }
    }
    return true;
}

const meter_reading_t *meters_readings(void)
{
    return readings;
}

bool meters_scan_step(int64_t due_us)
{
#if CONFIG_LOGGER_FAKE_ELECTRIC
    (void)due_us;
    return false;
#else
    int64_t now = esp_timer_get_time();
    int64_t probe_us = (int64_t)modbus_attempt_ms() * 1000;

    if (!bus_ready || meter_bus_scan_next() == 0 || now + probe_us >= due_us) {
        return false;
    }
    meter_bus_scan_continue(now + probe_us + 1000);
    return true;
#endif
}

void meters_bus_state(meters_bus_state_t *state)
{
    state->new_meter = meter_bus_new_name(meter_bus_new_state());
    state->scan_done = meter_bus_scan_done();
    state->scan_next = meter_bus_scan_next();
    state->found_count = meter_bus_scan_found(&state->found);
    state->missing_count = meter_bus_scan_missing(&state->missing);
}

void meters_log_list(void)
{
    const device_config_t *config = settings();

    ESP_LOGI(TAG, "Meter list: %u meter(s)", (unsigned)config->meter_count);
    for (size_t index = 0; index < config->meter_count; ++index) {
        ESP_LOGI(TAG, "  %s meter at address %u", meter_type_name(config->meters[index].type),
                 config->meters[index].address);
    }
}
