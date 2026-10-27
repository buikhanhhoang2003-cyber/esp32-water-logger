#pragma once

#include <stdint.h>

#include "esp_err.h"
#include "telemetry.h"

/* Reads voltage, current, active power and imported energy from a CHINT DDSU666
 * single-phase meter: registers 2000H-2005H (U V, I A, P kW) and 4000H (Ep kWh),
 * IEEE-754 floats with the high word first. Timeouts are retried `retries` times. Fills
 * `reading` including its status ("ok", "timeout", "invalid_response", "rejected" or
 * "error"); values that could not be read are marked invalid. Returns the first Modbus
 * error, ESP_OK otherwise. */
esp_err_t ddsu666_read(uint8_t slave, int retries, electric_reading_t *reading);

/* One read of the Addr register (0006H), quietly. ESP_OK when a DDSU666 answers with its own
 * address, ESP_ERR_TIMEOUT when nothing answers, ESP_ERR_INVALID_RESPONSE when something else
 * or several devices answer. */
esp_err_t ddsu666_identify(uint8_t slave);

/* Moves the meter at `current` to `target` and checks it answers there. ESP_ERR_INVALID_STATE:
 * it still answers at `current` (the meter refused); ESP_ERR_NOT_FOUND: it answers at neither;
 * ESP_ERR_INVALID_RESPONSE: garbled answer at `target` (several meters moved at once). */
esp_err_t ddsu666_set_address(uint8_t current, uint8_t target);
