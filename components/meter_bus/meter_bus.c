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
/* Cycles in a row a configured electric meter must stay silent before a new meter may take its
 * address: one missed reading of a flaky meter is not a replacement. */
#define SILENT_CYCLES_TO_REPLACE 2

static const char *TAG = "METER_BUS";

static const char REASON_DISABLED[] =
    "automatic assignment is off; set its address by hand";
static const char REASON_NONE_MISSING[] =
    "every configured electric meter answers, so it replaces none; set its address by hand and add it to the list";
static const char REASON_SEVERAL_MISSING[] =
    "several electric meters are silent and it could replace any of them; set its address by hand";
static const char REASON_TARGET_BUSY[] =
    "the address of the only silent electric meter answers again; nothing to replace";
static const char REASON_GAVE_UP[] =
    "giving it an address failed several times; set it by hand (DDSU666 tool or the meter button)";

static bool scan_started;
static uint8_t scan_list[METER_MAX_COUNT];
static size_t scan_count;
static size_t scan_index;
static uint8_t answered[METER_BUS_MAX_FOUND];
static size_t answered_count;
static uint8_t silent[METER_BUS_MAX_FOUND];
static size_t silent_count;

static meter_bus_new_t new_state = METER_BUS_NEW_NONE;
static const char *new_reason;
static unsigned assign_failures;
static uint8_t silent_cycles[METER_MAX_COUNT];

void meter_bus_scan_begin(const meter_t meters[], size_t count)
{
    scan_count = 0;
    for (size_t index = 0; index < count && index < METER_MAX_COUNT; ++index) {
        scan_list[scan_count++] = meters[index].address;
    }
    /* The list changed: silence counted against the old list means nothing now. */
    memset(silent_cycles, 0, sizeof(silent_cycles));
    assign_failures = 0;
    answered_count = 0;
    silent_count = 0;
    scan_index = 0;
    scan_started = true;
    if (scan_count == 0) {
        ESP_LOGI(TAG, "Bus scan skipped: the meter list is empty");
    } else {
        ESP_LOGI(TAG, "Bus scan of the %u listed address(es) runs in the idle time between read cycles",
                 (unsigned)scan_count);
    }
}

static void format_addresses(char *text, size_t size, const uint8_t addresses[], size_t count)
{
    size_t used = 0;

    text[0] = '\0';
    for (size_t index = 0; index < count && used < size; ++index) {
        used += (size_t)snprintf(text + used, size - used, "%s%u", index == 0 ? "" : ",", addresses[index]);
    }
}

static void log_scan_result(void)
{
    char list[METER_BUS_MAX_FOUND * 4 + 1];

    if (silent_count == 0) {
        ESP_LOGI(TAG, "Bus scan done: all %u listed address(es) answer", (unsigned)answered_count);
    } else {
        format_addresses(list, sizeof(list), silent, silent_count);
        ESP_LOGW(TAG, "Bus scan done: %u of %u listed address(es) do not answer: %s", (unsigned)silent_count,
                 (unsigned)scan_count, list);
    }
}

bool meter_bus_scan_continue(int64_t deadline_us)
{
    int64_t attempt_us = (int64_t)modbus_attempt_ms() * 1000;

    while (scan_started && scan_index < scan_count && esp_timer_get_time() + attempt_us < deadline_us) {
        uint8_t address = scan_list[scan_index++];
        esp_err_t err = ddsu666_identify(address);

        /* Any frame back, even a garbled one (a water meter, another model), means a device is there. */
        if (err == ESP_OK || err == ESP_ERR_INVALID_RESPONSE) {
            answered[answered_count++] = address;
        } else {
            silent[silent_count++] = address;
        }
        if (scan_index == scan_count) {
            log_scan_result();
        }
    }
    return meter_bus_scan_done();
}

bool meter_bus_scan_done(void)
{
    return scan_started && scan_index >= scan_count;
}

unsigned meter_bus_scan_next(void)
{
    return scan_started && scan_index < scan_count ? scan_list[scan_index] : 0;
}

size_t meter_bus_scan_found(const uint8_t **addresses)
{
    *addresses = answered;
    return answered_count;
}

size_t meter_bus_scan_missing(const uint8_t **addresses)
{
    *addresses = silent;
    return silent_count;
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

int meter_bus_handle_new(const meter_t meters[], meter_reading_t readings[], size_t count, bool assign)
{
    bool missing[METER_MAX_COUNT] = {false};
    bool settling = false;
    esp_err_t err;
    uint8_t address;
    int target;

    count = count < METER_MAX_COUNT ? count : METER_MAX_COUNT;
    for (size_t index = 0; index < count; ++index) {
        const char *status = readings[index].status;
        /* Only electric meters can be replaced: there is no water meter profile yet. */
        bool silent = meters[index].type == METER_ELECTRIC && status != NULL && strcmp(status, "timeout") == 0;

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
        /* A meter just went silent: decide once it has stayed silent long enough. */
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
    address = meters[target].address;
    /* A meter that only missed this cycle's reading must not get a twin. */
    if (ddsu666_identify(address) != ESP_ERR_TIMEOUT) {
        leave_waiting(REASON_TARGET_BUSY);
        return -1;
    }
    ESP_LOGW(TAG, "New meter at address 1: giving it address %u (the silent electric meter)", address);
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
    ddsu666_read(address, CONFIG_LOGGER_RETRIES, &readings[target]);
    readings[target].event = "assigned";
    ESP_LOGW(TAG, "Address %u now reads the new meter (status %s)", address, readings[target].status);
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
