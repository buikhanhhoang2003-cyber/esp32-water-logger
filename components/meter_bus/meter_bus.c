#include "meter_bus.h"

#include <stdio.h>
#include <string.h>

#include "ddsu666.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "modbus.h"
#include "sdkconfig.h"

/* Failed address writes in a row before the logger leaves the new meter alone until it is
 * disconnected (a meter that refuses the write would otherwise be retried every cycle). */
#define MAX_ASSIGN_FAILURES 3
/* Cycles in a row a position's meter must stay silent before a new meter may take its
 * address: one missed reading of a flaky meter is not a replacement. */
#define SILENT_CYCLES_TO_REPLACE 2

static const char *TAG = "METER_BUS";

static const char REASON_DISABLED[] =
    "automatic assignment is off (Water logger menu); set its address by hand";
static const char REASON_NONE_MISSING[] =
    "every configured position answers, so it replaces none; set its address by hand or add its position";
static const char REASON_SEVERAL_MISSING[] =
    "several positions are silent and it could replace any of them; set its address by hand";
static const char REASON_TARGET_BUSY[] =
    "the address of the only silent position answers again; nothing to replace";
static const char REASON_GAVE_UP[] =
    "giving it an address failed several times; set it by hand (DDSU666 tool or the meter button)";

static bool read_every_cycle[METER_MAX_ADDRESS + 1];
static bool scan_started;
static unsigned next_address;
static uint8_t found[METER_BUS_MAX_FOUND];
static size_t found_count;

static meter_bus_new_t new_state = METER_BUS_NEW_NONE;
static const char *new_reason;
static unsigned assign_failures;
static uint8_t silent_cycles[METER_MAX_ROOMS];

static void describe(unsigned address, char *text, size_t size)
{
    unsigned position = 0;

    switch (meter_address_role(address, &position)) {
    case METER_ROLE_NEW:
        snprintf(text, size, "new meter (factory address)");
        break;
    case METER_ROLE_MAIN:
        snprintf(text, size, "main or common-area meter, not read; a room meter needs address 10+n "
                             "for position n");
        break;
    case METER_ROLE_ELECTRIC:
        snprintf(text, size, "electric meter of position %u, which is not configured", position);
        break;
    case METER_ROLE_WATER:
        snprintf(text, size, "water meter of position %u (water meters are not read yet)", position);
        break;
    default:
        snprintf(text, size, "reserved address, not read; a room meter needs address 10+n for position n");
        break;
    }
}

void meter_bus_scan_begin(const room_address_t rooms[], size_t count)
{
    memset(read_every_cycle, 0, sizeof(read_every_cycle));
    for (size_t index = 0; index < count; ++index) {
        read_every_cycle[rooms[index].electric_slave] = true;
    }
    found_count = 0;
    /* Address 1 is asked every cycle by meter_bus_handle_new(). */
    next_address = METER_NEW_ADDRESS + 1;
    scan_started = true;
    ESP_LOGI(TAG, "Bus scan of addresses %u-%u runs in the idle time between read cycles",
             next_address, METER_MAX_ADDRESS);
}

static void log_scan_result(void)
{
    char list[METER_BUS_MAX_FOUND * 4 + 1] = "";
    size_t used = 0;

    for (size_t index = 0; index < found_count && used < sizeof(list); ++index) {
        used += (size_t)snprintf(list + used, sizeof(list) - used, "%s%u", index == 0 ? "" : ",", found[index]);
    }
    if (found_count == 0) {
        ESP_LOGI(TAG, "Bus scan done: only the configured electric meters answer");
    } else {
        ESP_LOGW(TAG, "Bus scan done: %u other address(es) answer: %s", (unsigned)found_count, list);
    }
}

bool meter_bus_scan_continue(int64_t deadline_us)
{
    int64_t attempt_us = (int64_t)modbus_attempt_ms() * 1000;

    while (scan_started && next_address <= METER_MAX_ADDRESS && esp_timer_get_time() + attempt_us < deadline_us) {
        unsigned address = next_address++;

        if (!read_every_cycle[address]) {
            esp_err_t err = ddsu666_identify((uint8_t)address);
            /* Any frame back, even a garbled one or an exception, means a device is there. */
            if (err == ESP_OK || err == ESP_ERR_INVALID_RESPONSE) {
                char text[112];
                describe(address, text, sizeof(text));
                ESP_LOGW(TAG, "Bus scan: address %u answers%s: %s", address,
                         err == ESP_OK ? "" : " (garbled or not a DDSU666)", text);
                if (found_count < METER_BUS_MAX_FOUND) {
                    found[found_count++] = (uint8_t)address;
                }
            }
        }
        if (next_address > METER_MAX_ADDRESS) {
            log_scan_result();
        }
    }
    return meter_bus_scan_done();
}

bool meter_bus_scan_done(void)
{
    return scan_started && next_address > METER_MAX_ADDRESS;
}

