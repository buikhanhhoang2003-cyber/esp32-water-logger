#pragma once

#include <stdint.h>

#include "esp_err.h"

esp_err_t modbus_init(void);
/* Reads registers with function 03H or 04H, retrying a timeout `retries` times. */
esp_err_t modbus_read_retry(uint8_t slave, uint8_t func, uint16_t addr, uint16_t count, uint16_t *data,
                            int retries);
/* modbus_read_retry() with the configured number of retries. */
esp_err_t modbus_read(uint8_t slave, uint8_t func, uint16_t addr, uint16_t count, uint16_t *data);
/* One read of one holding register without a warning when nothing answers: for addresses that
 * may well be empty. ESP_ERR_TIMEOUT means silence; ESP_ERR_INVALID_RESPONSE means something
 * answered with a garbled frame or an exception. */
esp_err_t modbus_probe(uint8_t slave, uint16_t addr, uint16_t *value);
/* Writes up to MODBUS_WRITE_MAX holding registers with function 10H, one attempt. */
#define MODBUS_WRITE_MAX 8
esp_err_t modbus_write(uint8_t slave, uint16_t addr, uint16_t count, const uint16_t *data);
/* Longest a single attempt takes when nothing answers: response timeout plus the cooldown the
 * master waits after a timeout. */
uint32_t modbus_attempt_ms(void);
void modbus_deinit(void);
