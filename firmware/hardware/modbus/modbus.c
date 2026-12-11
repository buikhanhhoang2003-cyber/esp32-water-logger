#include "modbus.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "mbcontroller.h"
#include "sdkconfig.h"
#include "soc/soc_caps.h"

static const char *TAG = "MODBUS";
static void *master;

static esp_err_t check_pins(void)
{
    if (CONFIG_LOGGER_UART_PORT >= SOC_UART_NUM) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!GPIO_IS_VALID_OUTPUT_GPIO(CONFIG_LOGGER_TX_GPIO) ||
        !GPIO_IS_VALID_GPIO(CONFIG_LOGGER_RX_GPIO) ||
        CONFIG_LOGGER_TX_GPIO == CONFIG_LOGGER_RX_GPIO) {
        return ESP_ERR_INVALID_ARG;
    }
    /* RTS -1: the transceiver switches direction itself (iMaker board); uart_set_pin() leaves it unrouted. */
#if CONFIG_LOGGER_RTS_GPIO >= 0
    if (!GPIO_IS_VALID_OUTPUT_GPIO(CONFIG_LOGGER_RTS_GPIO) ||
        CONFIG_LOGGER_TX_GPIO == CONFIG_LOGGER_RTS_GPIO ||
        CONFIG_LOGGER_RX_GPIO == CONFIG_LOGGER_RTS_GPIO) {
        return ESP_ERR_INVALID_ARG;
    }
#endif
    return ESP_OK;
}

static mb_communication_info_t serial_config(void)
{
    mb_communication_info_t comm = {0};
    comm.ser_opts.port = CONFIG_LOGGER_UART_PORT;
    comm.ser_opts.mode = MB_RTU;
    comm.ser_opts.baudrate = CONFIG_LOGGER_BAUD;
#if CONFIG_LOGGER_PARITY_EVEN
    comm.ser_opts.parity = MB_PARITY_EVEN;
#elif CONFIG_LOGGER_PARITY_ODD
    comm.ser_opts.parity = MB_PARITY_ODD;
#else
    comm.ser_opts.parity = MB_PARITY_NONE;
#endif
    comm.ser_opts.response_tout_ms = CONFIG_LOGGER_TIMEOUT_MS;
    comm.ser_opts.data_bits = UART_DATA_8_BITS;
#if CONFIG_LOGGER_STOP_BITS_TWO
    comm.ser_opts.stop_bits = UART_STOP_BITS_2;
#else
    comm.ser_opts.stop_bits = UART_STOP_BITS_1;
#endif
    return comm;
}

esp_err_t modbus_init(void)
{
    esp_err_t err;
    mb_communication_info_t comm;

    if (master != NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    err = check_pins();
    if (err != ESP_OK) {
        return err;
    }
    comm = serial_config();
    err = mbc_master_create_serial(&comm, &master);
    if (err != ESP_OK) {
        return err;
    }
    err = uart_set_pin(CONFIG_LOGGER_UART_PORT, CONFIG_LOGGER_TX_GPIO,
                       CONFIG_LOGGER_RX_GPIO, CONFIG_LOGGER_RTS_GPIO, UART_PIN_NO_CHANGE);
    if (err != ESP_OK) {
        goto fail;
    }
    err = uart_set_mode(CONFIG_LOGGER_UART_PORT, UART_MODE_RS485_HALF_DUPLEX);
    if (err != ESP_OK) {
        goto fail;
    }
    err = mbc_master_start(master);
    if (err != ESP_OK) {
        goto fail;
    }
    /* The library logs an error for every unanswered request, a line a second while the bus is
     * scanned; failed reads are reported by send() instead. */
    esp_log_level_set("MB_CONTROLLER_MASTER", ESP_LOG_NONE);
    ESP_LOGI(TAG, "RTU master ready, UART=%d baud=%d", CONFIG_LOGGER_UART_PORT, CONFIG_LOGGER_BAUD);
    return ESP_OK;

fail:
    modbus_deinit();
    return err;
}

static esp_err_t send(mb_param_request_t *request, void *data, int retries, bool warn)
{
    esp_err_t err = ESP_FAIL;
    int attempts = 0;

    for (int attempt = 0; attempt <= retries; ++attempt) {
        attempts = attempt + 1;
        err = mbc_master_send_request(master, request, data);
        if (err != ESP_ERR_TIMEOUT) {
            break;
        }
    }
    if (err != ESP_OK && warn) {
        ESP_LOGW(TAG, "slave=%u function=%u failed after %d attempt(s): %s",
                 request->slave_addr, request->command, attempts, esp_err_to_name(err));
    }
    return err;
}

static bool valid_request(uint8_t slave, uint16_t addr, uint16_t count, uint16_t max_count)
{
    return slave != 0 && slave <= 247 && count != 0 && count <= max_count && (uint32_t)addr + count <= 65536;
}

esp_err_t modbus_read_retry(uint8_t slave, uint8_t func, uint16_t addr, uint16_t count, uint16_t *data,
                            int retries)
{
    mb_param_request_t request = {0};

    if (master == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (data == NULL || retries < 0 || !valid_request(slave, addr, count, 125) || (func != 0x03 && func != 0x04)) {
        return ESP_ERR_INVALID_ARG;
    }
    request.slave_addr = slave;
    request.command = func;
    request.reg_start = addr;
    request.reg_size = count;
    return send(&request, data, retries, true);
}

esp_err_t modbus_read(uint8_t slave, uint8_t func, uint16_t addr, uint16_t count, uint16_t *data)
{
    return modbus_read_retry(slave, func, addr, count, data, CONFIG_LOGGER_RETRIES);
}

esp_err_t modbus_probe(uint8_t slave, uint16_t addr, uint16_t *value)
{
    mb_param_request_t request = {0};

    if (master == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (value == NULL || !valid_request(slave, addr, 1, 1)) {
        return ESP_ERR_INVALID_ARG;
    }
    request.slave_addr = slave;
    request.command = 0x03;
    request.reg_start = addr;
    request.reg_size = 1;
    return send(&request, value, 0, false);
}

esp_err_t modbus_write(uint8_t slave, uint16_t addr, uint16_t count, const uint16_t *data)
{
    mb_param_request_t request = {0};
    uint16_t values[MODBUS_WRITE_MAX];

    if (master == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (data == NULL || !valid_request(slave, addr, count, MODBUS_WRITE_MAX)) {
        return ESP_ERR_INVALID_ARG;
    }
    memcpy(values, data, count * sizeof(values[0]));
    request.slave_addr = slave;
    request.command = 0x10;
    request.reg_start = addr;
    request.reg_size = count;
    return send(&request, values, 0, false);
}

uint32_t modbus_attempt_ms(void)
{
#ifdef CONFIG_FMB_MASTER_TIMEOUT_COOLDOWN_MS
    return CONFIG_LOGGER_TIMEOUT_MS + CONFIG_FMB_MASTER_TIMEOUT_COOLDOWN_MS;
#else
    return CONFIG_LOGGER_TIMEOUT_MS;
#endif
}

void modbus_deinit(void)
{
    if (master != NULL) {
        esp_err_t err = mbc_master_delete(master);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Master cleanup failed: %s", esp_err_to_name(err));
        }
        master = NULL;
    }
}