size_t meter_bus_scan_found(const uint8_t **addresses)
{
    *addresses = found;
    return found_count;
}

static void leave_waiting(const char *reason)
{
    if (new_state != METER_BUS_NEW_WAITING || new_reason != reason) {
        ESP_LOGW(TAG, "New meter at address 1 left as is: %s", reason);
    }
    new_state = METER_BUS_NEW_WAITING;
    new_reason = reason;
}

static const char *assign_failure(esp_err_t err)
{
    switch (err) {
    case ESP_ERR_INVALID_STATE:
        return "it still answers at address 1, so it refused the write";
    case ESP_ERR_NOT_FOUND:
        return "it answers at neither address";
    case ESP_ERR_INVALID_RESPONSE:
        return "garbled answer at the new address: several new meters may have moved at once";
    default:
        return "Modbus error";
    }
}

int meter_bus_handle_new(const room_address_t rooms[], room_reading_t readings[], size_t count, bool assign)
{
    bool missing[METER_MAX_ROOMS] = {false};
    bool settling = false;
    esp_err_t err;
    uint8_t address;
    int target;

    count = count < METER_MAX_ROOMS ? count : METER_MAX_ROOMS;
    for (size_t index = 0; index < count; ++index) {
        const char *status = readings[index].electric.status;
        bool silent = status != NULL && strcmp(status, "timeout") == 0;

        if (!silent) {
            silent_cycles[index] = 0;
        } else if (silent_cycles[index] < SILENT_CYCLES_TO_REPLACE) {
            ++silent_cycles[index];
        }
        missing[index] = silent_cycles[index] >= SILENT_CYCLES_TO_REPLACE;
        settling = settling || (silent && !missing[index]);
    }
    err = ddsu666_identify(METER_NEW_ADDRESS);
    if (err == ESP_ERR_TIMEOUT) {
        if (new_state != METER_BUS_NEW_NONE) {
            ESP_LOGI(TAG, "Address 1 is silent again");
        }
        new_state = METER_BUS_NEW_NONE;
        new_reason = NULL;
        assign_failures = 0;
        return -1;
    }
    if (err != ESP_OK) {
        if (new_state != METER_BUS_NEW_GARBLED) {
            ESP_LOGE(TAG, "Address 1 answers garbled (%s): probably more than one new meter; "
                          "connect new meters one at a time", esp_err_to_name(err));
        }
        new_state = METER_BUS_NEW_GARBLED;
        new_reason = NULL;
        return -1;
    }
    if (!assign) {
        leave_waiting(REASON_DISABLED);
        return -1;
    }
    if (assign_failures >= MAX_ASSIGN_FAILURES) {
        leave_waiting(REASON_GAVE_UP);
        return -1;
    }
    if (settling) {
        /* A position just went silent: decide once it has stayed silent long enough. */
        new_state = METER_BUS_NEW_WAITING;
        return -1;
    }
    target = meter_only_missing(missing, count);
    if (target == -1) {
        leave_waiting(REASON_NONE_MISSING);
        return -1;
    }
    if (target == -2) {
        leave_waiting(REASON_SEVERAL_MISSING);
        return -1;
    }
    address = rooms[target].electric_slave;
    /* A meter that only missed this cycle's reading must not get a twin. */
    if (ddsu666_identify(address) != ESP_ERR_TIMEOUT) {
        leave_waiting(REASON_TARGET_BUSY);
        return -1;
    }
    ESP_LOGW(TAG, "New meter at address 1: giving it address %u (electric meter of position %u)",
             address, rooms[target].position);
    err = ddsu666_set_address(METER_NEW_ADDRESS, address);
    if (err != ESP_OK) {
        ++assign_failures;
        ESP_LOGE(TAG, "Address %u not taken, attempt %u of %u: %s (%s)", address, assign_failures,
                 MAX_ASSIGN_FAILURES, assign_failure(err), esp_err_to_name(err));
        new_state = METER_BUS_NEW_WAITING;
        new_reason = NULL;
        return -1;
    }
    assign_failures = 0;
    silent_cycles[target] = 0;
    new_state = METER_BUS_NEW_NONE;
    new_reason = NULL;
    ddsu666_read(address, CONFIG_LOGGER_RETRIES, &readings[target].electric);
    readings[target].electric.event = "assigned";
    ESP_LOGW(TAG, "Position %u now reads the new meter at address %u (status %s)",
             rooms[target].position, address, readings[target].electric.status);
    return target;
}

meter_bus_new_t meter_bus_new_state(void)
{
    return new_state;
}

const char *meter_bus_new_name(meter_bus_new_t state)
{
    switch (state) {
    case METER_BUS_NEW_WAITING:
        return "waiting";
    case METER_BUS_NEW_GARBLED:
        return "garbled";
    default:
        return "none";
    }
}
