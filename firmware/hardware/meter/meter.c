#include "meter.h"

#include <string.h>

const char *meter_type_name(unsigned type)
{
    switch (type) {
    case METER_ELECTRIC:
        return "electric";
    case METER_WATER:
        return "water";
    default:
        return NULL;
    }
}

const char *meter_status_name(meter_status_t status)
{
    switch (status) {
    case METER_STATUS_PENDING:
        return "pending";
    case METER_STATUS_OK:
        return "ok";
    case METER_STATUS_SIMULATED:
        return "simulated";
    case METER_STATUS_TIMEOUT:
        return "timeout";
    case METER_STATUS_INVALID_RESPONSE:
        return "invalid_response";
    case METER_STATUS_REJECTED:
        return "rejected";
    case METER_STATUS_ERROR:
        return "error";
    case METER_STATUS_UNSUPPORTED:
        return "unsupported";
    default:
        return "unknown";
    }
}

bool meter_status_answered(meter_status_t status)
{
    return status == METER_STATUS_OK || status == METER_STATUS_SIMULATED;
}

bool meter_status_failed(meter_status_t status)
{
    return !meter_status_answered(status) && status != METER_STATUS_PENDING && status != METER_STATUS_UNSUPPORTED;
}

bool meter_type_parse(const char *name, meter_type_t *type)
{
    if (name == NULL || type == NULL) {
        return false;
    }
    if (strcmp(name, "electric") == 0) {
        *type = METER_ELECTRIC;
        return true;
    }
    if (strcmp(name, "water") == 0) {
        *type = METER_WATER;
        return true;
    }
    return false;
}

const char *meter_list_check(const meter_t meters[], size_t count)
{
    bool used[METER_MAX_ADDRESS + 1] = {false};

    if (count > METER_MAX_COUNT) {
        return "too many meters: at most 32 per RS485 bus";
    }
    if (count > 0 && meters == NULL) {
        return "no meter list";
    }
    for (size_t index = 0; index < count; ++index) {
        unsigned address = meters[index].address;

        if (meter_type_name(meters[index].type) == NULL) {
            return "unknown meter type: use electric or water";
        }
        if (address == METER_NEW_ADDRESS) {
            return "address 1 is kept free for new meters";
        }
        if (address < METER_MIN_ADDRESS || address > METER_MAX_ADDRESS) {
            return "address out of range: use 2-247";
        }
        if (used[address]) {
            return "address listed twice";
        }
        used[address] = true;
    }
    return NULL;
}

void meter_list_sort(meter_t meters[], size_t count)
{
    /* Insertion sort: at most 32 entries. */
    for (size_t index = 1; index < count; ++index) {
        meter_t meter = meters[index];
        size_t slot = index;

        while (slot > 0 && meters[slot - 1].address > meter.address) {
            meters[slot] = meters[slot - 1];
            --slot;
        }
        meters[slot] = meter;
    }
}

int meter_list_find(const meter_t meters[], size_t count, unsigned address)
{
    for (size_t index = 0; index < count; ++index) {
        if (meters[index].address == address) {
            return (int)index;
        }
    }
    return -1;
}

int meter_only_missing(const bool missing[], size_t count)
{
    int found = -1;

    for (size_t index = 0; index < count; ++index) {
        if (missing[index]) {
            if (found >= 0) {
                return -2;
            }
            found = (int)index;
        }
    }
    return found;
}
