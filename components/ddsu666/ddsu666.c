#include "ddsu666.h"

#include <math.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "modbus.h"

#define READ_HOLDING_REGISTERS 0x03
#define REG_INSTANT 0x2000        /* U (V), I (A), P (kW): three consecutive floats */
#define REG_INSTANT_COUNT 6
#define REG_IMPORT_ENERGY 0x4000  /* Ep (kWh) */
#define REG_ADDR 0x0006           /* Modbus address, 1-247 */
/* Pause after an address write before asking the meter at its new address (as the DDSU666 tool). */
#define ADDRESS_SETTLE_MS 400

static float to_float(const uint16_t words[2])
{
    uint32_t bits = ((uint32_t)words[0] << 16) | words[1];
    float value;

    memcpy(&value, &bits, sizeof(value));
    return value;
}

/* The meter sends single-precision floats; round them so the JSON carries the meter's
 * resolution instead of float noise such as 229.60000610351562. */
static measurement_t measurement(float raw, double scale, int decimals)
{
    double factor = pow(10.0, decimals);
    measurement_t result = {0};

    if (isfinite(raw)) {
        result.valid = true;
        result.value = round((double)raw * scale * factor) / factor;
    }
    return result;
}

static meter_status_t status_of(esp_err_t err)
{
    switch (err) {
    case ESP_OK:
        return METER_STATUS_OK;
    case ESP_ERR_TIMEOUT:
        return METER_STATUS_TIMEOUT;
    case ESP_ERR_INVALID_RESPONSE:
        return METER_STATUS_INVALID_RESPONSE;
    case ESP_ERR_NOT_SUPPORTED:
        return METER_STATUS_REJECTED;
    default:
        return METER_STATUS_ERROR;
    }
}

esp_err_t ddsu666_read(uint8_t slave, int retries, meter_reading_t *reading)
{
    uint16_t instant[REG_INSTANT_COUNT];
    uint16_t energy[2];
    esp_err_t err;

    reading->voltage_v = (measurement_t){0};
    reading->current_a = (measurement_t){0};
    reading->power_w = (measurement_t){0};
    reading->energy_kwh = (measurement_t){0};

    err = modbus_read_retry(slave, READ_HOLDING_REGISTERS, REG_INSTANT, REG_INSTANT_COUNT, instant, retries);
    if (err == ESP_OK) {
        reading->voltage_v = measurement(to_float(&instant[0]), 1.0, 2);
        reading->current_a = measurement(to_float(&instant[2]), 1.0, 3);
        reading->power_w = measurement(to_float(&instant[4]), 1000.0, 1);  /* meter reports kW */
        err = modbus_read_retry(slave, READ_HOLDING_REGISTERS, REG_IMPORT_ENERGY, 2, energy, retries);
        if (err == ESP_OK) {
            reading->energy_kwh = measurement(to_float(energy), 1.0, 2);
        }
    }
    reading->status = status_of(err);
    return err;
}

esp_err_t ddsu666_identify(uint8_t slave)
{
    uint16_t value = 0;
    esp_err_t err = modbus_probe(slave, REG_ADDR, &value);

    if (err == ESP_OK && value != slave) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    return err;
}

esp_err_t ddsu666_set_address(uint8_t current, uint8_t target)
{
    uint16_t value = target;
    esp_err_t err;

    if (current == 0 || current > 247 || target == 0 || target > 247 || current == target) {
        return ESP_ERR_INVALID_ARG;
    }
    /* The acknowledgement may already come from the new address or not at all, so only the
     * read-back below decides. */
    (void)modbus_write(current, REG_ADDR, 1, &value);
    vTaskDelay(pdMS_TO_TICKS(ADDRESS_SETTLE_MS));
    err = modbus_read_retry(target, READ_HOLDING_REGISTERS, REG_ADDR, 1, &value, 1);
    if (err == ESP_OK) {
        return value == target ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
    }
    if (err != ESP_ERR_TIMEOUT) {
        return err;
    }
    return ddsu666_identify(current) == ESP_OK ? ESP_ERR_INVALID_STATE : ESP_ERR_NOT_FOUND;
}
